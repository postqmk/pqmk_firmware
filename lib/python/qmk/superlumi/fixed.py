"""The VM's 16.16 arithmetic and built-in functions, for working out constants exactly as the keyboard would.

Values are raw 16.16 numbers (the number times 65536) held in 32 bits, as the keyboard holds them, and every operation
is ported from superlumi_vm.c, or from the instructions lowering builds for it, wrapping and saturating where they do.
binary(), unary() and call() return that value and whether the exact result didn't fit 16.16 (so the keyboard's value
isn't the right answer): the resolver reports that as an error, but the value is the keyboard's either way. rgb(),
rgb_raw() and hsv() give a packed colour.
"""
import math

from qmk.superlumi import bytecode

ONE = 1 << 16
I32_MIN, I32_MAX = -2**31, 2**31 - 1


def wrap(v):
    """v as 32 bits keep it, as int32 arithmetic on the keyboard does."""
    return (v - I32_MIN) % 2**32 + I32_MIN


def sat(v):
    return I32_MAX if v > I32_MAX else (I32_MIN if v < I32_MIN else v)


def wrapped(exact):
    """An exact result as the keyboard's wrapping arithmetic gives it, and whether that's not the right answer."""
    value = wrap(exact)
    return value, value != exact


def saturated(exact):
    value = sat(exact)
    return value, value != exact


def c_div(a, b):
    """C's integer division, toward zero."""
    q = abs(a) // abs(b)
    return q if (a < 0) == (b < 0) else -q


def c_rem(a, b):
    """C's remainder, with the sign of a."""
    return a - c_div(a, b) * b


def binary(op, a, b):
    """A binary operator on raw numbers (comparisons give 0 or 1, raw): (the keyboard's value, out of range)."""
    if op in ('==', '!=', '<', '<=', '>', '>='):
        return ONE * {'==': a == b, '!=': a != b, '<': a < b, '<=': a <= b, '>': a > b, '>=': a >= b}[op], False
    if op in ('&&', '||'):
        return ONE * ((a != 0 and b != 0) if op == '&&' else (a != 0 or b != 0)), False
    if op == '+':
        return wrapped(a + b)
    if op == '-':
        return wrapped(a - b)
    if op == '*':
        return wrapped((a * b) >> 16)
    if op == '/':
        return wrapped(c_div(a * ONE, b)) if b else (0, False)  # division by zero gives 0
    # '%': by zero gives 0, as does INT32_MIN % -1 (the right answer, which C leaves undefined)
    return (c_rem(a, b) if b and not (a == I32_MIN and b == -1) else 0), False


def unary(op, a):
    if op == '-':
        return wrapped(-a)
    return (0 if a else ONE), False  # '!'


def fix_mul(a, b):
    return sat((a * b) >> 16)


def fix_div(a, b):
    return sat(c_div(a * ONE, b)) if b else 0


SIN16_BASE = (0, 6393, 12539, 18204, 23170, 27245, 30273, 32137)
SIN16_SLOPE = (49, 48, 44, 38, 31, 23, 14, 4)


