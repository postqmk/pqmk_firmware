"""Tests for the SuperLumi language: LumiScript compatibility, the SuperLumi additions, errors and the CLI.

Scripts are compiled and run in the host harness; the VM's built-ins themselves are tested in test_superlumi.py.
"""
import math
import os

import pytest

from qmk.constants import QMK_FIRMWARE
from qmk.superlumi import bytecode
from qmk.superlumi.nodes import CompileError
from qmk.tests.superlumi_harness import run_commands, first_key, HANDLER, ONE
from qmk.tests.superlumi_harness import layout as harness_layout
from qmk.superlumi.language import compile_source, hsv_color, rgb_color


def calls(image, commands, tmp_path):
    """Runs harness commands; returns the values of their call commands."""
    out = run_commands(image.to_bytes(), commands, tmp_dir=tmp_path)
    assert out[0] == 'load 0', out[0]
    return [int(line.split()[1]) for line in out if line.startswith('value')]


def globals_after(source, commands, count, tmp_path):
    """Runs a script for some harness commands; returns its first count globals, as stored (numbers in 16.16)."""
    out = run_commands(compile_source(source, 'test.slumi').to_bytes(), commands + [f'global {i}' for i in range(count)], tmp_dir=tmp_path)
    assert out[0] == 'load 0', out[0]
    return [int(line.split()[1]) for line in out if line.startswith('global ')]


# LumiScript: a script using its features, run through the harness and compared with the same script in Python floats

LUMISCRIPT = '''
type animation
global var phase = 0
global var level[3] = 10
key var glow = 0
key var was = 0

init {
    for i in 0..3 {
        level[i] = level[i] + i * 2.5
    }
}

update {
    phase = (phase + dt * speed * 0.12) % 360
}

render {
    if pressed && !was {
        glow = 100
    } else {
        glow = clamp(glow - dt * 0.3, 0, 100)
    }
    was = pressed
    let d = dist(x, y, 50, 20)
    let wave = (sin(d * 0.1 + phase * 0.05) + 1) * 0.5
    color if glow > 50 {
        rgb(255, glow * 2.55, level[2] * 4)
    } else {
        hsv(phase + d * 2, 80, lerp(level[0], 100, wave))
    }
}
'''


def reference(phase, levels, glow, x, y):
    d = math.hypot(x - 50, y - 20)
    wave = (math.sin(d * 0.1 + phase * 0.05) + 1) * 0.5
    if glow > 50:
        return rgb_color(255, glow * 2.55, levels[2] * 4)
    return hsv_color(phase + d * 2, 80, levels[0] + (100 - levels[0]) * wave)


def test_lumiscript_matches_float_reference(tmp_path):
    led, (row, col) = first_key()
    image = compile_source(LUMISCRIPT, 'test.lumi', coord_range=224)  # x and y unscaled
    commands = [f'call {HANDLER["init"]} 0 0 0 0', 'speed 128']
    expected = []
    phase, levels, glow, was = 0.0, [10.0, 12.5, 15.0], 0.0, False
    steps = [(16, 40, 10, False), (16, 40, 10, True), (33, 40, 10, True), (50, 90, 30, False), (400, 120, 5, False), (16, 200, 60, False)]
    for dt, x, y, pressed in steps:
        commands += [f'call {HANDLER["update"]} 0 0 0 {dt}', f'{"down" if pressed else "up"} {row} {col}', f'call {HANDLER["render"]} {led} {x} {y} {dt}']
        phase = (phase + dt * 1.0 * 0.12) % 360
        glow = 100.0 if pressed and not was else min(max(glow - dt * 0.3, 0), 100)
        was = pressed
        expected.append(reference(phase, levels, glow, x, y))
    got = calls(image, commands, tmp_path)[2::2]  # the render calls'
    assert len(got) == len(expected)
    for g, want in zip(got, expected):
        assert all(abs(((g >> shift) & 255) - ((want >> shift) & 255)) <= 2 for shift in (16, 8, 0)), (hex(g), hex(want))


def test_lumiscript_layout():
    image = compile_source(LUMISCRIPT, 'test.lumi')
    # Arrays indexed by constants become separate globals; level[2] starts at 10 (16.16)
    assert 10 * ONE in image.globals
    # glow is a number per key, was a flag per key
    assert image.arrays == [('i32', bytecode.DIM_LEDS, 0), ('u8', bytecode.DIM_LEDS, 0)]
    assert set(image.handlers) == {'init', 'update', 'render'}


def test_lumiscript_examples_compile():
    # The compiler refuses images over the keyboard's limit, so compiling is the whole check
    paths = sorted((QMK_FIRMWARE / 'quantum/superlumi/examples').glob('*.lumi'))
    assert paths
    for path in paths:
        compile_source(path.read_text(), str(path)).to_bytes()


# The SuperLumi additions


def handler_opcodes(image, handler):
    """The instruction names of one handler, up to the next one or the end of the code."""
    start = image.handlers[handler]
    end = min([offset for offset in image.handlers.values() if offset > start], default=len(image.code))
    return [name for _, name in bytecode.instructions(image.code, start, end)]


def test_counting_loop_is_tight():
    # The loop's bound is worked out once and its fresh locals start at 0 without a store; each round adds in place,
    # and tests and jumps back at the bottom in one instruction
    source = '''
type animation
global var rounds = 10
global var total = 0
update {
    var w = 0
    for i in 0..rounds {
        w += 1
    }
    total = w
}
render {
    color 0
}
'''
    ops = handler_opcodes(compile_source(source), 'update')
    assert ops == ['loadg', 'shri', 'storel', 'jmp', 'addl', 'addl', 'loadl', 'loadl', 'jlt', 'loadl', 'storeg', 'ret']


def test_jumps_some_rounds_take_keep_the_rounds_after_them(tmp_path):
    # A round that ends in a return or break, but that some rounds leave earlier with a continue or break, is followed
    # by the next round, or by the code after the loop
    source = (
        'type animation\nglobal var g = 0.5\nglobal var h = 0.5\nglobal var n = 1\nupdate {\n g = 1\n for i in 0..3 {\n'
        '  if n > 0 { break }\n  return\n }\n g = 2\n h = 0\n for i in 0..3 {\n  h = h + 1\n  if i < 2 && n > 0 { continue }\n'
        '  h = h + 10\n  return\n }\n}\nrender {\n color 0\n}\n'
    )
    assert globals_after(source, ['frame'], 2, tmp_path) == [2 * ONE, 13 * ONE]


def test_rounds_after_a_break_are_dropped_not_changed(tmp_path):
    # Unrolled, the rounds after an always-reached break are left out, and the rest of a round after a continue or
    # return: the loop still adds up what it would, and the code after a return doesn't run
    source = ('type animation\nglobal var g = 0\nglobal var h = 0\nupdate {\n g = 0\n for i in 0..10 {\n  if i == 3 { continue }\n'
              '  if i >= 6 { break }\n  g += i\n }\n g += 100\n h = 5\n return\n h = 7\n}\nrender {\n color 0\n}\n')
    assert globals_after(source, ['frame', 'frame'], 2, tmp_path) == [112 * ONE, 5 * ONE]


def test_constant_conditions_leave_out_what_never_runs():
    # && and || fold when their left side decides, and an if expression with a constant condition keeps one branch
    def size(body):
        return len(compile_source('type animation\nconst DEBUG = 0\nglobal var g = 0\nupdate {\n' + body + '\n}\nrender {\n color 0\n}').to_bytes())

    empty = size('')
    assert size('if DEBUG && hits > 0 { g = g + 1  g = g * 3 }') == empty
    assert size('if !DEBUG || hits > 0 { } else { g = g + 1  g = g * 3 }') == empty
    assert size('g = if DEBUG { hits } else { g }') == size('g = g')
    assert size('while DEBUG { g = g + 1  g = g * 3 }') == empty
    # Constants count as the keyboard sees them: 0.000001 is 0 as a 16.16 number, so it's false
    assert size('if 0.000001 && hits > 0 { g = g + 1  g = g * 3 }') == empty
    assert size('if 0.000001 || DEBUG { g = g + 1  g = g * 3 }') == empty
    assert size('g = if 0.000001 { hits } else { g }') == size('g = g')
    assert size('g = !0.000001') == size('g = 1')


def test_whole_numbers_and_flags_stay_cheap():
    # A flag times a constant is one multiplication; whole numbers compare without being made 16.16 first
    source = """
type animation
global var on = 1
global var r = 0
update {
    r = 50 * on
}
render {
    color if index == hits { rgb(255, 0, 0) } else { 0 }
}
"""
    image = compile_source(source)
    assert handler_opcodes(image, 'update') == ['loadg', 'muli', 'storeg', 'ret']
    assert handler_opcodes(image, 'render')[:3] == ['var', 'var', 'jne']


