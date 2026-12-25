"""Builds and runs the SuperLumi host test harness (tests/superlumi/harness.c), with the R87 Pro's LED layout.
"""
import functools
import re
import subprocess
from pathlib import Path

from qmk.constants import QMK_FIRMWARE
from qmk.info import info_json
from qmk.superlumi import bytecode

KEYBOARD = 'royal_kludge/r87pro_tri_mode'

ONE = 65536  # 1.0 in 16.16
HANDLER = {name: index for index, name in enumerate(bytecode.HANDLERS)}  # for the harness's call command

SOURCES = [
    'tests/superlumi/harness.c',
    'quantum/superlumi/superlumi_vm.c',
    'quantum/superlumi/superlumi.c',
    'quantum/confirmation/confirmation.c',
    'quantum/color.c',
    'quantum/led_tables.c',
    'lib/lib8tion/lib8tion.c',
]

INCLUDES = [
    'tests/superlumi/include',
    'quantum/superlumi',
    'quantum/rgb_matrix',
    'quantum/rgb_matrix/animations',
    'quantum/rgb_matrix/animations/runners',
    'quantum',
    'platforms',
    '.',
]

NO_LED = 255


@functools.cache
def layout():
    """The test keyboard's RGB matrix LEDs, as in its keyboard.json."""
    return info_json(KEYBOARD)['rgb_matrix']['layout']


def first_key():
    """The first LED with a key: (LED, (row, col))."""
    layout_ = layout()
    led = next(i for i, l in enumerate(layout_) if 'matrix' in l)
    return led, tuple(layout_[led]['matrix'])


def effect_enables():
    """Every ENABLE_RGB_MATRIX_* switch the core effects check.
    """
    names = set()
    for header in (QMK_FIRMWARE / 'quantum/rgb_matrix/animations').glob('*.h'):
        names.update(re.findall(r'ENABLE_RGB_MATRIX_(\w+)', header.read_text()))
    return sorted(names)


CONFIRM_KEY = (0, 13)  # the R87 Pro's CAL key, as on the keyboard
CONFIRM_WITH = (5, 9)  # and its Fn key


def layout_header(confirm_key=CONFIRM_KEY, confirm_with=CONFIRM_WITH, defines=()):
    """harness_layout.h: matrix size, LED layout and the RGB matrix switches, with the confirm keys (confirm_with None
    for none) and any extra defines.
    """
    info = info_json(KEYBOARD)
    rows = info['matrix_size']['rows']
    cols = info['matrix_size']['cols']
    layout = info['rgb_matrix']['layout']
    center = info['rgb_matrix'].get('center_point', [112, 32])

    matrix = [[NO_LED] * cols for _ in range(rows)]
    for index, led in enumerate(layout):
        if 'matrix' in led:
            row, col = led['matrix']
            matrix[row][col] = index

    lines = [
        '#pragma once',
        f'#define MATRIX_ROWS {rows}',
        f'#define MATRIX_COLS {cols}',
        f'#define RGB_MATRIX_LED_COUNT {len(layout)}',
        '#define RGB_MATRIX_KEYPRESSES',
        '#define RGB_MATRIX_FRAMEBUFFER_EFFECTS',
        '#define SUPERLUMI_HOST_TEST',
        f'#define SUPERLUMI_CONFIRM_KEY {confirm_key[0]}, {confirm_key[1]}',
        f'#define HARNESS_CENTER {{{center[0]}, {center[1]}}}',
    ]
    lines += [f'#define ENABLE_RGB_MATRIX_{name}' for name in effect_enables()]
    if confirm_with:
        lines.append(f'#define SUPERLUMI_CONFIRM_WITH {confirm_with[0]}, {confirm_with[1]}')
    lines += [f'#define {define}' for define in defines]
    matrix_init = ', '.join('{' + ', '.join(str(v) for v in row) + '}' for row in matrix)
    points = ', '.join(f'{{{led["x"]}, {led["y"]}}}' for led in layout)
    flags = ', '.join(str(led.get('flags', 0)) for led in layout)
    lines.append(f'#define HARNESS_LED_CONFIG {{{{{matrix_init}}}, {{{points}}}, {{{flags}}}}}')
    return '\n'.join(lines) + '\n'


