"""SuperLumi's resolver: checks a parse tree and turns it into the core tree that kind inference and lowering work on.

It finds what every name means, works out constant expressions, binds lets with constant values, unrolls loops with
constant bounds and drops code that never runs. Code that never runs is still checked, in a dead mode: for names,
arity and structure, but not for values, which it never has (a loop without rounds, the branch a guard skips, what
follows a break, continue or return that's always reached). It
reports constant colours where numbers belong (as conditions, loop bounds or key var elements); other errors about
kinds are left to lowering, once the kinds are known.

A local is named by the statement that declares it (let, var or for), which the copies an unrolled loop makes of it
share, along with its kind. The core tree has the parse tree's expression kinds (unary, binary, ifexpr, call), with:
    const       value: a float holding a 16.16 number, in range (a multiple of 1/65536, as the keyboard holds it),
                or a Color
    ref         a variable or array element: decl, element, indices. A key var's element is the one its first index
                picks if it's an array, and indices holds its key, if any; an array's indices are all its indexes, and
                element is the first one's value if they're all constants and the array has no keyboard size (lowering
                ignores it if the array is a VM array after all)
    local       sym: the statement that declares it
    input       name: a built-in value
    pick        an if expression with a constant condition that isn't a constant itself: live (the branch that runs),
                dead (the other one, only looked at for its kind: a 0 that runs is black if the other is a colour)
and statements let, var (sym, value), assign (target: ref or local; op, value), color (value), if (cond, then, other),
block (body: the branch of an if with a constant condition that runs), unrolled (bodies), for (counter: the for
statement; start, end, body), while (cond, body), break, continue and return.
"""
import math

from qmk.superlumi import bytecode, fixed
from qmk.superlumi.builtins import Color, DIMS, FUNCTIONS, INPUTS, truthy
from qmk.superlumi.nodes import CompileError, Node
from qmk.superlumi.parser import SECTIONS

MAX_UNROLL = 256
MAX_UNROLLED = 4096  # bodies of constant loops nested in each other, together


def to_raw(value):
    """A constant number as the raw 16.16 integer it stands for."""
    return round(value * fixed.ONE)


def from_raw(raw):
    """A raw 16.16 integer as a constant: a float, which holds every one exactly."""
    return raw / fixed.ONE


OUT_OF_RANGE = 'this calculation is out of range (numbers are about -32768 to 32767)'


class Resolved:
    """What the resolver works out: the variable declarations (with sizes and starting values), the core tree of each
    section (init always), and the arrays that need runtime indexes."""
    def __init__(self, vars_, sections, vm_arrays):
        self.vars = vars_
        self.sections = sections
        self.vm_arrays = vm_arrays