def test_conditions_and_loops(tmp_path):
    # Loops test their condition at the bottom, conditions jump directly, and fresh locals skip their store of 0
    source = '''
type animation
global var count = 20
global var odd = 0
global var last_i = 0
global var n = 0
global var hits = 0
global var sum = 0
global var z_out = 1
global var picks = 0
global var nonzero = 0
global var three = 3

update {
    // First, so acc's slot is still fresh: inside a loop it has to be set to 0 anyway (three is a global, so the
    // loop isn't unrolled)
    for k in 0..three {
        var acc = 0
        acc += k
        sum += acc
    }
    var i = 0
    while i < count {
        i += 1
        if i == 15 {
            break
        }
        if i % 2 == 0 {
            continue
        }
        odd += 1
    }
    last_i = i
    for k in 0..keys {
        if k >= 7 && k != 3 {
            break
        }
        n += 1
    }
    for a in 0..5 {
        for b in 0..5 {
            if (a < 2 || b > 2) && !(a == b) {
                hits += 1
            }
            picks += if a >= 3 || b == 0 { 1 } else { 0 }
        }
    }
    for k in 0..2 {
        var t = k + 5
    }
    var z = 0
    z_out = z
    if count != 0 {
        nonzero = 1
    }
}

render {
    color 0
}
'''
    hits = sum(1 for a in range(5) for b in range(5) if (a < 2 or b > 2) and a != b)
    picks = sum(1 for a in range(5) for b in range(5) if a >= 3 or b == 0)
    got = globals_after(source, ['frame'], 9, tmp_path)
    # nonzero only holds 0 and 1, so it is stored as such
    assert got == [20 * ONE, 7 * ONE, 15 * ONE, 7 * ONE, hits * ONE, 3 * ONE, 0, picks * ONE, 1]


def test_statements(tmp_path):
    source = '''
type animation
const N = 5
global var total = 0
global var evens = 0
global var last = 0
global var grade = 0
global var flag = 0

update {
    var i = 0
    while 1 {
        i += 1
        if i > 10 {
            break
        }
        if i % 2 == 1 {
            continue
        }
        evens += 1
    }
    for k in 0..keys {
        total += 1
    }
    for k in 0..N {
        last = k
    }
    grade = if total > 100 { 2 } else if total > 50 { 1 } else { 0 }
    flag = total > 5
}

render {
    color 0
}
'''
    # keys is the R87 Pro's 121 LEDs; flag only holds 0 and 1, so it is stored as such
    assert globals_after(source, ['frame'], 5, tmp_path) == [121 * ONE, 5 * ONE, 4 * ONE, 2 * ONE, 1]


def test_return_from_render(tmp_path):
    source = '''
type animation
render {
    if x < 50 {
        color rgb(255, 0, 0)
        return
    }
    color rgb(0, 0, 255)
}
'''
    out = run_commands(compile_source(source).to_bytes(), ['frame', 'dump'], tmp_dir=tmp_path)
    layout = harness_layout()
    colours = out[-1].split()
    for index, led in enumerate(layout[:88]):
        assert colours[index] == ('ff0000' if led['x'] * 100 / 224 < 50 else '0000ff')


def test_keys_hits_and_matrix(tmp_path):
    # Key presses from the hit list count per key, and a rows x cols array mirrors them by matrix position
    source = '''
type animation
global var seen[rows][cols] = 0
global var found = 0
key var count = 0

update {
    for j in 0..hits {
        if hit_age(j) <= dt {
            count[hit_key(j)] += 1
        }
    }
    found = 0
    for r in 0..rows {
        for c in 0..cols {
            let k = key_at(r, c)
            if k >= 0 {
                seen[r][c] = count[k]
                found += seen[r][c]
            }
        }
    }
}

render {
    color if count > 0 { rgb(255, 255, 255) } else { 0 }
}
'''
    led, (row, col) = first_key()
    out = run_commands(compile_source(source).to_bytes(), ['now 10', 'frame', f'key {row} {col}', 'now 30', 'frame', 'now 50', 'frame', 'global 0', 'dump'], tmp_dir=tmp_path)
    assert out[-2] == f'global {ONE}'  # counted once, though it stays in the hit list
    colours = out[-1].split()
    assert colours[led] == 'ffffff'
    assert set(colours[:88]) == {'ffffff', '000000'}
    assert colours.count('ffffff') == 1


def test_inputs(tmp_path):
    # Settings in LumiScript's units: hue in degrees, saturation 0..100, speed 1.0 at the middle setting
    source = '''
type animation
global var h = 0
global var s = 0
global var v = 0
global var n = 0
global var cx = 0

update {
    h = hue
    s = sat
    v = speed
    n = keys
    cx = center_x
}

render {
    color 0
}
'''
    values = globals_after(source, ['hsv 64 128 255', 'speed 64', 'frame'], 5, tmp_path)
    assert [v / ONE for v in values] == pytest.approx([90, 128 / 2.55, 0.5, 121, 50], abs=0.01)


def test_shadowing_superlumi_inputs(tmp_path):
    # LumiScript scripts may already use the names SuperLumi adds; their own declaration wins, here over the keyboard's
    # hits (none) and LED count
    source = 'type animation\nglobal var hits = 3\nglobal var out = 0\nupdate {\n let keys = 2\n out = hits * 10 + keys\n}\nrender {\n color 0\n}\n'
    assert globals_after(source, ['key 3 3', 'frame'], 2, tmp_path)[1] == 32 * ONE


