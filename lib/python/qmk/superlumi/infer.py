"""SuperLumi's kind inference: which variables hold colours, 0/1 flags or numbers.

A variable holds colours if it starts as one or is ever given one, and 0/1 flags if it starts at 0 or 1 and is only
ever given flags (comparisons, !, &&, ||, pressed, ...) or the constants 0 and 1; otherwise numbers. A var local holds
colours or numbers, by the same rule. As a variable's kind can depend on another's, the rules are applied until
nothing changes. That always happens: a kind only ever moves from flag to number to colour.
"""
from qmk.superlumi.builtins import Color, FUNCTIONS, INPUTS

COMPARISONS = ('==', '!=', '<', '<=', '>', '>=')
# The statements inside each kind of core tree statement that has them
BODIES = {
    'if': lambda stmt: [stmt.then, stmt.other],
    'block': lambda stmt: [stmt.body],
    'for': lambda stmt: [stmt.body],
    'while': lambda stmt: [stmt.body],
    'unrolled': lambda stmt: stmt.bodies,
}


def expr_kind(node, kinds, local):
    """The kind of a core tree expression ('color', 'bool' or 'num'), and its value if it's a constant. kinds gives
    each variable's kind; local(sym) gives a local's kind and constant value.
    """
    form = node.kind
    if form == 'const':
        return ('color' if isinstance(node.value, Color) else 'num'), node.value
    if form == 'local':
        return local(node.sym)
    if form == 'ref':
        return kinds[node.decl.name], None
    if form == 'input':
        return INPUTS[node.name].kind, None
    if form == 'unary':
        return ('num' if node.op == '-' else 'bool'), None
    if form == 'binary':
        if node.op in ('&&', '||') or node.op in COMPARISONS:
            return 'bool', None
        return 'num', None
    if form == 'call':
        return FUNCTIONS[node.name].kind, None
    if form == 'pick':
        value = expr_kind(node.live, kinds, local)
        if value[0] != 'color' and value[1] == 0 and expr_kind(node.dead, kinds, local)[0] == 'color':
            return 'color', None  # 0 is also the colour black
        return value
    # ifexpr
    branches = [expr_kind(node.then, kinds, local)[0], expr_kind(node.other, kinds, local)[0]]
    if 'color' in branches:
        return 'color', None
    return ('bool' if branches == ['bool', 'bool'] else 'num'), None


class Inference:
    """Applies the rules once with the current kinds, recording what's given to each variable and var local. Only let,
    var, assign and for need a look of their own; other statements give nothing to a variable.
    """
    def __init__(self, kinds, local_kinds):
        self.kinds = kinds
        self.local_kinds = local_kinds
        self.assigned = {}  # variable name -> (kind, constant) of each value given to it
        self.assigned_locals = {}  # var local (its declaring statement) -> the same

    def kind(self, node, env):
        return expr_kind(node, self.kinds, lambda sym: env[sym])

    def block(self, body, env):
        for stmt in body:
            handler = getattr(self, 'stmt_' + stmt.kind, None)
            if handler:
                handler(stmt, env)
            for inner in BODIES.get(stmt.kind, lambda stmt: [])(stmt):
                self.block(inner, env)

    def stmt_let(self, stmt, env):
        kind, const = self.kind(stmt.value, env)
        env[stmt.sym] = (kind, const)

    def stmt_var(self, stmt, env):
        value = self.kind(stmt.value, env)
        self.assigned_locals.setdefault(stmt.sym, []).append(value)
        env[stmt.sym] = (self.local_kinds.get(stmt.sym, 'num'), None)

    def stmt_assign(self, stmt, env):
        value = self.kind(stmt.value, env) if stmt.op == '=' else ('num', None)
        if stmt.target.kind == 'local':
            self.assigned_locals.setdefault(stmt.target.sym, []).append(value)
        else:
            self.assigned.setdefault(stmt.target.decl.name, []).append(value)

    def stmt_for(self, stmt, env):
        env[stmt.counter] = ('num', None)


def infer_kinds(resolved):
    """The kind of each variable (by name) and var local (by its declaring statement)."""
    kinds = dict.fromkeys(resolved.vars, 'bool')  # the least kind; the rules only ever raise it
    local_kinds = {}
    # Kinds only ever move up (flag, number, colour), so this ends
    while True:
        inference = Inference(kinds, local_kinds)
        for body in resolved.sections.values():
            inference.block(body, {})
        new_kinds = {}
        for name, decl in resolved.vars.items():
            values = inference.assigned.get(name, [])
            if isinstance(decl.initial, Color) or any(kind == 'color' for kind, _ in values):
                new_kinds[name] = 'color'
            elif decl.initial in (0.0, 1.0) and all(kind == 'bool' or const in (0.0, 1.0) for kind, const in values):
                new_kinds[name] = 'bool'
            else:
                new_kinds[name] = 'num'
        new_local_kinds = {sym: ('color' if any(kind == 'color' for kind, _ in values) else 'num') for sym, values in inference.assigned_locals.items()}
        if new_kinds == kinds and new_local_kinds == local_kinds:
            return kinds, local_kinds
        kinds, local_kinds = new_kinds, new_local_kinds
