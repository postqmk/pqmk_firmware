"""Tests for SuperLumi: the VM (through the host harness), the effect library, the chomper and uploading.

The language itself is tested in test_superlumi_language.py.
"""
import math
import random
import re
import struct
import sys
import time

import pytest

from qmk.constants import QMK_FIRMWARE
from qmk.superlumi import bytecode
from qmk.superlumi.bytecode import assemble, Image
from qmk.superlumi.compiler import verify_code
from qmk.superlumi.nodes import CompileError
from qmk.tests.superlumi_harness import run_commands, first_key, HarnessProcess, CONFIRM_KEY, CONFIRM_WITH, HANDLER, ONE, build_harness
from qmk.tests.superlumi_harness import layout as harness_layout
from qmk.superlumi.language import compile_source, hsv_color, rgb_color

ERR = {name: index for index, name in enumerate(bytecode.ERRORS)}


def wrap(v):
    """v as a 32-bit integer wraps it, as the keyboard's arithmetic does."""
    return (v + 2**31) % 2**32 - 2**31


def run(image, *commands, tmp_path):
    data = image.to_bytes() if isinstance(image, Image) else image
    return run_commands(data, list(commands), tmp_dir=tmp_path)


def load_result(image, tmp_path):
    return int(run(image, tmp_path=tmp_path)[0].split()[1])


def leds(line):
    return line.split()


# The tables in bytecode.py have to match the VM's header


def _enum_values(header, first, last):
    """Values of an enum's members from first to last, as {name: value}.
    """
    body = header[header.index(first):header.index(last) + len(last)]
    values = {}
    value = -1
    for name, explicit in re.findall(r'(SL_\w+)(?:\s*=\s*(0x[0-9A-Fa-f]+|\d+))?', body):
        value = int(explicit, 0) if explicit else value + 1
        values[name] = value
    return values


def test_tables_match_header():
    header = (QMK_FIRMWARE / 'quantum/superlumi/superlumi_vm.h').read_text()

    ops = _enum_values(header, 'SL_OP_PUSH8 = 0x01', 'SL_OP_LIMIT')
    assert {name[6:].lower(): value for name, value in ops.items() if name != 'SL_OP_LIMIT'} == bytecode.OPS

    funcs = _enum_values(header, 'SL_FN_RAND', 'SL_FN_COUNT')
    names = [name for name, _ in sorted(funcs.items(), key=lambda kv: kv[1]) if name != 'SL_FN_COUNT']
    assert [n[6:].lower() for n in names] == [name for name, _ in bytecode.FUNCS]

    variables = _enum_values(header, 'SL_VAR_SPEED', 'SL_VAR_COUNT')
    names = [name for name, _ in sorted(variables.items(), key=lambda kv: kv[1]) if name != 'SL_VAR_COUNT']
    assert [n[7:].lower() for n in names] == [v.lower() for v in bytecode.VARS]

    errors = _enum_values(header, 'SL_OK', 'SL_ERR_BUDGET')
    assert [n.replace('SL_ERR_', '').replace('SL_', '').lower() for n in errors] == bytecode.ERRORS

    for constant in ('MAX_GLOBALS', 'MAX_LOCALS', 'MAX_ARRAYS', 'STACK_SIZE', 'HEADER_SIZE', 'VERSION', 'DIM_MAX_CONST'):
        value = int(re.search(rf'#define SL_{constant} (\d+)', header).group(1))
        assert value == getattr(bytecode, constant), constant
    for constant in ('NO_HANDLER', 'DIM_NONE', 'DIM_LEDS', 'DIM_ROWS', 'DIM_COLS'):
        value = int(re.search(rf'#define SL_{constant} (0x[0-9A-F]+)', header).group(1), 16)
        assert value == getattr(bytecode, constant), constant
    assert ''.join(re.findall(r"#define SL_MAGIC_\d '(.)'", header)).encode() == bytecode.MAGIC
    handlers = _enum_values(header, 'SL_HANDLER_UPDATE', 'SL_HANDLER_INIT')
    assert [n[11:].lower() for n in handlers] == bytecode.HANDLERS
    types = _enum_values(header, 'SL_TYPE_U8', 'SL_TYPE_I32')
    assert [n[8:].lower() for n in types] == bytecode.TYPES

    # The VM's tables of operand sizes and function arities
    vm = (QMK_FIRMWARE / 'quantum/superlumi/superlumi_vm.c').read_text()
    sizes = {name.lower(): int(size) for name, size in re.findall(r'OPERAND\(SL_OP_(\w+), (\d)\)', vm)}
    assert sizes == {name: bytecode.OPERAND_SIZES.get(name, 0) for name in bytecode.OPS}
    arity_table = re.search(r'fn_arity\[SL_FN_COUNT\][^=]*= \{(.*?)\};', vm, re.S).group(1)
    arities = {name.lower(): int(arity) for name, arity in re.findall(r'\[SL_FN_(\w+)\] = (\d)', arity_table)}
    assert arities == bytecode.FUNC_ARITY


# Loading and verification

# The pixel colour is red 255 with the hue and saturation settings as green and blue, so the default (hue 0, sat 255)
# is magenta; the keyboard then scales it by the brightness setting
SETTINGS_PIXEL = '''
.render
    push32 0xFF0000
    var hue
    push8 16
    shl
    var sat
    push8 16
    shl
    call rgb
    retv
'''


def test_load_valid(tmp_path):
    assert load_result(assemble(SETTINGS_PIXEL), tmp_path) == ERR['ok']


def test_reject_bad_magic_crc_and_size(tmp_path):
    data = bytearray(assemble(SETTINGS_PIXEL).to_bytes())

    bad = bytearray(data)
    bad[0] = ord('X')
    assert load_result(bytes(bad), tmp_path) == ERR['magic']

    bad = bytearray(data)
    bad[-4] ^= 0xFF  # a code byte, CRC unchanged
    assert load_result(bytes(bad), tmp_path) == ERR['crc']

    assert load_result(bytes(data[:-1]), tmp_path) == ERR['size']
    assert load_result(b'SL', tmp_path) == ERR['size']
    assert load_result(bytes(data) + b'\0' * bytecode.MAX_IMAGE, tmp_path) == ERR['size']


def test_reject_limits(tmp_path):
    assert load_result(Image(b'\x38', {'update': 0}, globals_=[0] * (bytecode.MAX_GLOBALS + 1)), tmp_path) == ERR['limits']
    assert load_result(Image(b'\x38', {'update': 0}, nlocals=bytecode.MAX_LOCALS + 1), tmp_path) == ERR['limits']
    # A 250 x 250 byte array doesn't fit the arena
    assert load_result(Image(b'\x38', {'update': 0}, arrays=[('u8', 250, 250)]), tmp_path) == ERR['limits']


BAD_CODE = [
    ('.update\n call 200\n ret', 'operand'),  # unknown built-in
    ('.update\n var 99\n ret', 'operand'),  # unknown value
    ('.update\n push8 1\n storeg 0\n ret', 'operand'),  # no globals
    ('.update\n push8 1\n storel 0\n ret', 'operand'),  # no locals
    ('.update\n push8 1\n storea 0\n ret', 'operand'),  # no arrays
    ('.update\n neg\n ret', 'stack'),  # underflow
    ('.update\n push8 1\n ret', 'stack'),  # ret with a value left
    ('.update\n retv', 'stack'),  # retv without a value
    ('.locals 1\n.update\n push8 1\n storel 0', 'falloff'),  # runs off the end
    ('.update\n jmp 1\n ret', 'jump'),  # into an operand
    ('.update\n jmp 100\n ret', 'jump'),  # out of the code
    # Paths that meet with different stack depths
    ('.update\n var dt\n jz skip\n push8 1\nskip:\n ret', 'stack'),
    # Unbounded growth in a loop
    ('.update\ntop:\n push8 1\n jmp top', 'stack'),
    ('.update\n varm 99 1\n ret', 'operand'),  # unknown value
    ('.update\n push8 1\n teel 0\n ret', 'operand'),  # no locals
    ('.update\n addl 0 1\n ret', 'operand'),  # no locals
    ('.locals 1\n.update\n teel 0\n ret', 'stack'),  # nothing to store
    ('.update\n addi 1\n ret', 'stack'),  # nothing to add to
    ('.update\n push8 1\n jlt end\nend:\n ret', 'stack'),  # a comparison needs two values
    ('.update\n push8 1\n push8 2\n jge 100\n ret', 'jump'),  # out of the code
]


@pytest.mark.parametrize('source,error', BAD_CODE)
def test_reject_bad_code(source, error, tmp_path):
    assert load_result(assemble(source), tmp_path) == ERR[error]


@pytest.mark.parametrize('source,error', BAD_CODE)
def test_compiler_verifier_rejects_bad_code(source, error):
    # The compiler's copy of the keyboard's verifier turns down the same code for the same reason, so a compiler bug is
    # reported with a line number instead of by the keyboard
    found = verify_code(assemble(source))
    assert found is not None
    assert {'complex': 'stack'}.get(found[0], found[0]) == error


BAD_OPCODES = [b'\xEE\x38', b'\x38\x03\x01', b'\x38' + bytes([bytecode.OPS['varm']]) + b'\x00\x01\x00\x00']  # unknown, cut short


@pytest.mark.parametrize('code', BAD_OPCODES)
def test_reject_unknown_opcode(code, tmp_path):
    assert load_result(Image(code, {'update': 0}), tmp_path) == ERR['opcode']
    assert verify_code(Image(code, {'update': 0}))[0] == 'opcode'


EVERY_OPCODE = '''
.locals 1
.update
 push8 1
 push16 300
 push32 70000
 storel 0
 storeg 0
 loadg 0
 loadl 0
 teel 0
 addl 0 5
 var dt
 varm dt 3
 push8 0
 loada 0
 storea 0
 push8 0
 push8 1
 storea 1
 push8 1
 push8 2
 loada 1
 call abs
 add
 push8 1
 sub
 push8 1
 mul
 push8 1
 div
 push8 1
 mod
 push8 1
 and
 push8 1
 shl
 push8 1
 shr
 push8 1
 eq
 push8 1
 ne
 push8 1
 lt
 push8 1
 le
 push8 1
 gt
 push8 1
 ge
 neg
 lnot
 bool
 addi 1
 muli 2
 fmuli 65536
 andi 255
 shli 1
 shri 1
 storel 0
 storeg 0
 jz a
a:
 push8 1
 jnz b
b:
 push8 1
 push8 2
 jeq c
c:
 push8 1
 push8 2
 jne d
d:
 push8 1
 push8 2
 jlt e
e:
 push8 1
 push8 2
 jle f
f:
 push8 1
 push8 2
 jgt g
g:
 push8 1
 push8 2
 jge h
h:
 jmp end
end:
 ret
.render
 push8 0
 retv
'''


def test_verifiers_accept_every_opcode(tmp_path):
    # Every instruction once, used correctly: both verifiers take it, and the stack-effect table covers every opcode
    assert set(bytecode.STACK_EFFECTS) == set(bytecode.OPS)
    image = assemble(EVERY_OPCODE)
    image.globals = [0]
    image.arrays = [('i32', 4, bytecode.DIM_NONE), ('u8', 2, 3)]
    used = {name for _, name in bytecode.instructions(image.code)}  # by instruction, so operand bytes aren't taken for opcodes
    assert used == set(bytecode.OPS)
    assert verify_code(image) is None
    assert load_result(image, tmp_path) == 0


def test_verifier_checks_each_instruction_once(tmp_path):
    # A chain of backward jumps reaches one more instruction per pass over the code; checking every reached instruction
    # again on each pass took about 230,000 checks for this 2 KB script, a few tenths of a second on the keyboard
    n = (bytecode.MAX_IMAGE - 40) // 3
    lines = ['.update', f' jmp j{n - 1}', 'j0:', ' ret'] + [f'j{i}:\n jmp j{i - 1}' for i in range(1, n)]
    out = run(assemble('\n'.join(lines)), 'checks', tmp_path=tmp_path)
    assert out[0] == 'load 0'
    assert int(out[1].split()[1]) == n + 1


def test_verifier_with_many_branches_waiting(tmp_path):
    # Over 32 branches waiting at once overflow the verifier's work list; the instructions left over are found by a pass
    # over the code, and each is still checked once, with the right depth
    n = 40
    lines = ['.globals 1', '.update'] + [f' loadg 0\n jz b{i}' for i in range(n)] + [' ret'] + [f'b{i}:\n push8 {i}\n storeg 0\n ret' for i in range(n)]
    image = assemble('\n'.join(line for line in lines if not line.startswith('.globals')))
    image.globals = [0]
    out = run(image, 'checks', tmp_path=tmp_path)
    assert out[0] == 'load 0'
    assert int(out[1].split()[1]) == 2 * n + 1 + 3 * n


def test_verifier_passes_stay_few(tmp_path):
    # A crafted script that keeps overflowing the work list: runs of straight code, each ending in a jump back to the
    # previous run. Only backward jumps count against the list during a pass, so a few passes find everything
    run_length = 33
    fans = (bytecode.MAX_IMAGE - 300) // (run_length + 3)
    lines = []
    for j in range(fans, 0, -1):
        lines.append(f'f{j}:')
        lines += [' lnot'] * run_length
        lines.append(' retv' if j == fans else f' jmp f{j + 1}')
    lines += [f'leaf{i}:\n ret' for i in range(32)]
    lines.append('.update')
    lines += [f' push8 0\n jz leaf{i}' for i in range(32)]
    lines += [' push8 1'] + [' lnot'] * run_length + [' jmp f1']
    image = assemble('\n'.join(lines))
    out = run(image, 'checks', tmp_path=tmp_path)
    assert out[0] == 'load 0'
    passes = int(out[1].split()[3])
    assert passes <= fans // 32 + 2, out[1]


def test_reject_bad_handler(tmp_path):
    # neg, ret: a handler past the code, and one that starts with a stack underflow
    assert load_result(Image(b'\x20\x38', {'update': 7}), tmp_path) == ERR['handler']
    assert load_result(Image(b'\x20\x38', {'update': 0}), tmp_path) == ERR['stack']


def test_failed_load_keeps_old_script(tmp_path):
    data = bytearray(assemble(SETTINGS_PIXEL).to_bytes())
    data[0] = ord('X')
    bad = tmp_path / 'bad.bin'
    bad.write_bytes(bytes(data))
    out = run(assemble(SETTINGS_PIXEL), 'frame', f'load {bad}', 'frame', 'dump', tmp_path=tmp_path)
    assert out[2] == f'load {ERR["magic"]}'
    assert set(leds(out[-1])[:88]) == {'ff00ff'}


# Running


def test_render_handler(tmp_path):
    out = run(assemble(SETTINGS_PIXEL), 'frame', 'dump', 'hsv 85 255 255', 'frame', 'dump', 'flags 4', 'hsv 0 0 255', 'frame', 'dump', tmp_path=tmp_path)
    assert out[0] == 'load 0'
    # 121 LEDs in chunks of (121 + 4) / 5 = 25
    assert out[1] == 'frame 5'
    # LEDs 0-87 are keys; 88-120 (side light, battery) have no flags, so no effect draws them, as in QMK
    assert set(leds(out[2])[:88]) == {'ff00ff'}
    assert set(leds(out[2])[88:]) == {'000000'}
    assert set(leds(out[4])[:88]) == {'ff55ff'}
    # With only key lights drawn (flags 4), the modifier keys (flag 1) stay dark
    flags = [led.get('flags', 0) for led in harness_layout()[:88]]
    assert {c for c, f in zip(leds(out[6])[:88], flags) if f == 4} == {'ff0000'}
    assert {c for c, f in zip(leds(out[6])[:88], flags) if f == 1} == {'000000'}


def cie_curve():
    """QMK's brightness curve (CIE1931_CURVE), from quantum/led_tables.c."""
    text = (QMK_FIRMWARE / 'quantum/led_tables.c').read_text()
    table = text[text.index('CIE1931_CURVE['):]
    return [int(v) for v in re.findall(r'\d+', table[table.index('{'):table.index('}')])]


