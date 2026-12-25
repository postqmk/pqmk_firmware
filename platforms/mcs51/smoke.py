# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the default Onekey image in SDCC's uCsim (s51)."""
import re
import subprocess
from pathlib import Path


def main():
    image = Path('.build/handwired_onekey_mcs51_default.hex')
    symbols = image.with_suffix('.map').read_text()

    def address(name):
        match = re.search(rf'^D:\s+([0-9a-fA-F]+)\s+_{name}\s', symbols, re.MULTILINE)
        if not match:
            raise SystemExit(f'Missing XRAM symbol {name}')
        return int(match[1], 16)

    # onekey.c overrides keyboard_post_init_kb and sets all four debug flags.
    debug = address('debug_config')
    report = address('mcs51_report')
    commands = ['step 200000', f'dx {debug} {debug}']
    for pins in (0xff, 0xfd, 0xff):
        commands += [f'set hw port[1] {pins}', 'step 220000', f'dx {report} {report + 7}']
    commands.append('quit')
    result = subprocess.run(
        ['s51', '-q', '-b', '-t', '52', '-c', '-', str(image)],
        input='\n'.join(commands) + '\n', text=True, capture_output=True, check=True, timeout=15,
    )

    def reads(addr, count):
        pattern = rf'^0x{addr:04x} ((?:[0-9a-f]{{2}} ){{{count}}})'
        return [bytes.fromhex(value) for value in re.findall(pattern, result.stdout, re.MULTILINE | re.IGNORECASE)]

    if reads(debug, 1) != [b'\x0f']:
        raise SystemExit('Onekey startup override failed\n' + result.stdout)
    if reads(report, 8) != [bytes(8), bytes.fromhex('00 00 04 00 00 00 00 00'), bytes(8)]:
        raise SystemExit('Expected idle, KC_A, idle\n' + result.stdout)
    print('Passed Onekey startup override, KC_A press and release')


if __name__ == '__main__':
    main()
