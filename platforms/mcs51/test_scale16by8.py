# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise lib8tion with a real 16-bit int. Native tests promote to 32 bits."""
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


@unittest.skipUnless(shutil.which('sdcc') and shutil.which('s51'), 'requires SDCC and uCsim')
class TestScaling(unittest.TestCase):
    def test_scale16by8(self):
        # Speed 127 in reactive splash gives scale 128. A 16-bit product
        # makes a half-second-old hit appear new again.
        vectors = [(507, 128), (508, 128), (512, 128), (65535, 255),
                   (65535, 0), (65535, 1), (31337, 88), (255, 254)]
        lib = Path(__file__).resolve().parents[2] / 'lib/lib8tion'
        for fixed in (0, 1):
            with self.subTest(fixed=fixed), tempfile.TemporaryDirectory() as tmp:
                calls = ''.join(f'    factor = {scale}; results[{n}] = scale16by8({age}, factor);\n'
                                for n, (age, scale) in enumerate(vectors))
                Path(tmp, 'scale.c').write_text('''#include "lib8tion.h"
uint16_t rand16seed;
uint32_t get_millisecond_timer(void) { return 0; }
volatile uint8_t factor;
volatile __xdata __at(0x100) uint16_t results[8];
void main(void) {
''' + calls + '    for (;;) {}\n}\n')
                subprocess.run(['sdcc', '-mmcs51', f'-I{lib}', f'-DFASTLED_SCALE8_FIXED={fixed}', 'scale.c'],
                               check=True, cwd=tmp, timeout=15)
                output = subprocess.run(['s51', '-q', '-b', '-t', '52', '-c', '-', 'scale.ihx'],
                                        input='step 40000\ndx 0x100 0x10f\nquit\n', text=True, cwd=tmp,
                                        check=True, capture_output=True, timeout=15).stdout
                data = re.findall(r'^0x010[08] ((?:[0-9a-f]{2} ){8})', output, re.I | re.M)
                expected = b''.join(((age * (scale + fixed)) >> 8).to_bytes(2, 'little') for age, scale in vectors)
                self.assertEqual(bytes.fromhex(''.join(data)), expected)
