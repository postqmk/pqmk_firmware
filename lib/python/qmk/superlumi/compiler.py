"""SuperLumi code generator: the lowered tree from qmk.superlumi.lower to a bytecode image.

The language has already been checked and lowered to integer maths on int32 values: lowering decided where numbers
are 16.16 and where they are whole, worked out the constants and named the VM's values and functions. What's left here
is laying out the storage (globals, arrays, and local slots reused once their block ends) and emitting the code with
its jumps. The code uses the VM's combined instructions where it can: operators with a constant operand, comparisons
that jump, a local plus a constant in place, a built-in value times a constant. Of two operands that can go in either
order, the one that needs more stack goes first, so deep expressions fit the VM's stack. Loops test their condition at
the bottom, and fresh locals skip their store of 0. verify() repeats the VM's stack analysis to report problems with a
line number.

The lowered tree:

    expressions  num value, name name (a local or global), var name (a VM value), index name indices,
                 call name args (a VM function), unary op e (- !), binary op a b, logic op a b (&& ||), cond cond a b
    statements   block body, local name value, set target value (target is a name or index), if cond then other,
                 while cond body, loop cond step body (continue runs step), unrolled bodies (copies of a loop body),
                 break, continue, return value (None in handlers without a value)

Every name is unique: lowering gives globals, arrays and locals distinct prefixes.
"""
import struct

from qmk.superlumi import bytecode
from qmk.superlumi.bytecode import Image, JUMPS, OPS, OP_NAMES, OPERAND_SIZES, STACK_EFFECTS, FUNC_IDS, VAR_IDS, to_i32
from qmk.superlumi.nodes import CompileError

BINARY_OPS = {
    '+': 'add',
    '-': 'sub',
    '*': 'mul',
    '/': 'div',
    '%': 'mod',
    '&': 'and',
    '<<': 'shl',
    '>>': 'shr',
    '==': 'eq',
    '!=': 'ne',
    '<': 'lt',
    '<=': 'le',
    '>': 'gt',
    '>=': 'ge',
}

# Operators with a constant right-hand side get one instruction that carries the constant
IMMEDIATE_OPS = {'+': 'addi', '*': 'muli', '&': 'andi', '<<': 'shli', '>>': 'shri'}
COMMUTATIVE = {'+', '*', '&'}
# Operators and functions whose operands can be worked out in either order: the same operator, or its mirror image
SWAPPED = {'+': '+', '*': '*', '&': '&', '==': '==', '!=': '!=', '<': '>', '<=': '>=', '>': '<', '>=': '<='}
SYMMETRIC_FUNCTIONS = {'min', 'max', 'mul'}

# Comparisons in conditions jump directly; when the jump is for a false condition, it uses the opposite comparison
COMPARE_JUMPS = {'==': 'jeq', '!=': 'jne', '<': 'jlt', '<=': 'jle', '>': 'jgt', '>=': 'jge'}
OPPOSITE = {'==': '!=', '!=': '==', '<': '>=', '<=': '>', '>': '<=', '>=': '<'}


class Emitter:
    def __init__(self):
        self.code = bytearray()
        self.lines = {}  # instruction offset -> source line
        self.fixups = []  # (operand offset, label)
        self.labels = {}
        self.label_offsets = set()
        self.next_label = 0
        self.last = None  # offset of the last instruction

    def emit(self, op, operand=None, line=0):
        """An instruction; jumps go through jump().

        Two pairs are merged where no jump lands in between: storing a local and loading it again keeps the value on
        the stack instead (teel), and a local stored only to be returned is not stored at all.
        """
        here = len(self.code)
        last = self.code[self.last] if self.last is not None and here not in self.label_offsets else None
        if op == 'loadl' and last == OPS['storel'] and self.code[self.last + 1] == operand:
            self.code[self.last] = OPS['teel']
            return
        if op == 'retv' and last == OPS['teel']:
            del self.code[self.last:]
            here = self.last
        self.last = here
        self.lines[here] = line
        self.code.append(OPS[op])
        size = OPERAND_SIZES.get(op, 0)
        if op in ('varm', 'addl'):
            first, value = operand
            self.code.append(VAR_IDS[first] if op == 'varm' else first)
            self.code += struct.pack('<i', to_i32(value))
        elif size == 1:
            self.code.append(operand & 0xFF)
        elif size == 2:
            self.code += struct.pack('<h', operand)
        elif size == 4:
            self.code += struct.pack('<i', to_i32(operand))

    def push(self, value, line=0):
        value = to_i32(value)
        if -128 <= value <= 127:
            self.emit('push8', value, line)
        elif -32768 <= value <= 32767:
            self.emit('push16', value, line)
        else:
            self.emit('push32', value, line)

    def new_label(self):
        self.next_label += 1
        return self.next_label

    def place(self, label):
        self.labels[label] = len(self.code)
        self.label_offsets.add(len(self.code))

    def jump(self, op, label, line=0):
        """A jump to a label; resolve() fills in its offset."""
        self.last = len(self.code)
        self.lines[len(self.code)] = line
        self.code.append(OPS[op])
        self.fixups.append((len(self.code), label))
        self.code += b'\0\0'

    def resolve(self):
        """Fills in the jumps' offsets; returns False if one is too long for 16 bits (code over 32 KB)."""
        for at, label in self.fixups:
            offset = self.labels[label] - (at + 2)
            if not -0x8000 <= offset <= 0x7FFF:
                return False
            struct.pack_into('<h', self.code, at, offset)
        return True