def test_brightness_scales_the_colour(tmp_path):
    # Each channel times (val + 1) / 256, as the core effects' scale8() of the brightness does, then the brightness
    # curve on the brightest channel with the others scaled alike, as QMK's hsv_to_rgb() does
    out = run(assemble(SETTINGS_PIXEL), 'hsv 128 64 120', 'frame', 'dump', 'hsv 128 64 0', 'frame', 'dump', tmp_path=tmp_path)
    curve = cie_curve()
    assert len(curve) == 256
    dimmed = [255 * 121 >> 8, 128 * 121 >> 8, 64 * 121 >> 8]
    channels = [(c * curve[dimmed[0]] + dimmed[0] // 2) // dimmed[0] for c in dimmed]
    assert set(leds(out[2])[:88]) == {''.join(f'{c:02x}' for c in channels)}
    assert set(leds(out[4])[:88]) == {'000000'}


def test_raw_colours_skip_the_curve(tmp_path):
    # rgb_raw() channels are scaled by the brightness setting only, as an effect that sets them directly would draw
    # them; rgb() goes through the curve. Each LED remembers which kind it drew last
    source = 'type animation\nglobal var raw = 1\nupdate {\n raw = hits == 0\n}\nrender {\n color if raw { rgb_raw(40, 128, 0) } else { rgb(40, 128, 0) }\n}\n'
    out = run(compile_source(source), 'hsv 0 255 255', 'frame', 'dump', 'hsv 0 255 127', 'frame', 'dump', 'key 3 3', 'frame', 'dump', tmp_path=tmp_path)
    curve = cie_curve()
    assert leds(out[2])[0] == f'{40:02x}{128:02x}00'
    assert leds(out[4])[0] == f'{40 * 128 >> 8:02x}{128 * 128 >> 8:02x}00'
    dimmed = [40 * 128 >> 8, 128 * 128 >> 8]
    assert leds(out[6])[0] == ''.join(f'{(c * curve[dimmed[1]] + dimmed[1] // 2) // dimmed[1]:02x}' for c in dimmed) + '00'


def test_raw_colours_are_other_colours():
    # They draw differently, so they don't compare equal to the same channels from rgb()
    image = compile_source('type animation\nconst SAME = rgb_raw(1, 2, 3) == rgb(1, 2, 3)\nglobal var g = SAME\nrender {\n color 0\n}\n')
    assert image.globals == [0]


def test_colours_match_qmks_conversion(tmp_path):
    # A script's hsv() at any brightness comes out as QMK's own hsv_to_rgb() of the same colour, as a core effect
    # would draw it: within rounding
    curve = cie_curve()
    image = compile_source('render { color hsv(200, 80, 60) }').to_bytes()
    for val in (255, 200, 120, 40):
        out = run(image, f'hsv 0 0 {val}', 'frame', 'dump', tmp_path=tmp_path)
        got = bytes.fromhex(leds(out[-1])[0])
        v = curve[60 * 255 // 100 * (val + 1) >> 8]
        # QMK's hsv_to_rgb() for h 200 degrees (region 3: g = q, b = v), s 80%, with the curve applied to v
        h, s = 200 * 256 // 360, 80 * 255 // 100
        region, remainder = h * 6 // 255, (h * 2 - h * 6 // 255 * 85) * 3
        want = (v * (255 - s) >> 8, v * (255 - (s * remainder >> 8)) >> 8, v)
        assert region == 3
        assert all(abs(a - b) <= 2 for a, b in zip(got, want)), (val, got.hex(), want)


def test_handlers_run_in_order(tmp_path):
    # init runs once, before the first frame; update once per frame; render once per drawn LED
    source = '''
.global 0
.global 0
.global 0
.init
    push8 100
    storeg 0
    ret
.update
    loadg 0
    push8 1
    add
    storeg 0
    loadg 1
    push8 1
    add
    storeg 1
    ret
.render
    loadg 2
    push8 1
    add
    storeg 2
    push8 0
    retv
'''
    out = run(assemble(source), 'frame', 'frame', 'global 0', 'global 1', 'global 2', tmp_path=tmp_path)
    assert out[3:] == ['global 102', 'global 2', 'global 176']


def test_globals_and_division_by_zero(tmp_path):
    source = '''
.global 0
.global 0
.global 0
.update
    push8 7
    push8 0
    div
    storeg 0
    push8 7
    push8 0
    mod
    storeg 1
    push8 -7
    push8 2
    div
    storeg 2
    ret
'''
    out = run(assemble(source), 'frame', 'global 0', 'global 1', 'global 2', tmp_path=tmp_path)
    assert out[2:] == ['global 0', 'global 0', 'global -3']


MAX_OPS = 200000  # SUPERLUMI_MAX_OPS
SLICE_OPS = 2000  # SUPERLUMI_SLICE_OPS
CALL_COST = 9  # what starting a handler call counts as


def test_instruction_budget(tmp_path):
    source = '''
.global 0
.update
top:
    loadg 0
    push8 1
    add
    storeg 0
    jmp top
'''
    out = run(assemble(source), 'frame', 'error', 'global 0', 'sliceops', tmp_path=tmp_path)
    # The frame still finishes: the script is cut off, not the effect
    assert out[1] == 'frame 5'
    assert out[2] == f'error {ERR["budget"]}'
    # Five instructions per round, after the call's own cost
    assert int(out[3].split()[1]) == (MAX_OPS - CALL_COST) // 5
    # Never more than a slice at a time
    assert out[4] == f'sliceops {SLICE_OPS}'


def test_instruction_budget_is_shared_by_a_frame(tmp_path):
    # A render handler that never returns: the first LED uses up the frame's budget, and the rest stay dark, instead
    # of every LED getting a budget of its own
    source = '''
.global 0
.render
top:
    loadg 0
    push8 1
    add
    storeg 0
    jmp top
'''
    out = run(assemble(source), 'frame', 'error', 'global 0', 'ops', 'dump', tmp_path=tmp_path)
    assert out[1] == 'frame 5'
    assert out[2] == f'error {ERR["budget"]}'
    assert int(out[3].split()[1]) == (MAX_OPS - CALL_COST) // 5
    assert out[4] == f'ops {MAX_OPS}'
    assert set(leds(out[5])) == {'000000'}


def test_frames_run_in_slices(tmp_path):
    # update takes about 15000 instructions, more than one frame's five render calls run; the frame carries on in
    # the next frame's render calls and the passes between them, and the next one only starts with QMK's next frame
    # after it's done
    source = '''
type animation
global var rounds = 3000
global var frames = 0
global var seen = 0
update {
    var w = 0
    for i in 0..rounds {
        w += 1
    }
    frames += 1
    // The key hits as they were when the frame started, not when update gets here: QMK takes in new presses at the
    // start of each of its frames
    seen = hits
}
render {
    color rgb(255, seen * 255, 0)
}
'''
    led, (row, col) = first_key()
    passes = ['pass'] * 10
    out = run(
        compile_source(source),
        'render init', 'done', 'sliceops', f'key {row} {col}', 'render', *passes, 'done', 'global 1', 'global 2',
        'render', 'global 1', 'dump', *passes, 'render', 'global 1', 'dump',
        tmp_path=tmp_path)  # yapf: disable
    out = [line for line in out[1:] if not line.startswith('render')]
    assert out[:3] == ['done 0', f'sliceops {SLICE_OPS}', 'done 1']
    # The press came in with QMK's second frame, after the script's frame started
    assert out[3:5] == [f'global {ONE}', 'global 0']
    # The second frame is under way, and the LEDs show the first
    assert out[5] == f'global {ONE}'
    assert leds(out[6])[led] == 'ff0000'
    assert out[7] == f'global {2 * ONE}'
    assert leds(out[8])[led] == 'ffff00'


HEAVY_UPDATE = '''
type animation
global var rounds = 3000
update {
    var w = 0
    for i in 0..rounds {
        w += 1
    }
}
'''


def test_frames_see_held_keys_as_they_started(tmp_path):
    # The key goes down after the frame started: the frame still sees it up, and the next one sees it down
    source = HEAVY_UPDATE + 'render {\n color if pressed { rgb(255, 0, 0) } else { rgb(0, 0, 255) }\n}\n'
    led, (row, col) = first_key()
    passes = ['pass'] * 10
    out = run(compile_source(source), 'render init', f'down {row} {col}', *passes, 'done', 'render', 'dump', *passes, 'render', 'dump', tmp_path=tmp_path)
    out = [line for line in out[1:] if not line.startswith('render')]
    assert out[0] == 'done 1'
    assert leds(out[1])[led] == '0000ff'
    assert leds(out[2])[led] == 'ff0000'


def test_slices_stay_within_their_share(tmp_path):
    # Starting a call counts too: one that doesn't fit in what's left of a slice starts the next one
    light = compile_source('type animation\nrender {\n color rgb(255, 0, 0)\n}\n')
    out = run(light, 'slice 50', 'frame', 'frame', 'sliceops', tmp_path=tmp_path)
    assert 40 < int(out[-1].split()[1]) <= 50
    # A costly built-in at a slice's end can take it a little past: pow() with a fractional exponent counts 30
    costly = compile_source('type animation\nrender {\n color hsv(pow(x, 2.5), 50, 50)\n}\n')
    out = run(costly, 'slice 50', 'frame', 'frame', 'sliceops', tmp_path=tmp_path)
    assert 50 < int(out[-1].split()[1]) <= 50 + 29


def test_call_abandons_a_paused_frame(tmp_path):
    source = HEAVY_UPDATE + 'render {\n color rgb(255, 0, 0)\n}\n'
    out = run(compile_source(source), 'render init', 'done', 'call 1 0 0 0 0', 'error', 'slice 0', 'frame', 'done', tmp_path=tmp_path)
    assert out[2:5] == ['done 0', f'value {0xFF0000}', 'error 0']
    # A slice of 0 still gets the frame done
    assert out[6] == 'done 1'


def test_init_that_runs_out_runs_again(tmp_path):
    # An init cut short leaves the globals half set, so update and render must not run on them: the next frame starts
    # over, init and all
    source = HEAVY_UPDATE.replace('update {', 'global var updated = 0\ninit {\n    var w = 0\n    for i in 0..rounds {\n        for j in 0..rounds {\n            w += 1\n        }\n    }\n}\nupdate {\n    updated = 1') + 'render {\n color 0\n}\n'
    image = compile_source(source)
    out = run(image, 'frame init', 'frame', 'frame', 'error', 'global 1', tmp_path=tmp_path)
    assert out[-2] == f'error {bytecode.ERRORS.index("budget")}'
    assert out[-1] == 'global 0'


def test_init_that_runs_out_runs_again_from_no_time_passed(tmp_path):
    # After init runs again, update sees dt 0, as when the effect starts, not the time since the init that ran out
    source = '''type animation
global var rounds = 3000
global var seen = -1
init {
    if hits == 0 {
        var w = 0
        for i in 0..rounds {
            for j in 0..rounds {
                w += 1
            }
        }
    }
}
update {
    seen = dt
}
render {
    color 0
}
'''
    row, col = first_key()[1]
    out = run(compile_source(source), 'frame init', f'key {row} {col}', 'now 50', 'frame', 'error', 'global 1', tmp_path=tmp_path)
    assert out[-2] == f'error {bytecode.ERRORS.index("budget")}'
    assert out[-1] == 'global 0'


def test_pow_keeps_precision_for_negative_exponents(tmp_path):
    source = """type animation
global var base = 0
global var exponent = 0
global var small = 0
global var large = 0
global var negative = 0
update {
    base = 0.01
    exponent = -2
    small = pow(base, exponent)
    large = pow(base * 300, exponent - 3)
    negative = pow(-base * 30, exponent - 1)
}
render {
    color 0
}
"""
    out = run(compile_source(source), 'frame init', 'global 2', 'global 3', 'global 4', tmp_path=tmp_path)
    values = [int(line.split()[1]) / ONE for line in out[-3:]]
    for value, expected in zip(values, [10000, 3**-5, (-0.3)**-3]):
        assert value == pytest.approx(expected, rel=2e-3)


def test_inline_builtins_match_arity(tmp_path):
    # The built-ins run in the interpreter take as many values as the verifier assumes: with a value below them on
    # the stack, a wrong count would show in the sum
    for name, arity in bytecode.FUNCS:
        if name not in ('abs', 'min', 'max', 'clamp', 'led_x', 'led_y', 'hit_x', 'hit_y', 'hit_index', 'hit_tick', 'mul'):
            continue
        args = ''.join(' push8 0\n' for _ in range(arity))
        alone = assemble(f'.update\n{args} call {name}\n storeg 0\n ret')
        summed = assemble(f'.update\n push32 1000\n{args} call {name}\n add\n storeg 0\n ret')
        alone.globals = summed.globals = [0]
        expected = run(alone, 'frame init', 'global 0', tmp_path=tmp_path)[-1]
        got = run(summed, 'frame init', 'global 0', tmp_path=tmp_path)[-1]
        assert int(got.split()[1]) - int(expected.split()[1]) == 1000, name


def test_light_frames_are_drawn_at_once(tmp_path):
    # A frame that fits in one slice is done, and drawn, in the first render call
    source = 'type animation\nrender {\n color rgb(255, 0, 0)\n}\n'
    led, _ = first_key()
    out = run(compile_source(source), 'render init', 'done', 'dump', tmp_path=tmp_path)
    assert out[2] == 'done 1'
    assert leds(out[3])[led] == 'ff0000'


@pytest.mark.parametrize('effect', ['SOLID_REACTIVE_MULTINEXUS', 'TYPING_HEATMAP', 'DIGITAL_RAIN', 'PIXEL_FRACTAL', 'CYCLE_LEFT_RIGHT'])
def test_slices_dont_change_frames(effect, tmp_path):
    # Paused and resumed after every few instructions, wherever that falls, a script draws exactly the same frames
    image = effect_image(effect)
    whole = similar_effect(effect, image, frames=60, tmp_dir=tmp_path, slice_ops=10**9)
    assert similar_effect(effect, image, frames=60, tmp_dir=tmp_path, slice_ops=37) == whole


def test_dt_restarts_when_the_effect_is_selected_again(tmp_path):
    # Time spent on another effect doesn't count: the first frame after init sees dt 0
    source = 'type animation\nglobal var total = 0\nupdate {\n total += dt\n}\nrender {\n color 0\n}\n'
    out = run(compile_source(source), 'now 10', 'frame', 'now 30', 'frame', 'global 0', 'now 60030', 'frame init', 'global 0', 'now 60050', 'frame', 'global 0', tmp_path=tmp_path)
    totals = [int(line.split()[1]) // ONE for line in out if line.startswith('global')]
    # init resets total to 0 (every variable starts over), then dt counts from the new start
    assert totals == [20, 0, 20]


def test_presses_under_another_effect_arent_new_hits(tmp_path):
    # While another effect runs, the RGB matrix still starts frames, which take the keys; when the script's effect is
    # selected again, those presses are old. Presses after that are new again
    source = 'type animation\nglobal var n = 0\nupdate {\n n = new_hits\n}\nrender {\n color 0\n}\n'
    commands = ['frame init', 'key 3 3', 'key 3 4', 'key 3 5']
    for _ in range(5):
        commands += ['tick 1000', 'start']
    commands += ['frame init', 'global 0', 'key 3 6', 'frame', 'global 0']
    out = run(compile_source(source), *commands, tmp_path=tmp_path)
    assert [int(line.split()[1]) // ONE for line in out if line.startswith('global')] == [0, 1]


def test_press_that_starts_the_effect_is_a_new_hit(tmp_path):
    # A press just before the effect starts again (the key that wakes the lighting, say) is new to its first frame;
    # older presses under another effect still aren't
    source = 'type animation\nglobal var n = 0\nupdate {\n n = new_hits\n}\nrender {\n color 0\n}\n'
    commands = ['frame init', 'key 3 3', 'key 3 4']
    for _ in range(3):
        commands += ['tick 1000', 'start']
    commands += ['key 3 6', 'frame init', 'global 0']
    out = run(compile_source(source), *commands, tmp_path=tmp_path)
    assert [int(line.split()[1]) // ONE for line in out if line.startswith('global')] == [1]


def test_press_during_the_first_frame_is_a_new_hit(tmp_path):
    # A press after the effect's first frame took the keys, but before it rendered, is new to the next frame
    source = 'type animation\nglobal var n = 0\nupdate {\n n = new_hits\n}\nrender {\n color 0\n}\n'
    out = run(compile_source(source), 'start', 'key 3 6', 'finish', 'global 0', 'frame', 'global 0', tmp_path=tmp_path)
    assert [int(line.split()[1]) // ONE for line in out if line.startswith('global')] == [0, 1]


def test_dt_is_capped_at_a_second(tmp_path):
    # A frame long after the last one, without the effect starting over, sees dt 1000 ms: 16.16 can't hold much more,
    # and decay mustn't run backwards
    source = 'type animation\nglobal var total = 0\nupdate {\n total += dt\n}\nrender {\n color 0\n}\n'
    out = run(compile_source(source), 'now 10', 'frame', 'now 40010', 'frame', 'global 0', 'now 40030', 'frame', 'global 0', tmp_path=tmp_path)
    totals = [int(line.split()[1]) // ONE for line in out if line.startswith('global')]
    assert totals == [1000, 1020]


def test_array_bounds_and_types(tmp_path):
    source = '''
.global 0
.global 0
.global 0
.array u8 4
.array i32 rows cols
.update
    push8 3
    push16 300
    storea 0      ; u8: 300 -> 44
    push8 3
    loada 0
    storeg 0
    push8 99
    push8 5
    storea 0      ; out of bounds: ignored
    push8 99
    loada 0       ; out of bounds: 0
    storeg 1
    push8 5
    push8 16
    push32 -70000
    storea 1      ; i32: kept as is
    push8 5
    push8 16
    loada 1
    storeg 2
    ret
'''
    out = run(assemble(source), 'frame', 'global 0', 'global 1', 'global 2', tmp_path=tmp_path)
    assert out[2:] == ['global 44', 'global 0', 'global -70000']


def call_builtin(name, args_list, tmp_path):
    """Calls a built-in through the render handler, with the arguments passed in as led, x, y and dt."""
    arity = bytecode.FUNC_ARITY[name]
    loads = ''.join(f' var {v}\n' for v in ('led', 'x', 'y', 'dt')[:arity])
    image = assemble(f'.render\n{loads} call {name}\n retv\n')
    commands = [f'call {HANDLER["render"]} ' + ' '.join(str(a) for a in (list(args) + [0] * 4)[:4]) for args in args_list]
    out = run(image, *commands, tmp_path=tmp_path)
    assert out[0] == 'load 0'
    return [int(line.split()[1]) for line in out[1:]]


def test_integer_builtins(tmp_path):
    assert call_builtin('abs', [(-5,), (7,), (-2**31,)], tmp_path) == [5, 7, -2**31]
    assert call_builtin('min', [(3, -4)], tmp_path) == [-4]
    assert call_builtin('max', [(3, -4)], tmp_path) == [3]
    # Like LumiScript, hi wins when lo > hi
    assert call_builtin('clamp', [(5, 0, 3), (-1, 0, 3), (2, 0, 3), (0, 10, 5)], tmp_path) == [3, 0, 2, 5]
    # Matrix [5, 5] is LED 0 on the R87 Pro; positions without an LED or off the matrix give -1
    layout = harness_layout()
    assert call_builtin('matrix_led', [(5, 5), (99, 0), (0, -1)], tmp_path) == [0, -1, -1]
    assert call_builtin('led_x', [(0,), (999,)], tmp_path) == [layout[0]['x'], 0]
    assert call_builtin('led_y', [(0,)], tmp_path) == [layout[0]['y']]
    assert call_builtin('led_flags', [(0,)], tmp_path) == [layout[0]['flags']]


def fix(value):
    return round(value * ONE)


def test_rand(tmp_path):
    # A fraction from 0 up to 1, as 16.16
    got = call_builtin('rand', [()] * 50, tmp_path)
    assert all(0 <= g < ONE for g in got)
    assert len(set(got)) > 40


def test_mul_div(tmp_path):
    pairs = [(1.5, 2.25), (-3.0, 0.5), (100.0, -0.01), (0.0, 7.0)]
    got = call_builtin('mul', [(fix(a), fix(b)) for a, b in pairs], tmp_path)
    assert [g / ONE for g in got] == pytest.approx([fix(a) * fix(b) / ONE**2 for a, b in pairs], abs=2 / ONE)
    pairs = [(1.0, 3.0), (-7.5, 2.5), (5.0, 0.0)]
    got = call_builtin('div', [(fix(a), fix(b)) for a, b in pairs], tmp_path)
    assert [g / ONE for g in got] == pytest.approx([1 / 3, -3.0, 0.0], abs=2 / ONE)


def test_sin_cos_atan2(tmp_path):
    angles = [i * 0.37 for i in range(-30, 31)]
    for name, func in (('sin', math.sin), ('cos', math.cos)):
        got = call_builtin(name, [(fix(a),) for a in angles], tmp_path)
        assert [g / ONE for g in got] == pytest.approx([func(a) for a in angles], abs=0.01)
    points = [(1, 0), (0, 1), (-1, 0), (0, -1), (3, 4), (-3, 4), (-3, -4), (0.01, -50), (0, 0)]
    got = call_builtin('atan2', [(fix(y), fix(x)) for x, y in points], tmp_path)
    assert [g / ONE for g in got] == pytest.approx([math.atan2(y, x) for x, y in points], abs=0.005)


def test_sqrt_dist_lerp_round(tmp_path):
    values = [0.0, 0.25, 2.0, 1000.0, 30000.0, -4.0]
    got = call_builtin('sqrt', [(fix(v),) for v in values], tmp_path)
    assert [g / ONE for g in got] == pytest.approx([math.sqrt(max(v, 0)) for v in values], abs=2 / ONE)

    got = call_builtin('dist', [(fix(3), fix(4), 0, 0), (fix(-1.5), fix(2), fix(10), 0)], tmp_path)
    assert [g / ONE for g in got] == pytest.approx([5.0, math.hypot(11.5, 2)], abs=2 / ONE)

    # The ends far apart: their difference doesn't fit 16.16, the result does
    got = call_builtin('lerp', [(fix(20), fix(100), fix(0.25)), (fix(10), fix(-10), fix(1.5)), (fix(-20000), fix(20000), fix(0.5)), (fix(-30000), fix(30000), fix(0.75))], tmp_path)
    assert [g / ONE for g in got] == pytest.approx([40.0, -20.0, 0.0, 15000.0], abs=2 / ONE)

    values = [2.5, -2.5, 2.4999, -0.5, 7.0]
    got = call_builtin('round', [(fix(v),) for v in values], tmp_path)
    assert [g / ONE for g in got] == [3.0, -3.0, 2.0, -1.0, 7.0]


def test_combined_instructions_at_their_edges(tmp_path):
    # The instructions that carry a constant or compare and jump, each at its edges
    lo, hi = -2**31, 2**31 - 1
    count = len(harness_layout())
    cases = [  # (assembly leaving one value, expected)
        (f'push32 {hi}\n addi 1', lo), (f'push32 {lo}\n addi -1', hi),
        ('push32 0x10000\n muli 0x10000', 0), ('push8 -3\n muli 7', -21),
        (f'push32 {30000 * ONE}\n fmuli {30000 * ONE}', wrap(30000 * 30000 * ONE)), (f'push32 {30000 * ONE}\n fmuli {-30000 * ONE}', wrap(-30000 * 30000 * ONE)),
        ('push8 -1\n fmuli 1', -1), (f'push32 {3 * ONE // 2}\n fmuli {9 * ONE // 4}', 27 * ONE // 8),
        ('push8 -1\n andi 0xFF00', 0xFF00),
        ('push8 3\n shli 33', 6), ('push8 1\n shli 31', lo), (f'push32 {lo}\n shri 31', -1), ('push8 -8\n shri 1', -4),
        ('varm leds 3', 3 * count), ('varm leds -65536', -count * ONE),
        ('push8 5\n teel 0\n loadl 0\n add', 10),
        (f'push32 {hi}\n storel 0\n addl 0 1\n loadl 0', lo), ('push8 7\n storel 0\n addl 0 -10\n loadl 0', -3),
    ]
    jumps = {'jeq': lambda a, b: a == b, 'jne': lambda a, b: a != b, 'jlt': lambda a, b: a < b, 'jle': lambda a, b: a <= b, 'jgt': lambda a, b: a > b, 'jge': lambda a, b: a >= b}
    for op, holds in jumps.items():
        for a, b in ((1, 2), (2, 2), (3, 2), (lo, hi), (hi, lo)):
            cases.append((f'push32 {a}\n push32 {b}\n {op} taken_{{n}}\n push8 0\n jmp done_{{n}}\ntaken_{{n}}:\n push8 1\ndone_{{n}}:', int(holds(a, b))))
    got = []
    for first in range(0, len(cases), bytecode.MAX_GLOBALS):
        batch = cases[first:first + bytecode.MAX_GLOBALS]
        lines = ['.locals 1'] + ['.global 0' for _ in batch] + ['.update']
        for n, (code, _) in enumerate(batch):
            lines += [' ' + code.format(n=n), f' storeg {n}']
        lines += [' ret', '.render', ' push32 0', ' retv']
        out = run(assemble('\n'.join(lines) + '\n'), 'frame init', *[f'global {n}' for n in range(len(batch))], tmp_path=tmp_path)
        got += [int(line.split()[1]) for line in out[-len(batch):]]
    assert [(code, g) for (code, _), g in zip(cases, got)] == [(code, want) for code, want in cases]


def test_interpreter_builtins_at_their_edges(tmp_path):
    # abs, min, max, clamp, led_x, led_y, the hit functions and mul run in the interpreter itself instead of through
    # call(); each is checked at its edges, assembled so the compiler can't take shortcuts
    lo, hi = -2**31, 2**31 - 1
    layout = harness_layout()
    (row, col), index, _ = _key_led(112)
    cases = [
        ('abs', [lo], lo),
        ('abs', [-5 * ONE], 5 * ONE),
        ('abs', [7], 7),
        ('min', [-3, 2], -3),
        ('min', [hi, lo], lo),
        ('max', [hi, lo], hi),
        ('max', [-3, 2], 2),
        ('clamp', [15, 0, 10], 10),
        ('clamp', [-1, 0, 10], 0),
        ('clamp', [5, 0, 10], 5),
        ('clamp', [5, 7, 3], 3),
        ('led_x', [index], layout[index]['x']),
        ('led_y', [index], layout[index]['y']),
        ('led_x', [-1], 0),
        ('led_y', [len(layout)], 0),
        ('hit_x', [0], layout[index]['x']),
        ('hit_y', [0], layout[index]['y']),
        ('hit_index', [0], index),
        ('hit_x', [-1], 0),
        ('hit_y', [8], 0),
        ('hit_index', [8], 0),
        ('hit_tick', [-1], 0),
        ('mul', [round(1.5 * ONE), round(2.25 * ONE)], round(3.375 * ONE)),
        ('mul', [-98304, 147456], -221184),
        ('mul', [-1, 1], -1),
        ('mul', [30000 * ONE, 30000 * ONE], wrap(30000 * 30000 * ONE)),
        ('mul', [30000 * ONE, -30000 * ONE], wrap(-30000 * 30000 * ONE)),
    ]
    lines = ['.global 0' for _ in cases] + ['.global 0', '.update']
    for i, (fn, args, _) in enumerate(cases):
        lines += [f'    push32 {a}' for a in args] + [f'    call {fn}', f'    storeg {i}']
    lines += ['    push8 0', '    call hit_tick', f'    storeg {len(cases)}', '    ret', '.render', '    push32 0', '    retv']
    out = run(assemble('\n'.join(lines) + '\n'), 'frame init', f'key {row} {col}', 'frame', 'frame', *[f'global {i}' for i in range(len(cases) + 1)], tmp_path=tmp_path)
    got = [int(line.split()[1]) for line in out[-len(cases) - 1:]]
    assert [(fn, args, g) for (fn, args, _), g in zip(cases, got)] == [(fn, args, want) for fn, args, want in cases]
    assert 0 <= got[-1] <= 100  # the press's age in milliseconds, a frame or two


def test_square_roots_are_close(tmp_path):
    # dist() and sqrt() find the high bits of the root in 32 bits and the rest with 64-bit squares; the result is the
    # exact root of the 16.16 values, rounded down. Adding a variable that holds 0 keeps the compiler from folding.
    dists = [(0, 0, 0.0001, 0.0002), (0, 0, 0.3, 0.4), (1.5, 2, 4.5, 6), (0, 0, 100, 28), (-10000, 0, 10000, 20000), (12.25, 7, 12.25, 7), (5, 5, 5.001, 5)]
    roots = [0.0001, 0.25, 2, 1000, 32767]
    lines = ['type animation', 'global var zero = 0']
    lines += [f'global var r{i} = 0' for i in range(len(dists) + len(roots))]
    lines.append('update {')
    lines += [f' r{i} = dist({x1} + zero, {y1} + zero, {x2} + zero, {y2} + zero)' for i, (x1, y1, x2, y2) in enumerate(dists)]
    lines += [f' r{len(dists) + i} = sqrt({v} + zero)' for i, v in enumerate(roots)]
    lines += ['}', 'render {', ' color 0', '}']
    count = len(dists) + len(roots)
    out = run(compile_source('\n'.join(lines) + '\n').to_bytes(), 'frame init', 'frame', *[f'global {i + 1}' for i in range(count)], tmp_path=tmp_path)
    got = [int(line.split()[1]) / ONE for line in out[-count:]]
    want = [math.isqrt((round(x2 * ONE) - round(x1 * ONE))**2 + (round(y2 * ONE) - round(y1 * ONE))**2) / ONE for x1, y1, x2, y2 in dists]
    want += [math.isqrt(round(v * ONE) << 16) / ONE for v in roots]
    assert got == want


def test_builtins_at_the_limits(tmp_path):
    # Far apart points and values near 16.16's ends saturate instead of wrapping
    big, low = 2**31 - 1, -2**31
    got = call_builtin('dist', [(fix(32767.99), 0, low, 0), (fix(24320), fix(24320), fix(-24320), fix(-24320))], tmp_path)
    assert got == [big, big]
    assert call_builtin('round', [(0x7FFFF000,), (low,)], tmp_path) == [big, low]
    got = call_builtin('cos', [(big,), (low,)], tmp_path)
    assert [g / ONE for g in got] == pytest.approx([math.cos(big / ONE), math.cos(low / ONE)], abs=0.01)


def test_pow(tmp_path):
    # Whole exponents of any size work for negative bases too
    pairs = [(2.0, 3.0), (2.0, -2.0), (-3.0, 3.0), (2.0, 0.5), (10.0, 1.5), (0.5, 2.5), (100.0, 0.25), (0.0, 2.0), (-1.0, 17.0), (-1.0, 40.0), (1.01, 100.0), (-2.0, -3.0)]
    got = call_builtin('pow', [(fix(a), fix(b)) for a, b in pairs], tmp_path)
    for (a, b), g in zip(pairs, got):
        assert g / ONE == pytest.approx(math.pow(a, b), rel=0.005, abs=2 / ONE), (a, b)
    # 0 to a negative power is 0, like division by zero; huge powers saturate, and their reciprocals are 0
    assert call_builtin('pow', [(0, fix(-1)), (fix(10), fix(20))], tmp_path) == [0, 2**31 - 1]
    assert call_builtin('pow', [(fix(2), fix(-40)), (fix(-32768), fix(-2)), (fix(2), fix(-17))], tmp_path) == [0, 0, 0]
    assert call_builtin('pow', [(fix(2), fix(-15)), (fix(-2), fix(-15)), (fix(2), fix(-16))], tmp_path) == [2, -2, 1]


def test_pow_costs_what_it_does(tmp_path):
    # A whole exponent from 0 to 16 is a few multiplications; a negative or larger one divides or squares more, and
    # costs as much as a fractional one
    def ops(exponent):
        source = f'type animation\nglobal var b = 1.5\nglobal var e = {exponent}\nglobal var g = 0\nupdate {{\n g = pow(b, e)\n}}\nrender {{\n color 0\n}}\n'
        return int(run(compile_source(source), 'frame init', 'frame', 'ops', tmp_path=tmp_path)[-1].split()[1])

    cheap, dear = ops(16), ops(0.5)
    assert ops(2) == ops(3) == cheap < dear  # (0 and 1 would make e a flag)
    assert ops(17) == ops(-1) == ops(-20) == dear


def test_hsv_rgb_match_lumiscript(tmp_path):
    grid = [(h, s, v) for h in (0, 30, 59.5, 60, 119, 180, 240, 300, 359.9, 400, -30) for s in (0, 50, 100, 120) for v in (0, 35, 100)]
    got = call_builtin('hsv', [(fix(h), fix(s), fix(v)) for h, s, v in grid], tmp_path)
    for (h, s, v), g in zip(grid, got):
        want = hsv_color(h, s, v)
        assert all(abs(((g >> shift) & 255) - ((want >> shift) & 255)) <= 1 for shift in (16, 8, 0)), (h, s, v, hex(g), hex(want))
    triples = [(0, 127.5, 255), (-5, 300, 12.49), (254.6, 0.5, 0.49)]
    got = call_builtin('rgb', [tuple(fix(c) for c in t) for t in triples], tmp_path)
    assert got == [rgb_color(*t) for t in triples]


def test_key_down(tmp_path):
    led, (row, col) = first_key()
    image = assemble('.render\n var led\n call key_down\n retv\n')
    render = HANDLER['render']
    commands = ['frame', f'call {render} {led} 0 0 0', f'down {row} {col}', f'call {render} {led} 0 0 0', f'call {render} {led + 1} 0 0 0', f'up {row} {col}', f'call {render} {led} 0 0 0', f'call {render} 999 0 0 0']
    out = run(image, *commands, tmp_path=tmp_path)
    # Only the pressed key's LED, and nothing for LEDs that don't exist
    assert [int(line.split()[1]) for line in out if line.startswith('value')] == [0, 1, 0, 0, 0]


@pytest.mark.parametrize('effect, step', [('band_val', 64), ('cycle_spiral', 127), ('raindrops', 255)])
def test_effect_timers_at_top_speed_after_a_long_frame(effect, step, tmp_path):
    # At speed 255, after 600 ms (frames can be up to a second apart), the timers move dt * step / 256 without
    # overflowing on the way
    image = compile_source((QMK_FIRMWARE / f'quantum/superlumi/effects/{effect}.slumi').read_text())
    out = run(image, 'speed 255', 'frame', 'tick 600', 'frame', 'global 0', tmp_path=tmp_path)
    assert int(out[-1].split()[1]) == round(600 * step / 256 % (1280 if effect == 'raindrops' else 256) * ONE)


def test_new_hits(tmp_path):
    # The presses since the script's last frame, also those the RGB matrix took while the script's frame went on
    image = compile_source('type animation\nglobal var seen = 0\nupdate {\n seen = new_hits\n}\nrender {\n color 0\n}\n')
    out = run(image, 'frame', 'global 0', 'key 5 5', 'frame', 'global 0', 'frame', 'global 0', 'key 5 5', 'key 4 4', 'frame', 'global 0', 'key 5 5', 'start', 'key 4 4', 'frame', 'global 0', tmp_path=tmp_path)
    assert [int(line.split()[1]) // ONE for line in out if line.startswith('global')] == [0, 1, 0, 2, 2]


def test_hits(tmp_path):
    # A key press shows up in the hit tracker at the next frame: its LED and position
    layout = harness_layout()
    image = assemble('.global 0\n.update\n var hits\n storeg 0\n ret\n.render\n var led\n call hit_index\n retv\n')
    out = run(image, 'key 5 5', 'frame', 'global 0', f'call {HANDLER["render"]} 0 0 0 0', tmp_path=tmp_path)
    assert out[2:] == ['global 1', 'value 0']
    for name, want in (('hit_x', layout[0]['x']), ('hit_y', layout[0]['y'])):
        assert run(assemble(f'.render\n push8 0\n call {name}\n retv\n'), 'key 5 5', 'frame', f'call {HANDLER["render"]} 0 0 0 0', tmp_path=tmp_path)[2] == f'value {want}'


def test_image_header_layout():
    image = assemble('.global 7\n.locals 3\n.array u8 leds\n.array i32 4 rows\n.render\n push8 0\n retv\n.init\n ret\n')
    data = image.to_bytes()
    assert data[:6] == b'SL' + bytes([bytecode.VERSION, 1, 3, 2])
    assert struct.unpack_from('<H', data, 6)[0] == len(data)
    # update (none), render and init offsets into the code
    assert struct.unpack_from('<3H', data, 8) == (bytecode.NO_HANDLER, 0, 3)
    assert struct.unpack_from('<i', data, bytecode.HEADER_SIZE)[0] == 7
    assert data[18:24] == bytes([0, bytecode.DIM_LEDS, bytecode.DIM_NONE, 1, 4, bytecode.DIM_ROWS])
    assert data[24:-2] == image.code
    assert struct.unpack_from('<H', data, len(data) - 2)[0] == bytecode.crc16(data[:-2])


def test_reject_version_1(tmp_path):
    # A script saved by an older firmware: version 1 had a different header
    data = bytearray(assemble(SETTINGS_PIXEL).to_bytes())
    data[2] = 1
    struct.pack_into('<H', data, len(data) - 2, bytecode.crc16(data[:-2]))
    assert load_result(bytes(data), tmp_path) == ERR['magic']


# The effect library: every core effect has a SuperLumi script that looks like it

from qmk.tests.superlumi_harness import builtin_effects, similar_effect  # noqa: E402

EFFECTS_DIR = QMK_FIRMWARE / 'quantum/superlumi/effects'

# Effects drawn from random numbers: the script can't draw the same keys as the C effect, so these only have to run
RANDOM_EFFECTS = {'STARLIGHT', 'STARLIGHT_SMOOTH', 'STARLIGHT_DUAL_HUE', 'STARLIGHT_DUAL_SAT', 'RAINDROPS', 'JELLYBEAN_RAINDROPS', 'PIXEL_RAIN', 'PIXEL_FLOW', 'PIXEL_FRACTAL', 'DIGITAL_RAIN'}
# The harness's last scenario lowers the brightness; a few C effects shape their pattern from it, where a script leaves
# brightness to the keyboard, so only the full brightness scenarios are compared
FULL_BRIGHTNESS = 5


def effect_image(effect):
    path = EFFECTS_DIR / f'{effect.lower()}.slumi'
    data = compile_source(path.read_text(), str(path)).to_bytes()
    assert len(data) <= bytecode.MAX_IMAGE
    return data


def test_held_keys_uses_matrix_state_without_hits(tmp_path):
    # Hold a chord before the first frame, without generating any hit events.
    keys = [(i, *led['matrix']) for i, led in enumerate(harness_layout()) if 'matrix' in led][:10]
    down = [f'down {row} {col}' for _, row, col in keys]
    up = [f'up {row} {col}' for _, row, col in keys]
    out = run(effect_image('HELD_KEYS'), 'hsv 0 255 255', *down, 'frame init', 'dump', 'now 5000', 'frame', 'dump', *up, 'frame', 'dump', tmp_path=tmp_path)
    expected = ['000000'] * len(harness_layout())
    for i, _, _ in keys:
        expected[i] = 'ff0000'
    assert leds(out[2]) == leds(out[4]) == expected
    assert set(leds(out[6])) == {'000000'}


def test_digital_rain_colours_match_qmks(tmp_path):
    # Its random drops can't be compared frame by frame, but its colours can: QMK's effect writes them without the
    # brightness curve, from each key's level, and so does the script (rgb_raw()). Every level is drawn with the
    # script's own render section, at full brightness and dimmed; the script's levels run to 255 at any brightness,
    # QMK's to the brightness
    from pathlib import Path
    script = Path('quantum/superlumi/effects/digital_rain.slumi').read_text()
    source = 'type animation\nglobal var lv = 0\nkey var level = 0\nupdate {\n level[0] = lv\n lv += 1\n}\n' + script[script.index('render {'):]
    for v, slack in ((255, 1), (127, 2)):
        out = run(compile_source(source), f'hsv 0 255 {v}', *['frame', 'dump'] * 256, tmp_path=tmp_path)
        drawn = [leds(out[2 + 2 * level])[0] for level in range(256)]
        pure_green = v * 3 >> 2
        for b in range(v + 1):
            if b > pure_green:
                boost = pure_green * (b - pure_green) // (v - pure_green)
                want = (boost, v, boost)
            else:
                want = (0, v * b // pure_green, 0)
            colour = drawn[round(b * 255 / v)]
            have = tuple(int(colour[i:i + 2], 16) for i in (0, 2, 4))
            assert all(abs(h - w) <= slack for h, w in zip(have, want)), (v, b, have, want)


def test_effect_library_covers_core_effects():
    scripts = {path.stem.upper() for path in EFFECTS_DIR.glob('*.slumi')}
    assert scripts == set(builtin_effects())


@pytest.mark.parametrize('effect', sorted(set(builtin_effects()) - RANDOM_EFFECTS))
def test_effect_library_looks_like_core_effect(effect, tmp_path):
    scenarios = similar_effect(effect, effect_image(effect), tmp_dir=tmp_path)
    # Room to spare in the instruction budget
    assert max(scenario['ops'] for scenario in scenarios) <= MAX_OPS // 2, effect
    for number, scenario in enumerate(scenarios[:FULL_BRIGHTNESS]):
        # Average channel difference out of 255, and the share of LEDs that are clearly off
        assert scenario['mean'] <= 8, f'{effect} scenario {number}: {scenario}'
        assert scenario['bad'] <= 0.1, f'{effect} scenario {number}: {scenario}'


@pytest.mark.parametrize('effect', sorted(RANDOM_EFFECTS))
def test_random_effects_run(effect, tmp_path):
    scenarios = similar_effect(effect, effect_image(effect), tmp_dir=tmp_path)
    assert any(scenario['lit_got'] > 0 for scenario in scenarios), effect
    assert max(scenario['ops'] for scenario in scenarios) <= MAX_OPS // 2, effect


@pytest.mark.parametrize(
    'effect,source',
    [
        ('CYCLE_LEFT_RIGHT', 'render {\n color hsv(x * 3.6, sat, 100)\n}'),  # no movement
        ('SOLID_COLOR', 'render {\n color hsv(hue + 30, sat, 100)\n}'),
        ('SPLASH', (EFFECTS_DIR / 'solid_splash.slumi').read_text()),
    ],
)
def test_similar_detects_differences(effect, source, tmp_path):
    scenarios = similar_effect(effect, compile_source(source).to_bytes(), tmp_dir=tmp_path)
    assert any(scenario['mean'] > 8 or scenario['bad'] > 0.1 for scenario in scenarios[:FULL_BRIGHTNESS])


# The chomper example

CHOMPER = QMK_FIRMWARE / 'quantum/superlumi/examples/chomper.slumi'
PILLS, RUNNING, ARMED, DIR, WAIT, POS, PREV = range(7)  # globals, in declaration order
CHOMPER_RADIUS = math.sqrt(386)  # in x and y units, 0..100 across the keyboard


class Session(HarnessProcess):
    """Drives a script in the harness one frame at a time."""
    def __init__(self, path, tmp_path):
        image = tmp_path / 'chomper.slb'
        image.write_bytes(compile_source(path.read_text(), str(path)).to_bytes())
        super().__init__(image)
        assert self.read() == 'load 0'
        self.now = 1000
        self.frame()  # the effect is running before any key is pressed

    def frame(self, ms=20):
        self.now += ms
        self.command(f'now {self.now}')
        assert self.send('frame').startswith('frame')

    def press(self, row, col):
        """Holds a key down for one frame, then lets go."""
        self.command(f'down {row} {col}')
        self.frame()
        self.command(f'up {row} {col}')

    def frames_until(self, done, limit=500):
        """Runs frames until done() is true or limit frames have run; returns how many ran."""
        for count in range(1, limit + 1):
            self.frame()
            if done():
                return count
        return limit

    def glob(self, index):
        return int(self.send(f'global {index}').split()[1])


def _key_led(x_wanted):
    """The matrix position, LED index and x (0..100) of the key nearest a given x (0..224) in the middle row."""
    layout = harness_layout()
    keys = [(abs(led['x'] - x_wanted) + abs(led['y'] - 38), index, led) for index, led in enumerate(layout) if 'matrix' in led]
    _, index, led = min(keys)
    return led['matrix'], index, led['x'] * 100 / 224


def test_chomper_eats_pills_ahead_and_keeps_pills_behind(tmp_path):
    (row, col), index, key_x = _key_led(112)
    s = Session(CHOMPER, tmp_path)
    try:
        s.press(row, col)
        assert s.glob(PILLS) == ONE
        colour = s.colors()[index]
        channels = [int(colour[i:i + 2], 16) for i in (0, 2, 4)]
        assert min(channels) >= 0x90 and max(channels) == 0xFF and min(channels) < 0xFF  # white with a tint of colour

        # The pill arms a round five seconds away; a second pill doesn't put it off
        s.frame()
        assert s.glob(ARMED) == 1 and not s.glob(RUNNING)
        for _ in range(100):
            s.frame()
        (row2, col2), _, _ = _key_led(40)
        s.press(row2, col2)
        assert s.glob(PILLS) == 2 * ONE
        frames = s.frames_until(lambda: s.glob(RUNNING), 300)
        assert s.glob(RUNNING) and not s.glob(ARMED)
        assert (frames + 101) * 20 == 5000  # 101 frames since arming, before this wait
        direction = 1 if s.glob(DIR) > 0 else -1
        assert direction == (-1 if _key_led(40)[2] < 50 else 1)  # from the side furthest from the last key pressed

        # The chomper is a round yellow body: in the middle of the keyboard it covers keys in every row
        s.frames_until(lambda: abs(s.glob(POS) / ONE - 50) < 3)
        assert abs(s.glob(POS) / ONE - 50) < 3
        assert len([c for c in s.colors()[:88] if c[0:4] != '0000' and c[4:6] == '00']) >= 20

        # Run until the chomper is past the key: the pill is gone
        s.frames_until(lambda: direction * (s.glob(POS) / ONE - key_x) > CHOMPER_RADIUS + 2)
        assert s.colors()[index] == '000000'
        assert s.glob(PILLS) == (0 if direction * (_key_led(40)[2] - key_x) < 0 else ONE)
        s.frames_until(lambda: not s.glob(PILLS) or not s.glob(RUNNING))  # the second pill, if it's further along
        assert s.glob(PILLS) == 0

        # The same key again, now behind the chomper: it survives the rest of the round
        s.press(row, col)
        s.frames_until(lambda: not s.glob(RUNNING))
        assert not s.glob(RUNNING)
        assert s.glob(PILLS) == ONE

        # The pill left behind arms the next round, five seconds later, which eats it
        s.frame()
        assert s.glob(ARMED) == 1
        frames = s.frames_until(lambda: s.glob(RUNNING), 300)
        assert frames * 20 == 5000
        s.frames_until(lambda: s.glob(PILLS) == 0)
        assert s.glob(PILLS) == 0
    finally:
        s.close()


@pytest.mark.parametrize('path', [CHOMPER, CHOMPER.with_suffix('.lumi')])
def test_chomper_eats_on_its_last_move(path, tmp_path):
    # At top speed with 300 ms frames the chomper moves about 38 a frame, so its last move takes it over the rightmost
    # key and out at once: the pill there is still eaten
    (row, col), index, key_x = _key_led(224)
    s = Session(path, tmp_path)
    try:
        s.command('speed 255')
        s.press(row, col)
        assert s.glob(PILLS) == ONE
        s.frames_until(lambda: s.glob(RUNNING), 300)
        assert s.glob(RUNNING) and s.glob(DIR) > 0
        while s.glob(RUNNING):
            s.frame(300)
        assert s.glob(PREV) / ONE < key_x and s.glob(PILLS) == 0
    finally:
        s.close()


def test_chomper_skips_keys_next_to_a_pill(tmp_path):
    (row, col), index, key_x = _key_led(112)
    (row_next, col_next), index_next, next_x = _key_led(112 + 12)
    (row_far, col_far), index_far, far_x = _key_led(112 + 25)
    assert 4 < next_x - key_x < 7 and far_x - key_x > 10  # the next key along, and the one after it
    s = Session(CHOMPER, tmp_path)
    try:
        s.press(row, col)
        s.press(row_next, col_next)  # next to the pill: stays dark
        assert s.glob(PILLS) == ONE
        assert s.colors()[index_next] == '000000'
        s.press(row_far, col_far)  # a key further on: a pill
        assert s.glob(PILLS) == 2 * ONE
        assert s.colors()[index_far] != '000000'
    finally:
        s.close()


# Uploading: the CLI's protocol client against superlumi.c, built into the harness

from qmk.superlumi import protocol  # noqa: E402
from qmk.superlumi.protocol import Keyboard, NotSuperLumiError, SuperLumiError  # noqa: E402
from qmk.superlumi.protocol import CMD_INFO, CMD_BEGIN, CMD_DATA, CMD_COMMIT, CMD_SAVE, CMD_ERASE, CMD_CONFIRM, CMD_READ, STATUS_NO_SCRIPT, STATUS_PENDING, STATUS_BUSY, STATUS_COOLDOWN  # noqa: E402

RED_SOURCE = 'type animation\nrender {\n color hsv(0, 100, 100)\n}\n'

BLINK_SEEN = 500  # ms the blink shows before the confirm key counts


class HarnessTransport(HarnessProcess):
    """The harness's superlumi.c over a pipe. Unless confirm is False, it plays the user: it lets the keyboard's pause
    after an upload pass, and presses Fn and the confirm key once the tool, having read the upload back, first asks
    how it went."""
    def __init__(self, tmp_path, storage=True, confirm=True, harness=None):
        self.confirm = confirm
        self.awaiting = False  # an upload waits, and the tool hasn't asked about it yet
        self.storage = tmp_path / 'flash.bin'
        super().__init__('-', *([self.storage] if storage else []), harness=harness)
        self.command(f'tick {COOLDOWN + 100}')  # past the pause after the keyboard starts

    def command(self, line):
        super().command(line)
        if line == 'boot':
            super().command(f'tick {COOLDOWN + 100}')  # past the pause after it starts, as most tests want

    def idle(self, seconds):
        """The tool waits between polls: the keyboard's time moves on as much (at least one lighting pass)."""
        self.command(f'tick {max(10, round(seconds * 1000))}')

    def exchange(self, packet, skip=None):
        reply = bytes.fromhex(self.send('hid ' + bytes(packet).hex()).split()[1])
        if self.confirm and packet[1] == CMD_COMMIT and reply[2] == STATUS_COOLDOWN:
            # Right after the last upload: let the keyboard's pause pass before the tool tries again
            self.command('tick 2100')
        if self.confirm and packet[1] == CMD_COMMIT:
            self.awaiting = reply[2] == STATUS_PENDING
        elif self.awaiting and packet[1] == CMD_CONFIRM and reply[2] == STATUS_PENDING:
            self.awaiting = False
            self.confirm_upload()
        return reply

    def event(self, row, col, down):
        """A key press or release as matrix_task() sees it; returns whether it reaches the computer."""
        return self.send(f'event {row} {col} {int(down)}') == 'taken 0'

    def press(self, row, col, hold=0):
        """Presses a key, holds it for hold ms and lets go; returns whether the press and the release reach the
        computer."""
        down = self.event(row, col, True)
        if hold:
            self.command(f'tick {hold}')
        return [down, self.event(row, col, False)]

    def chord(self, keys=(CONFIRM_WITH, CONFIRM_KEY), hold=20, gap=0):
        """Presses keys in order, gap ms apart, holds them for hold ms and lets go in reverse; returns whether each
        press and release reaches the computer."""
        self.command('tick 10')  # a lighting pass, as there always is between scans, sees what happened before
        reached = []
        for i, key in enumerate(keys):
            if i and gap:
                self.command(f'tick {gap}')
            reached.append(self.event(*key, True))
        self.command(f'tick {hold}')
        reached += [self.event(*key, False) for key in reversed(keys)]
        self.command('tick 10')
        return reached

    def confirm_upload(self):
        """Watches the blink for a moment, then presses Fn and the confirm key together."""
        self.command(f'tick {BLINK_SEEN + 100}')
        return self.chord()


@pytest.fixture
def device(tmp_path):
    transport = HarnessTransport(tmp_path)
    yield transport
    transport.close()


def test_upload_info(device):
    info = Keyboard(device).info()
    assert info['leds'] == 121 and info['rows'] == 6 and info['cols'] == 17
    assert info['max_image'] == bytecode.MAX_IMAGE
    assert info['storage'] and not info['loaded'] and not info['active']


def test_upload_commit_save_boot_erase(device):
    keyboard = Keyboard(device)
    data = compile_source(CHOMPER.read_text()).to_bytes()
    assert len(data) > 3 * 26  # needs several data packets

    keyboard.upload(data)
    info = keyboard.info()
    assert info['loaded'] and info['active']
    assert device.send('mode') == 'mode 60 1'  # selected, but not saved

    # After a power cycle without saving, the script and the effect are gone
    device.command('boot')
    assert device.send('loaded') == 'loaded 0'
    assert device.send('mode') == 'mode 1 1'

    keyboard.upload(data)
    keyboard.save()
    assert device.send('mode') == 'mode 60 60'
    device.command('boot')
    assert device.send('loaded') == 'loaded 1'
    assert device.send('mode') == 'mode 60 60'

    keyboard.erase()
    assert device.send('loaded') == 'loaded 0'
    assert device.send('mode') == 'mode 1 1'
    device.command('boot')
    assert device.send('loaded') == 'loaded 0'


def test_no_script_shows_the_colour_setting(device):
    # Without a script (none saved, or one for another firmware), the effect shows the colour setting, not darkness
    device.command('hsv 85 255 255')
    assert device.send('frame').startswith('frame')
    assert set(device.colors()[:88]) == {'00ff00'}


def test_erase_goes_back_to_the_saved_effect(device):
    keyboard = Keyboard(device)
    data = compile_source(RED_SOURCE).to_bytes()
    # Uploaded but not saved: erasing goes back to the effect that is saved
    device.command('effect 7 1')
    keyboard.upload(data)
    assert device.send('mode') == 'mode 60 7'
    keyboard.erase()
    assert device.send('mode') == 'mode 7 7'
    # Saved, while another effect runs: erasing makes the default effect the saved one, so the next start isn't the
    # script effect without a script
    keyboard.upload(data)
    keyboard.save()
    device.command('effect 9 0')
    keyboard.erase()
    assert device.send('mode') == 'mode 1 1'


def test_lights_off_refuses_changes(device):
    # QMK can't change the effect while the lighting is off, so the script can't be selected or saved
    keyboard = Keyboard(device)
    keyboard.upload(compile_source(RED_SOURCE).to_bytes())
    device.command('lights 0')
    with pytest.raises(SuperLumiError, match='lighting is off'):
        keyboard.upload(compile_source(CHOMPER.read_text()).to_bytes())
    with pytest.raises(SuperLumiError, match='lighting is off'):
        keyboard.save()
    device.command('lights 1')
    assert device.send('frame').startswith('frame')
    assert set(device.colors()[:88]) == {'ff0000'}  # still the first script


def test_erase_with_lights_off_changes_nothing(device):
    # QMK can't change the saved effect while the lighting is off, so erasing would leave the script effect saved
    # without a script
    keyboard = Keyboard(device)
    keyboard.upload(compile_source(RED_SOURCE).to_bytes())
    keyboard.save()
    device.command('lights 0')
    with pytest.raises(SuperLumiError, match='lighting is off'):
        keyboard.erase()
    assert device.send('loaded') == 'loaded 1'
    device.command('boot')
    assert device.send('loaded') == 'loaded 1'
    assert device.send('mode') == 'mode 60 60'


def test_erase_without_storage_stops_the_script(tmp_path):
    device = HarnessTransport(tmp_path, storage=False)
    try:
        keyboard = Keyboard(device)
        # Back to the saved effect, as with storage
        device.command('effect 7 1')
        keyboard.upload(compile_source(RED_SOURCE).to_bytes())
        assert device.send('mode') == 'mode 60 7'
        with pytest.raises(SuperLumiError, match='cannot save'):
            keyboard.erase()
        assert device.send('loaded') == 'loaded 0'
        assert device.send('mode') == 'mode 7 7'
    finally:
        device.close()


def test_boot_forgets_an_unfinished_upload(device):
    keyboard = Keyboard(device)
    keyboard.send_image(compile_source(RED_SOURCE).to_bytes())
    device.command('boot')
    with pytest.raises(SuperLumiError, match='no script'):
        keyboard.command(CMD_COMMIT)


def test_no_upload_right_after_the_keyboard_starts(unconfirmed):
    # An uploader whose upload a restart ended finds out on its next poll, or when that times out: until then, no other
    # upload can be blinking in its place
    device = unconfirmed
    keyboard = Keyboard(device)
    keyboard.send_image(compile_source(RED_SOURCE).to_bytes())
    HarnessProcess.command(device, 'boot')  # without stepping past the pause
    keyboard.send_image(compile_source(RED_SOURCE).to_bytes())
    device.command(f'tick {COOLDOWN - 100}')
    with pytest.raises(SuperLumiError, match='just started') as e:
        keyboard.command(CMD_COMMIT)
    assert e.value.status == STATUS_COOLDOWN
    device.command('tick 200')
    assert keyboard.commit(poll=0)


def test_upload_rejected_keeps_running_script(device):
    keyboard = Keyboard(device)
    keyboard.upload(compile_source(RED_SOURCE).to_bytes())
    bad = bytearray(compile_source(CHOMPER.read_text()).to_bytes())
    bad[30] ^= 0xFF
    with pytest.raises(SuperLumiError, match='crc'):
        keyboard.upload(bytes(bad))
    assert keyboard.info()['loaded']
    assert device.send('frame').startswith('frame')
    assert set(device.colors()[:88]) == {'ff0000'}


def test_upload_protocol_errors(device):
    keyboard = Keyboard(device)
    with pytest.raises(SuperLumiError, match='bad length'):
        keyboard.command(CMD_BEGIN, struct.pack('<H', bytecode.MAX_IMAGE + 1))
    keyboard.command(CMD_BEGIN, struct.pack('<H', 10))
    with pytest.raises(SuperLumiError, match='bad offset'):
        keyboard.command(CMD_DATA, struct.pack('<HB', 8, 4) + b'abcd')
    with pytest.raises(SuperLumiError, match='unknown command'):
        keyboard.command(0x42)
    with pytest.raises(SuperLumiError, match='no script'):
        keyboard.save()


def test_upload_arrays_too_large(device):
    # Three numbers per matrix position (6 x 17 x 4 bytes each) fit the 1024 byte arena on their own, not together
    source = 'type animation\n' + ''.join(f'global var g{n}[rows][cols] = 0\n' for n in range(3)) + 'update {\n' + ''.join(f' g{n}[1][2] = 3\n' for n in range(3)) + '}\nrender {\n color 0\n}\n'
    with pytest.raises(SuperLumiError, match="arrays don't fit"):
        Keyboard(device).upload(compile_source(source).to_bytes())


def test_upload_reports_other_protocol_versions(monkeypatch):
    # A keyboard with SuperLumi speaking another protocol version says so, rather than not being found
    from qmk.cli.superlumi import upload

    class OtherVersion:
        def __init__(self, path):
            pass

        def exchange(self, packet, skip=None):
            return bytes([packet[0], packet[1], 0, 8]).ljust(32, b'\0')

        def close(self):
            pass

    monkeypatch.setattr(upload, 'find_devices', lambda vid, pid: [{'path': b'x', 'vendor_id': 1, 'product_id': 2}])
    monkeypatch.setattr(upload, 'HidTransport', OtherVersion)
    with pytest.raises(SuperLumiError, match='protocol 8'):
        upload._open_keyboard(None)


class FakeHidDevice:
    """Stands in for hid.Device: replies queued per write, a reply already waiting, or a failure."""
    def __init__(self, replies=(), waiting=(), fail=None):
        self.replies = list(replies)  # lists of reports to return after each write
        self.pending = list(waiting)
        self.fail = fail

    def write(self, data):
        if self.fail:
            raise self.fail
        self.pending += self.replies.pop(0) if self.replies else []

    def read(self, size, timeout):
        return self.pending.pop(0) if self.pending else b''

    def close(self):
        pass


def fake_transport(monkeypatch, device):
    import types
    from qmk.superlumi.protocol import HidTransport
    monkeypatch.setitem(sys.modules, 'hid', types.SimpleNamespace(Device=lambda path: device))
    return HidTransport(b'fake', timeout=50)


def reply(command, status=0, rest=b''):
    return bytes([0xF5, command, status]) + rest.ljust(29, b'\0')


def test_upload_skips_replies_to_other_requests(monkeypatch):
    # A late reply to an earlier request, and replies to another program (VIA here), aren't taken for this one's
    stale = reply(2)
    via = bytes([0x01, 0x00, 0x0C]).ljust(32, b'\0')
    device = FakeHidDevice(replies=[[reply(0, rest=bytes([1]))], [stale, via, reply(4)]], waiting=[via])
    keyboard = Keyboard(fake_transport(monkeypatch, device))
    keyboard.command(CMD_INFO)
    assert keyboard.command(CMD_SAVE)[1] == 4


@pytest.mark.parametrize('error, says', [('device disconnected', ': device disconnected$'), ('Success', '$'), ('', '$')])
def test_upload_reports_a_lost_keyboard(monkeypatch, error, says):
    # hidapi often reports an unplugged keyboard with the text for no error ("Success"), which isn't worth repeating
    keyboard = Keyboard(fake_transport(monkeypatch, FakeHidDevice(fail=OSError(error))))
    with pytest.raises(SuperLumiError, match=r'^lost the connection to the keyboard \(unplugged, or switched to another connection\)' + says):
        keyboard.info()


def test_upload_reports_unopenable_interfaces(monkeypatch):
    from qmk.cli.superlumi import upload

    def refuse(path):
        raise OSError('permission denied')

    monkeypatch.setattr(upload, 'find_devices', lambda vid, pid: [{'path': b'x', 'vendor_id': 1, 'product_id': 2}])
    monkeypatch.setattr(upload, 'HidTransport', refuse)
    with pytest.raises(SuperLumiError, match='permission denied.*udev'):
        upload._open_keyboard(None)


def test_upload_accepts_a_byte_order_mark(tmp_path):
    from qmk.cli.superlumi import upload
    path = tmp_path / 'red.slumi'
    path.write_bytes(b'\xef\xbb\xbf' + RED_SOURCE.encode())
    assert upload._load_image(path, 100) == compile_source(RED_SOURCE).to_bytes()


def test_upload_skips_other_programs_before_identifying(monkeypatch):
    # A VIA reply to another program arriving first doesn't make the keyboard look like it has no SuperLumi
    via = bytes([0x01, 0x00, 0x0C]).ljust(32, b'\0')
    info = reply(0, rest=bytes([7, 0, 8, 0, 4, 121, 6, 17, 0, 0, 1, 0, 3, 1]))
    keyboard = Keyboard(fake_transport(monkeypatch, FakeHidDevice(replies=[[via, info]])))
    assert keyboard.info()['leds'] == 121


def test_upload_takes_via_unhandled_as_no_superlumi(monkeypatch):
    # VIA without SuperLumi sends the request back with 0xFF first
    unhandled = bytes([0xFF, 0x00, 0x00]).ljust(32, b'\0')
    keyboard = Keyboard(fake_transport(monkeypatch, FakeHidDevice(replies=[[unhandled]])))
    with pytest.raises(NotSuperLumiError):
        keyboard.info()


def test_upload_times_out_without_a_reply(monkeypatch):
    keyboard = Keyboard(fake_transport(monkeypatch, FakeHidDevice()))
    with pytest.raises(NotSuperLumiError, match='no reply'):
        keyboard.info()


def test_upload_rejects_a_short_reply(monkeypatch):
    keyboard = Keyboard(fake_transport(monkeypatch, FakeHidDevice(replies=[[bytes([0xF5, 0, 0, 7, 0, 8])]])))
    with pytest.raises(SuperLumiError, match='short reply'):
        keyboard.info()


def test_upload_takes_an_echo_for_no_superlumi(monkeypatch):
    # A keymap that sends raw HID packets back as they are isn't taken for SuperLumi with protocol 0
    keyboard = Keyboard(fake_transport(monkeypatch, FakeHidDevice(replies=[[bytes([0xF5, 0, 0]).ljust(32, b'\0')]])))
    with pytest.raises(NotSuperLumiError):
        keyboard.info()


def test_upload_skips_via_unhandled_after_identifying(monkeypatch):
    # Once the keyboard is known to have SuperLumi, a VIA echo answers another program
    info = reply(0, rest=bytes([7, 0, 8, 0, 4, 121, 6, 17, 0, 0, 1, 0, 3, 1]))
    unhandled = bytes([0xFF, 0x04, 0x00]).ljust(32, b'\0')
    keyboard = Keyboard(fake_transport(monkeypatch, FakeHidDevice(replies=[[info], [unhandled, reply(4)]])))
    keyboard.info()
    assert keyboard.command(CMD_SAVE)[1] == 4


@pytest.mark.parametrize(
    'args, message', [
        ({}, 'Give a script to upload'),
        ({
            'filename': 'red.slumi',
            'erase': True
        }, "don't take a script"),
        ({
            'filename': 'red.slumi',
            'info': True
        }, "don't take a script"),
        ({
            'erase': True,
            'info': True
        }, 'not both'),
        ({
            'filename': 'red.slumi'
        }, None),
        ({
            'erase': True
        }, None),
        ({
            'erase': True,
            'save': True
        }, '--save saves an uploaded script'),
        ({
            'info': True,
            'save': True
        }, '--save saves an uploaded script'),
        ({
            'info': True,
            'coord_range': 224
        }, '--range only applies'),
        ({
            'filename': 'red.slumi',
            'save': True,
            'coord_range': 224
        }, None),
    ]
)
def test_upload_arguments(args, message):
    import types
    from qmk.cli.superlumi import upload
    defaults = {'filename': None, 'erase': False, 'info': False, 'save': False, 'coord_range': None}
    problem = upload._bad_arguments(types.SimpleNamespace(**dict(defaults, **args)))
    assert (problem is None) if message is None else (message in problem)


def test_upload_range_does_not_apply_to_compiled_scripts(tmp_path):
    from qmk.cli.superlumi import upload
    compiled = tmp_path / 'red.slb'
    compiled.write_bytes(compile_source(RED_SOURCE).to_bytes())
    assert upload._load_image(compiled, None) == compiled.read_bytes()
    # Cut short (with its length field), or with a byte changed
    whole = compiled.read_bytes()
    short = bytearray(whole[:-6])
    short[6:8] = struct.pack('<H', len(whole))
    for damaged in (bytes(short), whole[:-1] + bytes([whole[-1] ^ 1]), whole[:10]):
        bad = tmp_path / 'bad.slb'
        bad.write_bytes(damaged)
        with pytest.raises(ValueError, match='damaged or incomplete'):
            upload._load_image(bad, None)
    with pytest.raises(ValueError, match='already compiled'):
        upload._load_image(compiled, 224)
    source = tmp_path / 'red.slumi'
    source.write_text(RED_SOURCE)
    assert upload._load_image(source, None) == upload._load_image(source, 100)


def test_erase_messages(monkeypatch):
    from qmk.cli.superlumi import upload

    class Fake:
        def __init__(self, status):
            self.status = status

        def erase(self):
            if self.status:
                raise SuperLumiError('x', self.status)

    logged = []
    monkeypatch.setattr(upload.cli.log, 'info', lambda message, *args: logged.append(message % args))
    upload._erase(Fake(None), 'kb')
    upload._erase(Fake(0x84), 'kb')
    assert logged == ['Stopped the running script and deleted the saved one on kb.', 'Stopped the running script on kb; it cannot save scripts, so there was none to delete.']
    with pytest.raises(SuperLumiError):
        upload._erase(Fake(0x86), 'kb')


BLUE_SOURCE = 'type animation\nrender {\n color hsv(240, 100, 100)\n}\n'


def confirm_led():
    layout = harness_layout()
    return next(index for index, led in enumerate(layout) if led.get('matrix') == list(CONFIRM_KEY))


def before(keyboard, command, action, once=False):
    """Has another program do action just before keyboard sends command (only the first time, if once)."""
    real = keyboard.command

    def meddle(cmd, payload=b''):
        if cmd == command:
            action()
            if once:
                keyboard.command = real
        return real(cmd, payload)

    keyboard.command = meddle


def waiting_upload(keyboard, source=RED_SOURCE):
    """Leaves an upload waiting for confirmation, after one lighting pass has put the blink on the LEDs (keys pressed
    before that go to the computer as usual); returns its token."""
    keyboard.send_image(compile_source(source).to_bytes())
    number = keyboard.commit(poll=0)
    assert number
    keyboard.transport.command('tick 10')
    return number


COOLDOWN = 2000  # ms, SUPERLUMI_CONFIRM_COOLDOWN
CONFIRM_TIMEOUT = 30000  # ms, SUPERLUMI_CONFIRM_TIMEOUT


@pytest.fixture
def unconfirmed(tmp_path):
    device = HarnessTransport(tmp_path, confirm=False)
    yield device
    device.close()


OTHER_KEY = (CONFIRM_KEY[0] + 1, CONFIRM_KEY[1])


def forge_crc(source, crc):
    """Compiles a script whose image ends in the given two CRC bytes, by choosing 16 bits of a global's starting
    value (CRC-16 is linear, so any CRC can be had)."""
    from qmk.superlumi.bytecode import crc16
    base = 'type animation\nglobal var g = {}\nrender {{\n color hsv(240, 100, 100)\n g = g + 1\n}}\n'
    image = bytearray(compile_source(base.format(0)).to_bytes())
    position = image.index(bytes(4), 14)  # g's starting value
    want = int.from_bytes(crc, 'little')

    def crc_with(value):
        image[position:position + 2] = value.to_bytes(2, 'little')
        return crc16(bytes(image[:-2]))

    zero = crc_with(0)
    columns = [crc_with(1 << bit) ^ zero for bit in range(16)]
    # Solve columns . x = want ^ zero over GF(2)
    rows = [(columns[bit], 1 << bit) for bit in range(16)]
    target, value = want ^ zero, 0
    for bit in reversed(range(16)):
        pivot = next((r for r in rows if r[0] >> bit & 1), None)
        if pivot is None:
            continue
        rows.remove(pivot)
        rows = [(r[0] ^ pivot[0], r[1] ^ pivot[1]) if r[0] >> bit & 1 else r for r in rows]
        if target >> bit & 1:
            target ^= pivot[0]
            value ^= pivot[1]
    assert target == 0 and crc_with(value) == want
    image[-2:] = crc
    return bytes(image)


def test_forged_crc_compiles():
    real = compile_source(RED_SOURCE).to_bytes()
    forged = forge_crc(RED_SOURCE, real[-2:])
    assert forged != real and forged[-2:] == real[-2:]


def test_upload_waits_for_the_confirm_key(unconfirmed):
    device = unconfirmed
    keyboard = Keyboard(device)
    keyboard.upload(compile_source(RED_SOURCE).to_bytes(), waiting=device.confirm_upload)
    assert device.send('mode') == 'mode 60 1'
    # The next upload waits: the running script stays, and the confirm key blinks over everything
    device.command(f'tick {COOLDOWN + 100}')
    keyboard.send_image(compile_source(BLUE_SOURCE).to_bytes())
    with pytest.raises(SuperLumiError, match='waiting for the confirm key') as e:
        keyboard.command(CMD_COMMIT)
    assert e.value.status == STATUS_PENDING
    number = 0  # the token of a COMMIT sent with nothing after it
    blink = []
    for _ in range(2):
        device.command('tick 100')
        colors = device.colors()
        blink.append((colors[confirm_led()], colors[led_at(CONFIRM_WITH)]))
    assert sorted(blink) == [('000000', '000000'), ('c8c8c8', 'c8c8c8')]  # Fn blinks with it
    assert keyboard.pending(number)
    # Fn and the confirm key run the script; neither their presses nor their releases reach the computer
    assert device.confirm_upload() == [False] * 4
    assert not keyboard.pending(number)
    device.send('frame')
    assert device.colors()[first_key()[0]] == '0000ff'
    # Afterwards, keys work as usual
    assert device.press(*CONFIRM_KEY) == [True, True]


def test_confirm_needs_fn_and_the_confirm_key(unconfirmed):
    # The confirm key alone (it has an everyday use), or Fn alone, doesn't confirm, and neither cancels; both
    # together do, in either order, also when lighting passes see one down before the other
    device = unconfirmed
    keyboard = Keyboard(device)
    for order in ((CONFIRM_WITH, CONFIRM_KEY), (CONFIRM_KEY, CONFIRM_WITH)):
        for gap in (0, 10, 30):
            number = waiting_upload(keyboard)
            device.command(f'tick {BLINK_SEEN + 100}')
            for key in order:
                assert device.chord([key]) == [False, False]
                assert keyboard.pending(number)
            assert device.send('loaded') == 'loaded 0'
            assert device.chord(order, gap=gap) == [False] * 4, (order, gap)
            assert not keyboard.pending(number), (order, gap)
            keyboard.erase()
            device.command(f'tick {COOLDOWN + 100}')


def test_confirm_key_counts_only_once_the_blink_shows(unconfirmed):
    # Pressed before the blink has shown for a moment, Fn and the confirm key do nothing, however long they stay
    # down; pressed again afterwards, they confirm
    device = unconfirmed
    keyboard = Keyboard(device)
    number = waiting_upload(keyboard)
    device.command(f'tick {BLINK_SEEN - 200}')
    assert device.chord(hold=1000) == [False] * 4
    assert keyboard.pending(number)
    assert device.chord() == [False] * 4
    assert not keyboard.pending(number)


def test_blink_counts_only_once_it_reaches_the_leds(unconfirmed):
    # Frames that draw the blink but never reach the LEDs (another program keeps changing the effect between
    # rendering and flushing) don't count as the blink showing, however long that goes on
    device = unconfirmed
    keyboard = Keyboard(device)
    number = waiting_upload(keyboard)
    device.command(f'unflushed {BLINK_SEEN + 500}')
    assert device.chord() == [False] * 4
    assert keyboard.pending(number)
    device.command(f'tick {BLINK_SEEN + 100}')
    assert device.chord() == [False] * 4
    assert not keyboard.pending(number)


def test_keys_before_the_blink_shows_go_to_the_computer(unconfirmed):
    # Until a frame with the blink reaches the LEDs nothing tells the user an upload waits: a press then reaches the
    # computer and doesn't cancel. Drawn but not yet flushed doesn't count either
    device = unconfirmed
    keyboard = Keyboard(device)
    keyboard.send_image(compile_source(RED_SOURCE).to_bytes())
    number = keyboard.commit(poll=0)
    assert device.press(*OTHER_KEY) == [True, True]
    device.command('unflushed 10')
    assert device.press(*OTHER_KEY) == [True, True]
    assert keyboard.pending(number)
    device.command('flushed')
    assert device.press(*OTHER_KEY) == [False, False]
    with pytest.raises(SuperLumiError, match='cancelled'):
        keyboard.pending(number)


def test_blink_starts_lit(unconfirmed):
    # The first frame lights the keys, so they visibly change straight away, also over an effect that has them dark;
    # keys are only taken once a lit frame has reached the LEDs
    device = unconfirmed
    keyboard = Keyboard(device)
    keyboard.send_image(compile_source(RED_SOURCE).to_bytes())
    number = keyboard.commit(poll=0)
    device.command('tick 10')
    assert [device.colors()[led] for led in (confirm_led(), led_at(CONFIRM_WITH))] == ['c8c8c8'] * 2
    assert device.press(*OTHER_KEY) == [False, False]
    with pytest.raises(SuperLumiError, match='cancelled'):
        keyboard.pending(number)


def test_release_held_back_after_the_key_is_up_is_still_taken(unconfirmed):
    # QMK can hold a release back (ghost filtering) after the matrix shows the key up: when it comes, it still doesn't
    # reach the computer, as its press didn't. A new press of the key is a press like any other
    device = unconfirmed
    keyboard = Keyboard(device)
    waiting_upload(keyboard)
    assert device.event(*OTHER_KEY, True) is False
    device.command('up {} {}'.format(*OTHER_KEY))
    device.command('tick 20')
    assert device.event(*OTHER_KEY, False) is False
    device.command(f'tick {COOLDOWN + 100}')
    assert device.press(*OTHER_KEY) == [True, True]


def test_uploader_asks_for_the_keys_once_they_count(unconfirmed):
    # The keyboard says when the blink has shown long enough; the uploader only asks then, and a chord right away counts
    device = unconfirmed
    keyboard = Keyboard(device)
    asked = []
    keyboard.upload(compile_source(RED_SOURCE).to_bytes(), waiting=lambda: asked.append(device.chord(hold=20)), poll=0.05)
    assert asked == [[False] * 4]
    assert device.send('loaded') == 'loaded 1'


def test_pending_says_when_the_keys_count(unconfirmed):
    device = unconfirmed
    keyboard = Keyboard(device)
    number = waiting_upload(keyboard)
    assert keyboard.pending(number) and not keyboard.keys_count
    device.command(f'tick {BLINK_SEEN - 100}')
    assert keyboard.pending(number) and not keyboard.keys_count
    device.command('tick 200')
    assert keyboard.pending(number) and keyboard.keys_count
    device.command('dark')
    with pytest.raises(SuperLumiError, match='cancelled'):
        keyboard.pending(number)
    assert not keyboard.keys_count


@pytest.mark.parametrize('how', ['dark', 'lights'])
def test_cancel_by_another_program_keeps_the_place(unconfirmed, how):
    # Another program cancels the user's upload as the user is asked to confirm (the lighting off and on over VIA, say):
    # its own upload can't be blinking in its place until the user's upload would have timed out
    device = unconfirmed
    keyboard = Keyboard(device)
    number = waiting_upload(keyboard)
    device.command(f'tick {BLINK_SEEN + 100}')
    if how == 'dark':
        device.command('dark')
    else:
        device.command('lights 0')
        device.command('tick 20')
        device.command('lights 1')
    with pytest.raises(SuperLumiError, match='cancelled'):
        keyboard.pending(number)
    theirs = Keyboard(device)
    theirs.send_image(compile_source(BLUE_SOURCE).to_bytes())
    device.command(f'tick {CONFIRM_TIMEOUT - BLINK_SEEN - 400}')
    with pytest.raises(SuperLumiError, match='finishing the last upload'):
        theirs.command(CMD_COMMIT)
    assert device.chord() == [True] * 4  # nothing blinks; the keys are typing again
    device.command('tick 500')
    assert theirs.commit(poll=0)


def test_uploader_does_not_ask_if_cancelled_while_the_blink_shows(unconfirmed, monkeypatch):
    # Another program cancels while the uploader waits for the blink to count: it doesn't ask the user to press
    device = unconfirmed
    keyboard = Keyboard(device)

    monkeypatch.setattr(device, 'idle', lambda seconds: device.command('dark'))  # while it waits for the keys to count
    asked = []
    with pytest.raises(SuperLumiError, match='cancelled'):
        keyboard.upload(compile_source(RED_SOURCE).to_bytes(), waiting=lambda: asked.append(1), poll=0.01)
    assert asked == []


def test_key_held_from_before_blocks_confirming(unconfirmed):
    # A key already down when the upload started (so no press while it waited) doesn't cancel, but Fn and the
    # confirm key only confirm once nothing else is held
    device = unconfirmed
    keyboard = Keyboard(device)
    device.command('down {} {}'.format(*OTHER_KEY))
    number = waiting_upload(keyboard)
    device.command(f'tick {BLINK_SEEN + 100}')
    device.chord()
    assert keyboard.pending(number)
    device.command('up {} {}'.format(*OTHER_KEY))
    device.chord()
    assert not keyboard.pending(number)


@pytest.mark.parametrize('why', ['dark', 'lights'])
def test_lighting_not_showing_the_blink_cancels(unconfirmed, why):
    # Timed out, asleep (nothing drawn) or turned off: nobody can see what they'd confirm
    device = unconfirmed
    keyboard = Keyboard(device)
    number = waiting_upload(keyboard)
    device.command(f'tick {BLINK_SEEN + 100}')
    device.command('dark' if why == 'dark' else 'lights 0')
    device.command('tick 20')
    with pytest.raises(SuperLumiError, match='cancelled'):
        keyboard.pending(number)
    device.command('lights 1')
    assert device.chord() == [True] * 4
    assert device.send('loaded') == 'loaded 0'


def test_another_key_cancels_an_upload(unconfirmed):
    device = unconfirmed
    keyboard = Keyboard(device)
    # A key held from before: its release still reaches the computer
    device.event(*OTHER_KEY, True)
    released = []
    with pytest.raises(SuperLumiError, match='cancelled on the keyboard'):
        keyboard.upload(compile_source(RED_SOURCE).to_bytes(), waiting=lambda: (device.command('tick 10'), released.append(device.event(*OTHER_KEY, False)), device.press(3, 4)))
    assert released == [True]
    assert device.send('loaded') == 'loaded 0'
    assert device.send('mode') == 'mode 1 1'
    # The cancelling press and its release are taken
    device.command(f'tick {COOLDOWN + 100}')
    waiting_upload(keyboard)
    assert device.press(3, 4) == [False, False]


def test_upload_confirmation_times_out(unconfirmed):
    device = unconfirmed
    keyboard = Keyboard(device)
    with pytest.raises(SuperLumiError, match='cancelled'):
        keyboard.upload(compile_source(RED_SOURCE).to_bytes(), waiting=lambda: device.command(f'tick {CONFIRM_TIMEOUT + 1}'), poll=0)
    assert device.send('loaded') == 'loaded 0'
    # Keys aren't taken any more
    assert device.press(*CONFIRM_KEY) == [True, True]


def test_held_keys_do_not_carry_into_the_next_upload(unconfirmed):
    # Still holding the confirm key as one upload times out: for the next one it isn't a fresh press, so completing
    # the chord with Fn doesn't confirm; let go and pressed again, it does. A stale blink doesn't count either
    device = unconfirmed
    keyboard = Keyboard(device)
    number = waiting_upload(keyboard)
    device.command('tick 29300')
    device.event(*CONFIRM_KEY, True)
    device.command('tick 800')
    with pytest.raises(SuperLumiError, match='cancelled'):
        keyboard.pending(number)
    device.event(*CONFIRM_KEY, False)
    device.command(f'tick {COOLDOWN + 100}')
    number = waiting_upload(keyboard, BLUE_SOURCE)
    device.chord()  # at once: before the blink has shown
    assert keyboard.pending(number)
    device.event(*CONFIRM_KEY, True)
    device.command(f'tick {BLINK_SEEN + 100}')
    device.chord([CONFIRM_WITH])
    assert keyboard.pending(number)
    device.event(*CONFIRM_KEY, False)
    device.chord()
    assert not keyboard.pending(number)


def test_no_other_upload_while_one_waits(unconfirmed):
    # Another program can't put its script in the place of the one the user is asked about
    device = unconfirmed
    keyboard = Keyboard(device)
    waiting_upload(keyboard)
    data = compile_source(BLUE_SOURCE).to_bytes()
    for command, payload in ((CMD_BEGIN, struct.pack('<H', len(data))), (CMD_DATA, struct.pack('<HB', 0, 4) + data[:4]), (CMD_COMMIT, b'')):
        with pytest.raises(SuperLumiError, match='another upload') as e:
            keyboard.command(command, payload)
        assert e.value.status == STATUS_BUSY
    device.confirm_upload()
    device.send('frame')
    assert device.colors()[first_key()[0]] == 'ff0000'


def test_upload_swapped_before_commit_is_caught(unconfirmed):
    # Another program swaps in its own image, with the same CRC, between the uploader's DATA and COMMIT: the uploader
    # reads back what the keyboard waits with, and tells the user not to hold the key
    device = unconfirmed
    keyboard = Keyboard(device)
    mine = compile_source(RED_SOURCE).to_bytes()
    theirs = forge_crc(BLUE_SOURCE, mine[-2:])
    before(keyboard, CMD_COMMIT, lambda: Keyboard(device).send_image(theirs))
    held = []
    with pytest.raises(SuperLumiError, match='another program changed the upload'):
        keyboard.upload(mine, waiting=lambda: held.append(device.confirm_upload()))
    assert held == []


def test_no_upload_right_after_one_ended(unconfirmed):
    # The user's keys just started their script: another program's upload can't follow straight away. The pause runs
    # from the end of the upload, however long the keys stay held (when they're let go would show over raw HID), and
    # the keys still held can't confirm the next upload. The uploader sees its own upload went through
    device = unconfirmed
    keyboard = Keyboard(device)
    other = Keyboard(device)
    keyboard.send_image(compile_source(RED_SOURCE).to_bytes())
    number = keyboard.commit(poll=0)
    device.command(f'tick {BLINK_SEEN + 100}')
    device.event(*CONFIRM_WITH, True)
    device.event(*CONFIRM_KEY, True)
    device.command('tick 20')
    assert not keyboard.pending(number)
    other.send_image(compile_source(BLUE_SOURCE).to_bytes())
    device.command(f'tick {COOLDOWN - 500}')
    with pytest.raises(SuperLumiError, match='finishing the last upload') as e:
        other.command(CMD_COMMIT)
    assert e.value.status == STATUS_COOLDOWN
    device.command('tick 600')
    theirs = other.commit(poll=0)
    assert theirs
    # Asked about the earlier upload, the keyboard doesn't answer for the new one
    with pytest.raises(SuperLumiError, match='moved on to another upload'):
        keyboard.pending(number)
    device.command(f'tick {BLINK_SEEN + 100}')
    assert other.pending(theirs)
    device.event(*CONFIRM_KEY, False)
    device.event(*CONFIRM_WITH, False)


def test_cancelling_is_rate_limited(unconfirmed):
    # A program that keeps re-uploading eats at most one key per cooldown
    device = unconfirmed
    keyboard = Keyboard(device)
    waiting_upload(keyboard)
    device.press(3, 4)
    keyboard.send_image(compile_source(RED_SOURCE).to_bytes())
    with pytest.raises(SuperLumiError, match='finishing the last upload'):
        keyboard.command(CMD_COMMIT)
    assert device.press(3, 5) == [True, True]


def test_read_returns_the_upload(unconfirmed):
    device = unconfirmed
    keyboard = Keyboard(device)
    data = compile_source(RED_SOURCE).to_bytes()
    keyboard.send_image(data)
    assert keyboard.read(len(data)) == data
    with pytest.raises(SuperLumiError, match='bad offset'):
        keyboard.command(CMD_READ, struct.pack('<HB', len(data) - 2, 4))


def test_rejected_upload_does_not_wait(unconfirmed):
    device = unconfirmed
    keyboard = Keyboard(device)
    data = bytearray(compile_source(RED_SOURCE).to_bytes())
    data[-1] ^= 0xFF  # CRC
    with pytest.raises(SuperLumiError, match='crc') as e:
        keyboard.upload(bytes(data))
    assert e.value.status != STATUS_PENDING
    assert device.press(*CONFIRM_KEY) == [True, True]
    # Nothing waited, so the next upload needn't wait out a pause
    keyboard.send_image(compile_source(RED_SOURCE).to_bytes())
    with pytest.raises(SuperLumiError) as e:
        keyboard.command(CMD_COMMIT)
    assert e.value.status == STATUS_PENDING


def test_failed_erase_changes_nothing(device):
    # If the flash can't be erased, the saved script would come back at the next boot, so the running one stays too
    keyboard = Keyboard(device)
    keyboard.upload(compile_source(RED_SOURCE).to_bytes())
    keyboard.save()
    device.command('broken 1')
    with pytest.raises(SuperLumiError) as e:
        keyboard.erase()
    assert e.value.status == 0x85
    assert device.send('loaded') == 'loaded 1'
    assert device.send('mode') == 'mode 60 60'
    device.command('broken 0')
    keyboard.erase()
    assert device.send('loaded') == 'loaded 0'


@pytest.mark.parametrize('command', [CMD_SAVE, CMD_ERASE])
def test_save_and_erase_wait_for_the_upload(unconfirmed, command):
    # Neither changes what the user is asked about, nor ends it
    device = unconfirmed
    keyboard = Keyboard(device)
    number = waiting_upload(keyboard)
    with pytest.raises(SuperLumiError, match='another upload') as e:
        keyboard.command(command)
    assert e.value.status == STATUS_BUSY
    assert keyboard.pending(number)
    assert device.confirm_upload() == [False] * 4
    assert device.send('loaded') == 'loaded 1'


HITS_SOURCE = 'type animation\nglobal var seen = -1\nglobal var last = -1\nglobal var age = -1\nglobal var at = -1\nupdate {\n seen = hits\n last = hit_key(0)\n age = hit_age(0)\n at = hit_x(0) + hit_y(0)\n}\nrender {\n color 0\n}\n'


def test_answering_keys_are_no_hits_for_the_lighting(unconfirmed):
    # The press answering an upload isn't typing: neither the script it starts nor the one it leaves running sees it
    device = unconfirmed

    def hits():
        device.send('frame')
        return device.send('global 0')

    keyboard = Keyboard(device)
    keyboard.upload(compile_source(HITS_SOURCE).to_bytes(), waiting=device.confirm_upload)
    assert hits() == 'global 0'
    device.command(f'tick {COOLDOWN + 100}')
    with pytest.raises(SuperLumiError, match='cancelled'):
        keyboard.upload(compile_source(RED_SOURCE).to_bytes(), waiting=lambda: (device.command('tick 10'), device.press(*OTHER_KEY)))
    assert hits() == 'global 0'
    # Other presses are hits as usual
    device.press(*OTHER_KEY)
    assert hits() == f'global {ONE}'


def test_confirmed_script_does_not_see_earlier_typing(unconfirmed):
    # Keys typed before the user agreed (a password, say) are forgotten when the script starts
    device = unconfirmed
    keyboard = Keyboard(device)
    for col in range(5):
        device.press(3, col)
    device.command('tick 2000')
    keyboard.upload(compile_source(HITS_SOURCE).to_bytes(), waiting=device.confirm_upload)
    device.send('frame')
    # Neither the count nor the hits themselves
    assert [device.send(f'global {n}') for n in range(4)] == ['global 0'] * 4


def test_answering_key_is_not_held_for_scripts(unconfirmed):
    # Still held down after confirming, the key isn't a press for the script it started (the chomper looks at held
    # keys); once let go, it's a key like any other
    device = unconfirmed
    source = f'type animation\nglobal var held = -1\nupdate {{\n held = key_pressed({confirm_led()})\n}}\nrender {{\n color 0\n}}\n'

    def held():
        device.send('frame')
        return device.send('global 0')

    keyboard = Keyboard(device)

    def hold_on():
        device.command(f'tick {BLINK_SEEN + 100}')
        device.event(*CONFIRM_WITH, True)
        device.event(*CONFIRM_KEY, True)
        device.command('tick 20')

    keyboard.upload(compile_source(source).to_bytes(), waiting=hold_on)
    assert held() == 'global 0'
    assert device.event(*CONFIRM_KEY, False) is False
    assert device.event(*CONFIRM_WITH, False) is False
    assert device.event(*CONFIRM_KEY, True) is True
    assert held() == f'global {ONE}'


def test_pause_after_a_cancelling_key_runs_from_the_press(unconfirmed):
    # The key that cancelled stays taken until it's let go, but the pause doesn't wait for it: when it's let go would
    # show over raw HID
    device = unconfirmed
    keyboard = Keyboard(device)
    waiting_upload(keyboard)
    assert device.event(3, 3, True) is False
    device.command(f'tick {COOLDOWN - 500}')
    keyboard.send_image(compile_source(RED_SOURCE).to_bytes())
    with pytest.raises(SuperLumiError, match='finishing the last upload'):
        keyboard.command(CMD_COMMIT)
    device.command('tick 600')
    assert keyboard.commit(poll=0)
    assert device.event(3, 3, False) is False


def test_upload_warns_at_once_when_another_waits(unconfirmed):
    # Another program's upload starts waiting just before this one commits: the key blinks for theirs, so the
    # uploader warns straight away instead of retrying quietly
    device = unconfirmed
    keyboard = Keyboard(device)
    before(keyboard, CMD_COMMIT, lambda: waiting_upload(Keyboard(device), BLUE_SOURCE))
    held = []
    start = time.monotonic()
    with pytest.raises(SuperLumiError, match='do not press the blinking key') as e:
        keyboard.upload(compile_source(RED_SOURCE).to_bytes(), waiting=lambda: held.append(1))
    assert e.value.status == STATUS_BUSY and held == [] and time.monotonic() - start < 1


def test_upload_warns_when_read_back_fails(unconfirmed):
    # Another program's shorter upload takes the place of this one's before COMMIT: reading it back fails partway,
    # and the uploader tells the user not to hold the key
    device = unconfirmed
    keyboard = Keyboard(device)
    theirs = compile_source(BLUE_SOURCE).to_bytes()
    mine = compile_source('type animation\nglobal var a = 1\nglobal var b = 2\nrender {\n color hsv(0, 100, a + b)\n}\n').to_bytes()
    assert len(theirs) < len(mine)
    before(keyboard, CMD_COMMIT, lambda: Keyboard(device).send_image(theirs))
    held = []
    with pytest.raises(SuperLumiError, match='another program changed the upload'):
        keyboard.upload(mine, waiting=lambda: held.append(1))
    assert held == []


def test_upload_cancelled_before_prompt(unconfirmed):
    # Another program turns the lighting off between COMMIT and the read-back: the uploader doesn't ask the user to
    # press keys for an upload that no longer waits
    device = unconfirmed
    keyboard = Keyboard(device)
    before(keyboard, CMD_READ, lambda: device.command('dark'), once=True)
    held = []
    with pytest.raises(SuperLumiError, match='cancelled'):
        keyboard.upload(compile_source(RED_SOURCE).to_bytes(), waiting=lambda: held.append(1))
    assert held == []


@pytest.mark.parametrize(
    'command, payload, other',
    [
        (CMD_BEGIN, struct.pack('<H', 300), struct.pack('<H', 200)),  # BEGIN: the length
        (CMD_DATA, struct.pack('<HB', 26, 4) + b'abcd', struct.pack('<HB', 0, 4) + b'abcd'),  # DATA: offset and count
        (CMD_COMMIT, struct.pack('<II', 5, 9), struct.pack('<II', 6, 9)),  # COMMIT: the tag; the token is left out
        (CMD_CONFIRM, struct.pack('<II', 5, 9), struct.pack('<II', 6, 9)),  # CONFIRM: the same
        (CMD_READ, struct.pack('<HB', 26, 4), struct.pack('<HB', 0, 4)),  # READ: offset and count
    ]
)
def test_replies_to_other_programs_requests_are_skipped(command, payload, other):
    # Every program reading the keyboard sees every reply; one to the same command with other echoed bytes answers
    # someone else
    from qmk.superlumi.protocol import ECHOED
    kept = ECHOED[command]

    def reply(request):
        return (bytes([0xF5, command, 0]) + request[:kept]).ljust(32, b'\0')

    class Transport:
        def exchange(self, packet, skip=None):
            assert skip(reply(other))
            assert not skip(reply(packet[3:]))
            return reply(packet[3:])

    keyboard = Keyboard(Transport())
    keyboard.identified = True
    assert keyboard.command(command, payload)[3:3 + kept] == payload[:kept]


def test_press_after_the_timeout_does_not_confirm(unconfirmed):
    device = unconfirmed
    keyboard = Keyboard(device)
    number = waiting_upload(keyboard, BLUE_SOURCE)
    device.command(f'tick {CONFIRM_TIMEOUT + 100}')
    assert device.chord() == [True] * 4
    with pytest.raises(SuperLumiError, match='cancelled'):
        keyboard.pending(number)
    device.send('frame')
    assert device.colors()[first_key()[0]] != '0000ff'


FOLDING_CASES = {
    # A function or operator, and how to pick its arguments
    'sin': (1, lambda r: [r.uniform(-50, 50)]),
    'cos': (1, lambda r: [r.uniform(-50, 50)]),
    'sqrt': (1, lambda r: [r.uniform(-10, 30000)]),
    'pow': (2, lambda r: [r.uniform(0.01, 12), r.choice([r.uniform(-3, 3), float(r.randint(-4, 4))])]),
    'pow ': (2, lambda r: [r.uniform(-12, 12), float(r.randint(-4, 4))]),
    'atan2': (2, lambda r: [r.uniform(-500, 500), r.uniform(-500, 500)]),
    'dist': (4, lambda r: [r.uniform(-9000, 9000) for _ in range(4)]),
    'lerp': (3, lambda r: [r.uniform(-1000, 1000), r.uniform(-1000, 1000), r.uniform(-2, 2)]),
    'round': (1, lambda r: [r.uniform(-1000, 1000)]),
    'floor': (1, lambda r: [r.uniform(-1000, 1000)]),
    'ceil': (1, lambda r: [r.uniform(-1000, 1000)]),
    'abs': (1, lambda r: [r.uniform(-1000, 1000)]),
    'clamp': (3, lambda r: [r.uniform(-100, 100), r.uniform(-100, 100), r.uniform(-100, 100)]),
    'min': (2, lambda r: [r.uniform(-100, 100), r.uniform(-100, 100)]),
    'max': (2, lambda r: [r.uniform(-100, 100), r.uniform(-100, 100)]),
    'hsv': (3, lambda r: [r.uniform(-720, 720), r.uniform(-10, 110), r.uniform(-10, 110)]),
    'rgb': (3, lambda r: [r.uniform(-10, 270) for _ in range(3)]),
    '+': (2, lambda r: [r.uniform(-9000, 9000), r.uniform(-9000, 9000)]),
    '-': (2, lambda r: [r.uniform(-9000, 9000), r.uniform(-9000, 9000)]),
    '*': (2, lambda r: [r.uniform(-150, 150), r.uniform(-150, 150)]),
    '/': (2, lambda r: [r.uniform(-9000, 9000), r.choice([r.uniform(-50, 50), float(r.randint(-9, 9))])]),
    '%': (2, lambda r: [r.uniform(-9000, 9000), r.uniform(-50, 50)]),
    '==': (2, lambda r: [r.uniform(0, 0.00002), r.choice([0.0, 0.00001])]),
    '<': (2, lambda r: [r.uniform(0, 0.0001), r.uniform(0, 0.0001)]),
}


@pytest.mark.parametrize('name', FOLDING_CASES)
def test_constants_are_worked_out_as_the_keyboard_does(name, tmp_path):
    # The compiler's value for a constant expression is exactly the keyboard's for the same arguments at run time, so
    # making a var a let never changes a script
    arity, pick = FOLDING_CASES[name]
    rng = random.Random(name)
    cases = [[float(f'{v:.6g}') for v in pick(rng)] for _ in range(12)]

    def call(args):
        op = name.strip()
        return f'{op}({", ".join(args)})' if op[0].isalpha() else f'({args[0]} {op} {args[1]})'

    def number(value):
        return f'{value:.10f}'.rstrip('0').rstrip('.')

    per_case = 2 + arity  # globals: the folded value, the run-time value and the arguments
    chunk = 32 // per_case
    for first in range(0, len(cases), chunk):
        part = cases[first:first + chunk]
        lines = ['type animation']
        for i, args in enumerate(part):
            lines.append(f'global var folded{i} = {call([number(a) for a in args])}')
            lines.append(f'global var at_runtime{i} = 0')
            lines += [f'global var arg{i}_{j} = {number(a)}' for j, a in enumerate(args)]
        lines.append('update {')
        for i in range(len(part)):
            if name in ('hsv', 'rgb'):
                lines.append(f' at_runtime{i} = {call([f"arg{i}_{j}" for j in range(arity)])}')
            else:
                # Numbers, not flags stored as 0 or 1
                lines.append(f' at_runtime{i} = {call([f"arg{i}_{j}" for j in range(arity)])} + 0')
                lines.append(f' folded{i} = folded{i} + 0')
        lines += ['}', 'render {', ' color 0', '}']
        out = run(compile_source('\n'.join(lines) + '\n'), 'frame', *[f'global {i * per_case + k}' for i in range(len(part)) for k in (0, 1)], tmp_path=tmp_path)
        values = [line.split()[1] for line in out if line.startswith('global')]
        for i, args in enumerate(part):
            assert values[2 * i] == values[2 * i + 1], (name, args)


@pytest.mark.parametrize('folded, at_runtime', [('0.1 + 0.2 == 0.3', 'tenth + 0.2 == 0.3'), ('0.000001 == 0', 'tiny == 0'), ('0.1 * 3 == 0.3', 'tenth * 3 == 0.3')])
def test_constant_comparisons_as_the_keyboard_sees_them(folded, at_runtime, tmp_path):
    # A let and a var holding the same calculation agree (16.16 numbers, not floating point)
    source = f'type animation\nglobal var tenth = 0.1\nglobal var tiny = 0.000001\nrender {{\n let a = {folded}\n var b = {at_runtime}\n color rgb((a == b) * 255, 0, 0)\n}}\n'
    out = run(compile_source(source), 'frame', 'dump', tmp_path=tmp_path)
    assert set(leds(out[2])[:88]) == {'ff0000'}


def test_large_coordinate_ranges_are_exact(tmp_path):
    # Ranges too large to multiply the position first: each LED's position is still exactly x * range / 224, and the
    # LED number is worked out once (twice, two rand() calls would mix two LEDs' positions)
    from qmk.superlumi.fixed import c_div
    lines = ['type animation'] + [f'global var p{k} = 0.5' for k in range(4)] + ['global var r = 0.5', 'global var r2 = 0.5', 'update {']
    lines += [f' p{k} = key_x({k})' for k in range(4)] + [' r = key_x(rand() * 2)', ' r2 = key_x(rand() * 2 + 2)', '}', 'render {', ' color 0', '}']
    layout = harness_layout()
    out = run(compile_source('\n'.join(lines) + '\n', coord_range=30000), *['frame', 'global 0', 'global 1', 'global 2', 'global 3', 'global 4', 'global 5'] * 20, tmp_path=tmp_path)
    values = [int(line.split()[1]) for line in out if line.startswith('global')]
    wanted = [c_div(layout[k]['x'] * 30000 * 65536, 224) for k in range(4)]
    for frame in range(20):
        got = values[frame * 6:frame * 6 + 6]
        assert got[:4] == wanted
        assert got[4] in wanted[:2] and got[5] in wanted[2:]


@pytest.mark.parametrize('coord_range', [100, 18, 5000])
def test_positions_and_saturation_reach_their_ends(coord_range, tmp_path):
    # The rightmost LED (x 224) is exactly at the coordinate range, the centre (112) exactly half of it, and saturation
    # 255 is exactly 100
    source = f'type animation\nrender {{\n color rgb((x * 2 == {coord_range} * 2) * 255, (center_x * 2 == {coord_range}) * 255, (sat == 100) * 255)\n}}\n'
    out = run(compile_source(source, coord_range=coord_range), 'hsv 0 255 255', 'frame', 'dump', tmp_path=tmp_path)
    colors = leds(out[2])
    layout = harness_layout()
    assert {colors[i][:2] for i, led in enumerate(layout) if led['x'] == 224} == {'ff'}
    assert {colors[i][:2] for i, led in enumerate(layout) if 'matrix' in led and led['x'] < 224} == {'00'}
    assert {colors[i][2:] for i, led in enumerate(layout) if 'matrix' in led} == {'ffff'}


def test_whole_numbers_that_overflow_wrap_like_any_number(device):
    # index * 1000 leaves 16.16's range from LED 33 on: a let (which could keep it as a plain integer) and a var must
    # still hold the same value
    source = 'type animation\nrender {\n let a = index * 1000 + 1\n var b = index * 1000 + 1\n color rgb((a == b) * 255, (a < 0) * 255, 0)\n}\n'
    Keyboard(device).upload(compile_source(source).to_bytes())
    device.send('frame')
    colors = device.colors()[:88]
    assert {c[:2] for c in colors} == {'ff'}
    assert colors[40][2:4] == 'ff'  # 40001 wrapped to a negative number


def test_modifier_keys_on_the_r87_pro(device):
    # Shift, Ctrl, the F row and the like are modifiers, letters and space aren't (alphas_mods depends on it)
    source = 'type animation\nrender {\n color rgb(modifier * 255, 0, 0)\n}\n'
    Keyboard(device).upload(compile_source(source).to_bytes())
    device.send('frame')
    colors = device.colors()
    by_matrix = {tuple(led['matrix']): colors[i] for i, led in enumerate(harness_layout()) if 'matrix' in led}
    assert by_matrix[(4, 0)] == 'ff0000' and by_matrix[(0, 0)] == 'ff0000'  # left Shift, Esc
    assert by_matrix[(2, 1)] == '000000' and by_matrix[(5, 5)] == '000000'  # Q, space


def test_held_keys_come_from_the_scan_the_hits_do(device):
    # A key pressed after the frame started (the RGB matrix takes the hits then) isn't held for that frame's script
    # either, only for the next one
    source = f'type animation\nglobal var held = -1\nupdate {{\n held = key_pressed({first_key()[0]})\n}}\nrender {{\n color 0\n}}\n'
    Keyboard(device).upload(compile_source(source).to_bytes())
    row, col = harness_layout()[first_key()[0]]['matrix']
    device.command('start')
    device.command(f'down {row} {col}')
    device.send('finish')
    assert device.send('global 0') == 'global 0'
    device.send('frame')
    assert device.send('global 0') == f'global {ONE}'


def test_lost_releases_leave_nothing_taken(unconfirmed):
    # Releases that never reach SuperLumi (lost to a wake-up, say): once the keys are up in the matrix, scripts no
    # longer see them taken, and their next presses reach the computer as usual
    device = unconfirmed
    source = f'type animation\nglobal var held = -1\nupdate {{\n held = key_pressed({confirm_led()})\n}}\nrender {{\n color 0\n}}\n'
    keyboard = Keyboard(device)
    number = waiting_upload(keyboard, source)
    device.command(f'tick {BLINK_SEEN + 100}')
    device.event(*CONFIRM_WITH, True)
    device.event(*CONFIRM_KEY, True)
    device.command('tick 20')
    assert not keyboard.pending(number)
    device.command('up {} {}'.format(*CONFIRM_KEY))
    device.command('up {} {}'.format(*CONFIRM_WITH))
    device.command('tick 20')
    device.command('down {} {}'.format(*CONFIRM_KEY))  # down again in the matrix, its press not yet processed
    device.send('frame')
    assert device.send('global 0') == f'global {ONE}'
    device.command('up {} {}'.format(*CONFIRM_KEY))
    device.command(f'tick {COOLDOWN + 100}')
    assert device.chord() == [True] * 4


def test_saving_or_erasing_again_does_not_wear_the_flash(device):
    keyboard = Keyboard(device)
    keyboard.erase()  # nothing saved: nothing to erase
    assert device.send('wear') == 'wear 0'
    keyboard.upload(compile_source(RED_SOURCE).to_bytes())
    keyboard.save()
    assert device.send('wear') == 'wear 1'
    keyboard.save()  # already saved
    assert device.send('wear') == 'wear 1'
    device.command('boot')
    assert device.send('loaded') == 'loaded 1'
    keyboard.save()  # after a power cycle, the saved script is the running one
    assert device.send('wear') == 'wear 1'
    keyboard.upload(compile_source(HITS_SOURCE).to_bytes())  # another one
    keyboard.save()
    keyboard.save()
    assert device.send('wear') == 'wear 2'
    keyboard.upload(compile_source(HITS_SOURCE).to_bytes())  # the same one again, as pqmk superlumi-upload --save does
    keyboard.save()
    assert device.send('wear') == 'wear 2'
    keyboard.upload(compile_source(RED_SOURCE).to_bytes())
    keyboard.save()
    assert device.send('wear') == 'wear 3'
    keyboard.erase()
    keyboard.erase()  # already erased
    assert device.send('wear') == 'wear 4'
    device.command('boot')
    assert device.send('loaded') == 'loaded 0'
    keyboard.erase()  # nothing saved after a power cycle either
    assert device.send('wear') == 'wear 4'


@pytest.mark.parametrize('how', ['save', 'erase'])
def test_saved_mode_is_in_eeprom_when_the_answer_comes(device, how):
    # Unplugged right after SAVE or ERASE answers, the keyboard comes back with the effect that goes with the flash
    keyboard = Keyboard(device)
    keyboard.upload(compile_source(RED_SOURCE).to_bytes())
    keyboard.save()
    if how == 'erase':
        keyboard.erase()
    device.command('boot')
    assert device.send('mode') == ('mode 60 60' if how == 'save' else 'mode 1 1')


@pytest.mark.parametrize('text', ['1342d:e45c', '342d', '342d:', ':e45c', '342d:e45c:1', 'zz:e45c'])
def test_device_ids_must_be_vid_and_pid(text):
    from qmk.cli.superlumi import upload
    with pytest.raises(SuperLumiError, match='not a USB ID'):
        upload._parse_device(text)
    assert upload._parse_device('342D:e45c') == (0x342d, 0xe45c)


@pytest.mark.parametrize('command', [CMD_COMMIT, CMD_CONFIRM])
def test_short_commit_is_refused(unconfirmed, command):
    # COMMIT and CONFIRM take a tag and a token, and CONFIRM replies in byte 7: a packet too short for them is refused,
    # nothing is written past its end, and what it has of a token is left out of the reply too
    from qmk.superlumi.protocol import RAW_HID_ID, STATUS_BAD_LENGTH
    device = unconfirmed
    Keyboard(device).send_image(compile_source(RED_SOURCE).to_bytes())
    reply = bytes.fromhex(device.send('hidn 10 ' + bytes([RAW_HID_ID, command, 0] + [1] * 7).hex()).split()[1])
    assert reply[2] == STATUS_BAD_LENGTH and reply[10:] == b'\xaa' * 22
    assert reply[3:7] == b'\x01' * 4 and reply[7:10] == b'\0' * 3


def test_malformed_replies_are_errors():
    from qmk.superlumi.protocol import RAW_HID_ID

    class Canned:
        def __init__(self, *replies):
            self.replies = list(replies)

        def exchange(self, packet, skip=None):
            return self.replies.pop(0)

    # A read that echoes the request but carries none of the bytes, again and again
    short = bytes([RAW_HID_ID, CMD_READ, 0, 0, 0, 26])
    with pytest.raises(SuperLumiError, match='less of the upload'):
        Keyboard(Canned(short, short, short)).read(26)


@pytest.mark.parametrize('effect', ['SOLID_REACTIVE_WIDE', 'SOLID_REACTIVE_MULTIWIDE', 'SOLID_REACTIVE_CROSS', 'SOLID_REACTIVE_MULTICROSS'])
def test_reactive_effects_stay_dark_long_after_a_press(effect, tmp_path):
    # Long after a press, at full speed, the hit's age plus the distance once overflowed and lit the keys again
    image = tmp_path / 'effect.bin'
    image.write_bytes(effect_image(effect))
    s = HarnessProcess(image)
    try:
        assert s.read() == 'load 0'
        s.command('hsv 0 255 255')
        s.command('speed 255')
        s.send('frame init')
        s.command('key 3 5')
        frames = []
        for wait in (100, 900, 19000, 20000, 20000):  # until 60 s, a while before the hit tracker forgets the hit
            s.command(f'tick {wait}')
            assert s.send('frame').startswith('frame')
            frames.append(s.colors())
        assert frames[0] != frames[1]  # lit right after the press, then faded
        assert frames[2:] == [frames[1]] * 3
    finally:
        s.close()


def test_old_hits_are_forgotten_and_new_ones_kept(tmp_path):
    # An expiring hit makes room without losing the newer ones behind it; and a long pause without lighting updates
    # forgets the hits instead of making them look new
    image = tmp_path / 'hits.bin'
    image.write_bytes(compile_source(HITS_SOURCE).to_bytes())
    s = HarnessProcess(image)
    try:
        assert s.read() == 'load 0'

        def seen():
            s.send('frame')
            return [int(s.send(f'global {n}').split()[1]) / ONE for n in range(2)]  # hits, hit_key(0)

        s.command('key 3 5')
        second = seen()[1]
        s.command('tick 65540')  # forgotten
        s.command('key 1 1')
        first = seen()[1]
        assert first != second
        s.command('tick 65530')
        s.command('key 3 5')
        s.command('tick 10')  # the first expires
        assert seen() == [1, second]
        s.command('tick 10')
        assert seen() == [1, second]

        s.command('now 200000')
        s.command('tick 10')  # one step of more than 65 seconds
        assert seen()[0] == 0
    finally:
        s.close()


def test_uploader_gives_up_on_a_flood_of_reports(monkeypatch):
    class Flood(FakeHidDevice):
        def read(self, size, timeout):
            return bytes(32)

    keyboard = Keyboard(fake_transport(monkeypatch, Flood()))
    with pytest.raises(SuperLumiError, match='keeps sending'):
        keyboard.command(CMD_INFO)


def test_harness_rejects_a_short_packet_without_data(unconfirmed):
    assert unconfirmed.send('hidn 3') == 'hid bad'
    assert unconfirmed.send('hidn 3 zz').startswith('hid ')


class RandomKeys:
    """Random presses, releases, lost releases, lighting gaps and waits, and what the confirmation rules say of them."""

    KEYS = [CONFIRM_KEY, CONFIRM_WITH, OTHER_KEY, (3, 4)]

    def __init__(self, device, rng):
        self.device, self.rng = device, rng
        self.now, self.down, self.reached, self.status = 0, set(), {}, 'pending'
        self.seen_from = 10 + BLINK_SEEN  # first drawn on the first pass, 10 ms in
        self.armed_at = None  # end of the first wait after the blink showed with the confirm key up

    def step(self):
        """Does something random; returns its kind, what should cancel because of it (or None), and the wait."""
        device, rng = self.device, self.rng
        kind = rng.choices(['press', 'release', 'lose', 'tick', 'dark'], [5, 4, 1, 8, 0.3])[0]
        free = [k for k in self.KEYS if k not in self.down]
        if kind == 'press' and free:
            key = rng.choice(free)
            self.reached[key] = device.event(*key, True)
            self.down.add(key)
            showing = self.now > 0  # a pass has put the blink on the LEDs
            assert self.reached[key] == (self.status != 'pending' or not showing)  # taken while it blinks, and only then
            return kind, None if key in (CONFIRM_KEY, CONFIRM_WITH) or not showing else 'other key', 0
        if kind in ('release', 'lose') and self.down:
            key = rng.choice(sorted(self.down))
            self.down.remove(key)
            if kind == 'lose':
                device.command('up {} {}'.format(*key))
            else:
                assert device.event(*key, False) == self.reached[key]  # a release goes where its press went
            return kind, None, 0
        if kind == 'dark':
            device.command('dark')
            return kind, 'dark', 0
        wait = rng.choice([10, 20, 50, 100, 300, 600, 2000])
        device.command(f'tick {wait}')
        self.now += wait
        if CONFIRM_KEY not in self.down and self.now >= self.seen_from and self.armed_at is None:
            self.armed_at = self.now
        return 'tick', None, wait

    def chord_ready(self, wait):
        """Whether Fn and the confirm key have been down, pressed afresh in sight of the blink, for a whole pass."""
        return wait >= 20 and self.down == {CONFIRM_KEY, CONFIRM_WITH} and self.armed_at is not None and self.armed_at + 100 <= self.now - wait and self.now < CONFIRM_TIMEOUT - 100


@pytest.mark.parametrize('seed', range(150))
def test_random_key_sequences_follow_the_confirmation_rules(tmp_path, seed):
    # Checked against the rules in docs/features/superlumi.md by a checker that knows nothing of how superlumi.c keeps
    # track
    import random
    device = HarnessTransport(tmp_path, confirm=False)
    try:
        keyboard = Keyboard(device)
        keyboard.send_image(compile_source(RED_SOURCE).to_bytes())
        number = keyboard.commit(poll=0)  # no lighting pass yet: presses until the first one go to the computer
        keys = RandomKeys(device, random.Random(seed))
        for step in range(40):
            kind, cause, wait = keys.step()
            try:
                after = 'pending' if keyboard.pending(number) else 'confirmed'
            except SuperLumiError as e:
                assert 'cancelled' in str(e)
                after = 'cancelled'
            if keys.status != 'pending':
                assert after == keys.status  # an answer is final
            elif after == 'confirmed':
                assert kind == 'tick' and keys.down == {CONFIRM_KEY, CONFIRM_WITH}
                assert keys.armed_at is not None and keys.armed_at < keys.now <= CONFIRM_TIMEOUT + 10
            elif after == 'cancelled':
                assert cause or keys.now > CONFIRM_TIMEOUT
            else:
                assert not cause, f'step {step}: {cause} did not cancel'
                assert keys.now <= CONFIRM_TIMEOUT + 10, f'step {step}: still waiting after the timeout'
                assert not keys.chord_ready(wait), f'step {step}: Fn and the confirm key did not confirm'
            keys.status = after
        # Once every key is up, nothing stays taken and the pause runs out
        for key in sorted(keys.down):
            assert device.event(*key, False) == keys.reached[key]
        device.command(f'tick {CONFIRM_TIMEOUT + COOLDOWN}')
        keyboard.erase()
        for key in RandomKeys.KEYS:
            assert device.chord([key]) == [True, True]
        assert waiting_upload(keyboard)
    finally:
        device.close()


def led_at(key):
    return next(index for index, led in enumerate(harness_layout()) if led.get('matrix') == list(key))


def test_lighting_off_just_before_the_keys_is_a_cancel(unconfirmed):
    # The lighting goes off (over VIA, say) just before Fn and the confirm key go down, with no lighting pass in
    # between: that's a cancel that keeps the upload's place, not an upload ended by the lighting being off
    device = unconfirmed
    keyboard = Keyboard(device)
    number = waiting_upload(keyboard)
    device.command(f'tick {BLINK_SEEN + 100}')
    device.command('lights 0')
    device.event(*CONFIRM_WITH, True)
    device.event(*CONFIRM_KEY, True)
    device.command('task')
    with pytest.raises(SuperLumiError, match='cancelled'):
        keyboard.pending(number)
    device.event(*CONFIRM_KEY, False)
    device.event(*CONFIRM_WITH, False)
    device.command('lights 1')
    device.command(f'tick {COOLDOWN + 100}')
    theirs = Keyboard(device)
    theirs.send_image(compile_source(BLUE_SOURCE).to_bytes())
    with pytest.raises(SuperLumiError, match='finishing the last upload'):
        theirs.command(CMD_COMMIT)


def test_confirm_key_pressed_with_another_key_held_has_to_be_let_go(unconfirmed):
    # With a key held from before the upload, Fn and the confirm key go down; letting go of the other key doesn't make
    # that press count: the confirm key has to be pressed again with nothing else held
    device = unconfirmed
    keyboard = Keyboard(device)
    device.command('down {} {}'.format(*OTHER_KEY))
    number = waiting_upload(keyboard)
    device.command(f'tick {BLINK_SEEN + 100}')
    device.event(*CONFIRM_WITH, True)
    device.event(*CONFIRM_KEY, True)
    device.command('tick 20')
    device.event(*OTHER_KEY, False)
    device.command('tick 20')
    assert keyboard.pending(number)
    device.event(*CONFIRM_KEY, False)
    device.command('tick 20')
    device.event(*CONFIRM_KEY, True)
    device.command('tick 20')
    assert not keyboard.pending(number)


def test_fn_held_from_before_is_not_held_for_the_script(unconfirmed):
    # Fn held down since before the upload and the confirm key then pressed: the script they start doesn't see Fn
    # held either, and Fn's release still reaches the computer
    device = unconfirmed
    source = f'type animation\nglobal var held = -1\nupdate {{\n held = key_pressed({led_at(CONFIRM_WITH)})\n}}\nrender {{\n color 0\n}}\n'
    keyboard = Keyboard(device)
    device.command('down {} {}'.format(*CONFIRM_WITH))
    number = waiting_upload(keyboard, source)
    device.command(f'tick {BLINK_SEEN + 100}')
    device.event(*CONFIRM_KEY, True)
    device.command('tick 20')
    assert not keyboard.pending(number)
    device.send('frame')
    assert device.send('global 0') == 'global 0'
    device.event(*CONFIRM_KEY, False)
    assert device.event(*CONFIRM_WITH, False) is True
    device.event(*CONFIRM_WITH, True)
    device.send('frame')
    assert device.send('global 0') == f'global {ONE}'


def test_cancelled_blink_does_not_stay_lit(unconfirmed):
    # An effect that doesn't redraw every key (pixel rain) would keep the blink's white once the upload ends
    device = unconfirmed
    keyboard = Keyboard(device)
    waiting_upload(keyboard)
    for _ in range(4):
        device.command('tick 50')
        if device.colors()[confirm_led()] != '000000':
            break
    assert [device.colors()[led] for led in (confirm_led(), led_at(CONFIRM_WITH))] == ['c8c8c8'] * 2
    device.event(*OTHER_KEY, True)  # cancels
    device.command('indicators')
    assert [device.colors()[led] for led in (confirm_led(), led_at(CONFIRM_WITH))] == ['000000'] * 2


def test_saving_a_script_the_flash_already_holds_leaves_it_alone(device):
    # Saved, another script run without saving, then the saved one uploaded and saved again: the flash already holds it
    keyboard = Keyboard(device)
    keyboard.upload(compile_source(RED_SOURCE).to_bytes())
    keyboard.save()
    keyboard.upload(compile_source(HITS_SOURCE).to_bytes())
    keyboard.upload(compile_source(RED_SOURCE).to_bytes())
    keyboard.save()
    assert device.send('wear') == 'wear 1'
    keyboard.upload(compile_source(HITS_SOURCE).to_bytes())
    keyboard.save()  # a different one is still written
    assert device.send('wear') == 'wear 2'


def test_saving_with_an_unreadable_flash_leaves_it_alone(device):
    # The saved copy can't be compared: rather than erase and rewrite a flash that may hold it already, SAVE reports
    # the storage error
    keyboard = Keyboard(device)
    keyboard.upload(compile_source(RED_SOURCE).to_bytes())
    keyboard.save()
    keyboard.upload(compile_source(HITS_SOURCE).to_bytes())
    keyboard.upload(compile_source(RED_SOURCE).to_bytes())
    device.command('unreadable 1')
    with pytest.raises(SuperLumiError, match='storage error'):
        keyboard.save()
    assert device.send('wear') == 'wear 1'
    device.command('unreadable 0')
    keyboard.save()
    assert device.send('wear') == 'wear 1'


def test_uploader_waits_as_long_as_the_keyboard_does(monkeypatch):
    # A keyboard built with a long SUPERLUMI_CONFIRM_TIMEOUT says the upload is pending for minutes; the uploader
    # keeps asking until it's answered
    clock = [0.0]
    monkeypatch.setattr(protocol.time, 'monotonic', lambda: clock[0])
    monkeypatch.setattr(protocol.time, 'sleep', lambda seconds: clock.__setitem__(0, clock[0] + max(seconds, 0)))
    answers = iter([True] * 3000 + [False])  # 5 minutes of asking every 0.1 s
    keyboard = Keyboard(None)
    image = compile_source(RED_SOURCE).to_bytes()
    monkeypatch.setattr(keyboard, 'send_image', lambda data: None)
    monkeypatch.setattr(keyboard, 'commit', lambda poll: 1)
    monkeypatch.setattr(keyboard, 'read', lambda length: image)
    keyboard.keys_count = True  # as pending() finds once the blink has shown long enough
    monkeypatch.setattr(keyboard, 'pending', lambda number: next(answers))
    keyboard.upload(image)
    assert clock[0] > 290


def test_multiplying_and_dividing_wrap_however_they_are_built(tmp_path):
    # (a * 200) / 200 and (a * b) / 200 with a and b 200: a whole-number literal and two variables give the same wrapped
    # answer, and so does a fraction; the same calculation on constants overflows on the way, so it's an error rather
    # than a different answer
    from qmk.superlumi.fixed import c_div
    source = ('type animation\nglobal var a = 200\nglobal var b = 200\nglobal var r1 = 0\nglobal var r2 = 0\n'
              'global var r3 = 0\nupdate {\n r1 = (a * 200) / 200\n r2 = (a * b) / 200\n r3 = (a * 200.5) / 200.5\n}\n'
              'render {\n color 0\n}\n')
    wanted = wrap(c_div(wrap(200 * 200 * ONE) * ONE, 200 * ONE))
    fraction = wrap(c_div(wrap((200 * ONE * (200 * ONE + ONE // 2)) >> 16) * ONE, 200 * ONE + ONE // 2))
    out = run(compile_source(source), 'frame init', 'global 2', 'global 3', 'global 4', tmp_path=tmp_path)
    assert out[-3:] == [f'global {wanted}', f'global {wanted}', f'global {fraction}']
    with pytest.raises(CompileError, match='this calculation is out of range'):
        compile_source('type animation\nglobal var r = (200 * 200) / 200\nrender {\n color 0\n}\n')


def no_led_key():
    """A matrix position with no LED (and no key) on the R87 Pro."""
    used = {tuple(led['matrix']) for led in harness_layout() if 'matrix' in led}
    return next((row, col) for row in range(6) for col in range(17) if (row, col) not in used)


@pytest.mark.parametrize('which', ['key', 'with'])
@pytest.mark.parametrize('insecure', [False, True])
def test_confirm_key_without_an_led(tmp_path, insecure, which):
    # The confirm key or the one to press with it can't blink: the keyboard refuses uploads, unless SUPERLUMI_INSECURE
    # runs them straight away, and INFO says which
    keys = (no_led_key(), CONFIRM_WITH) if which == 'key' else (CONFIRM_KEY, no_led_key())
    harness = build_harness(*keys, defines=('SUPERLUMI_INSECURE',) if insecure else ())
    device = HarnessTransport(tmp_path, confirm=False, harness=harness)
    try:
        keyboard = Keyboard(device)
        assert keyboard.info()['confirm'] == (protocol.CONFIRM_NONE if insecure else protocol.CONFIRM_LOCKED)
        if insecure:
            keyboard.upload(compile_source(RED_SOURCE).to_bytes())
            assert device.send('loaded') == 'loaded 1'
        else:
            keyboard.send_image(compile_source(RED_SOURCE).to_bytes())
            with pytest.raises(SuperLumiError):
                keyboard.command(CMD_COMMIT)
            assert device.send('loaded') == 'loaded 0'
    finally:
        device.close()


def test_confirm_key_alone(tmp_path):
    # Without SUPERLUMI_CONFIRM_WITH, only the confirm key blinks, and it confirms on its own
    device = HarnessTransport(tmp_path, confirm=False, harness=build_harness(CONFIRM_KEY, None))
    try:
        keyboard = Keyboard(device)
        assert keyboard.info()['confirm'] == protocol.CONFIRM_KEY
        number = waiting_upload(keyboard)
        seen = set()
        for _ in range(4):
            device.command('tick 50')
            colors = device.colors()
            seen.add((colors[confirm_led()], colors[led_at(CONFIRM_WITH)]))
        assert ('c8c8c8', 'c8c8c8') not in seen and any(c == 'c8c8c8' for c, _ in seen)  # Fn doesn't blink
        device.command(f'tick {BLINK_SEEN}')
        assert device.chord(keys=(CONFIRM_KEY,)) == [False, False]
        assert not keyboard.pending(number)
        assert device.send('loaded') == 'loaded 1'
    finally:
        device.close()


def test_replies_leave_the_token_out(unconfirmed):
    # Every program reading the keyboard sees every reply: none of them carries an uploader's token, whatever the
    # status (waiting, busy, cooling down, cancelled, no such upload)
    from qmk.superlumi.protocol import RAW_HID_ID
    device = unconfirmed
    keyboard = Keyboard(device)
    token = bytes([0x12, 0x34, 0x56, 0x78])
    statuses = set()

    def send(command):
        packet = bytes([RAW_HID_ID, command, 0]) + bytes([0xA1, 0xA2, 0xA3, 0xA4]) + token
        reply = bytes.fromhex(device.send('hid ' + packet.ljust(32, b'\0').hex()).split()[1])
        assert token not in reply, (command, reply.hex())
        assert reply[3:7] == bytes([0xA1, 0xA2, 0xA3, 0xA4])  # the tag stays
        statuses.add(reply[2])

    send(CMD_CONFIRM)  # no upload yet
    keyboard.send_image(compile_source(RED_SOURCE).to_bytes())
    send(CMD_COMMIT)  # waits
    send(CMD_COMMIT)  # busy
    device.command(f'tick {BLINK_SEEN + 100}')
    send(CMD_CONFIRM)  # pending, keys count
    device.press(*OTHER_KEY)
    send(CMD_CONFIRM)  # cancelled
    send(CMD_COMMIT)  # cooling down
    assert statuses == {STATUS_NO_SCRIPT, STATUS_PENDING, STATUS_BUSY, 0x88, STATUS_COOLDOWN}


def test_an_upload_after_a_restart_does_not_pass_for_the_one_waiting(unconfirmed, tmp_path):
    # The keyboard restarts while an upload waits (its contact kept, as through the dongle), and another program gets
    # its own upload waiting first: asked about its upload, the uploader is told it's gone, not the other's PENDING
    keyboard = Keyboard(unconfirmed)
    token = waiting_upload(keyboard)
    (tmp_path / 'restarted').mkdir()
    device = HarnessTransport(tmp_path / 'restarted', confirm=False)  # all of the keyboard's memory starts over
    keyboard.transport = device
    other = Keyboard(device)
    other.send_image(compile_source(BLUE_SOURCE).to_bytes())
    theirs = other.commit(poll=0)
    assert theirs is not None and theirs != token
    device.command(f'tick {BLINK_SEEN + 100}')
    with pytest.raises(SuperLumiError, match='moved on to another upload'):
        keyboard.pending(token)
    assert other.pending(theirs) and other.keys_count
    device.close()


def test_short_pending_reply_is_an_error():
    # A PENDING reply too short to say whether the keys count is a protocol error, not a crash
    class Transport:
        def exchange(self, packet, skip=None):
            return bytes([0xF5, CMD_CONFIRM, STATUS_PENDING]) + packet[3:7]

    keyboard = Keyboard(Transport())
    keyboard.identified = True
    with pytest.raises(SuperLumiError, match='short reply'):
        keyboard.pending(1)


def test_blink_time_counts_from_the_first_lit_frame(unconfirmed):
    # The first lit frame is thrown away and a dark one reaches the LEDs: over keys that were dark that shows nothing,
    # so the half second the blink has to show starts with the first lit frame that reaches them
    device = unconfirmed
    keyboard = Keyboard(device)
    keyboard.send_image(compile_source(RED_SOURCE).to_bytes())
    token = keyboard.commit(poll=0)
    device.command('unflushed 100')  # lit, never shown
    device.command('unflushed 10')  # dark, shown
    device.command('flushed')
    device.command('unflushed 100')  # lit, shown
    device.command('flushed')
    device.command(f'tick {BLINK_SEEN - 90}')
    assert keyboard.pending(token) and not keyboard.keys_count
    device.command('tick 100')
    assert keyboard.pending(token) and keyboard.keys_count


def test_dark_frames_count_after_the_keys_lit_up(unconfirmed):
    # A dark frame before the first lit one may have changed nothing on the LEDs: the blink has to show lit, then dark
    device = unconfirmed
    keyboard = Keyboard(device)
    keyboard.send_image(compile_source(RED_SOURCE).to_bytes())
    token = keyboard.commit(poll=0)
    device.command('unflushed 100')  # lit, never shown
    device.command('unflushed 10')  # dark, shown
    device.command('flushed')
    device.command('unflushed 100')  # lit, shown
    device.command('flushed')
    device.command(f'unflushed {BLINK_SEEN + 100}')  # nothing more reaches the LEDs
    assert keyboard.pending(token) and not keyboard.keys_count
    device.command('tick 200')
    assert keyboard.pending(token) and keyboard.keys_count


@pytest.mark.parametrize('lost', [CMD_COMMIT, CMD_CONFIRM])
def test_uploader_lost_after_commit_says_not_to_press(lost):
    # From COMMIT on, the keyboard may be blinking for the upload, or after a restart for another program's: losing
    # it, the uploader says not to press the blinking keys

    class Transport:
        def exchange(self, packet, skip=None):
            if packet[1] == lost:
                raise NotSuperLumiError('no reply from the keyboard')
            status = STATUS_PENDING if packet[1] == CMD_COMMIT else 0
            reply = bytearray(packet)
            reply[2] = status
            if packet[1] in (CMD_COMMIT, CMD_CONFIRM):
                reply[7:11] = bytes(4)
            return bytes(reply)

        def idle(self, seconds):
            pass

    image = compile_source(RED_SOURCE).to_bytes()
    keyboard = Keyboard(Transport())
    keyboard.identified = True
    keyboard.read = lambda length: image  # what it waits with is this upload
    with pytest.raises(SuperLumiError, match='no reply from the keyboard; if keys blink on the keyboard, do not press them'):
        keyboard.upload(image, poll=0)


def test_save_checks_which_script_it_saved(device):
    # SAVE stores what runs; if that isn't the uploader's script by then (the keyboard restarted after the upload and
    # loaded the saved one), the uploader says so instead of reporting it saved
    keyboard = Keyboard(device)
    red, blue = (compile_source(source).to_bytes() for source in (RED_SOURCE, BLUE_SOURCE))
    keyboard.upload(red)
    keyboard.save(red)
    keyboard.upload(blue)
    device.command('boot')
    with pytest.raises(SuperLumiError, match='saved another script'):
        keyboard.save(blue)
    keyboard.upload(blue)
    keyboard.save(blue)


def test_begin_starts_from_nothing(device):
    # After a restart the saved script is still in the upload buffer: BEGIN with its length and a COMMIT without any
    # DATA mustn't pass it off as a new upload
    keyboard = Keyboard(device)
    red = compile_source(RED_SOURCE).to_bytes()
    keyboard.upload(red)
    keyboard.save(red)
    device.command('boot')
    keyboard.command(CMD_BEGIN, struct.pack('<H', len(red)))
    with pytest.raises(SuperLumiError, match='not a script for this firmware') as e:
        keyboard.command(CMD_COMMIT)
    assert e.value.status not in (0, STATUS_PENDING)


def two_keyboards(monkeypatch):
    """Two identical keyboards, told apart only by their HID paths."""
    from qmk.cli.superlumi import upload

    class Opened:
        def __init__(self, path):
            self.path = path

        def close(self):
            pass

    class Answering:
        def __init__(self, transport):
            self.transport = transport

        def info(self):
            return {'path': self.transport.path}

    found = [{'path': p, 'vendor_id': 0x342d, 'product_id': 0xe45c, 'product_string': 'R87'} for p in (b'/dev/hidraw1', b'/dev/hidraw2')]
    monkeypatch.setattr(upload, 'find_devices', lambda vid, pid: found)
    monkeypatch.setattr(upload, 'HidTransport', Opened)
    monkeypatch.setattr(upload, 'Keyboard', Answering)
    return upload


def test_erase_needs_one_keyboard(monkeypatch):
    # Erasing needs no confirmation on the keyboard, so with two to choose from it doesn't guess; an upload, which the
    # keyboard confirms, takes the first
    upload = two_keyboards(monkeypatch)
    with pytest.raises(SuperLumiError, match='more than one keyboard found .*/dev/hidraw1.*/dev/hidraw2.*--path'):
        upload._open_keyboard(None, only_one=True)
    assert upload._open_keyboard(None)[4] == '/dev/hidraw1'


def test_path_picks_one_of_identical_keyboards(monkeypatch):
    upload = two_keyboards(monkeypatch)
    keyboard = upload._open_keyboard('342d:e45c', '/dev/hidraw2', only_one=True)
    assert keyboard[3] == {'path': b'/dev/hidraw2'} and keyboard[4] == '/dev/hidraw2'
    with pytest.raises(SuperLumiError, match='no keyboard with SuperLumi at /dev/hidraw3'):
        upload._open_keyboard(None, '/dev/hidraw3')


def test_upload_holds_scripts_to_the_keyboards_limit(tmp_path):
    # A keyboard built with a larger SUPERLUMI_MAX_IMAGE takes larger scripts: uploading compiles up to what the
    # bytecode allows, and the keyboard's own limit decides
    from qmk.cli.superlumi import upload
    path = tmp_path / 'big.slumi'
    path.write_text('global var n = 0\nupdate {\n' + ' n = n * 3 + 1\n' * 200 + '}\nrender {\n color 0\n}\n')
    data = upload._load_image(path, None)
    assert len(data) > bytecode.MAX_IMAGE
    from qmk.superlumi.protocol import CONFIRM_KEYS
    info = {'confirm': CONFIRM_KEYS, 'bytecode': bytecode.VERSION, 'max_image': bytecode.MAX_IMAGE, 'storage': True}
    assert 'takes up to 2048' in upload._check_fits(data, info, 'R87', False)
    assert upload._check_fits(data, dict(info, max_image=4096), 'R87', False) is None
    with pytest.raises(CompileError, match='the limit is 2048'):
        compile_source(path.read_text())
    assert compile_source(path.read_text(), max_image=4096).to_bytes() == data