@pytest.mark.parametrize(
    'source, message',
    [
        ('render {\n color rgb(1, 2, 3)\n x = 1\n}', "'x' is an input"),
        ('render {\n let a = 1\n a = 2\n color 0\n}', "'a' is a let binding"),
        ('global var a[2] = 0\nrender {\n color rgb(a[2], 0, 0)\n}', 'out of range'),
        ('render {\n color if x < 5 { 0 }\n}', 'else'),
        ('render {\n if x < 5 {\n color 0\n }\n}', None),  # paths without a colour draw black
        ('render {\n color rgb(missing, 0, 0)\n}', "unknown name 'missing'"),
        ('render {\n color 5\n}', 'needs a colour'),
        ('update {\n let a = pressed\n}\nrender {\n color 0\n}', 'not available in update'),
        ('global var g = dt\nrender {\n color 0\n}', 'compile-time constants'),
        ('render {\n color rgb(1, 2)\n}', 'takes 3 arguments'),
        ('render {\n color rgb(300, -5, 0)\n}', None),  # constant colours clamp, like LumiScript
        # but their channels are numbers like any other
        ('render {\n color rgb(40000, 0, 0)\n}', '2:12: error: 40000 is out of range'),
        ('update {\n}\n', 'render section is required'),
        ('const A = 1\nupdate {\n A = 2\n}\nrender {\n color 0\n}', "'A' is a const"),
        ('const A = dt\nrender {\n color 0\n}', 'compile-time constant value'),
        ('update {\n break\n}\nrender {\n color 0\n}', 'outside a loop'),
        ('global var c = 0\nupdate {\n c = rgb(1, 2, 3)\n c += 1\n}\nrender {\n color c\n}', "'c' holds colours"),
        # A let binding or loop variable hides a variable of the same name, also for assigning and indexing
        ('global var g = 0\nupdate {\n let g = 2\n g = 5\n}\nrender {\n color 0\n}', "'g' is a let binding"),
        ('global var i = 0\nupdate {\n for i in 0..3 {\n  i = 3\n }\n}\nrender {\n color 0\n}', "'i' is a let binding or loop variable"),
        ('global var a[3] = 0\nrender {\n let a = 1\n color rgb(a[0], 0, 0)\n}', "'a' is not an array"),
        # A colour variable starts as a colour or 0
        ('global var c = 5\nupdate {\n c = rgb(1, 2, 3)\n}\nrender {\n color c\n}', "'c' holds colours; it can start"),
        ('key var c = 5\nrender {\n c = rgb(1, 2, 3)\n color c\n}', "'c' holds colours; it can start"),
        # Constants that don't fit, or have no value, are errors rather than crashes
        ('const A = pow(10, 400)\nrender {\n color 0\n}', 'out of range'),
        ('global var g = pow(10, 300) * pow(10, 300)\nrender {\n color 0\n}', 'out of range'),
        ('render {\n color rgb(sin(pow(10, 300) * pow(10, 300)), 0, 0)\n}', 'out of range'),
        ('render {\n color rgb(pow(10, 300) * pow(10, 300) - pow(10, 300) * pow(10, 300), 0, 0)\n}', 'out of range'),
        ('const A = pow(0, -1)\nrender {\n color 0\n}', None),  # 0, like division by zero
        # A constant calculation that leaves the range on the way is an error, wherever it's used: where the keyboard
        # would wrap, folding it would give another answer
        ('global var g = 0\nupdate {\n g = !(16384 * 4)\n}\nrender {\n color 0\n}', '3:14: error: this calculation is out of range'),
        ('global var g = 0\nupdate {\n g = (16384 * 4) || g\n}\nrender {\n color 0\n}', '3:13: error: this calculation is out of range'),
        ('global var g = 0\nupdate {\n while (16384 * 4) || 0 { g = 1 }\n}\nrender {\n color 0\n}', 'out of range'),
        ('global var g = 0\nupdate {\n g = 100 / pow(10, 5)\n}\nrender {\n color 0\n}', '3:12: error: this calculation is out of range'),
        ('global var g = 0\nupdate {\n g = pow(2, 16) / pow(2, 15)\n}\nrender {\n color 0\n}', '3:6: error: this calculation is out of range'),
        ('global var g = 0\nupdate {\n g = 40000 - 39999\n}\nrender {\n color 0\n}', '40000 is out of range'),
        ('global var g = 0\nupdate {\n g = -(40000) + 39999\n}\nrender {\n color 0\n}', '40000 is out of range'),
        ('render {\n color rgb(ceil(32767.5), 0, 0)\n}', 'this calculation is out of range'),
        ('render {\n color rgb(ceil(32767), 0, 0)\n}', None),
        ('render {\n color rgb_raw(40000, 0, 0)\n}', '40000 is out of range'),  # like rgb()
        # The keyboard's value doesn't count where it isn't the right answer, even inside a colour or another function
        # that would take it (found by test_folding_gives_what_the_keyboard_works_out): pow() saturates, and ceil()
        # of that wraps
        ('render {\n color rgb(ceil(pow(1.469, 255)), 0, 0)\n}', '2:17: error: this calculation is out of range'),
        ('render {\n color hsv(pow(181, 3), 0, 0)\n}', '2:12: error: this calculation is out of range'),
        ('render {\n color rgb(lerp(13.9, 3, 32767.99998), 0, 0)\n}', '2:12: error: this calculation is out of range'),
        ('global var g = 0\nupdate {\n g = abs(-32767 - 1)\n}\nrender {\n color 0\n}', '3:6: error: this calculation is out of range'),
        ('global var g = 0\nupdate {\n g = -(-32767 - 1)\n}\nrender {\n color 0\n}', '3:6: error: this calculation is out of range'),
        ('global var g = 0\nupdate {\n g = round(32767.9)\n}\nrender {\n color 0\n}', '3:6: error: this calculation is out of range'),
        ('global var g = 0\nupdate {\n g = dist(-32767, 0, 32767, 0)\n}\nrender {\n color 0\n}', '3:6: error: this calculation is out of range'),
        ('global var g = 0\nupdate {\n g = pow(0.00002, -1)\n}\nrender {\n color 0\n}', '3:6: error: this calculation is out of range'),
        ('global var g = 0\nupdate {\n g = pow(-2, 0.5) + pow(0, -1) + abs(-32767) + round(-32767.9)\n}\nrender {\n color 0\n}', None),
        # Of two operands that can go in either order, the deeper one is worked out first, so long chains fit the
        # stack; others can still run out of it
        ('global var g = 1\nupdate {\n g = ' + 'g + (' * 40 + 'g' + ')' * 40 + '\n}\nrender {\n color 0\n}', None),
        ('global var g = 1\nupdate {\n g = ' + 'max(g, ' * 40 + 'g' + ')' * 40 + '\n}\nrender {\n color 0\n}', None),
        ('global var g = 1\nupdate {\n if g < ' + 'g * (' * 40 + 'g' + ')' * 40 + ' { g = 0 }\n}\nrender {\n color 0\n}', None),
        ('global var g = 1\nupdate {\n g = ' + 'g - (' * 20 + 'g' + ')' * 20 + '\n}\nrender {\n color 0\n}', r'expression too complex \(needs more than 16 stack entries\)'),
        ('global var g = 0\nupdate {\n for i in 0..200 {\n  g = g * i + 3\n }\n}\nrender {\n color 0\n}', 'the limit is 2048'),
        # Nested constant loops stop early, at the loop, rather than after building a huge script
        ('global var g = 0\nupdate {\n for i in 0..100 {\n  for j in 0..100 {\n   g = g + i * j\n  }\n }\n}\nrender {\n color 0\n}', '4:3: error: for loops with constant bounds are unrolled; these nested ones repeat their body more than 4096 times'),
        # A script's own variable named after a keyboard size isn't that size
        ('global var keys = 3\nglobal var a[keys] = 0\nrender {\n color 0\n}', 'array sizes are whole numbers'),
        ('key var a[2] = 0\nrender {\n a[x] = 1\n color 0\n}', "the element of key var 'a' must be a compile-time number"),
        # Code that never runs is still checked
        ('const DEBUG = 0\nupdate {\n if DEBUG { nosuch = 1 }\n}\nrender {\n color 0\n}', "'nosuch' is not defined"),
        ('update {\n for i in 0..0 { nosuch = 1 }\n}\nrender {\n color 0\n}', "'nosuch' is not defined"),
        ('render {\n color if 1 { 0 } else { nosuch(3) }\n}', "unknown function 'nosuch'"),
        ('render {\n color if 1 { rgb(40000, 0, 0) } else { 0 }\n}', '40000 is out of range'),
        ('render {\n color if 0 { rgb(40000, 0, 0) } else { 0 }\n}', None),  # values don't matter in code that never runs
        # nor after a break, continue or return that's always reached: in an unrolled loop, the rounds after a break
        # never run, but those after a continue do, as does the code after the loop
        ('render {\n color 0\n return\n color rgb(32767 + 1, 0, 0)\n}', None),
        ('global var g = 1\nglobal var n = 3\nupdate {\n for i in 0..10 {\n  if i >= 5 { break }\n  g = g + pow(2, i * 3)\n }\n}\nrender {\n color 0\n}', None),
        ('global var g = 1\nglobal var n = 3\nupdate {\n for i in 0..3 {\n  if i == 0 { continue }\n  g = 32767 * i\n }\n}\nrender {\n color 0\n}', '6:13: error: this calculation is out of range'),
        ('global var g = 1\nglobal var n = 3\nupdate {\n for i in 0..3 {\n  if g > 0 { break }\n  g = 32767 * i\n }\n}\nrender {\n color 0\n}', '6:13: error: this calculation is out of range'),
        ('global var g = 1\nglobal var n = 3\nupdate {\n for i in 0..3 {\n  break\n }\n g = 40000 - 1\n}\nrender {\n color 0\n}', '40000 is out of range'),
        ('update {\n return\n nosuch = 1\n}\nrender {\n color 0\n}', "'nosuch' is not defined"),  # still checked for names
        # A runtime if or loop in code that never runs doesn't make it run; an if that returns either way, or a while 1
        # without a break, ends too; but one branch returning, or a break some rounds take, leaves the rest live
        ('global var g = 1.5\nglobal var n = 3\nupdate {\n for i in 0..10 {\n  g = g + pow(2, i * 2)\n  if i >= 6 { break }\n  if g > 100 { g = 0 }\n }\n}\nrender {\n color 0\n}', None),
        ('global var g = 1.5\nglobal var n = 3\nupdate {\n if 1 {\n  return\n  if g > 0 { g = 1 }\n  for k in 0..n {}\n }\n g = 32767 * 2\n}\nrender {\n color 0\n}', None),
        ('global var g = 1.5\nglobal var n = 3\nupdate {\n if g > 0 { return } else { return }\n g = 32767 * 2\n}\nrender {\n color 0\n}', None),
        ('global var g = 1.5\nglobal var n = 3\nupdate {\n while 1 { return }\n g = 32767 * 2\n}\nrender {\n color 0\n}', None),
        ('global var g = 1.5\nglobal var n = 3\nupdate {\n if g > 0 { return }\n g = 32767 * 2\n}\nrender {\n color 0\n}', '5:12: error: this calculation is out of range'),
        ('global var g = 1.5\nglobal var n = 3\nupdate {\n while 1 {\n  if g > 0 { break }\n  return\n }\n g = 32767 * 2\n}\nrender {\n color 0\n}', '8:12: error: this calculation is out of range'),
        ('global var g = 1.5\nglobal var n = 3\nupdate {\n for i in 0..2 {\n  if g > 0 { continue }\n  g = 32767 * (i + 1)\n  return\n }\n}\nrender {\n color 0\n}', '6:13: error: this calculation is out of range'),
        # A constant if that runs 0 where the other branch is a colour function is black, in a declaration too
        ('global var black = if 1 { 0 } else { rgb(rand(), 0, 0) }\nrender {\n color black\n}', None),
        # -32768 is in range, as a power too; a literal too long for a float is out of range, not a crash
        ('const A = min(pow(-32, 3), pow(-2, 15))\nrender {\n color 0\n}', None),
        ('const A = -32768\nglobal var g = -32768\nrender {\n color 0\n}', None),
        ('global var g = -32769\nrender {\n color 0\n}', '1:17: error: -32769 is out of range'),
        # A constant on the left of a comparison goes on the stack too, so the deeper side still goes first
        (
            'render {\n color rgb((1 < index - (index - (index - (index - (index - (index - (index - (index - (index - (index - (index - (index - (index - (index - (index - (index)))))))))))))))) * 255, 0, 0)\n if 1 < index - (index - (index - (index - (index - (index - (index - (index - (index - (index - (index - (index - (index - (index - (index - (index))))))))))))))) { color 0 }\n}',
            None
        ),
        (
            'global var g = 99999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999\nrender {\n color 0\n}',
            '1e\\+305 is out of range'
        ),
        # / and % by a constant still need a stack entry for it, so the deeper side goes first
        (
            'global var g = 1\nglobal var n = 3\nupdate {\n g = (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g))))))))))))))) + (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (n / 3)))))))))))))))\n}\nrender {\n color 0\n}',
            None
        ),
        (
            'global var g = 1\nglobal var n = 3\nupdate {\n g = (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g))))))))))))))) + (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (g - (n % 3)))))))))))))))\n}\nrender {\n color 0\n}',
            None
        ),
        # LumiScript's inputs can't be redeclared by locals either
        ('render {\n let x = 5\n color 0\n}', "'x' is an input"),
        ('update {\n var dt = 5\n}\nrender {\n color 0\n}', "'dt' is an input"),
        ('render {\n for pressed in 0..2 { }\n color 0\n}', "'pressed' is an input"),
        # A colour isn't a condition anywhere
        ('global var on = 0\nupdate {\n on = !rgb(1, 2, 3)\n}\nrender {\n color 0\n}', 'a colour cannot be a condition'),
        ('global var on = 0\nupdate {\n on = 1 && rgb(1, 2, 3)\n}\nrender {\n color 0\n}', 'a colour cannot be a condition'),
        # As in LumiScript, statements may share a line
        ('global var g = 0 global var h = 1\nrender {\n g = 1 h = 2 color rgb(g, h, 0)\n}', None),
        ('render {\n color 0 1\n}', 'expected the end of the line'),
        # Nesting is limited, where it goes too deep
        ('render {\n color ' + '(' * 5000 + '1' + ')' * 5000 + '\n}', r'2:107: error: the script is nested too deeply \(more than 100 levels\)'),
        ('render {\n color ' + '(' * 98 + 'rgb(1, 2, 3)' + ')' * 98 + '\n}', None),
        ('render {\n color ' + 'abs(' * 101 + '1' + ')' * 101 + '\n}', 'nested too deeply'),
        ('render {\n color ' + '-' * 101 + '1\n}', 'nested too deeply'),
        ('global var g = 0\nupdate {\n' + 'if g > 0 {\n' * 101 + 'g = 1\n' + '}\n' * 101 + '}\nrender {\n color 0\n}', 'nested too deeply'),
        ('global var g = 0\nupdate {\n if g == 0 { g = 1 }' + ' else if g == 1 { g = 2 }' * 101 + '\n}\nrender {\n color 0\n}', 'nested too deeply'),
        ('global var g = 0\nupdate {\n g = ' + ' + '.join(['g'] * 1026) + '\n}\nrender {\n color 0\n}', r'this expression is too long \(more than 1024 operators\)'),
        # Code that never runs is checked for names, sections and structure, but not for kinds or values, which it never has
        ('const DEBUG = 0\nrender {\n var c = 0\n if DEBUG { c = rgb(255, 0, 0) }\n if DEBUG { color c }\n}', None),
        ('const DEBUG = 0\nglobal var c = 0\nupdate {\n if DEBUG { c = rgb(255, 0, 0) }\n}\nrender {\n if DEBUG { color c } else { color hsv(0, 0, 0) }\n}', None),
        ('const N = 0\nrender {\n var c = 0\n for i in 0..N { c = hsv(i, 100, 100) }\n for i in 0..N { color c }\n}', None),
        ('const N = 0\nglobal var a[4] = 0\nupdate {\n if N > 0 { a[N - 1] = 1 }\n}\nrender {\n color 0\n}', None),
        ('const N = 0\nglobal var a[4] = 0\nglobal var t = 0\nupdate {\n t = if N > 0 { a[N - 1] } else { 0 }\n}\nrender {\n color 0\n}', None),
        ('const S = 4\nglobal var a[4] = 0\nglobal var t = 0\nupdate {\n for i in S..4 { a[i] = 1 }\n for i in S..4 { t = t + 10000 * i }\n}\nrender {\n color 0\n}', None),
        ('const N = 0\nglobal var t = 0\nupdate {\n if N > 0 { for i in 0..300 { for j in 0..300 { t = t + i } } }\n}\nrender {\n color 0\n}', None),
        ('const DEBUG = 0\nglobal var g = 0\nupdate {\n if DEBUG && nosuch { g = 1 }\n}\nrender {\n color 0\n}', "unknown name 'nosuch'"),
        ('const DEBUG = 0\nupdate {\n if DEBUG { color 0 }\n}\nrender {\n color 0\n}', 'color can only be set in render'),
        ('const S = 4\nrender {\n for i in S..4 { color nosuch }\n}', "unknown name 'nosuch'"),
        ('render {\n color if 1 { rgb(1, 2, 3) } else { nosuch }\n}', "unknown name 'nosuch'"),
        ('const A = if 1 { 1 } else { nosuch }\nrender {\n color 0\n}', "unknown name 'nosuch'"),
        ('global var g = if 1 { 1 } else { nosuch }\nrender {\n color 0\n}', "unknown name 'nosuch'"),
        ('global var a[if 1 { 4 } else { nosuch }] = 0\nrender {\n color 0\n}', "unknown name 'nosuch'"),
        ('render {\n for i in 0..(if 1 { 2 } else { nosuch }) { color 0 }\n}', "unknown name 'nosuch'"),
        ('const A = if 1 { 1 } else { hits }\nrender {\n color 0\n}', "'hits' is not available in a constant"),
        # Code that runs is still checked for values and kinds
        ('global var a[4] = 0\nupdate {\n a[4] = 1\n}\nrender {\n color 0\n}', 'index 4 is out of range'),
        ('const N = 1\nglobal var a[4] = 0\nupdate {\n if N > 0 { a[N + 3] = 1 }\n}\nrender {\n color 0\n}', 'index 4 is out of range'),
        # Infinite and undefined constants in code that never runs don't trip the compiler; in code that runs, they're errors
        ('render {\n if 0 { let a = key_pressed(' + '1' + '0' * 400 + ') }\n color 0\n}', None),
        ('global var a[keys] = 0\nrender {\n if 0 { let q = a[pow(10, 400) - pow(10, 400)] }\n color 0\n}', None),
        ('render {\n if 0 { for i in ' + '1' + '0' * 400 + '..rows { } }\n color 0\n}', None),
        ('render {\n let a = key_x(' + '1' + '0' * 400 + ')\n color 0\n}', 'out of range'),
        # A while loop whose condition is constantly false never runs: it's only checked like dead code
        ('const N = 0\nglobal var a[4] = 0\nrender {\n while N > 0 { a[N - 1] = 1 }\n color 0\n}', None),
        ('render {\n while 0 { nosuch = 1 }\n color 0\n}', "'nosuch' is not defined"),
        # What's left of a constant colour choice is still a colour
        ('render {\n var c = if 0 { rgb(1, 2, 3) } else { 0 }\n color c\n}', None),
        ('render {\n var c = if 0 { rgb(x, 2, 3) } else { 0 }\n color c\n}', None),
        ('const A = if 0 { rgb(1, 2, 3) } else { 0 }\nrender {\n color A\n}', None),
        # Declaration, name, structure and kind errors, with their positions
        ('global var g = 0\nglobal var g = 1\nrender {\n color 0\n}', "2:12: error: 'g' is already defined"),
        ('const x = 1\nglobal var x = 0\nrender {\n color 0\n}', "1:7: error: 'x' is an input"),
        ('global var a[2][rows][2] = 0\nrender {\n color 0\n}', '1:12: error: arrays have one or two dimensions'),
        ('key var k[rows] = 0\nrender {\n color 0\n}', '1:9: error: a key var already has one value per key; its array sizes must be numbers'),
        ('global var a[2][3] = 0\nrender {\n color 0\n}', '1:12: error: a two-dimensional array needs keys, rows or cols as a size, e\\.g\\. \\[rows\\]\\[cols\\]'),
        ('global var a[2] = 0\nupdate {\n a = 1\n}\nrender {\n color 0\n}', "3:2: error: 'a' has 1 dimension"),
        ('key var k[2] = 0\nupdate {\n k[0][1][2] = 1\n}\nrender {\n color 0\n}', "3:2: error: too many indexes for 'k'"),
        ('key var k[2] = 0\nrender {\n k = 1\n color 0\n}', "3:2: error: 'k' is an array; use k\\[index\\]"),
        ('key var k = 0\nupdate {\n k = 1\n}\nrender {\n color 0\n}', "3:2: error: key var 'k' needs a key number outside render: k\\[k\\]"),
        ('global var g = 0\nupdate {\n g = a[1]\n}\nrender {\n color 0\n}', "3:6: error: unknown array 'a'"),
        ('global var g = 0\nupdate {\n g = g(1)\n}\nrender {\n color 0\n}', "3:6: error: 'g' is not a function"),
        ('update {\n sin(1) = 2\n}\nrender {\n color 0\n}', '2:2: error: only variables can be assigned'),
        ('update {\n var v = 0\n v[1] = 2\n}\nrender {\n color 0\n}', "3:2: error: 'v' is not an array"),
        ('update {\n for i in 0..1.5 { }\n}\nrender {\n color 0\n}', '2:14: error: for loop bounds must be whole numbers'),
        ('update {\n for i in 0..300 { }\n}\nrender {\n color 0\n}', '2:2: error: for loops with constant bounds are unrolled; this one is longer than 256'),
        ('global var g = 0\nupdate {\n g = 1\n x = 2\n}\nrender {\n color 0\n}', "4:2: error: only variables can be assigned; 'x' is an input"),
        ('const C = 2\nupdate {\n C = 1\n}\nrender {\n color 0\n}', "3:2: error: only variables can be assigned; 'C' is a const"),
        ('update {\n hits = 1\n}\nrender {\n color 0\n}', "2:2: error: only variables can be assigned; 'hits' is an input"),
        ('update {\n let q = 1 + hits\n q = 2\n}\nrender {\n color 0\n}', "3:2: error: only variables can be assigned; 'q' is a let binding or loop variable"),
        ('global var g = 0\nupdate {\n g = 40000 + hits\n}\nrender {\n color 0\n}', '3:6: error: 40000 is out of range \\(about -32768 to 32767\\)'),
        ('global var g = 20000 * 20000\nrender {\n color 0\n}', '1:22: error: this calculation is out of range \\(numbers are about -32768 to 32767\\)'),
        ('global var g = 0\nupdate {\n g = hits[1]\n}\nrender {\n color 0\n}', "3:6: error: unknown array 'hits'"),
        ('const K = 1\nglobal var g = 0\nupdate {\n g = K[1]\n}\nrender {\n color 0\n}', "4:6: error: 'K' is not an array"),
        ('global var c = rgb(1,2,3)\nupdate {\n if c { }\n}\nrender {\n color 0\n}', '3:5: error: a colour cannot be a condition'),
        ('global var c = rgb(1,2,3)\nglobal var g = 0\nupdate {\n g = if hits > 0 { c } else { 3 }\n}\nrender {\n color 0\n}', '4:31: error: both branches must be colours, or neither'),
        ('global var c = rgb(1,2,3)\nupdate {\n c += 1\n}\nrender {\n color 0\n}', "3:2: error: 'c' holds colours; \\+= needs numbers"),
        ('global var c = 3\nupdate {\n c = rgb(1,2,3)\n}\nrender {\n color 0\n}', "1:16: error: 'c' holds colours; it can start as a colour or 0"),
        ('global var g = 0\nupdate {\n g = sin(rgb(1, 2, 3))\n}\nrender {\n color 0\n}', '3:10: error: a colour cannot be used as a number'),
        ('update {\n let x = 1\n}\nrender {\n color 0\n}', "2:6: error: 'x' is an input"),
        ('update {\n for dt in 0..2 { }\n}\nrender {\n color 0\n}', "2:2: error: 'dt' is an input"),
        ('key var k[2] = 0\nrender {\n k[hits] = 1\n color 0\n}', "3:4: error: the element of key var 'k' must be a compile-time number"),
        ('key var k[2] = 0\nrender {\n k[5] = 1\n color 0\n}', "3:4: error: index 5 is out of range for 'k\\[2\\]'"),
        ('global var a[2] = 0\nupdate {\n a[1][1] = 1\n}\nrender {\n color 0\n}', "3:2: error: 'a' has 1 dimension"),
        ('global var a[rows][2] = 0\nupdate {\n a[1] = 1\n}\nrender {\n color 0\n}', "3:2: error: 'a' has 2 dimensions"),
        ('global var g = rgb(1,2,3)\nupdate {\n g = 0.5\n}\nrender {\n color 0\n}', "3:6: error: 'g' holds colours; this is not one"),
        ('global var a[2] = 0\nglobal var g = 0\nupdate {\n g = a\n}\nrender {\n color 0\n}', "4:6: error: 'a' is an array; use a\\[index\\]"),
        ('global var g = 0\nupdate {\n g[1] = 2\n}\nrender {\n color 0\n}', "3:2: error: 'g' is not an array"),
        ('global var c = rgb(1, 2, 3)\nglobal var g = 0\nupdate {\n g = key_x(c)\n}\nrender {\n color 0\n}', '4:12: error: a colour cannot be used as a number'),
        # Division by zero gives 0, as on the keyboard; a power out of range is an error before it's divided
        ('global var g = 1 / 0\nrender {\n color 0\n}', None),
        ('global var g = pow(10, 400) / pow(10, 400)\nrender {\n color 0\n}', '1:16: error: this calculation is out of range'),
        # In a declaration, anything that isn't a constant is just that, unless a constant condition skips it
        ('global var a[2] = 0\nglobal var g = a[0]\nrender {\n color 0\n}', '2:16: error: variable initialisers must be compile-time constants'),
        ('const A = foo(1)\nrender {\n color 0\n}', '1:11: error: a const needs a compile-time constant value'),
        ('const A = if 0 { foo(1) } else { 2 }\nrender {\n color 0\n}', "1:18: error: unknown function 'foo'"),
        # A declaration's skipped parts may name any declaration, before or after it
        ('global var b = if 0 { a } else { 1 }\nglobal var a = 0\nrender {\n color 0\n}', None),
        ('global var a[if 0 { n } else { 2 }] = 0\nglobal var n = 0\nrender {\n color 0\n}', None),
        ('global var a = 0\nconst SHOW = 0\nconst A = SHOW && a > 1\nrender {\n color 0\n}', None),
        ('const A = 0 && B\nconst B = 1\nrender {\n color 0\n}', None),
        # Huge constants are out of range, however they're used
        ('const A = pow(10, 305)\nrender {\n color 0\n}', '1:11: error: this calculation is out of range'),
        ('global var g = pow(10, 305)\nrender {\n color 0\n}', '1:16: error: this calculation is out of range'),
        ('update {\n if pow(10, 305) { }\n}\nrender {\n color 0\n}', '2:5: error: this calculation is out of range'),
        # Kinds travel along any chain of var locals
        ('render {\n var v0 = rgb(1, 2, 3)\n' + ''.join(f' var v{i} = 0\n v{i} = v{i - 1}\n' for i in range(1, 10)) + ' color v9\n}', None),
        ('global var a[3] = 0\nupdate {\n a[rgb(1, 2, 3)] = 1\n}\nrender {\n color 0\n}', '3:4: error: a colour cannot be used as a number'),
        ('update {\n if rgb(1, 2, 3) { }\n}\nrender {\n color 0\n}', '2:5: error: a colour cannot be a condition'),
        # Values don't matter in code that never runs, not even a loop's bounds
        ('update {\n if 0 {\n  for i in 0..1.5 { }\n }\n}\nrender {\n color 0\n}', None),
        # A long expression that isn't nested fits
        ('global var g = 1\nupdate {\n g = ' + ' + '.join(['g'] * 600) + '\n}\nrender {\n color 0\n}', None),
        # Kind inference: a variable starting at 0 that's later given a colour is a colour variable, wherever it's used
        ('global var c = 0\nupdate {\n c = rgb(1, 2, 3)\n}\nrender {\n color if x < 5 { c } else { rgb(4, 5, 6) }\n}', None),
        ('key var c = 0\nrender {\n if pressed {\n  c = rgb(1, 2, 3)\n }\n color if c == rgb(1, 2, 3) { c } else { rgb(0, 0, 9) }\n}', None),
        ('render {\n var c = 0\n if pressed {\n  c = rgb(1, 2, 3)\n }\n color if x < 5 { c } else { rgb(4, 5, 6) }\n}', None),
    ]
)
def test_errors(source, message):
    if message is None:
        compile_source(source)
        return
    with pytest.raises(CompileError, match=message):
        compile_source(source)