class Compiler:
    def __init__(self, filename, max_image=bytecode.MAX_IMAGE):
        self.filename = filename
        self.max_image = max_image  # the keyboard's SUPERLUMI_MAX_IMAGE
        self.globals = {}  # name -> slot
        self.arrays = {}  # name -> slot
        self.locals = {}  # name -> local slot; names are unique, so a block's never clash with another's
        self.next_local = 0
        self.max_locals = 0
        self.loops = []  # (break label, continue label)
        self.loop_depth = 0  # loops around the current statement that run their body in place (not unrolled ones)
        self.fresh = 0  # local slots from here up haven't been used yet in this handler, so they still hold 0
        self.depths = {}  # id(node) -> depth(node), as working it out again for every level would take exponential time
        self.e = Emitter()

    def error(self, message, node):
        """A CompileError at node, or at the start of the file for the script as a whole (node None)."""
        raise CompileError(message, node.line if node else 1, node.col if node else 1, self.filename)

    def constant(self, node):
        """The value of a constant expression, or None."""
        return node.value if node.kind == 'num' else None

    def depth(self, node):
        """About how many stack entries working out an expression takes."""
        if id(node) not in self.depths:
            self.depths[id(node)] = self.work_out_depth(node)
        return self.depths[id(node)]

    def work_out_depth(self, node):
        kind = node.kind
        if kind == 'index':
            parts = node.indices
        elif kind == 'call':
            consts = [self.constant(arg) for arg in node.args]
            if node.name == 'mul' and (consts[0] is not None or consts[1] is not None):
                return self.depth(node.args[0] if consts[1] is not None else node.args[1])  # fmuli
            parts = self.ordered_args(node)
        elif kind == 'unary':
            return self.depth(node.e)
        elif kind == 'binary':
            other = self.immediate_operand(node)
            if other is not None:
                return self.depth(other)
            _, a, b = self.ordered(node.op, node.a, node.b)
            return max(self.depth(a), self.depth(b) + 1)
        elif kind in ('logic', 'cond'):
            return max(self.depth(part) for part in (node.a, node.b) + ((node.cond,) if kind == 'cond' else ()))
        else:
            return 1
        return max([1] + [self.depth(part) + i for i, part in enumerate(parts)])

    def immediate_operand(self, node):
        """The operand a binary operator works out on the stack if the other is a constant that goes into the
        instruction itself (as expr() builds it), or None."""
        if self.constant(node.b) is not None and (node.op in IMMEDIATE_OPS or node.op == '-'):
            return node.a
        if self.constant(node.a) is not None and node.op in COMMUTATIVE and node.op in IMMEDIATE_OPS:
            return node.b
        return None

    def ordered(self, op, a, b):
        """A binary operator's (op, first, second): the operand that needs more stack first, if the order can change.
        Only used where both go on the stack, constants too (not for a constant that goes into the instruction)."""
        if op in SWAPPED and self.depth(b) > self.depth(a):
            return SWAPPED[op], b, a
        return op, a, b

    def ordered_args(self, node):
        """A call's arguments, in the order to work them out."""
        args = node.args
        if node.name in SYMMETRIC_FUNCTIONS and self.depth(args[1]) > self.depth(args[0]):
            return [args[1], args[0]]
        return args

    # Program

    def compile(self, globals_, arrays, handlers):
        """Compiles a lowered program to an Image.

        globals_: (name, initial value, position) for each global
        arrays: (name, element type, dimensions, position) for each array, its dimensions DIM_* codes or sizes
        handlers: handler name -> statements
        """
        if len(globals_) > bytecode.MAX_GLOBALS:
            self.error(f'too many globals (at most {bytecode.MAX_GLOBALS})', globals_[bytecode.MAX_GLOBALS][2])
        if len(arrays) > bytecode.MAX_ARRAYS:
            self.error(f'too many arrays (at most {bytecode.MAX_ARRAYS})', arrays[bytecode.MAX_ARRAYS][3])
        self.globals = {name: slot for slot, (name, _, _) in enumerate(globals_)}
        self.arrays = {name: slot for slot, (name, _, _, _) in enumerate(arrays)}

        offsets = {}
        for name, body in handlers.items():
            # A label, so no peephole merges the handler's first instruction with the end of the one before
            start = self.e.new_label()
            self.e.place(start)
            offsets[name] = len(self.e.code)
            self.next_local = 0
            self.fresh = 0
            self.block(body)
            if not body or body[-1].kind != 'return':
                self.e.emit('ret')
        # Before anything that needs offsets to fit 16 bits; verify() checks the whole image's size
        if len(self.e.code) > self.max_image:
            self.error(f'the compiled script is over {len(self.e.code)} bytes; the limit is {self.max_image}', None)
        if not self.e.resolve():
            self.error('the compiled script has a jump over more than 32767 bytes, more than the bytecode can say', None)

        specs = [(element, dims[0], dims[1] if len(dims) > 1 else bytecode.DIM_NONE) for _, element, dims, _ in arrays]
        image = Image(self.e.code, offsets, [value for _, value, _ in globals_], self.max_locals, specs)
        self.verify(image)
        return image

    def verify(self, image):
        """Checks the stack depth on every path, as the keyboard will, to report problems with a line number."""
        error = verify_code(image)
        if error:
            _, message, pc = error
            line = 1
            for offset in sorted(self.e.lines):
                if offset > pc:
                    break
                line = self.e.lines[offset]
            raise CompileError(message, line, 1, self.filename)
        size = len(image.to_bytes())
        if size > self.max_image:
            self.error(f'the compiled script is {size} bytes; the limit is {self.max_image}', None)

    # Statements

    def block(self, body):
        saved = self.next_local
        for stmt in body:
            self.statement(stmt)
        self.next_local = saved

    def alloc_local(self, node):
        slot = self.next_local
        self.next_local += 1
        if self.next_local > bytecode.MAX_LOCALS:
            # The lowering's own locals: two for a loop with a runtime bound (the counter and the bound), one for each
            # runtime index of an array element that's read and written (a[i] += 1), and one for render's colour
            self.error(f'too many local variables (at most {bytecode.MAX_LOCALS} at once, counting two for each loop with a runtime bound, one for each '
                       'computed index in an assignment like a[i] += 1, and one for the colour in render)', node)
        self.max_locals = max(self.max_locals, self.next_local)
        return slot

    def statement(self, node):  # noqa: C901 one branch per statement kind
        kind = node.kind
        e = self.e
        if kind == 'block':
            self.block(node.body)
        elif kind == 'local':
            slot = self.alloc_local(node)
            # Every handler call starts with its locals at 0
            if self.loop_depth or slot < self.fresh or self.constant(node.value) != 0:
                self.expr(node.value)
                e.emit('storel', slot, node.line)
            self.fresh = max(self.fresh, slot + 1)
            # In scope from the next statement on
            self.locals[node.name] = slot
        elif kind == 'set':
            self.store(node.target, node.value)
        elif kind == 'if':
            other = e.new_label()
            self.branch(node.cond, other, False)
            self.block(node.then)
            if node.other:
                end = e.new_label()
                e.jump('jmp', end, node.line)
                e.place(other)
                self.block(node.other)
                e.place(end)
            else:
                e.place(other)
        elif kind in ('while', 'loop'):
            # The condition is tested at the bottom, so each round takes one jump
            const = self.constant(node.cond)
            if const is not None and not const:
                return
            top, step, test, end = e.new_label(), e.new_label(), e.new_label(), e.new_label()
            if const is None:
                e.jump('jmp', test, node.line)
            e.place(top)
            self.loops.append((end, step))
            self.loop_depth += 1
            self.block(node.body)
            self.loops.pop()
            e.place(step)
            if kind == 'loop':
                self.statement(node.step)
            self.loop_depth -= 1
            if const is None:
                e.place(test)
                self.branch(node.cond, top, True)
            else:
                e.jump('jmp', top, node.line)
            e.place(end)
        elif kind == 'unrolled':
            # A loop unrolled at compile time: break leaves it, continue goes to the next copy
            end = e.new_label()
            for body in node.bodies:
                nxt = e.new_label()
                self.loops.append((end, nxt))
                self.block(body)
                self.loops.pop()
                e.place(nxt)
            e.place(end)
        elif kind in ('break', 'continue'):
            e.jump('jmp', self.loops[-1][0 if kind == 'break' else 1], node.line)
        elif kind == 'return':
            if node.value is None:
                e.emit('ret', line=node.line)
            else:
                self.expr(node.value)
                e.emit('retv', line=node.line)
        else:
            raise AssertionError(kind)

    def branch(self, node, label, when):
        """Jumps to label if the condition's truth is when, and falls through otherwise."""
        e = self.e
        const = self.constant(node)
        if const is not None:
            if bool(const) == when:
                e.jump('jmp', label, node.line)
            return
        kind = node.kind
        if kind == 'unary' and node.op == '!':
            self.branch(node.e, label, not when)
        elif kind == 'logic':
            if (node.op == '&&') != when:
                # && jumping when false, || jumping when true: either side decides
                self.branch(node.a, label, when)
                self.branch(node.b, label, when)
            else:
                skip = e.new_label()
                self.branch(node.a, skip, not when)
                self.branch(node.b, label, when)
                e.place(skip)
        elif kind == 'binary' and node.op in COMPARE_JUMPS:
            op = node.op if when else OPPOSITE[node.op]
            a, b = node.a, node.b
            if op in ('==', '!=') and self.constant(a) == 0:
                a, b = b, a
            if op in ('==', '!=') and self.constant(b) == 0:
                self.expr(a)
                e.jump('jz' if op == '==' else 'jnz', label, node.line)
            else:
                op, a, b = self.ordered(op, a, b)
                self.expr(a)
                self.expr(b)
                e.jump(COMPARE_JUMPS[op], label, node.line)
        else:
            self.expr(node)
            e.jump('jnz' if when else 'jz', label, node.line)

    def store(self, target, value):
        slot = self.locals.get(target.name) if target.kind == 'name' else None  # None for globals and arrays
        if slot is not None and value.kind == 'binary' and value.op in ('+', '-') and value.a.kind == 'name' and value.a.name == target.name:
            const = self.constant(value.b)
            if const is not None:
                # A local plus or minus a constant, in place: loop counters, accumulators
                self.e.emit('addl', (slot, const if value.op == '+' else to_i32(-const)), target.line)
                return
        if target.kind == 'index':
            for index in target.indices:
                self.expr(index)
            self.expr(value)
            self.e.emit('storea', self.arrays[target.name], target.line)
            return
        self.expr(value)
        if slot is not None:
            self.e.emit('storel', slot, target.line)
        else:
            self.e.emit('storeg', self.globals[target.name], target.line)

    # Expressions

    def expr(self, node):  # noqa: C901 one branch per expression kind
        """Compiles an expression, leaving its value on the stack."""
        e = self.e
        const = self.constant(node)
        if const is not None:
            e.push(const, node.line)
            return

        kind = node.kind
        if kind == 'name':
            slot = self.locals.get(node.name)
            if slot is not None:
                e.emit('loadl', slot, node.line)
            else:
                e.emit('loadg', self.globals[node.name], node.line)
        elif kind == 'var':
            e.emit('var', VAR_IDS[node.name], node.line)
        elif kind == 'index':
            for index in node.indices:
                self.expr(index)
            e.emit('loada', self.arrays[node.name], node.line)
        elif kind == 'call':
            consts = [self.constant(arg) for arg in node.args]
            if node.name == 'mul' and (consts[0] is not None or consts[1] is not None):
                # A fixed-point multiply by a constant
                const, other = (consts[1], node.args[0]) if consts[1] is not None else (consts[0], node.args[1])
                self.expr(other)
                e.emit('fmuli', const, node.line)
                return
            for arg in self.ordered_args(node):
                self.expr(arg)
            e.emit('call', FUNC_IDS[node.name], node.line)
        elif kind == 'unary':
            self.expr(node.e)
            e.emit('neg' if node.op == '-' else 'lnot', line=node.line)
        elif kind == 'binary':
            op, a, b = node.op, node.a, node.b
            const = self.constant(b)
            if const is None and op in COMMUTATIVE:
                const, a, b = self.constant(a), b, a
            if op == '-' and const is not None:
                op, const = '+', to_i32(-const)  # wraps like sub
            if const is not None and a.kind == 'var' and op in ('*', '<<'):
                # A VM value times a constant: coordinates scaled to the script's range, whole values made 16.16
                e.emit('varm', (a.name, const if op == '*' else 1 << (const & 31)), node.line)
                return
            if const is not None and op in IMMEDIATE_OPS:
                self.expr(a)
                if op in ('<<', '>>'):
                    const &= 31
                if (op, const) not in (('+', 0), ('*', 1), ('<<', 0), ('>>', 0)):
                    e.emit(IMMEDIATE_OPS[op], const, node.line)
                return
            op, a, b = self.ordered(node.op, node.a, node.b)
            self.expr(a)
            self.expr(b)
            e.emit(BINARY_OPS[op], line=node.line)
        elif kind == 'logic':
            short, end = e.new_label(), e.new_label()
            self.branch(node.a, short, node.op == '||')
            self.expr(node.b)
            e.emit('bool', line=node.line)
            e.jump('jmp', end, node.line)
            e.place(short)
            e.push(0 if node.op == '&&' else 1, node.line)
            e.place(end)
        elif kind == 'cond':
            other, end = e.new_label(), e.new_label()
            self.branch(node.cond, other, False)
            self.expr(node.a)
            e.jump('jmp', end, node.line)
            e.place(other)
            self.expr(node.b)
            e.place(end)
        else:
            raise AssertionError(kind)


