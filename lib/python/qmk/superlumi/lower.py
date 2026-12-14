"""SuperLumi's lowering: the resolver's core tree to the code generator's tree (described in qmk.superlumi.compiler).

Every number becomes a 16.16 or whole int32 expression, and every name is made unique: g_ globals, k_ key vars, l<n>_
locals and color_ for render's colour, with .<n> for an array's elements (a dot can't be in a script's names, so g_a.0
is never g_a_0). The kinds of the variables are known (qmk.superlumi.infer), so a colour where a number belongs is an
error here.
"""
import math

from qmk.superlumi import bytecode
from qmk.superlumi.bytecode import to_i32
from qmk.superlumi.builtins import Color, DIMS, FUNCTIONS, INPUTS, ONE, WHOLE_MAX, WHOLE_MIN, X_SPAN, Val, fixed_point, truthy
from qmk.superlumi.infer import COMPARISONS, expr_kind
from qmk.superlumi.nodes import CompileError, Node
from qmk.superlumi.parser import Token


def element_name(prefix, decl, element):
    """The name of a variable, or of one element of an array indexed by constants."""
    return f'{prefix}{decl.name}' + (f'.{element}' if element is not None else '')


def element_names(prefix, decl):
    """The names element_name() gives a variable or every element of its array."""
    return [element_name(prefix, decl, e) for e in ([None] if not decl.sizes else range(decl.sizes[0]))]


def raw(value):
    """A 16.16 number from a constant (the resolver has checked that it fits)."""
    return fixed_point(value) or 0