def test_array_elements_dont_clash_with_names(tmp_path):
    # Element 0 of a and the variable a_0 are different globals
    source = 'type animation\nglobal var a[2] = 0\nglobal var a_0 = 5\nupdate {\n a[0] = 3\n}\nrender {\n color 0\n}\n'
    assert [v / ONE for v in globals_after(source, ['frame'], 3, tmp_path)] == [3, 0, 5]


def test_constant_indexes_round_down(tmp_path):
    # Like runtime indexes
    source = 'type animation\nglobal var a[3] = 0\nupdate {\n a[1.5] = 2\n}\nrender {\n color 0\n}\n'
    assert [v / ONE for v in globals_after(source, ['frame'], 3, tmp_path)] == [0, 2, 0]


def test_folded_and_runtime_calls_agree(tmp_path):
    # Each call twice: folded at compile time (globals 0, 2, ...) and computed by the VM from the same values held in
    # variables (globals 1, 3, ...)
    calls_ = ['clamp(0, 10, 5)', 'clamp(7, 0, 5)', 'pow(-1, 17)', 'pow(-2, 5)', 'pow(0, -1)', 'pow(-2, 0.5)', 'round(-2.5)', 'abs(-3)']
    lines = ['type animation', 'global var zero = 0']
    lines += [f'global var folded{i} = {c}\nglobal var runtime{i} = 0' for i, c in enumerate(calls_)]
    lines.append('update {')
    for i, c in enumerate(calls_):
        # Adding a variable that holds 0 hides each argument from the folder
        args = c[c.index('(') + 1:-1].split(', ')
        hidden = ', '.join(f'({a} + zero)' for a in args)
        lines.append(f' runtime{i} = {c[:c.index("(")]}({hidden})')
    lines += ['}', 'render {', ' color 0', '}']
    values = globals_after('\n'.join(lines) + '\n', ['frame'], 1 + 2 * len(calls_), tmp_path)[1:]
    for i, c in enumerate(calls_):
        assert values[2 * i] == pytest.approx(values[2 * i + 1], abs=2), c


