"""What SuperLumi knows without being told: constant colours, the keyboard sizes arrays can have, and the built-in
values and functions with their compile-time values and lowerings.
"""
import math

from qmk.superlumi import bytecode
from qmk.superlumi.parser import SECTIONS

ONE = 65536
X_SPAN = 224  # RGB matrix x runs 0..224

# Array sizes the keyboard decides: name -> (the image's DIM_* code, the VM value with the size)
DIMS = {'keys': (bytecode.DIM_LEDS, 'leds'), 'rows': (bytecode.DIM_ROWS, 'rows'), 'cols': (bytecode.DIM_COLS, 'cols')}


class Color(int):
    """A constant colour, packed 0xRRGGBB, with bytecode.COLOR_RAW for one from rgb_raw()."""


def fixed_point(value):
    """A constant as a 16.16 number, or None if it doesn't fit (or has no value)."""
    scaled = value * ONE
    if not math.isfinite(scaled) or not -2**31 <= round(scaled) < 2**31:
        return None
    return round(scaled)


def truthy(value):
    """Whether a constant counts as true, as the keyboard sees it: as a 16.16 number, so 0.000001 is 0."""
    scaled = value * ONE
    return not math.isfinite(scaled) or round(scaled) != 0


def hsv_color(h, s, v):
    """LumiScript's hsv_to_rgb() in floating point (what the VM's hsv() approximates)."""
    h = h % 360.0
    s = min(max(s, 0.0), 100.0) / 100.0
    v = min(max(v, 0.0), 100.0) / 100.0
    c = v * s
    hh = h / 60.0
    x = c * (1.0 - abs(math.fmod(hh, 2.0) - 1.0))
    m = v - c
    r, g, b = [(c, x, 0), (x, c, 0), (0, c, x), (0, x, c), (x, 0, c), (c, 0, x)][min(int(hh), 5)]
    return rgb_color((r + m) * 255.0, (g + m) * 255.0, (b + m) * 255.0)


def rgb_color(r, g, b):
    """LumiScript's pack_rgb() in floating point."""
    def channel(v):
        return 0 if v <= 0 else (255 if v >= 255 else int(v + 0.5))

    return Color((channel(r) << 16) | (channel(g) << 8) | channel(b))


# The whole numbers that also fit 16.16
WHOLE_MIN, WHOLE_MAX = -32768, 32767
# LED, hit, row and column numbers and counts (key_at() and hit_key() give -1 for none)
SMALL = (-1, 255)
# dt (MAX_DT in superlumi_vm.c)
DT = (0, 1000)


class Val:
    """A lowered expression: a node of the lowered tree and its kind ('num' 16.16, 'bool' 0/1, 'color' 0xRRGGBB).

    const is its value when known at compile time; whole is a node for its value as a plain integer, for numbers that
    are always whole (dt, loop counters, 0/1 flags), which multiply exactly without the VM's mul(). span is the
    (lowest, highest) that integer can be: it's only kept while that fits 16.16, where it always equals the 16.16 value.
    """
    def __init__(self, node, kind, const=None, whole=None, span=None):
        self.node = node
        self.kind = kind
        self.const = const
        if kind == 'bool' and whole is None:
            whole, span = node, (0, 1)
        fits = span is not None and WHOLE_MIN <= span[0] and span[1] <= WHOLE_MAX
        self.whole = whole if fits else None
        self.span = span if fits else None


# Built-in values and functions. Each lowering is called with the Lowering and the position (values), or with the
# Lowering, the argument values, the argument nodes and the position (functions), and returns a Val.

ALL = SECTIONS
UPDATE_RENDER = ('update', 'render')
RENDER = ('render',)


class Input:
    """A built-in value: the sections that may read it, its lowering and its kind. LumiScript's own inputs can't be
    declared again; a script may declare variables with SuperLumi's names, and its own then win.
    """
    def __init__(self, sections, lower, lumi=False, kind='num'):
        self.sections = sections
        self.lower = lower
        self.lumi = lumi
        self.kind = kind


