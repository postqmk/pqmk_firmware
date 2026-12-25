# SPDX-License-Identifier: GPL-2.0-or-later
"""Run with python3 -m unittest discover -s platforms/mcs51."""
import re
import shutil
import subprocess
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from collect_sdcc import collect


CODE = '\t.area CSEG (CODE)\n'


def function(name, body='ret'):
    return f';\t function {name}\n;\t------\n_{name}:\n\t{body}\n'


class TestCollector(unittest.TestCase):
    def test_roots_and_transitive_calls(self):
        main = ('.globl _main\n.globl _task\n.globl _unused\n'
                '.area HOME (CODE)\nljmp _irq\n'
                '.area GSINIT (CODE)\nmov dptr,#_init\n'
                '.area CONST (CODE)\n.dw _callback\n'
                + CODE + function('main', 'lcall _task\n\tret')
                + function('irq') + function('init') + function('callback'))
        task = ('.globl _task\n.globl _unused\n.globl ___sdcc_external_startup\n'
                + CODE + function('task', 'mov dptr,#_indirect\n\tljmp _leaf')
                + function('indirect') + function('leaf') + function('__sdcc_external_startup'))
        cycle = function('unused', 'ljmp _cycle') + function('cycle', 'ljmp _unused')
        output = dict(collect({'a': main, 'b': task + cycle}))
        self.assertEqual(output['a'], main.replace('.globl _unused', ''))
        self.assertEqual(output['b'], task.replace('.globl _unused', ''))

    def test_module_local_inline_and_register_aliases(self):
        alias = '\tar7 = 0x07\n'
        helper = function('helper', 'ar7 = 0x07\n\tret')
        first = '.globl _main\n' + CODE + helper + function('main', 'ljmp _helper')
        other = '.globl _other\n' + CODE + helper + function('other', 'push ar7\n\tret')
        output = dict(collect({'a': first, 'b': other}, keep=['other']))
        self.assertEqual(output['a'], first)
        self.assertEqual(output['b'], other.replace(helper, alias))

    def test_preserve_special_code_and_fallthrough(self):
        source = (CODE + function('isr', 'reti') + function('alias', 'entry::\n\tret')
                  + function('naked', '; naked function: no prologue.\n\tljmp _helper')
                  + function('helper') + function('falls_through', 'nop') + function('next')
                  + '.area SPECIAL (CODE)\n' + function('custom'))
        self.assertEqual(dict(collect({'a': source}))['a'], source)

    def test_duplicate_globals_still_reach_linker(self):
        source = '.globl _duplicate\n' + CODE + function('duplicate')
        units = {'a': source, 'b': source}
        self.assertEqual(dict(collect(units)), units)


@unittest.skipUnless(all(shutil.which(tool) for tool in ('make', 'sdcc', 'sdas8051')), 'needs the MCS-51 toolchain')
class TestIncrementalBuild(unittest.TestCase):
    def test_reachability_across_files(self):
        with TemporaryDirectory() as directory:
            root = Path(directory)
            platform = Path(__file__).resolve().parent
            (root / 'Makefile').write_text(f'''CC = sdcc
PLATFORM_COMMON_DIR := {platform}
PLATFORM_RULES := {platform}/rules.mk
BUILD_DIR := build
TARGET := demo
INTERMEDIATE_OUTPUT := build/obj
build/obj_SRC := driver.c main.c
include {platform}/rules.mk
''')
            (root / 'driver.c').write_text('''volatile unsigned char value;
void task(void) { value = 1; }
void irq(void) __interrupt(1) { value = 2; }
void handler(void) { value = 3; }
void (*callback)(void) = handler;
void unused(void) { value = 4; }
''')
            caller = '''void task(void);
void irq(void) __interrupt(1);
extern void (*callback)(void);
void main(void) { callback(); }
'''

            def build(*options):
                subprocess.run(['make', '-s', '-j4', 'hex', *options], cwd=root, check=True, stdout=subprocess.DEVNULL)
                symbols = (root / 'build/demo.map').read_text()
                names = set(re.findall(r'^C:\s+\w+\s+_(\w+)\s', symbols, re.MULTILINE))
                self.assertTrue({'main', 'irq', 'handler'} <= names)
                return names & {'task', 'unused'}

            main = root / 'main.c'
            main.write_text(caller)
            self.assertEqual(build(), set())
            self.assertIn('_task:', (root / 'build/obj/driver.raw').read_text())
            self.assertNotIn('_task:', (root / 'build/obj/driver.asm').read_text())
            image = root / 'build/demo.hex'
            original = image.read_bytes()
            main.write_text(caller.replace('callback();', 'callback(); task();'))
            self.assertEqual(build(), {'task'})
            main.write_text(caller)
            self.assertEqual(build(), set())
            self.assertEqual(image.read_bytes(), original)
            self.assertEqual(build('SDCC_KEEP=task'), {'task'})
            self.assertEqual(build('SDCC_GC=no'), {'task', 'unused'})
            self.assertEqual(build(), set())
            self.assertEqual(image.read_bytes(), original)

            # Reuse the same directory while changing the layout and passes.
            if '4.6.' in subprocess.check_output(['sdcc', '--version'], text=True):
                passes = 'SDCC_ASM_PASSES=empty,step,tails,page'
                main.write_text(caller.replace('callback();', 'task(); callback();'))
                self.assertEqual(build(passes), {'task'})
                self.assertIn('lcall\t_task', (root / 'build/obj/main.wide.asm').read_text())
                self.assertIn('acall\t_task', (root / 'build/obj/main.asm').read_text())
                optimized = image.read_bytes()
                self.assertEqual(build('SDCC_ASM_PASSES=no'), {'task'})
                self.assertNotEqual(image.read_bytes(), optimized)
                self.assertEqual(build(passes), {'task'})
                self.assertEqual(image.read_bytes(), optimized)
                main.write_text(caller)
                self.assertEqual(build(passes), set())
                self.assertEqual(build(), set())
                self.assertEqual(image.read_bytes(), original)