def test_compile_command_rejects_binary_files(tmp_path):
    from qmk.tests.test_cli_commands import check_subcommand
    script = tmp_path / 'binary.slumi'
    script.write_bytes(b'\xff\xfe\x00render')
    result = check_subcommand('superlumi-compile', str(script))
    assert result.returncode != 0
    assert 'not a text file' in result.stdout


def test_upload_command_rejects_bad_device_ids():
    from qmk.tests.test_cli_commands import check_subcommand
    result = check_subcommand('superlumi-upload', '--device', 'zz:1', '--info')
    assert result.returncode != 0
    assert 'not a USB ID' in result.stdout


def test_compile_command(tmp_path):
    from qmk.tests.test_cli_commands import check_subcommand
    script = tmp_path / 'glow.lumi'
    script.write_text(LUMISCRIPT)
    result = check_subcommand('superlumi-compile', str(script))
    assert result.returncode == 0, result.stdout
    assert (tmp_path / 'glow.slb').read_bytes()[:2] == b'SL'


def test_chomper_lumi_eats_pills(tmp_path):
    """The LumiScript chomper example: pressed keys become pills, then a round eats them all and ends."""
    path = QMK_FIRMWARE / 'quantum/superlumi/examples/chomper.lumi'
    layout = harness_layout()
    image = compile_source(path.read_text(), 'chomper.lumi')
    commands = ['speed 128', 'frame init']
    now = 0

    def frames(n):
        nonlocal now
        for _ in range(n):
            now += 16
            commands.extend([f'now {now}', 'frame'])

    for row, col in ((3, 3), (2, 10)):
        commands.append(f'down {row} {col}')
        frames(1)
        commands.append(f'up {row} {col}')
        frames(1)
    commands += ['global 0', 'dump']  # pills
    frames(353)  # the round starts five seconds after the first pill; by now it's a quarter of the way across
    commands += ['global 1', 'dump']  # running, mid-round
    frames(200)
    commands += ['global 0', 'global 1']
    out = run_commands(image.to_bytes(), commands, tmp_dir=tmp_path)
    values = [int(line.split()[-1]) for line in out if line.startswith('global')]
    dumps = [line.split()[:len(layout)] for line in out if len(line.split()) > 50]
    assert values[0] == 2 * ONE  # two pills
    assert sum(c != '000000' for c in dumps[0]) == 2  # glowing
    assert values[1] == 1  # a round is under way (a 0/1 flag, so not 16.16)
    assert sum(c[4:6] == '00' and c[0:2] != '00' for c in dumps[1]) >= 15  # a big yellow chomper
    assert values[2:] == [0, 0]  # both eaten, round over