# The verifier's errors, by the VM error the keyboard reports for the same problem
VERIFY_ERRORS = {
    'opcode': 'internal error: invalid or truncated instruction',
    'operand': 'internal error: operand out of range',
    'handler': 'internal error: handler outside the code',
    'jump': 'internal error: jump outside the code or into an instruction',
    'falloff': 'internal error: code runs past the end',
    'stack': 'internal error: wrong stack depth',
    'complex': f'expression too complex (needs more than {bytecode.STACK_SIZE} stack entries)',
}


def verify_code(image):  # noqa: C901 mirrors the VM's verifier
    """The VM's verifier: opcodes, operands, jumps and the stack depth on every path; returns (VM error, message, pc)
    or None. The VM reports 'complex' as a stack error."""
    code = image.code
    array_dims = [1 if spec[2] == bytecode.DIM_NONE else 2 for spec in image.arrays]
    # The first operand byte of these indexes something that must exist
    limits = {
        'loadg': len(image.globals), 'storeg': len(image.globals), 'loadl': image.nlocals, 'storel': image.nlocals,
        'teel': image.nlocals, 'addl': image.nlocals, 'loada': len(image.arrays), 'storea': len(image.arrays),
        'var': len(bytecode.VARS), 'varm': len(bytecode.VARS), 'call': len(bytecode.FUNCS),
    }  # yapf: disable

    def fail(error, pc):
        return error, VERIFY_ERRORS[error], pc

    starts = set()
    for pc, name in bytecode.instructions(code):
        if name is None:
            return fail('opcode', pc)
        starts.add(pc)

    depth_at = {}
    work = []
    for entry in image.handlers.values():
        if entry not in starts:
            return fail('handler', entry)
        depth_at[entry] = 0
        work.append(entry)

    while work:
        pc = work.pop()
        depth = depth_at[pc]
        name = OP_NAMES[code[pc]]
        nxt = pc + 1 + OPERAND_SIZES.get(name, 0)
        if name in limits and code[pc + 1] >= limits[name]:
            return fail('operand', pc)
        if name == 'loada':
            pops, pushes = array_dims[code[pc + 1]], 1
        elif name == 'storea':
            pops, pushes = array_dims[code[pc + 1]] + 1, 0
        elif name == 'call':
            pops, pushes = bytecode.FUNCS[code[pc + 1]][1], 1
        else:
            pops, pushes = STACK_EFFECTS[name]
        if depth < pops:
            return fail('stack', pc)
        after = depth - pops + pushes
        if after > bytecode.STACK_SIZE:
            return fail('complex', pc)
        if name in ('ret', 'retv'):
            if after != 0:
                return fail('stack', pc)
            continue
        target = nxt + struct.unpack_from('<h', code, pc + 1)[0] if name in JUMPS else None
        if target is not None and (target >= len(code) or target not in starts):
            return fail('jump', pc)
        followers = ([target] if target is not None else []) + ([nxt] if name != 'jmp' else [])
        for follower in followers:
            if follower >= len(code):
                return fail('falloff', pc)
            if follower in depth_at:
                if depth_at[follower] != after:
                    return fail('stack', pc)
            else:
                depth_at[follower] = after
                work.append(follower)
    return None
