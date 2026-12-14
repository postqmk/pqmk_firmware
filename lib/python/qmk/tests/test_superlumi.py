"""Tests for SuperLumi's VM, through the host harness.

The language itself is tested in test_superlumi_language.py.
"""
import math
import random
import re
import struct

import pytest

from qmk.constants import QMK_FIRMWARE
from qmk.superlumi import bytecode
from qmk.superlumi.bytecode import assemble, Image
from qmk.superlumi.compiler import verify_code
from qmk.superlumi.nodes import CompileError
from qmk.tests.superlumi_harness import run_commands, first_key, HANDLER, ONE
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


def _key_led(x_wanted):
    """The matrix position, LED index and x (0..100) of the key nearest a given x (0..224) in the middle row."""
    layout = harness_layout()
    keys = [(abs(led['x'] - x_wanted) + abs(led['y'] - 38), index, led) for index, led in enumerate(layout) if 'matrix' in led]
    _, index, led = min(keys)
    return led['matrix'], index, led['x'] * 100 / 224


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