def test_coordinate_range_is_checked():
    for bad in (0, -5, 100000):
        with pytest.raises(CompileError, match='coordinate range must be 1 to 32767'):
            compile_source('type animation\nrender {\n color 0\n}\n', coord_range=bad)


def test_local_limit_explains_hidden_locals():
    lets = ''.join(f' var v{i} = rand()\n' for i in range(32))
    with pytest.raises(CompileError, match='one for the colour in render'):
        compile_source('type animation\nrender {\n' + lets + ' color 0\n}\n')
    # Each runtime index of a compound assignment takes one
    lets = ''.join(f' var v{i} = rand()\n' for i in range(30))
    source = 'type animation\nglobal var a[rows][cols] = 0\nrender {\n' + lets + ' a[v0][v1] += 1\n color 0\n}\n'
    with pytest.raises(CompileError, match=r'computed index in an assignment like a\[i\] \+= 1'):
        compile_source(source)
    compile_source(source.replace('a[v0][v1] += 1', 'a[v0][v1] = 1'))


def test_logic_values(tmp_path):
    # && and || as values rather than conditions, including with a constant side
    source = 'type animation\nglobal var a = 0\nglobal var b = 0\n' + ''.join(
        f'global var r{i} = 5\n' for i in range(6)
    ) + ('update {\n a = a + 1\n r0 = a > 0 && b > 0\n r1 = a > 0 && a > 0\n r2 = b > 0 || b > 0\n r3 = a > 0 || b > 0\n'
         ' r4 = 1 && a > 0\n r5 = 0 || b > 0\n}\nrender {\n color 0\n}\n')
    assert [v / ONE for v in globals_after(source, ['frame'], 8, tmp_path)[2:]] == [0, 1, 0, 1, 1, 0]


def test_constant_if_with_a_variable_and_zero(tmp_path):
    # 'if DEBUG { v } else { 0 }' is 0, but black if v holds colours; that isn't known until the kinds are, so it keeps
    # v's kind. Where a number is needed (an index, a key var element), it's the constant 0.
    head = 'type animation\nconst DEBUG = 0\nglobal var c = rgb(1, 2, 3)\nglobal var v = 0\nglobal var n = 3\nglobal var a[4] = 7\n'
    compile_source(head + 'update {\n v = if DEBUG { c } else { 0 }\n}\nrender {\n color v\n}')
    # As a condition it's false, as 0 and black both are, so what it guards is left out
    compile_source(head + 'update {\n if (if DEBUG { n } else { 0 }) {\n  n = c + 1\n }\n}\nrender {\n color 0\n}')
    source = head + 'update {\n let z = if DEBUG { n } else { 0 }\n a[z] = 5\n n = a[0] + a[1]\n}\nrender {\n color 0\n}'
    assert globals_after(source, ['frame'], 3, tmp_path)[2] == 12 * ONE
    key = 'key var k[3] = 0\nrender {\n k[%s] = 1\n color 0\n}'
    assert compile_source(head + key % 'if DEBUG { n } else { 0 }').to_bytes() == compile_source(head + key % '0').to_bytes()


def test_rarer_forms(tmp_path):
    # Key vars starting at a value, key var elements of other keys, flag if expressions, constant colour comparisons,
    # non-whole constant LED numbers and the press input
    source = (
        'type animation\nconst SAME = rgb(1, 2, 3) == rgb(1, 2, 3)\nkey var k = 1\nkey var t[2] = 0\nglobal var f = 0\n'
        'global var p = 0\nglobal var s = 0\nglobal var q = 0\n'
        'update {\n s = k[0] + SAME\n q = key_x(1.5) == key_x(1)\n}\n'
        'render {\n t[1][2] = 1\n f = if x > 1000 { pressed } else { k == 1 }\n p = press\n color 0\n}'
    )
    assert globals_after(source, ['frame', 'frame'], 4, tmp_path) == [1, 0, 2 * ONE, 1]


@pytest.mark.parametrize(
    'picked, plain',
    [
        ('global var n = 3\nconst A = if 1 { 0 } else { n }\nrender {\n color A\n}', 'global var n = 3\nrender {\n color 0\n}'),
        ('key var k[2] = 0\nrender {\n k[if 1 { 0 } else { index }] = 1\n color 0\n}', 'key var k[2] = 0\nrender {\n k[0] = 1\n color 0\n}'),
        ('global var n = 3\nglobal var a[4] = 0\nupdate {\n a[if 1 { 0 } else { n }] = 1\n}\nrender {\n color 0\n}', 'global var n = 3\nglobal var a[4] = 0\nupdate {\n a[0] = 1\n}\nrender {\n color 0\n}'),
        ('global var n = 3\nupdate {\n for i in if 1 { 0 } else { n }..2 { n = n + i }\n}\nrender {\n color 0\n}', 'global var n = 3\nupdate {\n for i in 0..2 { n = n + i }\n}\nrender {\n color 0\n}'),
        ('key var k[2] = 0\nrender {\n let i = if 1 { 0 } else { index }\n k[i] = 1\n color 0\n}', 'key var k[2] = 0\nrender {\n k[0] = 1\n color 0\n}'),
        # An if inside an if (else if) picks its constant just the same
        ('global var n = 3\nconst A = if 0 { n } else if 0 { n } else { 0 }\nrender {\n color A\n}', 'global var n = 3\nrender {\n color 0\n}'),
        ('global var n = 3\nglobal var a[4] = 0\nupdate {\n a[if 0 { n } else if 0 { n } else { 2 }] = 1\n}\nrender {\n color 0\n}', 'global var n = 3\nglobal var a[4] = 0\nupdate {\n a[2] = 1\n}\nrender {\n color 0\n}'),
        ('key var k[2] = 0\nrender {\n let i = if 0 { index } else if 1 { 0 } else { index }\n k[i] = 1\n color 0\n}', 'key var k[2] = 0\nrender {\n k[0] = 1\n color 0\n}'),
    ]
)
def test_constant_if_that_picks_0_is_a_constant(picked, plain):
    # Where a number is needed, the 0 a constant if picks is that constant, even with a branch that isn't one
    assert compile_source(picked + '\n').to_bytes() == compile_source(plain + '\n').to_bytes()