class Lowering:
    def __init__(self, resolved, kinds, local_kinds, filename, coord_range):
        """kinds and local_kinds are from infer_kinds()."""
        self.resolved = resolved
        self.vars = resolved.vars
        self.vm_arrays = resolved.vm_arrays
        self.kinds = kinds
        self.local_kinds = local_kinds
        self.filename = filename
        self.xy_scale = (coord_range, X_SPAN)  # x and y: RGB matrix units to the script's
        self.section = None
        self.local_count = 0

    def error(self, message, node):
        raise CompileError(message, node.line, node.col, self.filename)

    # Lowered tree nodes, one helper per kind (the kinds are listed in compiler.py); Lowering builds nodes only through
    # these

    def n_num(self, value, at):
        return Node('num', at, value=to_i32(value))

    def n_name(self, name, at):
        return Node('name', at, name=name)

    def n_var(self, name, at):
        return Node('var', at, name=name)

    def n_index(self, name, indices, at):
        return Node('index', at, name=name, indices=indices)

    def n_call(self, name, args, at):
        return Node('call', at, name=name, args=args)

    def n_unary(self, op, e, at):
        return Node('unary', at, op=op, e=e)

    def n_bin(self, op, a, b, at):
        return Node('binary', at, op=op, a=a, b=b)

    def n_logic(self, op, a, b, at):
        return Node('logic', at, op=op, a=a, b=b)

    def n_cond(self, cond, a, b, at):
        return Node('cond', at, cond=cond, a=a, b=b)

    def n_local(self, name, value, at):
        return Node('local', at, name=name, value=value)

    def n_set(self, target, value, at):
        return Node('set', at, target=target, value=value)

    def n_block(self, body, at):
        return Node('block', at, body=body)

    def n_if(self, cond, then, other, at):
        return Node('if', at, cond=cond, then=then, other=other)

    def n_while(self, cond, body, at):
        return Node('while', at, cond=cond, body=body)

    def n_loop(self, cond, step, body, at):
        """A while loop with a step statement after the body, which continue also runs."""
        return Node('loop', at, cond=cond, step=step, body=body)

    def n_unrolled(self, bodies, at):
        return Node('unrolled', at, bodies=bodies)

    def n_jump(self, kind, at):
        """break or continue."""
        return Node(kind, at)

    def n_return(self, value, at):
        """A return, with a value or None."""
        return Node('return', at, value=value)

    def n_count(self, counter, limit, body, at):
        """A loop running body with the local counter from its current value up to limit."""
        step = self.n_set(self.n_name(counter, at), self.n_bin('+', self.n_name(counter, at), self.n_num(1, at), at), at)
        return self.n_loop(self.n_bin('<', self.n_name(counter, at), limit, at), step, body, at)

    # Values

    def fixed(self, whole, at, span):
        """A 16.16 Val from an integer node that is within span, (lowest, highest)."""
        return Val(self.n_bin('<<', whole, self.n_num(16, at), at), 'num', whole=whole, span=span)

    def scaled(self, node, ratio, at):
        """A 16.16 Val from an integer node 0..255 (an RGB matrix position or setting) times ratio, (to, from), rounded
        down: so from itself gives exactly to."""
        to, frm = ratio
        g = math.gcd(to * ONE, frm)
        num, den = to * ONE // g, frm // g
        if den == 1:
            return Val(self.n_bin('*', node, self.n_num(num, at), at), 'num')
        if 255 * num <= 0x7FFFFFFF:
            return Val(self.n_bin('/', self.n_bin('*', node, self.n_num(num, at), at), self.n_num(den, at), at), 'num')
        # Too large to multiply first: div() works out node * to * 65536 / from in 64 bits (node * to fits 32), the
        # same, and uses node once (it can be a call such as key_x(rand() * 2))
        return Val(self.n_call('div', [self.n_bin('*', node, self.n_num(to, at), at), self.n_num(frm, at)], at), 'num')

    def round_down(self, node, at):
        return Val(self.n_bin('&', node, self.n_num(-ONE, at), at), 'num')

    def key_down(self, led, at):
        return self.n_call('key_down', [led], at)

    def press(self, at):
        return Val(self.n_cond(self.key_down(self.n_var('led', at), at), self.n_num(100 * ONE, at), self.n_num(0, at), at), 'num')

    def hit_age(self, hit, at):
        # In milliseconds, held below 16.16's limit
        return self.fixed(self.n_call('min', [self.n_call('hit_tick', [hit], at), self.n_num(WHOLE_MAX, at)], at), at, (0, WHOLE_MAX))

    def abs_value(self, val, at_arg, at):
        node = self.n_call('abs', [self.num(val, at_arg)], at)
        if val.whole is None:
            return Val(node, 'num')
        lo, hi = val.span
        span = (0 if lo <= 0 <= hi else min(abs(lo), abs(hi)), max(abs(lo), abs(hi)))
        return Val(node, 'num', whole=self.n_call('abs', [val.whole], at), span=span)

    # Conversions between kinds

    def num(self, val, at):
        if val.kind == 'color':
            self.error('a colour cannot be used as a number', at)
        if val.kind == 'bool':
            # Flags are always 0 or 1
            return self.n_bin('<<', val.node, self.n_num(16, at), at)
        return val.node

    def color(self, val, at, message):
        """The node for a colour; the constant 0 is also the colour black."""
        if val.kind != 'color' and val.const != 0:
            self.error(message, at)
        return val.node if val.kind == 'color' else self.n_num(0, at)

    def integer_span(self, val):
        """The (lowest, highest) integer() of a number can be."""
        if val.whole is not None:
            return val.span
        if val.const is not None:
            return (math.floor(val.const),) * 2
        return (WHOLE_MIN, WHOLE_MAX)  # a 16.16 number shifted down

    def integer(self, val, at):
        """A node for a number as an integer, rounded down."""
        if val.kind == 'color':
            self.error('a colour cannot be used as a number', at)
        if val.whole is not None:
            return val.whole
        if val.const is not None:
            return self.n_num(math.floor(val.const), at)
        return self.n_bin('>>', val.node, self.n_num(16, at), at)

    # Expressions

    def expr(self, node, env):
        return getattr(self, 'expr_' + node.kind)(node, env)

    def expr_const(self, node, env):
        value = node.value
        if isinstance(value, Color):
            return Val(self.n_num(value, node), 'color', value)
        if float(value).is_integer() and abs(value) <= WHOLE_MAX:
            return Val(self.n_num(raw(value), node), 'num', value, self.n_num(int(value), node), (int(value),) * 2)
        return Val(self.n_num(raw(value), node), 'num', value)

    def expr_local(self, node, env):
        return env[node.sym]

    def expr_input(self, node, env):
        return INPUTS[node.name].lower(self, node)

    def expr_ref(self, node, env):
        return Val(self.var_ref(node, env), self.kinds[node.decl.name])

    def var_ref(self, ref, env, indices=None):
        """The node for a variable or array element; indices are its lowered indexes, if already lowered."""
        decl = ref.decl
        if indices is None:
            indices = [(self.expr(index, env), index) for index in ref.indices]
        if decl.storage == 'key':
            key = self.integer(*indices[0]) if indices else self.n_var('led', ref)
            return self.n_index(element_name('k_', decl, ref.element), [key], ref)
        if decl.name not in self.vm_arrays:
            # A variable, or an array element at constant indexes: a global of its own
            return self.n_name(element_name('g_', decl, ref.element), ref)
        return self.n_index(f'g_{decl.name}', [self.integer(val, node) for val, node in indices], ref)

    def expr_unary(self, node, env):
        operand = self.expr(node.operand, env)
        if node.op == '-':
            whole = self.n_unary('-', operand.whole, node) if operand.whole is not None else None
            span = (-operand.span[1], -operand.span[0]) if whole is not None else None
            return Val(self.n_unary('-', self.num(operand, node), node), 'num', whole=whole, span=span)
        if operand.kind == 'color':
            self.error('a colour cannot be a condition', node.operand)
        return Val(self.n_unary('!', operand.node, node), 'bool')

    def expr_binary(self, node, env):
        return self.binary(node.op, self.expr(node.left, env), self.expr(node.right, env), node, node.left, node.right)

    def binary(self, op, left, right, at, left_at, right_at):  # noqa: C901 one branch per operator
        if op in ('&&', '||'):
            for value, value_at in ((left, left_at), (right, right_at)):
                if value.kind == 'color':
                    self.error('a colour cannot be a condition', value_at)
            return Val(self.n_logic(op, left.node, right.node, at), 'bool')
        if op in ('==', '!=') and left.kind == 'color' and right.kind == 'color':
            return Val(self.n_bin(op, left.node, right.node, at), 'bool')
        if op in COMPARISONS and all(v.whole is not None for v in (left, right)):
            # Whole numbers and flags compare as they are, without making them 16.16 first
            return Val(self.n_bin(op, self.integer(left, left_at), self.integer(right, right_at), at), 'bool')
        a = self.num(left, left_at)
        b = self.num(right, right_at)
        if op in COMPARISONS:
            return Val(self.n_bin(op, a, b, at), 'bool')
        if op in ('+', '-'):
            whole = span = None
            if left.whole is not None and right.whole is not None:
                whole = self.n_bin(op, left.whole, right.whole, at)
                (llo, lhi), (rlo, rhi) = left.span, right.span
                span = (llo + rlo, lhi + rhi) if op == '+' else (llo - rhi, lhi - rlo)
            return Val(self.n_bin(op, a, b, at), 'num', whole=whole, span=span)
        if op == '%':
            return Val(self.n_bin(op, a, b, at), 'num')
        if op == '*':
            for factor, other, other_node in ((left, right, b), (right, left, a)):
                if factor.const is not None and float(factor.const).is_integer() and abs(factor.const) < 32768:
                    n = int(factor.const)
                    if n == 1:
                        return Val(other_node, 'num', whole=other.whole, span=other.span)
                    if other.whole is not None:
                        # One multiplication of the whole number, not making it 16.16 first (it wraps as the 16.16
                        # product would)
                        whole = self.n_bin('*', other.whole, self.n_num(n, at), at)
                        span = tuple(sorted(v * n for v in other.span))
                        return Val(self.n_bin('*', other.whole, self.n_num(n * ONE, at), at), 'num', whole=whole, span=span)
                    return Val(self.n_bin('*', other_node, self.n_num(n, at), at), 'num')
            for factor, other_node in ((left, b), (right, a)):
                if factor.whole is not None:
                    return Val(self.n_bin('*', factor.whole, other_node, at), 'num')
            return Val(self.n_call('mul', [a, b], at), 'num')
        # '/'
        if right.const is not None and float(right.const).is_integer() and 0 < abs(right.const) < 32768:
            return Val(self.n_bin('/', a, self.n_num(int(right.const), at), at), 'num')
        return Val(self.n_call('div', [a, b], at), 'num')

    def expr_pick(self, node, env):
        value = self.expr(node.live, env)
        # The branch that never runs only counts for its kind
        dead = expr_kind(node.dead, self.kinds, lambda sym: (env[sym].kind, env[sym].const))[0]
        if dead == 'color' and value.kind != 'color' and value.const == 0:
            # 0 is also the colour black: what's left of 'if DEBUG { rgb(...) } else { 0 }' is still a colour
            return Val(self.n_num(0, node), 'color')
        return value

    def expr_ifexpr(self, node, env):
        cond = self.condition(node.cond, env)
        then = self.expr(node.then, env)
        other = self.expr(node.other, env)
        if 'color' in (then.kind, other.kind):
            message = 'both branches must be colours, or neither'
            return Val(self.n_cond(cond.node, self.color(then, node.then, message), self.color(other, node.other, message), node), 'color')
        if then.kind == other.kind == 'bool':
            return Val(self.n_cond(cond.node, then.node, other.node, node), 'bool')
        return Val(self.n_cond(cond.node, self.num(then, node.then), self.num(other, node.other), node), 'num')

    def expr_call(self, node, env):
        function = FUNCTIONS[node.name]
        vals = [self.expr(arg, env) for arg in node.args]
        if function.lower:
            return function.lower(self, vals, node.args, node)
        return Val(self.n_call(node.name, [self.num(v, a) for v, a in zip(vals, node.args)], node), function.kind)

    # Statements

    def block(self, body, env):
        """Lowers statements; returns lowered statements. env maps each local's declaring statement to its Val; every
        local has its own, which an unrolled copy rebinds before using it, so blocks need no scopes."""
        out = []
        for stmt in body:
            out.extend(getattr(self, 'stmt_' + stmt.kind)(stmt, env))
        return out

    def new_local(self, name):
        self.local_count += 1
        return f'l{self.local_count}_{name}'

    def stmt_let(self, stmt, env):
        value = self.expr(stmt.value, env)
        if value.const is not None:
            # Only from a pick that runs a constant: the resolver binds other constant lets itself
            env[stmt.sym] = value
            return []
        local = self.new_local(stmt.sym.name)
        if value.whole is not None and value.kind == 'num':
            # A whole number: keep the integer, which is cheaper to multiply and index with
            env[stmt.sym] = self.fixed(self.n_name(local, stmt), stmt, value.span)
            return [self.n_local(local, value.whole, stmt)]
        env[stmt.sym] = Val(self.n_name(local, stmt), value.kind)
        return [self.n_local(local, value.node, stmt)]

    def stmt_var(self, stmt, env):
        value = self.expr(stmt.value, env)
        kind = self.local_kinds[stmt.sym]
        local = self.new_local(stmt.sym.name)
        env[stmt.sym] = Val(self.n_name(local, stmt), kind)
        return [self.n_local(local, self.store_value(kind, value, stmt.value, stmt.sym.name), stmt)]

    def store_value(self, kind, value, at, name):
        """The node for storing value in a variable of the given kind."""
        if kind == 'color':
            return self.color(value, at, f"'{name}' holds colours; this is not one")
        if kind == 'bool':
            if value.kind == 'bool':
                return value.node
            # Kind inference only makes a variable a flag if it's only given flags and the constants 0 and 1
            return self.n_num(int(truthy(value.const)), at)
        # A variable given a colour holds colours, so a number variable is only given numbers and flags
        return self.num(value, at)

    def stmt_assign(self, stmt, env):
        target = stmt.target
        prefix = []
        if target.kind == 'local':
            name = target.sym.name
            current = env[target.sym]
            kind = current.kind
        else:
            name = target.decl.name
            indices = [(self.expr(index, env), index) for index in target.indices]
            if stmt.op != '=':
                # The element is read and written: evaluate runtime indexes once
                for position, (val, node) in enumerate(indices):
                    if val.const is None:
                        tmp = self.new_local('index')
                        prefix.append(self.n_local(tmp, self.integer(val, node), node))
                        indices[position] = (self.fixed(self.n_name(tmp, node), node, self.integer_span(val)), node)
            kind = self.kinds[name]
            current = Val(self.var_ref(target, env, indices), kind)
        value = self.expr(stmt.value, env)
        if stmt.op != '=':
            if kind == 'color':
                self.error(f"'{name}' holds colours; {stmt.op} needs numbers", stmt)
            value = self.binary(stmt.op[0], current, value, stmt, target, stmt.value)
        assign = self.n_set(current.node, self.store_value(kind, value, stmt.value, name), stmt)
        if prefix:
            return [self.n_block(prefix + [assign], stmt)]
        return [assign]

    def stmt_color(self, stmt, env):
        node = self.color(self.expr(stmt.value, env), stmt.value, 'color needs a colour, from rgb() or hsv()')
        return [self.n_set(self.n_name('color_', stmt), node, stmt)]

    def condition(self, node, env):
        cond = self.expr(node, env)
        if cond.kind == 'color':
            self.error('a colour cannot be a condition', node)
        return cond

    def stmt_if(self, stmt, env):
        cond = self.condition(stmt.cond, env)
        return [self.n_if(cond.node, self.block(stmt.then, env), self.block(stmt.other, env), stmt)]

    def stmt_block(self, stmt, env):
        return [self.n_block(self.block(stmt.body, env), stmt)]

    def stmt_unrolled(self, stmt, env):
        return [self.n_unrolled([self.block(body, env) for body in stmt.bodies], stmt)]

    def stmt_for(self, stmt, env):
        counter = self.new_local(stmt.counter.name)
        limit = self.new_local(stmt.counter.name + '_end')
        start_val, end_val = self.expr(stmt.start, env), self.expr(stmt.end, env)
        start = self.integer(start_val, stmt.start)
        end = self.integer(end_val, stmt.end)
        # From start up to end - 1, and counters can't be assigned
        env[stmt.counter] = self.fixed(self.n_name(counter, stmt), stmt, (self.integer_span(start_val)[0], self.integer_span(end_val)[1] - 1))
        body = self.block(stmt.body, env)
        loop = self.n_count(counter, self.n_name(limit, stmt), body, stmt)
        return [self.n_block([self.n_local(counter, start, stmt), self.n_local(limit, end, stmt), loop], stmt)]

    def stmt_while(self, stmt, env):
        cond = self.condition(stmt.cond, env)
        return [self.n_while(cond.node, self.block(stmt.body, env), stmt)]

    def stmt_break(self, stmt, env):
        return [self.n_jump(stmt.kind, stmt)]

    stmt_continue = stmt_break

    def stmt_return(self, stmt, env):
        # render returns the pixel's colour; the keyboard scales it by the brightness setting
        value = self.n_name('color_', stmt) if self.section == 'render' else None
        return [self.n_return(value, stmt)]

    # Program

    def initial_raw(self, decl):
        value = decl.initial
        kind = self.kinds[decl.name]
        if kind == 'color':
            if not isinstance(value, Color) and value != 0:
                self.error(f"'{decl.name}' holds colours; it can start as a colour or 0", decl.init)
            return int(value) if isinstance(value, Color) else 0
        if kind == 'bool':
            return int(bool(value))
        return raw(value)

    def declarations(self):
        """The globals and arrays, as Compiler.compile() takes them, and the statements that set arrays to their
        starting values in init. The keyboard itself sets globals to theirs and arrays to 0 before init runs.
        """
        globals_, arrays, fills = [], [], []
        for decl in self.vars.values():
            initial = self.initial_raw(decl)
            element = 'u8' if self.kinds[decl.name] == 'bool' else 'i32'
            if decl.storage == 'key':
                for name in element_names('k_', decl):
                    arrays.append((name, element, [bytecode.DIM_LEDS], decl))
                    if initial:
                        fills.append(self.fill(name, ['keys'], initial, decl))
            elif decl.name in self.vm_arrays:
                dims = [DIMS[s][0] if isinstance(s, str) else s for s in decl.sizes]
                arrays.append((f'g_{decl.name}', element, dims, decl))
                if initial:
                    fills.append(self.fill(f'g_{decl.name}', decl.sizes, initial, decl))
            else:
                for name in element_names('g_', decl):
                    globals_.append((name, initial, decl))
        return globals_, arrays, fills

    def fill(self, name, sizes, value, at):
        """A statement setting every element of an array to value; sizes are keyboard size names or numbers."""
        counters = [self.new_local(f'fill{i}') for i in range(len(sizes))]
        body = self.n_set(self.n_index(name, [self.n_name(c, at) for c in counters], at), self.n_num(value, at), at)
        for counter, size in reversed(list(zip(counters, sizes))):
            limit = self.n_var(DIMS[size][1], at) if isinstance(size, str) else self.n_num(size, at)
            body = self.n_block([self.n_local(counter, self.n_num(0, at), at), self.n_count(counter, limit, [body], at)], at)
        return body

    def lower(self):
        """Lowers the program; returns the globals, arrays and handlers, as Compiler.compile() takes them."""
        sections = {}
        for name, body in self.resolved.sections.items():
            self.section = name
            sections[name] = self.block(body, {})
        globals_, arrays, fills = self.declarations()
        at = Token('', '', 1, 1)
        handlers = {}
        if fills or sections['init']:
            handlers['init'] = fills + sections['init']
        if 'update' in sections:
            handlers['update'] = sections['update']
        handlers['render'] = [self.n_local('color_', self.n_num(0, at), at)] + sections['render'] + [self.n_return(self.n_name('color_', at), at)]
        return globals_, arrays, handlers
