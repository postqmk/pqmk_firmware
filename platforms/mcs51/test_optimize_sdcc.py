# SPDX-License-Identifier: GPL-2.0-or-later
"""Assembly fixtures plus a real two-link build in test_collect_sdcc."""
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from optimize_sdcc import optimize, share_tails, step_dptr
from relax_sdcc import Branch, listing, plan, relax
from test_collect_sdcc import CODE, function


class TestOptimizer(unittest.TestCase):
    def test_empty_chain_preserves_address_and_arguments(self):
        main = '.globl _main\n.globl _wrapper\n.area CONST (CODE)\n.dw _hook\n'
        main += CODE + function('main', 'mov dpl,r7\n\tlcall _wrapper\n\tret')
        hook = '.globl _hook\n.globl _wrapper\n' + CODE + function('hook') + function('wrapper', 'ljmp _hook')
        out = optimize({'main': main, 'hook': hook}, ['empty'])
        self.assertIn('mov dpl,r7', out['main'])
        self.assertNotIn('lcall', out['main'])
        self.assertNotIn('_wrapper', out['hook'])
        self.assertIn('_hook:', out['hook'])

    def test_protected_and_ambiguous_stubs(self):
        main = '.globl _main\n.globl _f\n' + CODE + function('main', 'lcall _f\n\tret')
        other = '.globl _f\n' + CODE + function('f')
        for units, keep in [({'m': main, 'a': other}, ['f']), ({'m': main, 'a': other, 'b': other}, [])]:
            self.assertIn('lcall _f', optimize(units, ['empty'], keep)['m'])

    def test_dptr_tracks_only_known_offsets(self):
        src = ('mov dptr,#_x\nmovx @dptr,a\nmov dptr,#(_x + 0x0001)\n'
               'inc dptr\nmov dptr,#(_x + 0x0002)\nmovx a,@dptr\nmov dptr,#_y\n')
        self.assertEqual(step_dptr(src), 'mov dptr,#_x\nmovx @dptr,a\n\tinc\tdptr\ninc dptr\nmovx a,@dptr\nmov dptr,#_y\n')

    def test_dptr_barriers(self):
        for barrier in ('00100$:', 'mov 0x82,a', 'mov dph,a', 'pop dpl', 'lcall _f', 'db 0', 'sjmp 00100$'):
            body = f'mov dptr,#_x\n{barrier}\nmov dptr,#_x\n'
            self.assertEqual(step_dptr(body), body)

    def test_share_only_straight_line_exits(self):
        tail = 'dec sp\n\tdec sp\n\tret'
        first = CODE + function('a', 'sjmp 00100$\n00100$:\n\t' + tail)
        second = CODE + function('b', tail)
        out = share_tails({'a': first, 'b': second}, set())
        self.assertIn('00100$:\n__pqtail0 == .', out['a'])
        self.assertIn('ljmp\t__pqtail0', out['b'])
        self.assertNotIn('dec sp', out['b'])
        for body in ('dec sp\n00100$:\n\tdec sp\n\tret', 'lcall _local\n\tret',
                     'mov dptr,#_local\n\tret', 'mov dpl,r5\n\tret'):
            units = {'a': CODE + function('a', body), 'b': CODE + function('b', body)}
            self.assertEqual(share_tails(units, set()), units)

    def test_opaque_blocks(self):
        tail = 'mov dptr,#_x\n\tmov dptr,#_x\n\tdec sp\n\tdec sp\n\tret'
        for prefix in ('; naked function:', '; __endasm;', 'jmp @a+dptr', '.db 00102$', 'entry::'):
            body = prefix + '\n\t' + tail
            src = '.globl _main\n' + CODE + function('main', body)
            self.assertEqual(optimize({'m': src}, ['empty', 'step', 'tails'])['m'], src)
        units = {'a': CODE + function('a', tail), 'b': CODE + function('b', 'ar7 = 0x0f\n\t' + tail)}
        self.assertEqual(share_tails(units, set()), units)


class TestPageTransfers(unittest.TestCase):
    def test_2k_boundary(self):
        for pc, target, expected in [(0x7fe, 0x801, 'lcall'), (0x7ff, 0x803, 'lcall'),
                                     (0x800, 0x700, 'lcall'), (0x800, 0x804, 'acall'),
                                     (0x7fd, 0x800, 'acall')]:
            branch = dict(plan({0: Branch(pc, target, 'lcall', '_f')}))[0]
            self.assertEqual(branch.op, expected)
            self.assertEqual(branch.target, target - (expected == 'acall' and target > pc))

    def test_recheck_after_another_branch_stays_long(self):
        # The first branch crosses a page. Keeping its extra byte puts
        # the second branch's target back on the next page.
        branches = {1: Branch(0x700, 0x900, 'lcall', '_f'), 2: Branch(0x750, 0x801, 'ljmp', '00100$')}
        self.assertEqual(dict(plan(branches)), branches)

    def test_decode_upper_address_bits(self):
        rows = '      001020 B1 34            [24]  42 \tacall\t_helper\n'
        self.assertEqual(dict(listing(rows))[42], Branch(0x1020, 0x1534, 'acall', '_helper'))

    def test_verify_detects_wrong_or_missing_target(self):
        with TemporaryDirectory() as directory:
            wide = Path(directory) / 'x.wide.asm'
            link = wide.with_suffix('.map')
            link.write_text('CSEG 00000000 00000200\n')
            wide.write_text(CODE + function('main', 'lcall _f\n\tret'))
            wide.with_suffix('.rst').write_text('      000100 12 01 04 [24]  5 \tlcall\t_f\n')
            relax(link, [wide], set(), False)
            self.assertIn('acall', (wide.parent / 'x.asm').read_text())
            final = wide.parent / 'x.rst'
            final.write_text('      000100 31 03 [24]  5 \tacall\t_f\n')
            relax(link, [wide], set(), True)
            for bad in ('', '      000100 31 04 [24]  5 \tacall\t_f\n'):
                final.write_text(bad)
                with self.assertRaises(ValueError):
                    relax(link, [wide], set(), True)