# Constant folding: the compiler works out constant expressions itself, and has to get what the keyboard would. Random
# expressions, heavy on the edges of the number range, are compiled as they are (folded) and with their literals
# hidden behind a variable (worked out by the VM); both have to give the same, or the folded one has to be an error.


class FoldingCase:
    EDGES = ['0', '1', '2', '3', '0.5', '0.25', '0.1', '0.00002', '0.000015', '0.99998', '1.5', '10', '100', '180', '181', '255', '256', '360', '1000', '16384', '23170', '32767', '32767.99998', '3.14159', '6.28318', '1.41421']
    BINARY = ['+', '-', '*', '/', '%', '==', '!=', '<', '<=', '>', '>=', '&&', '||']
    FUNCTIONS = {'abs': 1, 'sin': 1, 'cos': 1, 'sqrt': 1, 'ceil': 1, 'floor': 1, 'round': 1, 'clamp': 3, 'dist': 4, 'lerp': 3, 'min': 2, 'max': 2, 'pow': 2, 'atan2': 2}

    def __init__(self, rng):
        self.rng = rng
        self.hide = rng.choice([0.5, 0.8, 1.0])  # how many literals the VM gets to work out

    def literal(self):
        rng = self.rng
        if rng.random() < 0.6:
            text = rng.choice(self.EDGES)
        else:
            text = f'{rng.uniform(0, 10 ** rng.uniform(-3, 4.5)):.{rng.randint(0, 5)}f}'
        return text, (f'(z + {text})' if rng.random() < self.hide else text)

    def number(self, depth):
        """A number expression: (as written, with literals hidden)."""
        rng = self.rng
        k = rng.random() if depth > 0 else 0
        if k < 0.3:
            return self.literal()
        if k < 0.42:
            op = rng.choice('-!')
            a = self.number(depth - 1)
            return f'{op}({a[0]})', f'{op}({a[1]})'
        if k < 0.75:
            op = rng.choice(self.BINARY)
            a, b = self.number(depth - 1), self.number(depth - 1)
            return f'({a[0]} {op} {b[0]})', f'({a[1]} {op} {b[1]})'
        if k < 0.93:
            return self.call(rng.choice(list(self.FUNCTIONS)), depth)
        c, a, b = (self.number(depth - 1) for _ in range(3))
        return tuple(f'(if {c[i]} {{ {a[i]} }} else {{ {b[i]} }})' for i in (0, 1))

    def call(self, name, depth):
        args = [self.number(depth - 1) for _ in range(self.FUNCTIONS.get(name, 3))]
        return tuple(f'{name}({", ".join(arg[i] for arg in args)})' for i in (0, 1))

    def top(self):
        if self.rng.random() < 0.15:
            return self.call(self.rng.choice(['rgb', 'rgb_raw', 'hsv']), self.rng.randint(1, 4))
        return self.number(self.rng.randint(1, 5))


def folding_script(exprs):
    # Results start at 0.5, so they're never 0/1 flags (which are stored as 0 or 1); colours have to start at 0
    lines = ['type animation', 'global var z = 0'] + [f'global var r{i} = {0 if e.startswith(("rgb", "hsv")) else 0.5}' for i, e in enumerate(exprs)]
    lines += ['update {'] + [f' r{i} = {e}' for i, e in enumerate(exprs)] + ['}', 'render {', ' color 0', '}']
    return '\n'.join(lines) + '\n'


def compiles(source):
    """Whether a script compiles; any error but a value out of range fails the test."""
    try:
        compile_source(source, 'fold.slumi')
        return True
    except CompileError as e:
        assert 'out of range' in str(e), str(e)
        return False


def fits(pairs):
    """Whether expressions fit one script, both as written and with their literals hidden."""
    try:
        for i in (0, 1):
            compile_source(folding_script([pair[i] for pair in pairs]), 'fold.slumi')
        return True
    except CompileError as e:
        assert 'bytes; the limit is' in str(e), str(e)
        return False


def folding_mismatches(rng, count, tmp_path):
    """Folds count random expressions and has the keyboard work them out; returns those that differ."""
    case = FoldingCase(rng)
    pairs = []
    while len(pairs) < count:
        written, hidden = case.top()
        # Out of range where it's folded is an error, the one thing folding may do that the keyboard doesn't; the
        # hidden version can also be one, where a constant condition no longer skips a branch that's out of range
        if compiles(folding_script([written])) and compiles(folding_script([hidden])):
            pairs.append((written, hidden))
    # As many to a script as fit: 30 at most (with z, within the 32 globals), and in the largest script
    batches = [[]]
    for pair in pairs:
        if len(batches[-1]) < 30 and fits(batches[-1] + [pair]):
            batches[-1].append(pair)
        else:
            batches.append([pair])
    mismatches = []
    for batch in batches:
        results = []
        for i in (0, 1):
            exprs = [pair[i] for pair in batch]
            out = run_commands(compile_source(folding_script(exprs), 'fold.slumi').to_bytes(), ['frame'] + [f'global {n + 1}' for n in range(len(exprs))], tmp_dir=tmp_path)
            assert out[0] == 'load 0', out[0]
            results.append([int(line.split()[1]) for line in out if line.startswith('global ')])
        mismatches += [(written, folded, worked_out) for (written, _), folded, worked_out in zip(batch, *results) if folded != worked_out]
    return mismatches


# 100 seeds of 30 expressions; for a bigger run, set SUPERLUMI_FOLDING_SEEDS (2000 takes about 8 minutes):
#     SUPERLUMI_FOLDING_SEEDS=2000 pytest lib/python/qmk/tests/test_superlumi_language.py -k folding_gives
@pytest.mark.parametrize('seed', range(int(os.environ.get('SUPERLUMI_FOLDING_SEEDS', 100))))
def test_folding_gives_what_the_keyboard_works_out(seed, tmp_path):
    import random
    for written, folded, worked_out in folding_mismatches(random.Random(seed), 30, tmp_path):
        assert folded == worked_out, f'{written}: folded {folded / ONE}, the keyboard gets {worked_out / ONE}'


# Control flow: random programs of loops, ifs, break, continue and return, compiled as written (constant loops
# unrolled, code that never runs left out) and with every constant bound and condition hidden in a global (real loops,
# nothing left out), run in the harness and checked against a Python reading of the same program. Where the program's
# own model says code never runs, as written, it also puts junk (a value out of range): that has to compile to the same
# bytes, so code that never runs is left out and its values aren't checked; running it checks the code that runs stays


# Not an error: carries break and continue out of nested statements
class Jump(Exception):  # noqa: N818
    pass