INPUTS = {
    'x': Input(RENDER, lambda self, at: self.scaled(self.n_var('x', at), self.xy_scale, at), lumi=True),
    'y': Input(RENDER, lambda self, at: self.scaled(self.n_var('y', at), self.xy_scale, at), lumi=True),
    'dt': Input(UPDATE_RENDER, lambda self, at: self.fixed(self.n_var('dt', at), at, DT), lumi=True),
    'delta_ms': Input(UPDATE_RENDER, lambda self, at: self.fixed(self.n_var('dt', at), at, DT), lumi=True),
    # 1.0 at speed 128
    'speed': Input(UPDATE_RENDER, lambda self, at: Val(self.n_bin('<<', self.n_var('speed', at), self.n_num(9, at), at), 'num'), lumi=True),
    'pressed': Input(RENDER, lambda self, at: Val(self.key_down(self.n_var('led', at), at), 'bool'), lumi=True, kind='bool'),
    'press': Input(RENDER, lambda self, at: self.press(at), lumi=True),
    'pressed_percentage': Input(RENDER, lambda self, at: self.press(at), lumi=True),
    # QMK's hue wraps at 256, so 256 steps make the full circle
    'hue': Input(ALL, lambda self, at: self.scaled(self.n_var('hue', at), (360, 256), at)),
    'sat': Input(ALL, lambda self, at: self.scaled(self.n_var('sat', at), (100, 255), at)),
    'keys': Input(ALL, lambda self, at: self.fixed(self.n_var('leds', at), at, SMALL)),
    'rows': Input(ALL, lambda self, at: self.fixed(self.n_var('rows', at), at, SMALL)),
    'cols': Input(ALL, lambda self, at: self.fixed(self.n_var('cols', at), at, SMALL)),
    'hits': Input(ALL, lambda self, at: self.fixed(self.n_var('hits', at), at, SMALL)),
    **{
        f'host{i}': Input(ALL, lambda self, at, i=i: self.fixed(self.n_var(f'host{i}', at), at, SMALL))
        for i in range(4)
    },
    'new_hits': Input(ALL, lambda self, at: self.fixed(self.n_var('new_hits', at), at, SMALL)),
    'center_x': Input(ALL, lambda self, at: self.scaled(self.n_var('cx', at), self.xy_scale, at)),
    'center_y': Input(ALL, lambda self, at: self.scaled(self.n_var('cy', at), self.xy_scale, at)),
    'index': Input(RENDER, lambda self, at: self.fixed(self.n_var('led', at), at, SMALL)),
    'modifier': Input(RENDER, lambda self, at: Val(self.n_bin('&', self.n_call('led_flags', [self.n_var('led', at)], at), self.n_num(1, at), at), 'bool'), kind='bool'),
}


class Function:
    """A built-in function: its number of arguments, its lowering and the kind of value it gives. Without a lowering
    it's the VM function of the same name, on numbers. Its value for constant arguments is in qmk.superlumi.fixed.
    """
    def __init__(self, arity, lower=None, kind='num'):
        self.arity = arity
        self.lower = lower
        self.kind = kind


def led_position(fn):
    """The lowering of key_x() and friends: a VM function of an LED or hit number, in RGB matrix units."""
    return lambda self, vals, args, at: self.scaled(self.n_call(fn, [self.integer(vals[0], args[0])], at), self.xy_scale, at)


def whole_number(fn):
    """The lowering of a VM function of whole numbers that gives an LED number, or -1."""
    return lambda self, vals, args, at: self.fixed(self.n_call(fn, [self.integer(v, a) for v, a in zip(vals, args)], at), at, SMALL)


FUNCTIONS = {
    'abs': Function(1, lambda self, vals, args, at: self.abs_value(vals[0], args[0], at)),
    'sin': Function(1),
    'cos': Function(1),
    'sqrt': Function(1),
    'ceil': Function(1, lambda self, vals, args, at: self.round_down(self.n_bin('+', self.num(vals[0], args[0]), self.n_num(ONE - 1, at), at), at)),
    'floor': Function(1, lambda self, vals, args, at: self.round_down(self.num(vals[0], args[0]), at)),
    'round': Function(1),
    'clamp': Function(3),
    'dist': Function(4),
    'lerp': Function(3),
    'min': Function(2),
    'max': Function(2),
    'pow': Function(2),
    'rand': Function(0),
    'rgb': Function(3, kind='color'),
    'rgb_raw': Function(3, kind='color'),
    'hsv': Function(3, kind='color'),
    # SuperLumi
    'atan2': Function(2),
    'key_x': Function(1, lower=led_position('led_x')),
    'key_y': Function(1, lower=led_position('led_y')),
    'key_pressed': Function(1, lower=lambda self, vals, args, at: Val(self.key_down(self.integer(vals[0], args[0]), at), 'bool'), kind='bool'),
    'key_at': Function(2, lower=whole_number('matrix_led')),
    'hit_x': Function(1, lower=led_position('hit_x')),
    'hit_y': Function(1, lower=led_position('hit_y')),
    'hit_age': Function(1, lower=lambda self, vals, args, at: self.hit_age(self.integer(vals[0], args[0]), at)),
    'hit_key': Function(1, lower=whole_number('hit_index')),
}
