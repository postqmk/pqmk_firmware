# SPDX-License-Identifier: GPL-2.0-or-later
"""Only a simulator training image can use the space before the SH68F90 journal."""
import os
import subprocess
import tempfile
import unittest
from pathlib import Path


class ProfileLimitTest(unittest.TestCase):
    def test_code_limit(self):
        platform = Path(__file__).with_name('platform.mk').resolve()
        rules = f'''MCU := SH68F90
include {platform}
limits:
\t@echo $(MCC51_LDFLAGS)
\t@echo $(SDCC_LDFLAGS)
'''
        with tempfile.TemporaryDirectory() as work:
            for flags, limit in [('', '0xc000'), ('--profile stored.profile', '0xc000'), ('--profile-map map', '0xce00')]:
                with self.subTest(flags=flags):
                    env = dict(os.environ, MCC51_LDFLAGS=flags, SDCC_LDFLAGS='', MAKEFLAGS='')
                    result = subprocess.check_output(['make', '-s', '-f', '-', 'limits'], input=rules, text=True, cwd=work, env=env)
                    mcc51, sdcc = result.splitlines()
                    self.assertIn('--code-size ' + limit, mcc51)
                    self.assertIn('--code-size 0xc000', sdcc)