class FlowProgram:
    """A random program that records the path it takes in g; source() writes it, run() works out g in Python."""
    def __init__(self, rng):
        self.rng, self.flags, self.bounds, self.whiles = rng, [rng.randint(0, 1) for _ in range(3)], [], 0
        self.body = self.block(0, None, [])

    def block(self, depth, loop, names):
        rng = self.rng
        out = []
        for _ in range(rng.randint(1, 3)):
            kinds = ['step', 'step'] + ['if', 'flag'] * (depth < 4) + ['for'] * 3 * (depth < 3) + ['while'] * (depth < 2)
            kinds += ['return'] * (rng.random() < (0.5 if loop else 0.1)) + ['break', 'continue'] * (loop is not None)
            kinds += ['guard'] * 3 * (loop is not None)
            kind = rng.choice(kinds)
            if kind == 'step':
                out.append(('step', rng.choice(names) if names else None, rng.randint(1, 9)))
            elif kind == 'if':
                # On a constant, or on a loop counter (constant when unrolled)
                test = ('const', rng.randint(0, 1)) if not names or rng.random() < 0.3 else ('ge', rng.choice(names), rng.randint(0, 3))
                out.append(('if', test, self.block(depth + 1, loop, names), self.block(depth + 1, loop, names) if rng.random() < 0.5 else []))
            elif kind == 'guard':
                # A jump some rounds take, on a flag or a loop counter, with the rest of the round after it
                test = ('flag', rng.randint(0, 2)) if not names or rng.random() < 0.5 else ('ge', rng.choice(names), rng.randint(0, 3))
                out.append(('if', test, [(rng.choice(['break', 'return', 'continue']),)], []))
            elif kind == 'flag':
                out.append(('if', ('flag', rng.randint(0, 2)), self.block(depth + 1, loop, names), self.block(depth + 1, loop, names) if rng.random() < 0.5 else []))
            elif kind == 'for':
                name = f'v{depth}'
                self.bounds.append(rng.randint(0, 3))
                out.append(('for', name, len(self.bounds) - 1, self.loop_body(depth + 1, names + [name])))
            elif kind == 'while':
                name = f'w{self.whiles}'
                self.whiles += 1
                body = self.loop_body(depth + 1, names + [name])
                if rng.random() < 0.7 or body[-1][0] not in ('break', 'return') or self.continues(body):
                    # Counted, so it ends even when a round goes on to the next: w counts the rounds
                    body = [('count', name), ('if', ('ge', name, 4), [('break',)], [])] + body
                out.append(('while', rng.randint(0, 1), name, body))
            else:
                out.append((kind,))
        return out

    def loop_body(self, depth, names):
        """A loop's body; often a round that some rounds leave early and the others end with a jump, the shape that
        decides which rounds and which code after the loop run."""
        rng = self.rng
        if rng.random() < 0.3:
            return self.block(depth, True, names)
        test = ('flag', rng.randint(0, 2)) if rng.random() < 0.5 else ('ge', rng.choice(names), rng.randint(0, 3))
        guard = ('if', test, [(rng.choice(['break', 'return', 'continue', 'continue']),)], [])
        return [('step', names[-1], rng.randint(1, 9)), guard, ('step', None, rng.randint(1, 9)), (rng.choice(['break', 'return', 'continue']),)]

    def continues(self, body):
        """Whether a continue in body (not in a loop inside it) goes on to the next round."""
        return any(stmt[0] == 'continue' or stmt[0] == 'if' and (self.continues(stmt[2]) or self.continues(stmt[3])) for stmt in body)

    def source(self, hidden, junk=False):
        """The script; with every constant in a global if hidden, and with junk (a value out of range) wherever code
        never runs if junk."""
        lines = ['type animation', 'global var g = 0.5', 'global var one = 1']
        lines += [f'global var f{i} = {v}' for i, v in enumerate(self.flags)]
        lines += [f'global var b{i} = {v}' for i, v in enumerate(self.bounds)]
        lines += [f'global var w{i} = 0' for i in range(self.whiles)]
        self.junk = junk
        lines += ['update {', ' g = 0'] + self.write(self.body, 1, hidden, [{}]) + ['}', 'render {', ' color 0', '}']
        return '\n'.join(lines) + '\n'

    def write(self, body, indent, hidden, envs):
        """Writes body, which runs in each of envs (the constant loop counters of every unrolled round it's in; none if
        it never runs)."""
        pad, out = ' ' * indent, []
        for stmt in body:
            if not envs and self.junk:
                out.append(f'{pad}g = 70000')
            kind = stmt[0]
            if kind == 'step':
                out.append(f'{pad}g = (g * 3 + {stmt[1] or 0} + {stmt[2]}) % 1000')
            elif kind == 'count':
                out.append(f'{pad}{stmt[1]} = {stmt[1]} + 1')
            elif kind == 'if':
                test = stmt[1]
                if test[0] == 'const':
                    cond = f'one == {test[1]}' if hidden else str(test[1])
                elif test[0] == 'ge':
                    cond = f'{test[1]} >= {test[2]}'
                else:
                    cond = f'f{test[1]} > 0'
                taken = [env for env in envs if self.decided(test, env) is not False]
                skipped = [env for env in envs if self.decided(test, env) is not True]
                out += [f'{pad}if {cond} {{'] + self.write(stmt[2], indent + 1, hidden, taken) + [f'{pad}}} else {{'] + self.write(stmt[3], indent + 1, hidden, skipped) + [f'{pad}}}']
            elif kind == 'for':
                bound = f'b{stmt[2]}' if hidden else str(self.bounds[stmt[2]])
                rounds = [dict(env, **{stmt[1]: i}) for env in envs for i in range(self.bounds[stmt[2]])]
                out += [f'{pad}for {stmt[1]} in 0..{bound} {{'] + self.write(stmt[3], indent + 1, hidden, rounds) + [f'{pad}}}']
            elif kind == 'while':
                cond = f'one == {stmt[1]}' if hidden else str(stmt[1])
                out += [f'{pad}{stmt[2]} = 0', f'{pad}while {cond} {{'] + self.write(stmt[3], indent + 1, hidden, envs if stmt[1] else []) + [f'{pad}}}']
            else:
                out.append(pad + kind)
            envs = [env for env in envs if self.reach([stmt], env)[0]]
        if not envs and self.junk:
            out.append(f'{pad}g = 70000')
        return out

    def decided(self, test, env):
        """An if's test where the compiler knows it: True or False with every constant written out, None if it's only
        known when the script runs (a flag, or a counter of a loop that isn't unrolled)."""
        if test[0] == 'const':
            return bool(test[1])
        if test[0] == 'ge' and test[1] in env:
            return env[test[1]] >= test[2]
        return None

    def reach(self, body, env):
        """Where body can go, with every constant written out: whether its end can be reached, and which of break and
        continue (to the loop it's in) can be."""
        exits = set()
        for stmt in body:
            kind = stmt[0]
            if kind == 'if':
                known = self.decided(stmt[1], env)
                branches = [stmt[2]] if known is True else [stmt[3]] if known is False else [stmt[2], stmt[3]]
                ends = [self.reach(branch, env) for branch in branches]
                for _, jumps in ends:
                    exits |= jumps
                if not any(falls for falls, _ in ends):
                    return False, exits
            elif kind == 'for':
                breaks, finished = False, True
                for i in range(self.bounds[stmt[2]]):
                    falls, jumps = self.reach(stmt[3], dict(env, **{stmt[1]: i}))
                    breaks = breaks or 'break' in jumps
                    if not (falls or 'continue' in jumps):
                        finished = False
                        break
                if not (breaks or finished):
                    return False, exits
            elif kind == 'while':
                if stmt[1] and 'break' not in self.reach(stmt[3], env)[1]:
                    return False, exits
            elif kind in ('break', 'continue', 'return'):
                if kind != 'return':
                    exits.add(kind)
                return False, exits
        return True, exits

    def run(self):
        self.g = 0
        try:
            self.exec(self.body, {})
        except Jump:
            pass  # return
        return self.g

    def exec(self, body, env):
        for stmt in body:
            kind = stmt[0]
            if kind == 'step':
                self.g = (self.g * 3 + (env[stmt[1]] if stmt[1] else 0) + stmt[2]) % 1000
            elif kind == 'count':
                env[stmt[1]] += 1
            elif kind == 'if':
                test = stmt[1]
                taken = test[1] if test[0] == 'const' else env[test[1]] >= test[2] if test[0] == 'ge' else self.flags[test[1]]
                self.exec(stmt[2] if taken else stmt[3], env)
            elif kind in ('for', 'while'):
                if kind == 'while':
                    env = dict(env, **{stmt[2]: 0})
                rounds = range(self.bounds[stmt[2]]) if kind == 'for' else iter(int, 1) if stmt[1] else ()
                for i in rounds:
                    try:
                        self.exec(stmt[-1], dict(env, **{stmt[1]: i}) if kind == 'for' else env)
                    except Jump as jump:
                        if jump.args[0] == 'return':
                            raise
                        if jump.args[0] == 'break':
                            break
            else:
                raise Jump(kind)


# 150 seeds; for a bigger run, set SUPERLUMI_FLOW_SEEDS
@pytest.mark.parametrize('seed', range(int(os.environ.get('SUPERLUMI_FLOW_SEEDS', 150))))
def test_control_flow_runs_as_written(seed, tmp_path):
    import random
    program = FlowProgram(random.Random(seed))
    wanted = program.run() * ONE
    for hidden in (False, True):
        source = program.source(hidden)
        try:
            image = compile_source(source, 'test.slumi')
        except CompileError as e:
            if 'the limit is' in str(e) or 'unrolled' in str(e):
                continue  # unrolled past the limits
            raise
        out = run_commands(image.to_bytes(), ['frame', 'error', 'global 0'], tmp_dir=tmp_path)
        assert out[-2:] == ['error 0', f'global {wanted}'], f'hidden={hidden}\n{source}'
        if not hidden:
            # Code that never runs is left out, and its values aren't checked: junk there changes nothing
            junked = program.source(False, junk=True)
            assert compile_source(junked, 'test.slumi').to_bytes() == image.to_bytes(), junked


def test_jumps_too_long_for_the_bytecode():
    # With a keyboard that takes large scripts, an if can be longer than a jump's 16 bits can skip
    source = 'global var n = 0\nupdate {\n if n > 1 {\n' + ' n = n * 3 + 1\n' * 2500 + ' }\n}\nrender {\n color 0\n}\n'
    with pytest.raises(CompileError, match='a jump over more than 32767 bytes'):
        compile_source(source, max_image=0xFFFF)