class Resolver:
    def __init__(self, program, filename):
        self.program = program
        self.filename = filename
        self.consts = {}
        self.vars = {}
        self.section = None
        self.dead = 0  # inside in_dead(): code that never runs
        self.reachable = True  # whether the code being resolved can run: false after a jump that's always taken
        self.exits = []  # for each loop being resolved, the jumps out of the current round its code can reach
        self.declaring = False  # working out a declaration's constants
        self.loop_depth = 0
        self.unrolling = 1  # how many times the constant loops being unrolled repeat what they're unrolling
        self.vm_arrays = set()

    def error(self, message, node):
        raise CompileError(message, node.line, node.col, self.filename)

    def value_error(self, message, node):
        """An error about a value, such as an index out of range: not in code that never runs."""
        if not self.dead:
            self.error(message, node)

    def in_dead(self, check):
        """Checks code that never runs; returns what check() returns."""
        self.dead += 1
        reachable = self.reachable
        try:
            return check()
        finally:
            self.dead -= 1
            self.reachable = reachable

    def resolve(self):
        self.declarations()
        sections = {}
        for name in SECTIONS:
            if name in self.program['sections'] or name == 'init':
                self.section = name
                self.reachable = True
                sections[name] = self.block(self.program['sections'].get(name, []), {})
        return Resolved(self.vars, sections, self.vm_arrays)

    # Names

    def check_name(self, name, node):
        if name in self.consts or name in self.vars:
            self.error(f"'{name}' is already defined", node)
        self.check_local_name(name, node)

    def check_local_name(self, name, at):
        # LumiScript's inputs can't be redeclared, not even by a local
        if name in INPUTS and INPUTS[name].lumi:
            self.error(f"'{name}' is an input", at)

    # Declarations

    def declarations(self):
        program = self.program
        self.section = 'a constant'
        self.declaring = True
        for decl in program['consts']:
            self.check_name(decl.name, decl)
            value = self.constant(decl.value)
            if value is None:
                self.error('a const needs a compile-time constant value', decl.value)
            self.consts[decl.name] = value
        for decl in program['vars']:
            self.check_name(decl.name, decl)
            self.vars[decl.name] = decl
        for decl in self.vars.values():
            self.check_dims(decl)
            decl.initial = self.constant(decl.init)
            if decl.initial is None:
                self.error('variable initialisers must be compile-time constants', decl.init)
            if decl.storage == 'global' and self.has_builtin_dims(decl):
                self.vm_arrays.add(decl.name)
        # Now that every name is known, the parts a constant condition skips are checked, as in code
        self.declaring = False
        for decl in program['vars']:
            for node in [dim for dim in decl.dims if not self.builtin_dim(dim)] + [decl.init]:
                self.fold(node, {})
        for decl in program['consts']:
            self.fold(decl.value, {})

    def constant(self, node):
        """The value of a declaration's constant expression, or None."""
        core = self.numeric(self.fold(node, {}))
        return core.value if core.kind == 'const' else None

    def builtin_dim(self, dim):
        """The name of the keyboard size an array dimension is, or None."""
        # A script's own const or variable of that name wins, as everywhere else
        return dim.name if dim.kind == 'symbol' and dim.name in DIMS and dim.name not in self.consts and dim.name not in self.vars else None

    def has_builtin_dims(self, decl):
        return any(self.builtin_dim(d) for d in decl.dims)

    def check_dims(self, decl):
        if len(decl.dims) > 2:
            self.error('arrays have one or two dimensions', decl)
        if decl.storage == 'key' and self.has_builtin_dims(decl):
            self.error('a key var already has one value per key; its array sizes must be numbers', decl)
        if len(decl.dims) == 2 and not self.has_builtin_dims(decl):
            self.error('a two-dimensional array needs keys, rows or cols as a size, e.g. [rows][cols]', decl)
        sizes = []
        for dim in decl.dims:
            if self.builtin_dim(dim):
                sizes.append(dim.name)
                continue
            value = self.constant(dim)
            if value is None or isinstance(value, Color) or not float(value).is_integer() or not 1 <= value <= bytecode.DIM_MAX_CONST:
                self.error(f'array sizes are whole numbers 1 to {bytecode.DIM_MAX_CONST}, or keys, rows or cols', dim)
            sizes.append(int(value))
        decl.sizes = sizes

    # Expressions. fold() resolves an expression and works it out if it's a constant, on the keyboard's numbers (see
    # qmk.superlumi.fixed), so the value is the one the keyboard would get. Where that isn't the right answer, as the
    # exact result didn't fit 16.16 on the way, it's an error, except in code that never runs, where the keyboard's
    # value just carries on.

    def expr(self, node, env):
        return self.fold(node, env)

    def computed(self, result, node):
        """A constant from fixed's (raw value, out of range)."""
        raw, out_of_range = result
        if out_of_range:
            self.value_error(OUT_OF_RANGE, node)
        return Node('const', node, value=from_raw(raw))

    def fold(self, node, env):
        return getattr(self, 'fold_' + node.kind)(node, env)

    @staticmethod
    def picked(core):
        """The constant a pick runs, through picks inside picks ('if 0 { n } else if 0 { n } else { 0 }'), or None."""
        while core.kind == 'pick':
            core = core.live
        return core if core.kind == 'const' else None

    def numeric(self, core):
        """A core tree used as a number: a pick that runs a constant is that constant (the pick only keeps that 0 is
        also the colour black)."""
        picked = self.picked(core) if core.kind == 'pick' else None
        return Node('const', core, value=picked.value) if picked else core

    def opaque(self, node):
        """Whether a name should just count as not a constant (declarations() then says so), rather than be resolved:
        while the declarations' values are worked out, before every name is known."""
        return self.declaring

    def fold_num(self, node, env, sign=1):
        """A literal, or with sign -1 a minus and the literal after it: -32768 is in range, 32768 isn't."""
        scaled = sign * node.value * fixed.ONE  # inf for a literal too long even for a float
        raw = round(scaled) if math.isfinite(scaled) else fixed.I32_MAX + 1
        if not fixed.I32_MIN <= raw <= fixed.I32_MAX:
            self.value_error(f'{sign * node.value:g} is out of range (about -32768 to 32767)', node)
            raw = 0
        return Node('const', node, value=from_raw(raw))

    def fold_symbol(self, node, env):
        name = node.name
        value = env[name] if name in env else self.consts.get(name)
        if isinstance(value, (float, Color)):
            return Node('const', node, value=value)
        if isinstance(value, Node) and value.kind == 'pick':
            return value  # a let bound to an if that picks a constant: that if, wherever it's used
        if isinstance(value, Node):
            return Node('local', node, sym=value)
        if self.opaque(node):
            return Node('opaque', node)
        if name in self.vars:
            decl = self.vars[name]
            if decl.sizes:
                self.error(f"'{name}' is an array; use {name}[index]", node)
            return self.ref(decl, [], node)
        if name in INPUTS:
            if self.section not in INPUTS[name].sections:
                self.error(f"'{name}' is not available in {self.section}", node)
            return Node('input', node, name=name)
        self.error(f"unknown name '{name}'", node)

    def fold_index(self, node, env):
        if self.opaque(node):
            return Node('opaque', node)
        decl = self.vars.get(node.name) if node.name not in env else None
        if decl is None:
            if node.name in env or node.name in self.consts:
                self.error(f"'{node.name}' is not an array", node)
            self.error(f"unknown array '{node.name}'", node)
        return self.ref(decl, [self.expr(index, env) for index in node.indices], node)

    def ref(self, decl, indices, at):
        """A variable or array element, with its indexes' core trees."""
        indices = [self.numeric(index) for index in indices]
        if decl.storage == 'key':
            if len(indices) > len(decl.sizes) + 1:
                self.error(f"too many indexes for '{decl.name}'", at)
            element = None
            if decl.sizes:
                if not indices:
                    self.error(f"'{decl.name}' is an array; use {decl.name}[index]", at)
                element = self.const_index(decl, indices[0])
                indices = indices[1:]
            if not indices and self.section != 'render':
                self.error(f"key var '{decl.name}' needs a key number outside render: {decl.name}[k]", at)
            return Node('ref', at, decl=decl, element=element, indices=indices)
        if len(indices) != len(decl.sizes):
            if not decl.sizes:
                self.error(f"'{decl.name}' is not an array", at)
            self.error(f"'{decl.name}' has {len(decl.sizes)} dimension{'s' if len(decl.sizes) > 1 else ''}", at)
        element = None
        if indices and all(index.kind == 'const' and not isinstance(index.value, Color) for index in indices):
            if not self.has_builtin_dims(decl):
                # Each element is a global of its own, unless a runtime index makes it a VM array
                element = self.const_index(decl, indices[0])
        elif indices and not self.dead:
            self.vm_arrays.add(decl.name)
        return Node('ref', at, decl=decl, element=element, indices=indices)

    def const_index(self, decl, index):
        """A constant index, rounded down like runtime ones; only a key var's element index can't be computed."""
        if index.kind != 'const' or isinstance(index.value, Color):
            self.error(f"the element of key var '{decl.name}' must be a compile-time number", index)
        element = math.floor(index.value)
        if not 0 <= element < decl.sizes[0]:
            self.value_error(f"index {element} is out of range for '{decl.name}[{decl.sizes[0]}]'", index)
            return 0
        return element

    def fold_unary(self, node, env):
        if node.op == '-' and node.operand.kind == 'num':
            return self.fold_num(node.operand, env, -1)
        operand = self.numeric(self.fold(node.operand, env))
        if operand.kind == 'const' and not isinstance(operand.value, Color):
            return self.computed(fixed.unary(node.op, to_raw(operand.value)), node)
        return Node('unary', node, op=node.op, operand=operand)

    def fold_binary(self, node, env):
        # Every operator takes numbers, except that == and != also compare colours
        numeric = self.numeric if node.op not in ('==', '!=') else (lambda core: core)
        left = numeric(self.fold(node.left, env))
        a = left.value if left.kind == 'const' else None
        if node.op in ('&&', '||') and a is not None and not isinstance(a, Color) and truthy(a) == (node.op == '||'):
            # The left side decides, so the right side never runs
            self.in_dead(lambda: self.fold(node.right, env))
            return Node('const', node, value=float(truthy(a)))
        right = numeric(self.fold(node.right, env))
        if a is not None and right.kind == 'const':
            b = right.value
            if not isinstance(a, Color) and not isinstance(b, Color):
                return self.computed(fixed.binary(node.op, to_raw(a), to_raw(b)), node)
            if node.op in ('==', '!=') and isinstance(a, Color) and isinstance(b, Color):
                return Node('const', node, value=float((a == b) == (node.op == '==')))
        return Node('binary', node, op=node.op, left=left, right=right)

    def condition(self, node, env):
        """A condition's core tree. A pick that runs a constant is that constant, as 0 and black are both false; a
        constant colour can't be a condition (other colours are found once the kinds are known)."""
        cond = self.numeric(self.fold(node, env))
        if cond.kind == 'const' and isinstance(cond.value, Color):
            self.value_error('a colour cannot be a condition', node)
        return cond

    def fold_ifexpr(self, node, env):
        cond = self.condition(node.cond, env)
        if cond.kind != 'const':
            return Node('ifexpr', node, cond=cond, then=self.expr(node.then, env), other=self.expr(node.other, env))
        # Only the branch that runs; the other is only checked
        run = truthy(cond.value)
        dead = self.in_dead(lambda: self.fold(node.other if run else node.then, env))
        live = self.fold(node.then if run else node.other, env)
        if live.kind == 'const':
            if live.value != 0 or isinstance(live.value, Color):
                return Node('const', node, value=live.value)
            # 0 is also the colour black, if the other branch is a colour; if the other branch isn't a constant or a
            # colour function, that's only known once the kinds are: a pick
            if dead.kind == 'const':
                return Node('const', node, value=Color(0) if isinstance(dead.value, Color) else live.value)
            if dead.kind == 'call' and FUNCTIONS[dead.name].kind == 'color':
                return Node('const', node, value=Color(0))
        return Node('pick', node, live=live, dead=dead)

    def fold_call(self, node, env):
        function = FUNCTIONS.get(node.name)
        if function is None or len(node.args) != function.arity:
            if self.opaque(node):
                return Node('opaque', node)
            if function is None:
                if node.name in self.vars or node.name in env:
                    self.error(f"'{node.name}' is not a function", node)
                self.error(f"unknown function '{node.name}'", node)
            self.error(f"{node.name}() takes {function.arity} argument{'s' if function.arity != 1 else ''}", node)
        args = [self.numeric(self.fold(arg, env)) for arg in node.args]
        if node.name in fixed.FUNCTIONS and all(arg.kind == 'const' and not isinstance(arg.value, Color) for arg in args):
            raw, out_of_range = fixed.call(node.name, [to_raw(arg.value) for arg in args])
            if out_of_range:
                self.value_error(OUT_OF_RANGE, node)
            return Node('const', node, value=Color(raw) if function.kind == 'color' else from_raw(raw))
        return Node('call', node, name=node.name, args=args)

    # Statements

    def block(self, body, env):
        """Resolves statements, in a scope of their own."""
        env = dict(env)
        out = []
        for i, stmt in enumerate(body):
            out.extend(getattr(self, 'stmt_' + stmt.kind)(stmt, env))
            if not self.reachable and not self.dead:
                # Always jumped away from: the rest never runs
                self.in_dead(lambda: self.block(body[i + 1:], env))
                break
        return out

    def stmt_let(self, stmt, env):
        self.check_local_name(stmt.name, stmt)
        value = self.expr(stmt.value, env)
        if value.kind == 'const':
            env[stmt.name] = value.value
            return []
        if value.kind == 'pick' and self.picked(value):
            env[stmt.name] = value
            return []
        sym = env[stmt.name] = stmt
        return [Node('let', stmt, sym=sym, value=value)]

    def stmt_var(self, stmt, env):
        self.check_local_name(stmt.name, stmt)
        value = self.expr(stmt.value, env)
        sym = env[stmt.name] = stmt
        return [Node('var', stmt, sym=sym, value=value)]

    def stmt_assign(self, stmt, env):
        target = stmt.target
        name = target.name
        if target.kind == 'call':
            self.error('only variables can be assigned', stmt)
        local = env.get(name)
        if isinstance(local, Node) and local.kind == 'var':
            if target.kind == 'index':
                self.error(f"'{name}' is not an array", target)
            ref = Node('local', target, sym=local)
        else:
            # A let binding or loop variable hides a variable of the same name
            decl = self.vars.get(name) if name not in env else None
            if decl is None:
                if name in env:
                    what = 'a let binding or loop variable'
                elif name in self.consts:
                    what = 'a const'
                elif name in INPUTS:
                    what = 'an input'
                else:
                    what = 'not defined'
                self.error(f"only variables can be assigned; '{name}' is {what}", stmt)
            ref = self.ref(decl, [self.expr(index, env) for index in (target.indices if target.kind == 'index' else [])], target)
        return [Node('assign', stmt, target=ref, op=stmt.op, value=self.expr(stmt.value, env))]

    def stmt_color(self, stmt, env):
        if self.section != 'render':
            self.error('color can only be set in render', stmt)
        return [Node('color', stmt, value=self.expr(stmt.value, env))]

    def stmt_if(self, stmt, env):
        cond = self.condition(stmt.cond, env)
        if cond.kind == 'const':
            live = truthy(cond.value)
            self.in_dead(lambda: self.block(stmt.other if live else stmt.then, env))
            return [Node('block', stmt, body=self.block(stmt.then if live else stmt.other, env))]
        then = self.block(stmt.then, env)
        then_reachable, self.reachable = self.reachable, True
        other = self.block(stmt.other, env)
        self.reachable = self.reachable or then_reachable  # the code after it runs if either branch gets to the end
        return [Node('if', stmt, cond=cond, then=then, other=other)]

    def loop_body(self, body, env):
        """Resolves a round of a loop; returns it and the jumps out of the round it can reach ('break', 'continue')."""
        self.loop_depth += 1
        self.exits.append(set())
        try:
            out = self.block(body, env)
        finally:
            self.loop_depth -= 1
            exits = self.exits.pop()
        return out, exits

    def stmt_for(self, stmt, env):
        self.check_local_name(stmt.name, stmt)
        start, end = self.numeric(self.fold(stmt.start, env)), self.numeric(self.fold(stmt.end, env))
        if start.kind == end.kind == 'const':
            bounds = [start.value, end.value]
            for bound in (start, end):
                if isinstance(bound.value, Color) or not float(bound.value).is_integer():
                    self.value_error('for loop bounds must be whole numbers', bound)
                    bounds = [0.0, 0.0]
            start, end = int(bounds[0]), int(bounds[1])
            if self.dead or start >= end:
                # Checked once, whatever the bounds: values don't matter in code that never runs
                self.in_dead(lambda: self.loop_body(stmt.body, dict(env, **{stmt.name: float(start)})))
                return [Node('unrolled', stmt, bodies=[])]
            if end - start > MAX_UNROLL:
                self.error(f'for loops with constant bounds are unrolled; this one is longer than {MAX_UNROLL}', stmt)
            if self.unrolling * (end - start) > MAX_UNROLLED:
                self.error(f'for loops with constant bounds are unrolled; these nested ones repeat their body more than {MAX_UNROLLED} times', stmt)
            self.unrolling *= end - start
            bodies, breaks, finished = [], False, True
            try:
                for i in range(start, end):
                    self.reachable = True
                    body, exits = self.loop_body(stmt.body, dict(env, **{stmt.name: float(i)}))
                    bodies.append(body)
                    breaks = breaks or 'break' in exits
                    if not (self.reachable or 'continue' in exits):
                        finished = False  # no round gets past this one: the later ones never run
                        break
            finally:
                self.unrolling //= end - start
            self.reachable = breaks or finished  # the code after it runs if a round can break out or all rounds end
            return [Node('unrolled', stmt, bodies=bodies)]
        # A real loop, counting whole numbers
        counter = stmt
        body, _ = self.loop_body(stmt.body, dict(env, **{stmt.name: counter}))
        self.reachable = True  # it may run no rounds
        return [Node('for', stmt, counter=counter, start=start, end=end, body=body)]

    def stmt_while(self, stmt, env):
        cond = self.condition(stmt.cond, env)
        if cond.kind == 'const' and not truthy(cond.value):
            # It never runs, like the dead branch of an if
            self.in_dead(lambda: self.loop_body(stmt.body, env))
            return []
        body, exits = self.loop_body(stmt.body, env)
        # Only a break gets out of a loop whose condition is always true; any other may run no rounds
        self.reachable = 'break' in exits or cond.kind != 'const'
        return [Node('while', stmt, cond=cond, body=body)]

    def stmt_break(self, stmt, env):
        if not self.loop_depth:
            self.error(f"'{stmt.kind}' outside a loop", stmt)
        return self.jump(stmt)

    stmt_continue = stmt_break

    def stmt_return(self, stmt, env):
        return self.jump(stmt)

    def jump(self, stmt):
        self.reachable = False
        if stmt.kind != 'return' and not self.dead:
            self.exits[-1].add(stmt.kind)
        return [Node(stmt.kind, stmt)]