def sin16(theta):
    """lib8tion's sin16_C()."""
    offset = (theta & 0x3FFF) >> 3
    if theta & 0x4000:
        offset = 2047 - offset
    section = offset // 256
    y = SIN16_SLOPE[section] * ((offset & 0xFF) // 2) + SIN16_BASE[section]
    return -y if theta & 0x8000 else y


def fix_sin(a):
    return sin16(((a * 683565276) >> 32) & 0xFFFF) * 2


def fix_log2(a):
    msb = 30
    while not a & (1 << msb):
        msb -= 1
    result = (msb - 16) * ONE
    z = (a << 30) >> msb
    for bit in range(15, -1, -1):
        z = (z * z) >> 30
        if z >= 2 << 30:
            z >>= 1
            result += 1 << bit
    return result


EXP2_STEPS = (1518500250, 1276901417, 1170923762, 1121280436, 1097253708, 1085434106, 1079572136, 1076653033, 1075196443, 1074468888, 1074105294, 1073923544, 1073832680, 1073787251, 1073764537, 1073753181)


def fix_exp2(a):
    r = 1 << 30
    for k in range(16):
        if a & (0x8000 >> k):
            r = (r * EXP2_STEPS[k]) >> 30
    shift = (a >> 16) - 14
    if shift >= 0:
        return I32_MAX if shift > 16 else sat(r << shift)
    return 0 if shift < -40 else r >> -shift


def fix_powi(base, e):
    result = ONE
    while e:
        if e & 1:
            result = fix_mul(result, base)
        e >>= 1
        if e:
            base = fix_mul(base, base)
    return result


def fix_pow(a, b):
    if not b & 0xFFFF:
        n = b >> 16
        e = abs(n)
        if n >= 0:
            return fix_powi(a, e)
        if a == 0:
            return 0
        if -ONE < a < ONE:
            return fix_powi(fix_div(ONE, a), e)
        power = fix_powi(a, e)
        return fix_powi(fix_div(ONE, a), e) if power in (I32_MAX, I32_MIN) else fix_div(ONE, power)
    if a <= 0:
        return 0
    return fix_exp2(fix_mul(b, fix_log2(a)))


def fix_channel(v):
    if v <= 0:
        return 0
    if v >= 255 * ONE:
        return 255
    return (v + ONE // 2) >> 16


def fix_rgb(r, g, b):
    return (fix_channel(r) << 16) | (fix_channel(g) << 8) | fix_channel(b)


def fix_hsv(h, s, v):
    full = 360 * ONE
    h = c_rem(h, full)
    if h < 0:
        h += full
    s = c_div(min(max(s, 0), 100 * ONE), 100)
    v = c_div(min(max(v, 0), 100 * ONE), 100)
    c = fix_mul(v, s)
    hh = c_div(h, 60)
    m2 = c_rem(hh, 2 * ONE) - ONE
    x = fix_mul(c, ONE - abs(m2))
    m = v - c
    r, g, b = [(c, x, 0), (x, c, 0), (0, c, x), (0, x, c), (x, 0, c), (c, 0, x)][min(hh >> 16, 5)]
    return fix_rgb((r + m) * 255, (g + m) * 255, (b + m) * 255)


def fix_atan2(y, x):
    if x == 0 and y == 0:
        return 0
    ax, ay = abs(x), abs(y)
    steep = ay > ax
    z = (ax << 16) // ay if steep else (ay << 16) // ax
    a = (z * (51472 + ((17891 * (ONE - z)) >> 16))) >> 16
    if steep:
        a = 102944 - a
    if x < 0:
        a = 205887 - a
    return -a if y < 0 else a


def fix_clamp(v, lo, hi):
    v = lo if v < lo else v
    return hi if v > hi else v


def float_power(a, b):
    """a to the power b in floating point: inf if too large for it, 0 where the keyboard gives 0 (0 to a negative
    power, a negative base to a fractional one)."""
    try:
        return math.pow(a, b)
    except OverflowError:
        return math.inf
    except (ValueError, ZeroDivisionError):
        return 0.0


def call_pow(a, b):
    # The keyboard's pow() saturates, inside as well as at the end, so whether it's right comes from the exact power
    return fix_pow(a, b), not -32768 <= float_power(a / ONE, b / ONE) < 32768


def call_round(a):
    m = (abs(a) + ONE // 2) & ~0xFFFF
    return saturated(-m if a < 0 else m)


def call_dist(x1, y1, x2, y2):
    dx, dy = abs(x1 - x2), abs(y1 - y2)
    if dx >= 1 << 31 or dy >= 1 << 31:
        return I32_MAX, True
    return saturated(math.isqrt(dx * dx + dy * dy))


def exact(function):
    """A function whose value is always the right answer."""
    return lambda *args: (function(*args), False)


# The built-ins with a value for constant arguments, on raw numbers: (the keyboard's value, out of range)
FUNCTIONS = {
    'abs': lambda a: (a if a >= 0 or a == I32_MIN else -a, a == I32_MIN),
    'sin': exact(fix_sin),
    'cos': exact(lambda a: fix_sin(a + 102944)),
    'sqrt': exact(lambda a: math.isqrt(a << 16) if a > 0 else 0),
    # ceil and floor are instructions: adding just under 1 (which wraps), then rounding down
    'ceil': lambda a: (wrap(a + ONE - 1) & -ONE, a + ONE - 1 > I32_MAX),
    'floor': exact(lambda a: a & -ONE),
    'round': call_round,
    'clamp': exact(fix_clamp),
    'dist': call_dist,
    'lerp': lambda a, b, t: saturated(a + (((b - a) * t) >> 16)),
    'min': exact(min),
    'max': exact(max),
    'pow': call_pow,
    'rgb': exact(fix_rgb),
    'rgb_raw': exact(lambda r, g, b: fix_rgb(r, g, b) | bytecode.COLOR_RAW),
    'hsv': exact(fix_hsv),
    'atan2': exact(fix_atan2),
}


def call(name, args):
    """A built-in function on raw numbers: (the keyboard's value, out of range)."""
    return FUNCTIONS[name](*args)