def build_harness(confirm_key=CONFIRM_KEY, confirm_with=CONFIRM_WITH, defines=()):
    """Builds the harness if needed and returns its path; other confirm keys or extra defines build a variant of
    their own.
    """
    settings = (tuple(confirm_key), tuple(confirm_with or ('none',)), tuple(defines))
    variant = '' if settings == (CONFIRM_KEY, CONFIRM_WITH, ()) else '_' + '_'.join(map(str, sum(settings, ())))
    build_dir = QMK_FIRMWARE / '.build' / 'superlumi' / (KEYBOARD.replace('/', '_') + variant)
    build_dir.mkdir(parents=True, exist_ok=True)
    header = build_dir / 'harness_layout.h'
    binary = build_dir / 'harness'

    content = layout_header(confirm_key, confirm_with, defines)
    if not header.exists() or header.read_text() != content:
        header.write_text(content)

    inputs = [header] + [QMK_FIRMWARE / s for s in SOURCES]
    inputs += list((QMK_FIRMWARE / 'tests/superlumi/include').glob('*.h'))
    inputs += list((QMK_FIRMWARE / 'quantum/superlumi').glob('*.h'))
    inputs.append(QMK_FIRMWARE / 'quantum/rgb_matrix/rgb_matrix_scratch.h')
    inputs += list((QMK_FIRMWARE / 'quantum/rgb_matrix/animations').rglob('*.h'))
    if binary.exists() and binary.stat().st_mtime >= max(p.stat().st_mtime for p in inputs):
        return binary

    # Every RGB matrix build has the brightness curve (CIE1931_CURVE in common_features.mk)
    cmd = ['cc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wno-unused-function', '-DUSE_CIE1931_CURVE', '-include', str(header), f'-I{build_dir}']
    cmd += [f'-I{QMK_FIRMWARE / i}' for i in INCLUDES]
    cmd += [str(QMK_FIRMWARE / s) for s in SOURCES]
    cmd += ['-o', str(binary)]
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError('building the SuperLumi harness failed:\n' + result.stderr)
    return binary


def write_script(image_bytes, tmp_dir):
    path = Path(tmp_dir) / 'script.bin'
    path.write_bytes(image_bytes)
    return path


def run_commands(image_bytes, commands, tmp_dir):
    """Loads an image in the harness and runs commands; returns the output lines.
    """
    binary = build_harness()
    path = write_script(image_bytes, tmp_dir)
    result = subprocess.run([str(binary), 'run', str(path)], input='\n'.join(commands) + '\n', capture_output=True, text=True, timeout=60)
    if result.returncode != 0:
        raise RuntimeError(f'harness failed ({result.returncode}):\n{result.stderr}')
    return result.stdout.splitlines()


def similar_effect(effect, image_bytes, tmp_dir, frames=150, slice_ops=None):
    """Runs a built-in effect and a script through the same scenarios; returns a list of per-scenario dicts with
    mean (average channel difference), bad (share of LED-frames differing by more than 48 in a channel), lit_want,
    lit_got (shares of LED-frames lit), ops (the most instructions the script used in one frame) and digest (a hash of
    every LED of the script's frames), or raises with
    the harness's message. The script runs in slices of slice_ops instructions, SUPERLUMI_SLICE_OPS by default.
    """
    binary = build_harness()
    path = write_script(image_bytes, tmp_dir)
    args = [str(binary), 'similar', effect, str(path), str(frames)] + ([str(slice_ops)] if slice_ops else [])
    result = subprocess.run(args, capture_output=True, text=True, timeout=300)
    if result.returncode != 0:
        raise RuntimeError((result.stdout + result.stderr).strip())
    scenarios = []
    for line in result.stdout.splitlines():
        f = line.split()
        scenarios.append({'mean': int(f[3]) / 100, 'bad': int(f[5]) / 1000, 'lit_want': int(f[7]) / 1000, 'lit_got': int(f[8]) / 1000, 'ops': int(f[10]), 'digest': f[12]})
    return scenarios


class HarnessProcess:
    """The harness's run mode, one command at a time."""
    def __init__(self, *args, harness=None):
        self.proc = subprocess.Popen([str(harness or build_harness()), 'run'] + [str(a) for a in args], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def command(self, line):
        """Sends a command that prints nothing."""
        self.proc.stdin.write(line + '\n')
        self.proc.stdin.flush()

    def read(self):
        return self.proc.stdout.readline().strip()

    def send(self, line):
        """Sends a command; returns the line it prints."""
        self.command(line)
        return self.read()

    def colors(self):
        """Every LED's colour after the last frame, as rrggbb."""
        return self.send('dump').split()

    def close(self):
        self.proc.stdin.close()
        self.proc.wait(timeout=10)


def builtin_effects():
    binary = build_harness()
    return subprocess.run([str(binary), 'effects'], capture_output=True, text=True, check=True).stdout.split()
