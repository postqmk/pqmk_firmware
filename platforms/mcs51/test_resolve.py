# SPDX-License-Identifier: GPL-2.0-or-later
"""Run with python3 -m unittest discover -s platforms/mcs51."""
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from resolve import resolve


class TestWeakSymbols(unittest.TestCase):
    def link(self, *sources):
        with TemporaryDirectory() as directory:
            paths = [Path(directory, f'unit{i}.i') for i in range(len(sources))]
            for path, source in zip(paths, sources):
                path.write_text(source)
            resolve(paths)
            return [path.with_suffix('.resolved').read_text() for path in paths]

    def test_override_before_or_after_default(self):
        default = 'PQMK_WEAK void hook(void) { if (1) { puts("}"); } }\nvoid call(void) { hook(); }'
        strong = 'void hook(void) { run(); }'
        for pair in [(default, strong), (strong, default)]:
            output = self.link(*pair)
            self.assertIn(strong, output)
            self.assertIn('void hook(void) ;\nvoid call(void) { hook(); }', output[pair.index(default)])

    def test_suffix_declaration(self):
        source = 'int f(void) PQMK_WEAK;\nint f(void) { return 1; }'
        self.assertIn('return 1;', self.link(source)[0])
        self.assertNotIn('return 1;', self.link(source, 'int f(void) { return 2; }')[0])

    def test_led_config(self):
        weak = 'PQMK_WEAK led_config_t g_led_config = {{1, 2}, {3, 4}};'
        strong = 'led_config_t g_led_config = {{5, 6}, {7, 8}};'
        self.assertIn('{1, 2}', self.link(weak)[0])
        self.assertEqual(self.link(weak, strong)[0].strip(), 'extern led_config_t g_led_config ;')

    def test_tables(self):
        weak = 'PQMK_WEAK const unsigned char lut[2] = {1, 2};'
        strong = 'const unsigned char lut[2] = {3, 4};'
        self.assertEqual(self.link(weak, strong)[0].strip(), 'extern const unsigned char lut[2] ;')

    def test_static_and_quoted_text_are_untouched(self):
        other = 'static void hook(void) { puts("PQMK_WEAK"); }'
        weak = 'PQMK_WEAK void hook(void) { go(); }'
        output = self.link(weak, other)
        self.assertIn('go();', output[0])
        self.assertEqual(output[1], other)

    def test_inline_assembly_markers_survive_resolution(self):
        with TemporaryDirectory() as directory:
            path = Path(directory, 'isp.i')
            code = b'void jump(void) __naked { __asm\n\x87 ljmp 0xff00\n\x87 __endasm; }'
            path.write_bytes(b'PQMK_WEAK ' + code)
            resolve([path])
            self.assertEqual(path.with_suffix('.resolved').read_bytes().strip(), code)

    def test_strong_duplicates_left_to_linker(self):
        source = 'void hook(void) {}'
        self.assertEqual(self.link(source, source), [source, source])

    def test_unsupported_weak_object_fails(self):
        with self.assertRaises(ValueError):
            self.link('PQMK_WEAK int value = 2;')
