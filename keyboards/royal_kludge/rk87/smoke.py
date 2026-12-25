# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise either RK87-family HEX with injected switch levels and USB events."""
import argparse
import hashlib
import json
import re
import subprocess
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('board', choices=('tri_mode', 'sink87g_rgb'))
group = parser.add_mutually_exclusive_group()
for name in ('wired', 'wireless', 'pqp'):
    group.add_argument('--' + name, dest='keymap', action='store_const', const=name, help=f'Exercise the {name} keymap')
parser.set_defaults(keymap='default')
parser.add_argument('--sleep-check-ms', type=int, default=65536,
                    help='idle time between the configured Sleep and Stop thresholds (256 ms steps)')
parser.add_argument('--actions', action='store_true', help='Test the dual-role fixture described in readme.md')
args = parser.parse_args()
SINK = args.board == 'sink87g_rgb'
RADIO_MODEL = b'Sink87G' if SINK else b'RK87'
RADIO_NAMES = [('name', 0, RADIO_MODEL + b' BLE'), ('name', 1, RADIO_MODEL + b' Classic')]
NAME_FINGERPRINT = 0xd1303fc9 if SINK else 0x78d5eef9
WIRELESS = args.keymap != 'wired'
TARGET = f'royal_kludge_rk87_{args.board}_{args.keymap}'
CHANNELS = (1, 2, 3, 0)
INITIAL_P7 = 'set mem sfr 0xf8 255' if SINK else 'set mem sfr 0xf8 223'
CABLE_IN = 'expression sfr[176]|=16' if SINK else 'expression sfr[248]|=32'
CABLE_OUT = 'expression sfr[176]&=239' if SINK else 'expression sfr[248]&=223'
CS_PORT, CS_DIR, CS_MASK = (0xf8, 0xd1, 0x20) if SINK else (0xb0, 0xe5, 0x10)
OTHER_CS_OUTPUT = 'sfr[0xe5]&16' if SINK else 'sfr[0xd1]&32'
CS_DELAY, ACK_ATTEMPTS, ACK_DELAY = (53, 100, 20) if SINK else (10, 60, 30)
MOSI_OUTPUT, CS_OUTPUT, CS_HIGH = 1 << 16, 1 << 17, 1 << 18
BUILD = Path('.build')
# Expected HID usages in drive order. E0-E7 denote modifier bits, FF is Fn.
KEYS = bytes.fromhex("""
    29 35 2b 39 e1 e0    00 1e 14 04 1d e3    3a 1f 1a 16 1b e2
    3b 20 08 07 06 00    3c 21 15 09 19 00    3d 22 17 0a 05 2c
    3e 23 1c 0b 11 00    3f 24 18 0d 10 00    40 25 0c 0e 36 e6
    41 26 12 0f 37 ff    42 27 13 33 38 65    43 2d 2f 34 00 00
    44 2e 30 00 00 00    45 2a 31 28 e5 e4    46 49 4c 00 00 50
    47 4a 4d 00 52 51    48 4b 4e 00 00 4f
""")
DRIVES = [(0xc0, n) for n in range(8)] + [(0x88, n) for n in (0, 1, 2, 7)] + [(0xb0, n) for n in (0, 2, 3, 5, 6)]


def number_breakpoints(cmd):
    """Map the script's breakpoint numbers to s51's.

    Scripts number breakpoints in creation order, one per break or tbreak.
    A break may list several addresses, one per copy of inlined code; s51
    numbers each and never reuses a number. Commands and deletes then
    apply to every copy.
    """
    real, numbers, placed, result = 0, {}, set(), []
    for line in cmd:
        words = line.split(' ', 2)
        if words[0] in ('break', 'tbreak'):
            addresses = words[1].split(',') if len(words) == 2 and words[1].startswith('0x') else [None]
            numbers[len(numbers) + 1] = list(range(real + 1, real + 1 + len(addresses)))
            real += len(addresses)
            for address in addresses:
                if address:
                    if words[0] == 'break' and int(address, 16) in placed:
                        raise SystemExit(f'Two breakpoints at {address}')
                    placed.add(int(address, 16))
                result.append(f'{words[0]} {address}' if address else line)
        elif words[0] == 'commands':
            result.extend(' '.join([words[0], str(n)] + words[2:]) for n in numbers[int(words[1])])
        elif words[0] == 'delete':
            result.append('delete ' + ' '.join(str(n) for w in words[1:] for n in numbers[int(w)]))
        else:
            result.append(line)
    return result


# The SH68F90's second data pointer: DPL1 0x84, DPH1 0x85, selected by
# INSCON (0x86) bit 0. Generic s51 models it as "multi DPTR, SFR style".
# Set the selector after both pointer bytes. The high address byte of
# paged MOVX comes from XPAGE instead of the standard 8051 port latch.
SH68F90_CONFIG = [
    'expression cpu_movxri_addr=0xf7',
    'expression cpu_mask_mdps=1',
    'expression cpu_aof_mdps1l=0x84',
    'expression cpu_aof_mdps1h=0x85',
    'expression cpu_aof_mdps=0x86',
]


def simulate(cmd):
    with tempfile.NamedTemporaryFile(mode='w') as script:
        script.write('\n'.join(SH68F90_CONFIG + number_breakpoints(cmd)) + '\n')
        script.flush()
        result = subprocess.run(
            ['s51', '-q', '-b', '-t', '52', '-c', '-', str(BUILD / f'{TARGET}.hex')],
            input=f'exec "{script.name}"\n', text=True, capture_output=True, check=True, timeout=60,
        )
    output = result.stdout
    if 'Parser error' in output:
        raise SystemExit('s51 rejected a simulator command')
    return output


def option(name, default):
    """A numeric option from the recorded build flags, or its default."""
    mcc51 = 'mcc51_program' in (BUILD / f'{TARGET}.map').read_text()
    flags = (BUILD / f'obj_{TARGET}' / ('mcc51.txt' if mcc51 else 'sdcc.txt')).read_text()
    found = re.search(rf'(?<!\S)-D{name}=(\d+)(?!\S)', flags)
    return int(found[1]) if found else default


def enabled(option):
    """Whether the build defines an option, from its recorded flags.

    A whole-program compiler inlines or renames functions, so a missing
    symbol must never decide that a feature needs no test.
    """
    mcc51 = 'mcc51_program' in (BUILD / f'{TARGET}.map').read_text()
    flags = (BUILD / f'obj_{TARGET}' / ('mcc51.txt' if mcc51 else 'sdcc.txt')).read_text()
    if '-DQMK_KEYBOARD' not in flags:
        raise SystemExit('No recorded build options')
    return re.search(rf'(?<!\S)-D{option}(?:=\S+)?(?!\S)', flags) is not None


# Held Keys is always last, immediately after the optional slot editor.
SLOT_MODE = 51


def wave_mode(symbols):
    return 13 if 'mcc51_program' in symbols else 3


def rgb_enabled(mode):
    return mode * 4 + 1


def host_key(n):
    # Q/W/E select Bluetooth 1-3, R selects the dongle, T selects USB.
    return 6 * n + 2


def instructions():
    """Relocated instructions, independent of which unit owns inlined code."""
    # ASxxxx omits the space after the cycle count at line 10000.
    pattern = r'^ +([A-F0-9]+) (?:[A-F0-9]{2} +)+\[\d+\]\s*\d+\s+([^;\n]+)'
    # Only use modules from the final link. The object tree may still
    # contain preliminary listings and modules from a different compiler.
    for module in (BUILD / f'{TARGET}.lk').read_text().splitlines():
        if not module.endswith('.rel'):
            continue
        rst = Path(module).with_suffix('.rst')
        for pc, op in re.findall(pattern, rst.read_text(), re.MULTILINE):
            yield pc, ' '.join(op.split()).replace(', ', ',')
        yield None, ''  # Never match across translation units.


def probe(name, *sequence, at=0):
    """Match one instruction sequence, rejecting missing or ambiguous sites."""
    matches = copies(name, *sequence, at=at).split(',')
    if len(matches) != 1:
        raise SystemExit(f'Expected one {name} probe, found {matches}')
    return matches[0][2:]


def copies(name, *sequence, at=0):
    """Match every copy of an inlined sequence, as a break address list."""
    matches = [OPS[i + at][0] for i in range(len(OPS) - len(sequence) + 1)
               if all(re.fullmatch(pattern, OPS[i + j][1]) for j, pattern in enumerate(sequence))]
    if not matches:
        raise SystemExit(f'Expected a {name} probe, found none')
    return ','.join(f'0x{pc}' for pc in matches)


OPS = list(instructions())


def check_clock_delays(loop):
    listing = (BUILD / f'obj_{TARGET}' / 'platforms/mcs51/sh68f90/platform.rst').read_text()
    delay = listing.split('_sh68f90_delay_iterations:')[1].split('ret\n')[0]
    if len(re.findall(r'^ +[A-F0-9]+ 00 +.*\bnop$', delay, re.MULTILINE)) != 23:
        raise SystemExit('Expected 23 NOPs per delay iteration')
    # Sample CLKCON and PLLCON at each watchdog write, including counter wraps.
    kick = re.search(r'^ +([A-F0-9]+) .*?mov\s+_RSTSTAT,\s*a$', delay, re.MULTILINE)[1]
    output = simulate([
        INITIAL_P7, 'set mem sfr 0x88 56',
        f'break 0x{loop}', f'break 0x{kick}',
        'commands 2 expression /x (0xab0000|(sfr[0xb2]<<8)|sfr[0xbc]);run',
        'run', 'quit',
    ])
    if re.findall(r'^ab([0-9a-f]{4})$', output, re.MULTILINE) != ['0800'] * 350 + ['0802'] * 533 + ['0c03'] * 250:
        raise SystemExit('Unexpected oscillator, PLL or post-switch delay')
    print('Passed oscillator, PLL and post-switch delay counts.')


def check_timer(loop):
    # Freeze Timer 2 and run real foreground passes. Cross the 16-bit
    # wrap, both sides of 1 ms and a long gap with identical high bytes.
    epoch = data_object('epoch', 'platforms/mcs51/sh68f90/platform')
    count = data_object('timer_count')
    cmd = [INITIAL_P7, 'set mem sfr 0x88 56', f'break 0x{loop}', 'run',
           'set mem sfr 0xc8 0']
    expected = []
    for start, elapsed in [(0xfff0, 16), (0x00ff, 1), (0, 1791), (0, 1999),
                           (0, 2000), (0xfff0, 1999), (0xfff0, 2000), (0x80f0, 65535)]:
        now = (start + elapsed) & 0xffff
        cmd.extend([f'expression {epoch(0)}={start & 255}', f'expression {epoch(1)}={start >> 8}',
                    f'expression {count()}=0', f'set mem sfr 0xcc {now & 255} {now >> 8}', 'run',
                    f'expression /x (0xab000000|({count()}<<16)|({epoch(1)}<<8)|{epoch(0)})'])
        ms = elapsed // 2000
        expected.append((ms << 16) | ((start + ms * 2000) & 0xffff))
    actual = [int(x, 16) for x in re.findall(r'^ab([0-9a-f]{6})$', simulate(cmd + ['quit']), re.M)]
    if actual != expected:
        raise SystemExit(f'Timer 2 rollover or fractional tick mismatch: {actual} != {expected}')
    print('Passed Timer 2 rollover, millisecond boundary and fractional ticks.')


def check_bootmagic(loop, sense):
    # The ISP is outside the HEX. Stop at its entry, before executing it.
    for name, mask in [('Esc', 1), ('Grave', 2)]:
        cmd = [
            INITIAL_P7, 'set mem sfr 0x88 56',
            f'break 0x{loop}', 'break 0xff00', f'break {sense}',
            f'commands 3 expression sfr[0xf8]=255^((sfr[192]&1)?0:{mask});run',
            'run',
            # Record A, B and the global interrupt enable bit in one value.
            'expression /x (0xab000000|(sfr[224]<<16)|(sfr[240]<<8)|(sfr[168]&128))',
            'quit',
        ]
        output = simulate(cmd)
        stop = re.search(r'Stop at 0x([0-9a-f]+):', output, re.IGNORECASE)
        expected = 0xff00 if name == 'Esc' else int(loop, 16)
        if not stop or int(stop[1], 16) != expected:
            raise SystemExit(f'Unexpected startup path with {name} held')
        if name == 'Esc' and not re.search(r'^ab5aa500$', output, re.MULTILINE | re.IGNORECASE):
            raise SystemExit('Incorrect ISP handoff registers')
    print('Passed Esc Bootmagic handoff and normal boot with Grave held.')


def trace_radio(cmd, symbols):
    # Capture MOSI on each rising edge, toggle ACK at deselect, and
    # supply a four-byte status response MSB first on MISO.
    # Init also raises CS and SCK. Match only the CS/WAKE pair and
    # the clock edge following the MOSI bit, wherever they were inlined.
    deselect = probe('CS release', 'setb _radio_cs', 'setb _radio_wake')
    clock = probe('SPI write', 'mov _radio_mosi,c', 'setb _radio_clock', at=1)
    miso = probe('SPI read', 'jn?b _radio_miso,.*|mov c,_radio_miso')
    delay = re.search(r'C:\s+([0-9A-F]+)\s+_sh68f90_delay_iterations\s', symbols)[1]
    cmd.extend([
        'break 0x' + deselect,
        # Withhold the first wake ACK to exercise the full retry loop.
        'set mem xram 8225 0',
        'commands 3 expression sfr[176]=sfr[176]^xram[8225];expression xram[8225]=2;expression /x 0xddff;run',
        'break 0x' + clock,
        'commands 4 expression /x (0xdd00|((sfr[128]>>4)&1));run',
        'break 0x' + miso,
        'commands 5 expression sfr[128]=(sfr[128]&247)|xram[8192+xram[8224]];expression xram[8224]=(xram[8224]+1)&31;run',
        'set mem xram 8224 0',
        # Trace DPTR, MOSI direction, CS direction and CS level. Also
        # flag any drive on the other board's CS pin (bit 19).
        f'break 0x{delay}',
        (
            f'commands 6 expression /x (0xde000000|((sfr[0xe1]&16)<<12)|'
            f'((sfr[{CS_DIR}]&{CS_MASK})?0x20000:0)|((sfr[{CS_PORT}]&{CS_MASK})?0x40000:0)|'
            f'(({OTHER_CS_OUTPUT})?0x80000:0)|'
            '(sfr[0x83]<<8)|sfr[0x82]);run'
        ),
    ])

    # Synchronize with the first status byte. The breakpoint at MISO
    # auto-resumes, so stop on the falling edge just before that read.
    i = next(i for i, (pc, _) in enumerate(OPS) if pc == miso)
    for pc, op in reversed(OPS[:i]):
        if not pc or op == 'setb _radio_clock':
            break
        if op == 'clr _radio_clock':
            return pc
    raise SystemExit('Missing falling edge before SPI read')


def radio_reply(cmd, channel, bars=10, state=0x18):
    # Sink87G with its receiver on channel zero replies BB 98 A5 18.
    flags = ((bars & 1) << 7) | (channel << 5) | state
    meta = 0xa0 | (bars >> 1)
    reply = bytes([0xbb, (0x55 - meta - flags) & 255, meta, flags])
    bits = ''.join(f'{byte:08b}' for byte in reply)
    cmd.append('set mem xram 8192 ' + ' '.join('8' if bit == '1' else '0' for bit in bits))


def radio_events(output, standby=False):
    bits = ''
    events = []
    expected_delays = []
    pressed = media = False
    for sample in re.findall(r'^(?:dd(00|01|ff)|df1234)$', output, re.MULTILINE):
        if not sample:
            events.append(('online', 0))
            continue
        if sample != 'ff':
            bits += sample[1]
        elif bits:
            first_write = not expected_delays
            write = CS_OUTPUT | MOSI_OUTPUT
            expected_delays.extend([write | CS_HIGH | 1, write | CS_HIGH | 3, write | CS_DELAY])
            expected_delays.extend([write | 2] * (2 * len(bits)))
            if first_write:
                expected_delays.extend([CS_HIGH | ACK_DELAY] * ACK_ATTEMPTS)
            frame = int(bits, 2).to_bytes(len(bits) // 8, 'big')
            bits = ''
            if frame[0] != 0xaa or frame[1] + 3 != len(frame) or sum(frame) % 256 != 0x55:
                raise SystemExit(f'Bad SPI frame {frame.hex()}')
            if frame[2] == 8:
                if len(frame) != 32 or frame[4] > 26 or any(frame[5 + frame[4]:-1]):
                    raise SystemExit(f'Bad name payload {frame.hex()}')
                events.append(('name', frame[3], frame[5:5 + frame[4]]))
            if frame[2] == 6:
                events.append(('idle', frame[3]))
            if frame[2] == 1:
                events.append(('pair' if frame[3] else 'link', frame[4]))
            if frame[2] == 2 and (pressed or frame[4]):
                events.append(('key', frame[4]))
                pressed = bool(frame[4])
            if frame[2] == 5 and (media or frame[9]):
                events.append(('media', int.from_bytes(frame[9:11], 'little')))
                media = bool(frame[9])
        else:
            expected_delays.extend([CS_OUTPUT | CS_HIGH | 223, CS_OUTPUT | 3] + [CS_OUTPUT | 2] * 64)
    delays = [int(value, 16) for value in re.findall(r'^de0([0-9a-f]{5})$', output, re.MULTILINE)]
    # Matrix deselection waits two iterations with CS released.
    if (CS_HIGH | 2) not in delays:
        raise SystemExit('Missing RK87 matrix settling delay')
    delays = [value for value in delays if value != (CS_HIGH | 2)]
    if standby:
        resume = [CS_HIGH | x for x in (5, 33, 5)]
        if [x for x in delays if x in resume] != resume * 8:
            raise SystemExit('Incorrect warm PLL delays')
        delays = [x for x in delays if x not in resume]
    if delays != expected_delays:
        at = next((i for i, (a, b) in enumerate(zip(delays, expected_delays)) if a != b),
                  min(len(delays), len(expected_delays)))
        raise SystemExit(f'Unexpected radio delay, chip select or MOSI direction at {at}: '
                         f'got {[hex(x) for x in delays[at:at + 4]]}, '
                         f'expected {[hex(x) for x in expected_delays[at:at + 4]]}')
    return events


def pwm_stub(cmd, loop, pc, count):
    jump = [2, int(loop, 16) >> 8, int(loop, 16) & 255]
    # JNB EA skips the vector while lights are off or saving settings.
    # Alternate register banks: the clock delay runs on bank 1 with
    # interrupts enabled. MOV PSW,#bank; LCALL 0x0043.
    calls = [b for n in range(count) for b in (0x75, 0xd0, 8 * ((n + 1) % 2), 0x12, 0, 0x43)] + [0x75, 0xd0, 0]
    stub = [0x30, 0xaf, len(calls)] + calls + jump
    cmd.append(f"set mem rom {pc} " + " ".join(map(str, stub)))


def advance_timer(cmd, timer, steps):
    """Advance the 32-bit millisecond counter in steps of 256 ms."""
    # Write high bytes first so each expression sees the original lower
    # bytes. Losing a carry here can turn a blink timeout into deep sleep.
    total = f'(({timer(2)}<<8)+{timer(1)}+{steps})'
    cmd.extend([f'expression {timer(3)}=({timer(3)}+({total}>>16))&255',
                f'expression {timer(2)}=({total}>>8)&255',
                f'expression {timer(1)}=({timer(1)}+{steps})&255'])


def save_delay_ms():
    eeprom = (Path(__file__).parents[3] / 'platforms/mcs51/sh68f90/eeprom_sh68f90.c').read_text()
    return int(re.search(r'SAVE_DELAY_MS\s*=\s*(\d+)', eeprom)[1])


def settle_startup(cmd, timer, scan):
    # The first journal save restarts PWM. Advance the firmware clock past
    # its deadline, then let the foreground service it before the first IRQ.
    scan([], 1)
    advance_timer(cmd, timer, (save_delay_ms() + 255) // 256)
    scan([], 2)


def check_reboot(cmd, loop, sense, scan, setup, timer):
    # s51 has no OVL reset. Stop before fetching A5 and check detach and EA.
    sites = []
    for module in (BUILD / f'{TARGET}.lk').read_text().splitlines():
        if module.endswith('.rel'):
            sites.extend(re.findall(r'^ +([A-F0-9]+) A5\s+\d+\s+\.db\s+0xa5\b',
                                    Path(module).with_suffix('.rst').read_text(), re.M | re.I))
    if len(sites) != 1:
        raise SystemExit(f'Expected one SH68F90 reset site, got {sites}')
    cmd[:] = [INITIAL_P7, 'set mem sfr 0x88 56', f'break 0x{loop}', 'run',
              f'break {sense}', f'break 0x{sites[0]}',
              'commands 3 expression /x (0xabcd0000|sfr[0x91]|(sfr[0xa8]&128));pc 0']
    setup('00 09 01 00 00 00 00 00')
    start = cmd.copy()
    scan([59])
    scan([59, 85])  # Fn + Insert
    if 'abcd0000' not in simulate(cmd + ['quit']).splitlines():
        raise SystemExit('QK_REBOOT failed to detach USB and request an OVL reset')
    print('Passed QK_REBOOT to OVL reset instruction.')
    cmd[:] = start
    for wait, release in [(1, [59]), (21, [79])]:
        scan([59])
        scan([59, 79])  # Fn + Backspace
        advance_timer(cmd, timer, wait)
        scan(release)
        scan([])
    scan([59])
    scan([59, 79])
    advance_timer(cmd, timer, 21)
    cmd.append('expression /x 0xabcd1234')
    scan([59])
    markers = re.findall(r'^abcd[0-9a-f]{4}$', simulate(cmd + ['quit']), re.M)
    if markers != ['abcd1234', 'abcd0000']:
        raise SystemExit(f'Incorrect settings reset guard: {markers}')
    print('Passed settings reset hold, early release and cancellation.')


def check_qk_boot(cmd, loop, sense, scan, setup, timer):
    # Stop at the original ISP entry. Record its arguments and the PWM state
    # even if a partial chord or an inactive USB link entered it early.
    cmd[:] = [
        'expression uart0_on=0', INITIAL_P7, 'set mem sfr 0x88 56',
        f'break 0x{loop}', 'run', f'break {sense}', 'break 0xff00',
        'commands 3 expression /x (0xab000000|(sfr[224]<<16)|(sfr[240]<<8)|(sfr[168]&128));'
        'expression /x (0xac00|xram[0xff80]|xram[0xff86]|xram[0xff8c])',
    ]
    settle_startup(cmd, timer, scan)
    setup('00 09 01 00 00 00 00 00')
    fn, shift, esc = 59, 82, 0
    for keys in ([fn], [], [esc], [], [shift], [shift, esc], []):
        scan(keys)
    if WIRELESS:
        # Keep USB configured while selecting the dongle. Then select
        # USB again but let the bus activity expire before the next chord.
        for host in (host_key(4), host_key(5)):
            cmd.append('set mem sfr 0x92 8')
            scan([fn])
            scan([fn, host])
            scan([])
            if host == host_key(5):
                advance_timer(cmd, timer, 8)
            scan([fn])
            scan([fn, esc])
            scan([])

    # Resume bus traffic and press Esc last. The PWM build must stop its
    # active row scanner during shutdown before handing the pins to ISP.
    pwm = enabled('RK87_PWM')
    cmd.extend(['set mem sfr 0x92 8', 'run'])
    if pwm:
        pwm_stub(cmd, loop, 0xf200, 18)
        cmd.extend(['set mem xram 0xff80 165', 'run'])
        scan([fn], 0)
        for _ in range(6):
            cmd.extend(['run 0xf200', 'run'])
    else:
        scan([fn])
    cmd.append('expression /x (0xad0000|(sfr[168]<<8)|sfr[169])')
    scan([fn, esc], 0)
    if pwm:
        cmd.append('run 0xf200')
    # Wait for the entry breakpoint, bounding a missing handoff to 100 polls.
    cmd.extend(['delete 1', f'break 0x{loop} 100', 'run', 'quit'])
    output = simulate(cmd)
    markers = re.findall(r'^a[bd][0-9a-f]+$', output, re.M)
    if markers != ['ad8002' if pwm else 'ad0000', 'ab5aa500'] or (pwm and 'ac00' not in output.splitlines()):
        raise SystemExit(f'Incorrect QK_BOOT chord, ISP registers or PWM shutdown: {markers}')
    print('Passed Fn + Esc, partial chords and QK_BOOT handoff.')


def check_scan_window(cmd):
    # Watch the real sense inputs on both reads, including the idle LED
    # slot. Two frames catch a cursor that accidentally resets at swap.
    trace = cmd + ['commands 2 expression /x (0xab000000|(sfr[192]<<16)|((sfr[136]&135)<<8)|(sfr[176]&109));run']
    trace += ['run 0xf100', 'expression /x 0xab000000'] * 36
    readings = [int(x, 16) for x in re.findall(r'^ab([0-9a-f]{6})$', simulate(trace + ['quit']), re.M)]
    drives = [0xff876d ^ (1 << ({192: 16, 136: 8, 176: 0}[port] + bit)) for port, bit in DRIVES]
    if not readings or readings[0] not in drives:
        raise SystemExit('Missing initial matrix drive during PWM')
    first = drives.index(readings[0])
    expected = []
    for slot in range(36):
        for i in range(4):
            expected.extend([drives[(first + 4 * slot + i) % len(drives)]] * 2)
        expected.append(0)  # End of slot.
    if readings != expected:
        raise SystemExit('Expected four consecutive double reads per PWM slot')
    print('Passed continuous four-row scans across two LED frames.')


def check_pwm(cmd, symbols, loop, sense, scan, setup, xpage):
    # Generic s51 lacks the PWM timer. Supply an overflow, then call the
    # actual vector from a scratch ROM stub. Check next-slot duty registers
    # and the currently selected common separately (one-slot pipeline).
    cmd[:] = [
        "expression uart0_on=0",
        INITIAL_P7,
        "set mem sfr 0x88 56",
        f"break 0x{loop}",
        "run",
        f"break {sense}",
    ]
    # Only the PWM stress replay needs instant solid red, blue and held
    # presets. Simulate a saved map with the old Fn+7/8/9 bindings. All
    # other suites exercise the unmodified factory map.
    keymaps = int(re.search(r'(?m)^C:\s+([0-9A-Fa-f]+)\s+_keymaps\b', symbols)[1], 16)
    for pos, code in ((43, 0x7e45), (49, 0x7e46), (55, 0x7e47)):
        cmd.insert(0, f'set mem rom {keymaps + 2 * (len(KEYS) + pos)} {code & 255} {code >> 8}')
    timer = data_object('timer_count')
    settle_startup(cmd, timer, scan)
    setup("00 09 01 00 00 00 00 00")
    cmd += ["set mem sfr 0xf7 3", "set mem xram 0xff80 165", "set mem sfr 0x92 8", "run"]
    pwm_stub(cmd, loop, 0xf100, 1)
    pwm_stub(cmd, loop, 0xf200, 18)
    # DRVCON authorizes only the very next write. Check the linked code.
    for port, unlock in enumerate(('05', '45', '85'), 1):
        copies(f'P{port} drive strength', f'mov _DRVCON,#0x{unlock}', f'mov _P{port}DRV,#0x00')
    check_scan_window(cmd)
    if xpage:
        check_paged_stream(cmd)
    want = []

    def sample(expr, value):
        cmd.append(f"expression /x (0xab000000|({expr}))")
        want.append(value)

    sample("sfr[0xf7]", 3)
    sample("sfr[168]<<8|sfr[169]", 0x8002)
    for i in range(3):
        sample(
            f"xram[{0xFF80 + 6 * i}]<<16|xram[{0xFF9C + i}]<<8|xram[{0xFF98 + i}]", ((0x8D if i else 0xCD) << 16) | 167
        )

    usb = True

    def advance(pressed, n):
        scan(pressed, 0)
        for _ in range(n):
            # A journal write stops PWM. Supply the next startup wrap.
            cmd.append("expression xram[0xff80]|=(xram[0xff80]==0x85?32:0)")
            cmd.append("run 0xf200")
            if usb:
                cmd.extend(["set mem sfr 0x92 8", "set mem sfr 0x9a 0"])
            cmd.append("run")

    # A settings change is saved SAVE_DELAY_MS later, which restarts PWM.
    # Starting from off writes settings again within 14 advances, and a
    # restart needs 20 advances to show a frame. Time 40 advances to size
    # the settle after a change; never shorter than 90 advances.
    clock = f'(({timer(1)}<<8)|{timer()})'
    mark = len(cmd)
    cmd.append(f'expression /x (0xac000000|{clock})')
    advance([], 40)
    cmd.append(f'expression /x (0xac000000|{clock})')
    start, end = (int(v, 16) for v in re.findall(r'^ac00([0-9a-f]{4})$', simulate(cmd + ['quit']), re.M)[-2:])
    del cmd[mark:]
    delay = save_delay_ms()
    saved = max(90, -(-40 * delay // max(1, (end - start) & 0xffff)) + 14 + 20 + 4)

    def tap(key):
        advance([59], 4)
        advance([59, key], 4)
        advance([], 4)

    def frame(g, r, b, pressed=None, settle=44, full=False):
        advance(pressed or [], settle)
        sample("sfr[168]<<8|sfr[169]", 0x8002)
        # A foreground journal commit clears XPAGE. Seed it after settling.
        cmd.append("set mem sfr 0xf7 3")
        for row in range(18):
            # Poison high duty bytes so a skipped zero write is observable.
            cmd.extend(["fill xram 0xffe8 0xfff9 255", "run 0xf100"])
            sample("sfr[0xf7]", 3)
            sample("|".join(f"xram[{0xffe8 + i}]" for i in range(18)), 0)
            common = 0xFF876D
            if row:
                port, bit = DRIVES[row - 1]
                common ^= 1 << ({192: 16, 136: 8, 176: 0}[port] + bit)
            sample("sfr[192]<<16|((sfr[136]&135)<<8)|(sfr[176]&109)", common)
            for col, first in enumerate((12, 15, 6, 9, 3, 0)):
                green = g if pressed is None or row * 6 + col in pressed else 0
                lit = row < 17 and KEYS[row * 6 + col]
                base = 0xFFD0 + first
                duty = (green << 16 | r << 8 | b) if lit else 0
                if full and not SINK and (row, col) == (16, 4):
                    duty = 96
                sample(f"xram[{base}]<<16|xram[{base + 1}]<<8|xram[{base + 2}]", 0x282828 + duty)

    if 'mcc51_program' in symbols:
        # Check the six effects after Cycle Left Right, then wrap
        # from Held Keys to solid using the actual shortcut.
        start_fx = len(cmd)
        rgb = data_object('rgb_matrix_config')
        wave = wave_mode(symbols)
        cmd.append(f"expression {rgb()}={rgb_enabled(wave)}")
        expected_modes = list(range(wave + 1, wave + 7)) + [1]
        for mode in expected_modes:
            if mode == 1:
                tap(55)
            tap(90)
            advance([], saved)
            cmd.append(f'expression /x (0xaf0000|{rgb()})')
            for _ in range(18):
                cmd.extend(['run 0xf100', 'expression /x (0xad000000|(xram[0xffdf]<<16)|(xram[0xffe0]<<8)|xram[0xffe1])'])
        effects = simulate(cmd + ['quit'])
        modes = [int(x, 16) for x in re.findall(r'^af([0-9a-f]{4})$', effects, re.M)]
        pixels = re.findall(r'^ad([0-9a-f]{6})$', effects, re.M)
        if modes != [rgb_enabled(mode) for mode in expected_modes] or len(pixels) != 18 * len(modes) or any(
                all(p == '282828' for p in pixels[i + 1:i + 11]) for i in range(0, 108, 18)):
            raise SystemExit(f'Incorrect extra RGB effects: {modes} {pixels}')
        del cmd[start_fx:]
        print('Passed extra RGB effects and wraparound.')

    if enabled('RGB_MATRIX_SLOT_ENABLE'):
        # Check the emitted GRB triples against physical HID usages, independent
        # of the layout and palette indices used to build the factory image.
        branch = len(cmd)
        expected = []

        def capture_slot(color, usages, overrides=None):
            advance([], saved)
            cmd.append(f'expression /x (0xaf0000|{rgb()})')
            for _ in range(18):
                cmd.append('run 0xf100')
                for offset in range(0xffd0, 0xffe2, 3):
                    cmd.append(f'expression /x (0xad000000|(xram[{offset}]<<16)|(xram[{offset+1}]<<8)|xram[{offset+2}])')
            # PWM triple order within each drive is 5, 4, 2, 3, 0, 1.
            # The last drive has no switches. Index only the named keys.
            lit = {KEYS.index(usage): color for usage in bytes.fromhex(usages)}
            if overrides:
                lit.update({KEYS.index(usage): value for usage, value in overrides.items()})
            expected.extend(lit.get(row * 6 + col, '282828')
                            for row in range(18) for col in (5, 4, 2, 3, 0, 1))

        tap(7)  # Esc, WASD, arrows
        capture_slot('302828', '29 1a 04 16 07 52 50 51 4f')
        tap(13)  # F1-F3, 1-5, Tab, QWER, ASDG, left Shift, B, left Ctrl/Alt
        red_keys = '3a 3b 3c 1e 1f 20 21 22 2b 14 1a 08 15 04 16 07 0a e1 05 e0 e2'
        capture_slot('283028', red_keys)
        tap(19)  # Esc, 1-7, QWERT, ASDFG, C, V
        capture_slot('282830', '29 1e 1f 20 21 22 23 24 14 1a 08 15 17 04 16 07 09 0a 06 19')

        # Fn+Delete outside edit mode must do nothing. Change only A from red
        # to green, save, switch away and reload the mixed pattern.
        for pos in (13, 86, 84):
            tap(pos)
        if SINK:
            # Both active-low lock lamps blink together while editing, even
            # when no host LED report or keypress arrives for a full cycle.
            for _ in range(0, saved, 4):
                advance([], 4)
                cmd.append('expression /x (0xae00|(sfr[128]&192))')
        advance([9], 6)
        advance([], 6)
        for pos in (84, 7, 13):
            tap(pos)
        capture_slot('283028', red_keys, {0x04: '302828'})
        if SINK:
            cmd.append('expression /x (0xae00|(sfr[128]&192))')

        # Reopen the edited slot and explicitly clear it. Check an empty
        # save and ensure that neither Fn nor Delete was painted.
        for pos in (84, 86, 84, 19, 13):
            tap(pos)
        capture_slot('282828', '')
        output = simulate(cmd + ['quit'])
        modes = re.findall(r'^af([0-9a-f]{4})$', output, re.M)
        pixels = re.findall(r'^ad([0-9a-f]{6})$', output, re.M)
        if SINK:
            lamps = re.findall(r'^ae([0-9a-f]{2})$', output, re.M)
            if set(lamps[:-1]) != {'00', 'c0'} or lamps[-1] != 'c0':
                raise SystemExit(f'Incorrect Caps and Win indicator blink or restore: {lamps}')
        if modes != [f'{rgb_enabled(SLOT_MODE):04x}'] * 5 or pixels != expected:
            diff = [(i // 108, i % 108, a, b) for i, (a, b) in enumerate(zip(pixels, expected)) if a != b]
            raise SystemExit(f'Incorrect slot PWM: modes {modes}, {len(pixels)}/{len(expected)} triples, differences {diff[:10]}')
        del cmd[branch:]
        print('Passed all three factory patterns, incremental edits, clear, switching and per-key PWM.')

    frame(8, 0, 0)
    tap(43)  # Fn+7
    # Sample the number row on every pass of the multi-pass repaint.
    # A display refresh may contain either complete color, never both.
    refreshes = 24
    for _ in range(refreshes):
        for row in range(17):
            cmd.extend(["run 0xf100", "expression /x (0xee0000|(xram[0xffdf]<<8)|xram[0xffe0])"])
        cmd.extend(["run 0xf100", "set mem sfr 0x92 8", "set mem sfr 0x9a 0", "run"])
    frame(0, 8, 0, settle=saved)
    tap(49)  # Fn+8
    frame(0, 0, 8, settle=saved)
    tap(94)  # Fn+Up. CIE lightness 104 maps to 30/255, or 11 ticks.
    frame(0, 0, 11, settle=saved)
    tap(95)  # Fn+Down
    frame(0, 0, 8, settle=saved)
    rgb = data_object('rgb_matrix_config')
    for key, speed in ((89, 111), (101, 127)):  # Fn+Left, Fn+Right
        tap(key)
        sample(rgb(4), speed)
    tap(96)  # Pause is a second hue-up key.
    sample(rgb(1), 178)
    tap(98)
    tap(97)  # Fn+Page Up changes hue, Fn+Page Down restores it.
    sample(rgb(1), 178)
    tap(98)
    sample(rgb(1), 170)
    tap(90)  # Next from solid, regardless of which effects are compiled.
    sample(rgb(), rgb_enabled(2))
    tap(55)  # Fn+9 selects Held Keys.
    last = SLOT_MODE + int(enabled('RGB_MATRIX_SLOT_ENABLE')) if 'mcc51_program' in symbols else 4
    sample(rgb(), rgb_enabled(last))
    # Step back to the horizontal rainbow from its immediate successor.
    if 'mcc51_program' in symbols:
        cmd.append(f"expression {rgb()}={rgb_enabled(wave_mode(symbols) + 1)}")
    tap(92)
    sample(rgb(), rgb_enabled(wave_mode(symbols)))
    advance([], 90)
    def read_wave():
        # Sample one horizontal row, from grave through Page Up.
        for row in range(18):
            cmd.append("run 0xf100")
            if row < 17:
                cmd.append("expression /x (0xad000000|(xram[0xffdf]<<16)|(xram[0xffe0]<<8)|xram[0xffe1])")

    read_wave()
    advance([], 24)
    read_wave()
    for row in range(17):
        cmd.append("run 0xf100")
        for col, first in enumerate((12, 15, 6, 9, 3, 0)):
            base = 0xFFD0 + first
            # One component at full brightness, at least one dark.
            channels = [f"xram[{base + i}]" for i in range(3)]
            lit = bool(KEYS[row * 6 + col])
            sample("||".join(f"{ch}==48" for ch in channels), int(lit))
            sample("||".join(f"{ch}==40" for ch in channels), 1)
            sample("||".join(f"{ch}>48||{ch}<40" for ch in channels), 0)
    cmd.append("run 0xf100")
    tap(92)  # Previous effect steps back one effect.
    advance([], 90)
    tap(91)  # Scroll Lock or Home returns to the wave.
    advance([], 90)
    tap(61)  # Fn+0 stops PWM entirely.
    advance([], 20)
    sample("sfr[168]<<8|sfr[169]", 0)
    sample("xram[0xff80]|xram[0xff86]|xram[0xff8c]", 0)
    # Fork the RGB-off replay. Read the actual Q/W/E/R comparators,
    # including dark phases, without relying on the renderer's state.
    branch = len(cmd)
    trace_radio(cmd, symbols)
    usb = False
    cmd.append(CABLE_OUT)
    pwm_stub(cmd, loop, 0xf300, 13)

    captures = []

    def capture_blink(key, period, count):
        # A settings commit briefly blanks PWM. Measure steady blinking
        # only after the mode/brightness and profile saves have settled.
        advance([], saved)
        captures.append((key, period, count))
        # Interleave rendering with short PWM bursts. A full frame of
        # interrupts per main loop makes the displayed edges too coarse
        # to time in s51. Nine loops still end on a frame boundary.
        pwm_stub(cmd, loop, 0xf200, 6)
        for _ in range(count):
            advance([], 9)
            cmd.append(f"expression /x (0xea0000|{clock})")
            cmd.append("run 0xf100")  # First drive, including Tab
            for _ in range(4):
                # Q/W/E/R use PWM triple 2. The old 1/2/3/4 indicators must stay dark.
                cmd.extend(["run 0xf100", "expression /x (0xeb000000|(xram[0xffd6]<<16)|(xram[0xffd7]<<8)|xram[0xffd8])",
                            "expression /x (0xef000000|(xram[0xffdf]<<16)|(xram[0xffe0]<<8)|xram[0xffe1])"])
            cmd.append("run 0xf300")  # Finish all 18 slots.

        pwm_stub(cmd, loop, 0xf200, 18)

    def capture_pairing(key):
        advance([59], 4)
        advance([59, 62], 4)
        advance_timer(cmd, timer, 12)  # Hold Fn+P.
        advance([59, 62], 4)
        capture_blink(key, 200, 40)

    def expect_dark():
        advance([], 50)
        cmd.append("expression /x (0xec00|sfr[168]|sfr[169]|xram[0xff80]|xram[0xff86]|xram[0xff8c])")

    radio_reply(cmd, 0, state=0x10)
    tap(host_key(4))  # Dongle searching with RGB disabled.
    capture_blink(4, 500, 60)
    capture_pairing(4)
    radio_reply(cmd, 0)
    expect_dark()  # Connected
    tap(61)  # Re-enable the effect, then reduce brightness to zero.
    for _ in range(6):
        tap(95)
    cmd.append(f"expression /x (0xed00|({rgb(0)}&1)|{rgb(3)}<<1)")
    for slot in (1, 3, 2):
        radio_reply(cmd, slot, state=0x10)
        tap(host_key(slot))
        capture_blink(slot, 500, 60)
    # At zero brightness the effect still renders. On SDCC that can take
    # longer than a 200 ms blink phase in s51. Test pairing with RGB off.
    tap(61)
    capture_pairing(2)
    advance_timer(cmd, timer, 120)
    expect_dark()  # Search indication timed out, radio still searching.
    blink = simulate(cmd + ['quit'])
    del cmd[branch:]
    usb = True
    if re.findall(r"^ec[0-9a-f]{2}$", blink, re.M) != ['ec00', 'ec00'] or 'ed01' not in blink.splitlines():
        raise SystemExit('Incorrect PWM shutdown or zero-brightness setting')
    events = [event for event in radio_events(blink) if event[0] in ('link', 'pair')]
    if events != [('link', 0), ('pair', 0), ('link', 1), ('link', 3), ('link', 2), ('pair', 2)]:
        raise SystemExit(f'Unexpected blink radio events {events}')
    times = [int(x, 16) for x in re.findall(r'^ea([0-9a-f]{4})$', blink, re.M)]
    pixels = re.findall(r'^eb([0-9a-f]{6})$', blink, re.M)
    if len(times) != sum(count for _, _, count in captures) or len(pixels) != 4 * len(times):
        raise SystemExit('Incomplete connection indicator trace')
    if re.findall(r'^ef([0-9a-f]{6})$', blink, re.M) != ['282828'] * len(pixels):
        raise SystemExit('Link indicator leaked onto the number keys')
    offset = 0
    for key, period, count in captures:
        dark = ['282828'] * 4
        lit = dark.copy()
        lit[key - 1] = '288828' if key == 4 else '282888'
        edges = []
        previous = dark
        for i in range(offset, offset + count):
            row = pixels[i * 4:i * 4 + 4]
            if row not in (dark, lit):
                raise SystemExit(f'Unexpected Q/W/E/R output for link key {key}: {row}')
            if row != previous:
                edges.append(times[i])
                previous = row
        offset += count
        # Ignore the first partial phase and allow for frame/sample quantization.
        if len(edges) < 4 or abs(((edges[-1] - edges[1]) & 65535) - period * (len(edges) - 2)) > 240:
            raise SystemExit(f'Incorrect {period} ms blink on {key}: {edges}')
    print('Passed dongle and BT indicators, pairing, zero brightness, RGB off and timeout.')

    if not SINK:
        # Stock 2149 puts four discrete lamps in two spare PWM triples.
        # Check the duty registers with the ordinary effects disabled.
        def lamps(locks, upper, lower):
            setup('21 09 00 02 00 00 01 00')
            cmd.extend([f'set mem xram 0x1100 {locks}', 'set mem sfr 0x9e 1', 'set mem sfr 0x93 16', 'run'])
            advance([], 90)
            sample('sfr[168]<<8|sfr[169]', 0x8002)
            for row in range(18):
                cmd.append('run 0xf100')
                if row in (14, 16):
                    sample('xram[0xffd3]<<16|xram[0xffd4]<<8|xram[0xffd5]', upper if row == 14 else lower)

        # Let the delayed RGB-off journal write finish before sampling.
        advance([], saved)
        setup('21 0b 00 00 00 00 00 00')  # Boot protocol LED reports.
        lamps(2, 0x882828, 0x282828)  # Caps Lock
        lamps(4, 0x282888, 0x282828)  # Scroll Lock
        tap(11)  # Fn+Win
        lamps(0, 0x282828, 0x882828)
        tap(11)
        cmd.append(CABLE_IN)
        # Full on USB: Caps keeps PWM running but the charge lamp is dark.
        lamps(2, 0x882828, 0x282828)
        # P7.7 low means charging. Observe the actual fourth lamp
        # across several blink phases, even with the backlight disabled.
        cmd.append('expression sfr[248]&=127')
        setup('21 09 00 02 00 00 01 00')
        cmd.extend(['set mem xram 0x1100 0', 'set mem sfr 0x9e 1', 'set mem sfr 0x93 16', 'run'])
        for _ in range(12):
            advance([], 24)
            for row in range(18):
                cmd.append('run 0xf100')
                if row == 16:
                    cmd.append('expression /x (0xde00|xram[0xffd5])')
        cmd.append('expression sfr[248]|=128')  # Full on USB, no other lamps.
        advance([], 20)
        sample('sfr[168]<<8|sfr[169]', 0)
        cmd.append(CABLE_OUT)
        setup('21 0b 01 00 00 00 00 00')

    tap(55)  # Fn+9 enables held keys even from off.
    # A shares PWM13 with Caps through Enter. Only drive 1 may light.
    frame(8, 0, 0, [9], settle=saved)
    frame(8, 0, 0, [])
    frame(8, 0, 0, [0, 7, 14, 21, 28, 35])
    # Low and maximum duty. Q shares A's drive, Y is separate, S
    # shares its color line. Check both release orders across the group.
    for width, adjust, steps in ((2, 95, 3), (96, 94, 14)):
        for _ in range(steps):
            tap(adjust)
        advance([], 90)
        for key in (8, 38, 15):
            frame(width, 0, 0, [9])
            frame(width, 0, 0, [9, key])
            frame(width, 0, 0, [key])
            frame(width, 0, 0, [])

    # Switch hosts with the PWM scanner running. Remove USB power and
    # SOFs, then check the radio reports and the actual held-key duties.
    trace_radio(cmd, symbols)
    usb = False
    cmd.append(CABLE_OUT)
    for channel in (0, 2):
        radio_reply(cmd, channel)
        tap(host_key(channel or 4))
        for _ in range(5):  # Allow name setup and the link poll.
            advance_timer(cmd, timer, 1)
            advance([], 6)
        frame(96, 0, 0, [9], settle=saved)
        frame(96, 0, 0, [])
        if not SINK and channel == 0:
            cmd.append(CABLE_IN)
            frame(96, 0, 0, [], full=True)  # Full while using the dongle.
            cmd.append(CABLE_OUT)

    def gauge(bars, color):
        advance([59], 12)
        advance([59, 34], 80)  # Hold Fn+B. Check the actual PWM duty bytes.
        for row in range(18):
            cmd.append('run 0xf100')
            if 1 <= row <= 10:
                sample('xram[0xffdf]<<16|xram[0xffe0]<<8|xram[0xffe1]',
                       color if row <= bars else 0x282828)
        advance([], 24)

    gauge(10, 0x582828)
    # A low gauge blanks the board on battery. Cable power restores
    # the effect without changing the saved brightness or the host.
    radio_reply(cmd, 2, bars=2)
    for _ in range(2):
        advance_timer(cmd, timer, 8)
        advance([], 6)
    sample("sfr[168]<<8|sfr[169]", 0)
    sample("xram[0xff80]|xram[0xff86]|xram[0xff8c]", 0)
    gauge(2, 0x285828)
    sample("sfr[168]<<8|sfr[169]", 0)
    scan([9])
    scan([])
    cmd.append(CABLE_IN)
    frame(96, 0, 0, [9], settle=90, full=True)
    frame(96, 0, 0, [], full=True)
    usb = True
    tap(host_key(5))  # Return to USB
    cmd += ["set mem sfr 0x92 2", "run"]
    sample("sfr[168]<<8|sfr[169]", 0)
    sample("xram[0xff80]|xram[0xff86]|xram[0xff8c]", 0)
    sample("sfr[192]<<16|((sfr[136]&135)<<8)|(sfr[176]&109)", 0xFF876D)
    # Resume, then withhold further overflows. The foreground must reclaim the pins.
    cmd.extend(["set mem sfr 0x92 4", "run", "set mem xram 0xff80 165", "run"])
    sample("sfr[168]<<8|sfr[169]", 0x8002)
    scan([], 30)
    sample("sfr[168]<<8|sfr[169]", 0)
    sample("xram[0xff80]|xram[0xff86]|xram[0xff8c]", 0)
    output = simulate(cmd + ["quit"])
    events = radio_events(output)
    a_tap = [('key', 4), ('key', 0)]
    expected = [('link', 0)] + a_tap + [('link', 2)] + a_tap * 3
    if [e for e in events if e[0] in ('link', 'key')] != expected:
        raise SystemExit(f'Unexpected wireless PWM events {events}')
    if not SINK:
        levels = re.findall(r'^de([0-9a-f]{2})$', output, re.M)
        if len(levels) != 12 or set(levels) != {'28', '88'}:
            raise SystemExit(f'Expected a blinking charger lamp, got {levels}')
        print('Passed lock lamps, charging blink, USB full-charge shutoff and wireless full-charge indication.')
    colors = re.findall(r"^ee([0-9a-f]{4})$", output, re.M)
    if len(colors) != refreshes * 17 or not any(
        colors == ['3028'] * (n * 17) + ['2830'] * ((refreshes - n) * 17) for n in range(1, refreshes)
    ):
        raise SystemExit(f'Incomplete or torn green-to-red refresh: {colors[::17]}')
    waves = re.findall(r"^ad([0-9a-f]{6})$", output, re.M)
    if len(waves) != 34 or len(set(waves[:17])) < 8 or waves[:17] == waves[17:]:
        raise SystemExit(f'Expected a moving rainbow, got {waves}')
    got = [int(v, 16) for v in re.findall(r"^ab([0-9a-f]{6})$", output, re.M)]
    if got != want:
        raise SystemExit(f'PWM mismatch {len(got)}/{len(want)} '+str([(i,hex(a),hex(b)) for i,(a,b) in enumerate(zip(got,want)) if a!=b][:10]))
    cmd.clear()
    print('Passed PWM vector, row pipeline, GRB, brightness, wave, held keys, suspend and lost IRQ fallback.')
    print('Passed wireless PWM on dongle and BT2, low-battery blanking, direct scanning and cable power.')


def check_storage(cmd, symbols, loop, sense, switch, timer, scan):
    # Model only byte programming into blank sectors. The native
    # storage tests exercise erase, ring wrap and interrupted commits.
    spi_flash = (BUILD / f'obj_{TARGET}' / 'platforms/mcs51/sh68f90/eeprom_sh68f90.rst').read_text()
    done = re.search(r'^ +([A-F0-9]+) .*?mov\s+_IB_CON5,\s*#0x06', spi_flash, re.MULTILINE)[1]
    pc = int(done, 16) + 7  # MOV direct,#imm and four NOPs
    image = ['fill rom 0xce00 0xedff 0']
    erased = []
    sectors = 2 if enabled("PQP_EEPROM_SHADOW") else 1
    if enabled('RGB_MATRIX_SLOT_ENABLE'):
        sectors *= 2

    rgb = data_object('rgb_matrix_config') if enabled('RGB_MATRIX_ENABLE') else None

    mods = data_object('real_mods', 'quantum/action_util')

    def boot(channel, *, fn=None, change=False, toggle=False, light=False, expect_wave=False, lock=False, check_win=False, os_key=None, expect_alt=False, paint=False, expect_slot=False):
        # None is switch OFF. Otherwise expect the saved wireless channel.
        expected = [] if channel is None else [('link', channel)]
        cmd[:] = image + [INITIAL_P7, 'set mem sfr 0x88 56', f'break 0x{loop}', 'run', f'break {sense}']
        trace_radio(cmd, symbols)
        radio_reply(cmd, channel or 0)
        cmd.extend([
            f'break {pc}',
            'commands 7 expression /x (0xab000000|(sfr[242]<<16)|(sfr[247]<<8)|sfr[251]);'
            'expression /x (0xac00|sfr[252]);'
            'expression rom[(sfr[247]<<8)|sfr[251]]=sfr[252];run',
            f'break 0x{switch}',
        ])

        def position(on, bluetooth=channel):
            # P5.5 selects USB. Tri-Mode also has a Bluetooth selector on P5.6.
            bits = (64 if bluetooth and not SINK else 0) if on else 32
            level = f'=(sfr[136]&159)|{bits}'
            cmd.append(f'commands 8 expression sfr[136]{level};run')
            scan([], 50)

        position(channel is not None)
        if fn is not None:
            if fn == 5:
                expected.append(('idle', 1))
            else:
                peer = fn % 4
                radio_reply(cmd, peer)
                if peer and not erased:
                    expected.extend(RADIO_NAMES)
                expected.append(('link', peer))
            scan([59])
            scan([59, host_key(fn)])
            scan([])
        if paint:
            for pos in (19, 84, 9, 84):  # Slot 3, edit blue A to yellow, save
                if pos != 9:
                    scan([59])
                scan([9] if pos == 9 else [59, pos])
                scan([])
        if os_key is not None:
            scan([59])
            scan([59, os_key])
            scan([])
        if lock:
            scan([59])
            scan([59, 11])
            scan([])
        if light:
            # Select Cycle Left Right from the factory solid effect.
            for _ in range(wave_mode(symbols) - 1):
                pos = 91  # Home advances the effect.
                scan([59])
                scan([59, pos])
                scan([])
            scan([59])
            scan([59, 94])  # Increase brightness
            scan([])
        if toggle:
            position(False)
            position(True)
            expected.append(('link', channel))
            if not SINK:
                # The power switch stays on while the selector changes.
                for peer in (0, channel):
                    radio_reply(cmd, peer)
                    position(True, peer)
                    expected.append(('link', peer))
        for _ in range(6):
            advance_timer(cmd, timer, 1)
            scan([])
        if lock or check_win or expect_alt:
            scan([11])  # Test the actual modifier after any deferred writes.
            cmd.append(f'expression /x (0xaf00|{mods()})')
            scan([])
        cmd.extend(['state', 'quit'])
        if expect_wave:
            cmd.insert(-2, f'expression /x (0xa9000000|({rgb(0)}<<16)|({rgb(1)}<<8)|{rgb(2)})')
            cmd.insert(-2, f'expression /x (0xaa00|{rgb(3)})')
        if expect_slot:
            slot = data_object('current_slot')
            colors = data_object('slot_colors')  # A is LED 51, matrix index 9.
            cmd.insert(-2, f'expression /x (0xae000000|({rgb()}<<16)|({slot()}<<8)|({colors(52)}<<4)|{colors(51)})')
        saved = simulate(cmd)
        if expect_slot and f'ae{rgb_enabled(SLOT_MODE):02x}0234' not in saved.splitlines():
            raise SystemExit('Expected slot 3 with yellow A and unchanged blue S after a cold boot')
        if expect_alt and 'af04' not in saved.splitlines():
            raise SystemExit('Mac layer did not restore Option')
        if (lock or check_win) and ('af00' if lock else 'af08') not in saved.splitlines():
            raise SystemExit('Incorrect Windows lock state')
        if expect_wave:
            # Enabled wave, green HSV at lightness 104.
            wave = rgb_enabled(wave_mode(symbols))
            if f'a9{wave:02x}55ff' not in saved.splitlines() or 'aa68' not in saved.splitlines():
                raise SystemExit('RGB Matrix mode or brightness lost across restart')
        events = radio_events(saved)
        if events != expected:
            raise SystemExit(f'Boot {channel}, Fn+{fn}: expected {expected}, got {events}')
        writes = re.findall(r'^ab([0-9a-f]{2})([0-9a-f]{4})$', saved, re.MULTILINE)
        values = re.findall(r'^ac([0-9a-f]{2})$', saved, re.MULTILINE)
        if bool(writes) != change:
            raise SystemExit(f'Boot {channel}, Fn+{fn}: unexpected EEPROM activity {writes}')
        for (op, addr), data in zip(writes, values, strict=True):
            address = int(addr, 16)
            if op == 'e6':
                if not 0xce00 <= address < 0xee00 or address != 0xce00 + 512 * (len(erased) % 16) or data != '00':
                    raise SystemExit(f'Bad EEPROM erase at {addr}')
                erased.append(address)
                image.append(f'fill rom {address} {address + 511} 0')
            elif op == '6e' and erased and erased[-sectors] <= address < erased[-1] + 512:
                image.append(f'set mem rom 0x{addr} 0x{data}')
            else:
                raise SystemExit(f'Bad EEPROM command {op} at {addr}')

        if writes:
            # s51 treats an erase as one byte write. Supply the rest of the
            # next destination blank when the journal wraps.
            following = 0xce00 + 512 * (len(erased) % 16)
            image.append(f'fill rom {following} {following + sectors * 512 - 1} 0')
        if (fn == 2 and change) or paint:
            # The channel can be saved before the second name ACK. Check
            # the latest snapshot against the board's expected FNV value.
            # After the 4-byte header, use the keyboard word or the 37-byte
            # core followed by the editor's 264 bytes.
            word = erased[-sectors] + 4 + (37 + 264 if enabled('RGB_MATRIX_SLOT_ENABLE') else 15)
            programmed = {int(addr, 16): int(v, 16) for (op, addr), v in zip(writes, values, strict=True) if op == '6e'}
            if bytes(programmed.get(word + i, 0) for i in range(4)) != NAME_FINGERPRINT.to_bytes(4, 'little'):
                raise SystemExit('Incompatible BK3632 name fingerprint')

    boot(None, fn=2, change=True)  # Name setup and BT2, without pairing.
    boot(2, fn=5, toggle=True)     # USB override, OFF then ON restores BT2.
    boot(2, fn=5)                  # Leave USB active when shutting down.
    boot(2)                        # USB override left the stored preference unchanged.
    boot(None)                     # OFF must not select a radio at boot.
    boot(None, fn=2)               # Reselecting the same slot costs no erase.
    for fn in (1, 3, 4):
        boot(None, fn=fn, change=SINK or fn != 4)
        boot(fn % 4)
    if not SINK:
        boot(3)  # Selecting the dongle must not forget the last Bluetooth slot.
    boot(None, os_key=15, change=True, expect_alt=True)  # Fn+S selects Mac.
    boot(None, expect_alt=True)
    boot(None, os_key=9, change=True, check_win=True)    # Fn+A selects Windows.
    boot(None, check_win=True)
    print('Passed Q/W/E and persistent Windows/Mac layers.')
    boot(None, lock=True)  # No EEPROM activity.
    boot(None, check_win=True)
    print('Passed session-only Fn+Win without EEPROM writes.')
    if rgb:
        # A lighting save must not capture the lock.
        boot(None, lock=True, light=True, change=True, expect_wave=True)
        boot(None, check_win=True, expect_wave=True)
        boot(0, expect_wave=True)  # Keep the dongle preference, too.
        print('Passed RGB Matrix mode and brightness persistence.')
    if enabled('RGB_MATRIX_SLOT_ENABLE'):
        boot(None, paint=True, change=True, expect_slot=True)
        boot(None, expect_slot=True)
        print('Passed custom slot, colour and selection persistence across cold boot.')
    print('Passed saved BT1/2/3 and dongle startup, USB override, switch and name persistence.')


def data_object(name, unit=None, optional=False):
    """Return a function giving the s51 expression for a byte of a data object.

    Objects are in XRAM, labelled in their unit's listing or in the map,
    unless the mcc51 stamp lists them among those it put in direct RAM.
    """
    # Only an mcc51 image has a stamp that describes it; an SDCC build of
    # the same target leaves an older one behind.
    if 'mcc51_program' in (BUILD / f'{TARGET}.map').read_text():
        for d in json.loads((BUILD / f'{TARGET}.mcc51.json').read_text()).get('direct', []):
            if d['symbol'] == f'_{name}' and (unit is None or d['unit'].endswith('/' + unit)):
                if d.get('space', 'data') != 'data':
                    raise SystemExit(f'{name} is in {d["space"]} memory; probe it there')
                return lambda offset=0, a=d['address']: f'iram[{a + offset}]'
    if unit:
        text = (BUILD / f'obj_{TARGET}' / f'{unit}.rst').read_text()
        found = re.search(rf'^ +([A-F0-9]+) +\d+ _{name}:', text, re.MULTILINE)
    else:
        found = re.search(rf'^D:\s+([0-9A-F]+)\s+_{name}\s', (BUILD / f'{TARGET}.map').read_text(), re.MULTILINE)
    if found is None:
        if optional:
            return None
        raise SystemExit(f'Missing data object {name}')
    if unit:
        # SD51 can also move individual bytes to internal RAM.
        area = re.findall(r'\d+\s+\.area\s+(\w+)', text[:found.start()])[-1]
        if area == 'DSEG':
            return lambda offset=0, a=int(found[1], 16): f'iram[{a + offset}]'
        if area not in ('XSEG', 'XISEG'):
            raise SystemExit(f'Unknown memory area for {name}: {area}')
    return lambda offset=0, a=int(found[1], 16): f'xram[{a + offset}]'


def check_standby(cmd, symbols, loop, sense, switch, timer, scan, setup):
    obj = BUILD / f'obj_{TARGET}'
    listing = (obj / 'platforms/mcs51/sh68f90/platform.rst').read_text()
    halt = listing.split('_halt_cpu:')[1].split('ret\n')[0]
    entry = int(re.search(r'^ +([A-F0-9]+) D2 AF .*setb\s+0xaf', halt, re.MULTILINE)[1], 16)
    code = bytes.fromhex(' '.join(re.findall(r'^ +[A-F0-9]+ ((?:[A-F0-9]{2} )+)', halt, re.MULTILINE)))
    if not code.startswith(bytes.fromhex('e582 d2af 758e55 4287 000000')):
        raise SystemExit('Bad SH68F90 interrupt enable, SUSLO/PCON pair or NOPs')

    # A whole-program compiler drops the core's percentage when nothing reads
    # it. The radio driver's cached gauge then shows the same parsed reply.
    gauge = data_object('last_bat_level', 'quantum/battery/battery', optional=True)
    if gauge is None:
        gauge = data_object('battery', 'drivers/wireless/bk3632/bk3632')
    power = data_object('level', 'quantum/low_power/low_power')
    cmd[:] = [INITIAL_P7, 'set mem sfr 0x88 24', f'break 0x{loop}', 'run', f'break {sense}']
    trace_radio(cmd, symbols)
    cmd.extend([f'break 0x{switch}', 'commands 7 expression sfr[136]&=223;run', f'break 0x{entry:x}'])
    radio_reply(cmd, 0)
    scan([], 50, consume=False)
    expected = []

    def observe(value, want):
        cmd.append(f'expression /x (0xab0000|({value}))')
        expected.append(want)

    def idle(ms, held=()):
        # Advance by multiples of 256 ms, leaving Timer 2 running.
        advance_timer(cmd, timer, ms >> 8)
        scan(held, 6, consume=False)

    # No stop while externally powered, while a key is held or when
    # active USB traffic contradicts the cable sense input.
    cmd.append(CABLE_IN)
    scan([], 2, consume=False)
    idle(327680)
    observe(f'{power()}', 0)
    cmd.extend([CABLE_OUT, 'set mem sfr 0x92 8'])
    scan([], 3, consume=False)
    observe(f'{power()}', 0)
    scan([9], consume=False)
    idle(331776, [9])
    observe(f'{power()}', 0)
    scan([], consume=False)

    # Both indicators must go dark for Sleep and Stop. Keep Win locked
    # across radio reconnects, and report Caps on the first link.
    scan([59], consume=False)
    scan([59, 11], consume=False)
    scan([], consume=False)
    radio_reply(cmd, 0, state=0x1a)
    idle(2048)
    if SINK:
        observe('sfr[128]&192', 0)

    # P5.5 aliases TCON in generic s51. Inject the final switch race
    # only at the baseline comparison, not at the masked GPIO read.
    read_p5 = probe('P5 change', 'mov (?:a|r[0-7]),_P5', r'(?:xrl .*|mov dptr,#\(_baseline .*\))')
    # Every other byte read of P5 sees the switch low, wherever GPIO reads
    # were inlined.
    switch_input = ','.join(f'0x{pc}' for pc, op in OPS if pc and pc != read_p5 and
                            re.fullmatch(r'(?:mov (?:a|r[0-7])|anl a|orl a|xrl a),_P5', op))
    cmd.extend([f'break 0x{read_p5}', f'break {switch_input}', 'commands 10 expression sfr[136]&=223;run'])
    # Observe the decoded wake pin before wake_reason classifies it.
    if any(op.endswith('call _platform_low_power_stop') for _, op in OPS):
        returned = probe('Stop return', '[al]call _platform_low_power_stop', '.+', at=1)
        result = 'iram[7]' if 'mcc51_program' in symbols else 'sfr[130]'
    else:
        # Inlined Stop compares the wake pin with NO_PIN after disarming
        # the matrix. It can keep the pin in a register or reload it first.
        comparisons = []
        for i, (_, op) in enumerate(OPS):
            if not re.fullmatch(r'[al]call _low_power_matrix_disarm', op):
                continue
            for pc, instruction in OPS[i + 1:i + 3]:
                match = re.fullmatch(r'cjne (a|r[0-7]),#0xff,.*', instruction)
                if match:
                    comparisons.append((pc, match[1]))
                if not instruction.startswith('mov '):
                    break
        if len(comparisons) != 1:
            raise SystemExit(f'Expected one wake pin comparison, found {comparisons}')
        returned, held = comparisons[0]
        result = 'sfr[224]' if held == 'a' else f'iram[{held[1]}]'
    cmd.extend([f'break 0x{returned}', f'commands 11 expression /x (0xf700|{result});run'])
    # s51 models an 8052, whose interrupt sources differ. Intercept before
    # EA, trace the real register setup, and inject the IRQ via its vector.
    # A simulator-only stub outside application flash calls the real ISR
    # and resumes at the NOPs after PCON, or before SUSLO for the entry race.
    expected_radio = [('link', 0), ('key', 4), ('key', 0)]
    for index, flags in enumerate([1, 2, 16, 32, 64, 128, 0, 0]):
        vector = 11 if flags else 59
        resume = entry + (2 if index == 4 else 7)
        # Exercise an early INT4 during IDL as well as Timer 2 overflow.
        light_vector = 11 if index == 2 else 3
        # CJNE A,#1,pd / LCALL light / SJMP done / pd: LCALL vector / done: LJMP resume
        stub = bytes([0xb4, 1, 5, 0x12, 0, light_vector, 0x80, 3, 0x12, 0, vector, 2, resume >> 8, resume & 255])
        cmd.extend(['set mem rom 0xf100 ' + ' '.join(map(str, stub)),
                    'set mem xram 8226 0',
                    'commands 8 expression /x (0xfa000000|(sfr[224]<<16)|(sfr[178]<<8)|sfr[188]);'
                    'expression /x (0xfb0000|(sfr[192]<<8)|(sfr[136]&133)|(sfr[176]&109));'
                    'expression /x (0xfc0000|((sfr[200]&4)<<8)|sfr[145]);'
                    'expression /x (0xfd000000|(sfr[168]<<16)|(sfr[169]<<8)|sfr[186]);'
                    'expression /x (0xfe0000|(sfr[148]<<8)|sfr[149]);'
                    'expression /x (0xf500|(sfr[128]&192));'
                    'expression xram[8226]+=(sfr[224]==2);'
                    'expression xram[8228]+=(sfr[224]==1);'
                    'expression /x (0xf60000|(sfr[224]<<8)|sfr[205]);'
                    f'expression sfr[205]={0xc4 if light_vector == 11 else 0};expression sfr[204]=0;'
                    f'expression sfr[232]={flags};run 0xf100',
                    # P5 aliases TCON. Inject a switch change on the final
                    # pre-sleep check only, since P5.5 has no IRQ of its own.
                    f'commands 9 expression sfr[136]=(sfr[136]&199)|{56 if index == 7 else 24};run'])
        # Only a connected dongle should skip CMD_IDLE on Stop.
        if index == 2:
            radio_reply(cmd, 0, state=0x10)
            idle(2048)
            expected_radio.append(('idle', 1))
        expected_radio.append(('link', 0))
        if index == 3:
            # The paired receiver is still searching when the MCU wakes.
            radio_reply(cmd, 0, state=0x10)
        if index == 0:
            idle(args.sleep_check_ms)
            observe(f'{power()}', 1)
            if SINK:
                observe('sfr[128]&192', 0xc0)
            # Six simulated 8.192 ms waits must advance the millisecond clock.
            # Count actual IDL instructions in this window. A later transition
            # to Stop can otherwise hide a Sleep state that kept busy-scanning.
            cmd.append('set mem xram 8228 0')
            cmd.append(f'expression xram[8227]={timer()}')
            scan([], 6, consume=False)
            observe('xram[8228]>=5', 1)
            observe(f'(({timer()}-xram[8227])&255)>=48', 1)
            if enabled('RK87_PWM'):
                # Cable wake restarts PWM. Deliver a wrap and a real ISR
                # heartbeat, then return to Sleep with the clock running.
                clocks = 'xram[0xff80]|xram[0xff86]|xram[0xff8c]'
                observe(clocks, 0)
                cmd.append(CABLE_IN)
                scan([], 4, consume=False)
                observe('xram[0xff80]', 0x85)
                if enabled('PQP_POWER_ENABLE'):
                    wake = data_object('last_wake', 'quantum/low_power/low_power')
                    observe(wake(), 2)  # LOW_POWER_WAKE_PIN from the cable edge
                if SINK:
                    observe('sfr[128]&192', 0)
                cmd.extend(['set mem xram 0xff80 165', 'run'])
                observe('sfr[168]<<8|sfr[169]', 0x8002)
                pwm_stub(cmd, loop, 0xf200, 1)
                cmd.extend([CABLE_OUT, 'run 0xf200'])
                idle(args.sleep_check_ms)
                observe(power(), 1)
                observe(clocks, 0)
        if index == 1:
            radio_reply(cmd, 0, bars=1)
            idle(2048)
            idle(2048)
            observe(f'{gauge()}', 10)
            observe(f'{power()}', 0)
            idle(32768)
            radio_reply(cmd, 0)
        else:
            idle(327680)
        observe('xram[8226]', int(index != 7))
        observe('sfr[168]|sfr[169]|sfr[186]|sfr[232]|(sfr[135]&3)', 0)
        observe('(sfr[178]<<8)|sfr[188]', 0x0c03)
        observe('((sfr[200]&4)<<8)|sfr[145]', 0x04c0)
        observe('sfr[192]', 255)
        cmd.append(CABLE_OUT)
        if index == 2:
            radio_reply(cmd, 0)
            idle(256)
        if index == 3:
            expected_radio.append(('online', 0))
            for pos, usage in [(9, 4), (15, 0x16)]:
                scan([pos], consume=False)
                scan([], consume=False)
                expected_radio.extend([('key', usage), ('key', 0)])
            cmd.append('expression /x 0xdf1234')
            radio_reply(cmd, 0)
        expected_radio.extend([('key', 4), ('key', 0)])
        scan([], 50, consume=False)
        observe(f'{power()}', 0)
        scan([9], consume=False)
        scan([], consume=False)
    # A host should be able to enumerate again after restoring the PLL.
    cmd.extend(['set mem sfr 0x92 1', 'run', 'set mem xram 0x1108 0 0 0 0 0 0 0 0'])
    setup('80 06 00 01 00 00 08 00')
    cmd.extend(['dx 0x1108 0x110f', 'state', 'quit'])
    standby = simulate(cmd)
    if not re.search(r'^0x1108 +12 01 10 01 00 00 00 08', standby, re.MULTILINE):
        raise SystemExit('USB device descriptor missing after standby')
    values = [int(x, 16) for x in re.findall(r'^ab([0-9a-f]{4})$', standby, re.MULTILINE)]
    if values != expected:
        raise SystemExit(f'Standby state mismatch {values} vs {expected}')
    states = re.findall(r'^fa([0-9a-f]{6})$', standby, re.MULTILINE)
    if states.count('020000') != 7 or states.count('010c03') < 5:
        raise SystemExit(f'Bad IDL/PD entries {states}')
    pins = re.findall(r'^f7([0-9a-f]{2})$', standby, re.MULTILINE)
    if pins != ['70', '71', '72', '73', '53', '54', '44' if SINK else '75', '55']:
        raise SystemExit(f'Incorrect wake pins {pins}')
    reloads = re.findall(r'^f601([0-9a-f]{2})$', standby, re.MULTILINE)
    if reloads != ['c0'] * states.count('010c03'):
        raise SystemExit(f'Incorrect Timer 2 preload {reloads}')
    checks = {'f5': ('c0', 'c0'),  # Both indicators off in IDL and power-down.
              'fb': ('0000', '0000'), 'fc': ('04c0', '00c1'),
              'fd': ('0300f3', '0201f3'), 'fe': ('5f11', '8500')}
    if not SINK:
        del checks['f5']  # P0.6/7 are inputs, not indicator outputs.
    for tag, (light, deep) in checks.items():
        seen = re.findall(rf'^{tag}([0-9a-f]+)$', standby, re.MULTILINE)
        if seen != [light if state == '010c03' else deep for state in states]:
            raise SystemExit(f'Bad sleep/stop register trace ({tag}) {seen}')
    events = radio_events(standby, standby=True)
    if events != expected_radio:
        raise SystemExit(f'Incorrect standby radio sequence {events}')
    print('Passed battery, IDL, PD, six INT4 inputs, USB wake, switch guard and buffered radio reconnect.')


def check_mcc51_stamp():
    # The link records every unit and every module sdld received. Check the
    # record against the files on disk and the linker script.
    stamp = json.loads((BUILD / f'{TARGET}.mcc51.json').read_text())
    image = BUILD / f'{TARGET}.hex'
    if stamp['sha256'] != hashlib.sha256(image.read_bytes()).hexdigest():
        raise SystemExit('mcc51 stamp does not describe this image')
    units = [u for u in stamp['units'] if not u['runtime']]
    for unit in stamp['units']:
        # Distributions prefix Clang's version ("Ubuntu clang version 23...").
        if not unit['frontend'].startswith('mcc51 ') or not re.match(r'(\S+ )?clang version 23\.', unit['producer']):
            raise SystemExit(f"Unit {unit['source']} not compiled by mcc51")
        if hashlib.sha256(Path(unit['bitcode']).read_bytes()).hexdigest() != unit['sha256']:
            raise SystemExit(f"Stale bitcode {unit['bitcode']}")
    rels = [line for line in (BUILD / f'{TARGET}.lk').read_text().splitlines() if line.endswith('.rel')]
    linked = stamp['linked']
    if rels != [m['rel'] for m in linked] or not all(m['header'].startswith('; Generated by mcc51') for m in linked):
        raise SystemExit('sdld received modules that mcc51 did not generate')
    print(f'Passed mcc51 stamp: {len(units)} units and {len(stamp["units"]) - len(units)} runtime modules '
          f'compiled by {stamp["compiler"].split(" (")[0]}, {len(linked)} generated modules linked.')
    return stamp


def check_paged_stream(cmd):
    # Trace just one PWM interrupt. Count the actual MOVX @Ri destinations,
    # independent of unrolling, register allocation or other paged streams.
    trace = cmd.copy()
    for r in (0, 1):
        sites = copies('paged PWM writes', f'movx @r{r},a')
        trace.extend([f'break {sites}', f'commands {3 + r} expression /x (0xae0000|(sfr[0xf7]<<8)|regs[{r}]);run'])
    output = simulate(trace + ['run 0xf100', 'quit'])
    writes = [int(x, 16) for x in re.findall(r'^ae([0-9a-f]{4})$', output, re.M)]
    expected = [base + n for n in range(18) for base in (0xffe8, 0xffd0)]
    if writes != expected:
        raise SystemExit(f'Expected paged PWM high/low stores for all 18 channels, got {len(writes)} writes: {writes}')
    print('Passed paged PWM stores for all 18 channels in order.')


# The Sink87G must reach Stop after five minutes, even at maximum Sleep delay.
SLEEP_MAX_MS = 300_000


def check_effect_order(doc, slots):
    """Spot-check the default built-in order and the tail of each enabled set."""
    lighting = next(sub for sub in doc['subsystems'] if sub['id'] == 3)
    effects = next(s['choices'] for s in lighting['settings'] if s['name'] == 'effect')
    last = SLOT_MODE + int(slots)
    expected = {2: 'Alphas Mods', 5: 'Breathing', 13: 'Cycle Left Right', 14: 'Cycle Up Down',
                20: 'Dual Beacon', 41: 'Solid Reactive Multinexus', 50: 'Riverflow', last: 'Held Keys'}
    if slots:
        expected[SLOT_MODE] = 'Per Key Slot'
    if [n for n, _ in effects] != list(range(last + 1)):
        raise SystemExit('Incorrect PQP effect count or numbering')
    if any(effects[n][1] != name for n, name in expected.items()):
        raise SystemExit('Incorrect PQP effect order')


def check_pqp(cmd, raw_request):
    """Read the actual HID replies, including both 16-byte EP1 transfers."""
    import gzip
    import struct

    src = BUILD / f'obj_{TARGET}' / 'src'
    meta = (src / 'pqp_meta.json').read_bytes()
    doc = json.loads(meta)
    header = (src / 'pqp_generated.h').read_text()
    encoded = bytes(map(int, re.search(r'description\[\] = \{([\d,]+)\}', header)[1].split(',')))
    # Generic s51 treats EP1CON as the UART buffer, so check the USB
    # transfer counts and both halves of each response directly.
    start = len(cmd)
    replies = []

    def exchange(op, data=b'', status=0):
        tag = len(replies) + 1
        key = struct.pack('<HBB', tag, 0, op)
        raw_request((b'\xf1\0' + key + bytes([0, len(data)]) + data).ljust(32, b'\0'))
        replies.append(b'\xf1\1' + key + bytes([status]))
        for _ in range(2):
            cmd.extend(['expression /x (0xabcd0000|(sfr[0x9c]&31))',
                        'dx 0x1120 0x112f', 'set mem sfr 0x99 0', 'run'])

    def read(sub, blob, size):
        exchange(2, bytes([sub, blob]))
        for pos in range(0, size, 24):
            exchange(3, struct.pack('<BBIB', sub, blob, pos, min(24, size - pos)))

    exchange(0)
    exchange(1, b'\0\0')
    exchange(1, b'\4\0')
    read(0, 0, len(encoded))
    writable = enabled('PQP_EEPROM_SHADOW')
    layers = 4
    size = 976 if writable else 204 * layers + 1
    read(2, 2, size)
    exchange(3, struct.pack('<BBIB', 2, 0, 203, 3))  # odd offset across layer boundary
    exchange(3, struct.pack('<BBIB', 2, 0, 204 * layers, 2), 2)
    exchange(11, status=2 if writable else 1)
    brightness = bytes([3, 2, 0])
    for op, value in ((4, b''), (5, b'!'), (4, b''), (7, b''), (5, b'!'), (6, b'!'), (7, b'')):
        exchange(op, brightness + value)
    output = simulate(cmd + ['quit'])
    del cmd[start:]
    packets = re.findall(r'^abcd([0-9a-f]{4})$', output, re.M)
    if packets != ['0010'] * (2 * len(replies)):
        raise SystemExit(f'Expected two 16-byte EP1 packets per PQP reply: {packets[:8]}')
    rows = re.findall(r'^0x112[08] ((?:[0-9a-f]{2} ){8})', output, re.M)
    wire = bytes.fromhex(''.join(rows[-4 * len(replies):]))
    payloads = []
    for i, prefix in enumerate(replies):
        reply = wire[32*i:32*i+32]
        if reply[:7] != prefix or reply[7] > 24 or any(reply[8 + reply[7]:]):
            raise SystemExit(f'Bad PQP reply {i}, expected {prefix.hex()}, got {reply.hex()}')
        payloads.append(reply[8:8+reply[7]])
    hello, first, last, info, *chunks = payloads
    ids = (0, 1, 2, 3, 5, 6) if enabled('PQP_POWER_ENABLE') else (0, 1, 2, 3, 6)
    directory = b''.join(bytes([sub, 1, 0, 0, 0]) for sub in ids)
    if first != bytes([4, 0, 4, 5]) + directory[:20] or last != bytes([255, 255, len(ids) - 4, 5]) + directory[20:]:
        raise SystemExit('Incorrect PQP directory')
    count = (len(encoded) + 23) // 24
    data = b''.join(chunks[:count])
    if (hello != struct.pack('<BBHBBI', 1, 0, 32, 1, 24, size if writable else 0) + hashlib.sha256(data).digest()[:12] or
            info != struct.pack('<IIBB', len(data), len(meta), 1, 1) or gzip.decompress(data) != meta or
            len(doc['leds']) != 87 or doc['keymap']['layers'] != layers or
            doc['keymap']['macro_bytes'] != (159 if writable else 0) or
            doc['confirm'] != ([[14, 2], [9, 5]] if writable else [])):
        raise SystemExit('PQP description mismatch')
    check_effect_order(doc, enabled('RGB_MATRIX_SLOT_ENABLE'))
    if enabled('PQP_POWER_ENABLE'):
        power = next(sub for sub in doc['subsystems'] if sub['id'] == 5)
        sleep = next(s for s in power['settings'] if s['name'] == 'sleep_ms')
        if (sleep['min'], sleep['max']) != (1000, SLEEP_MAX_MS):
            raise SystemExit(f'Incorrect PQP sleep range: {sleep}')
    backup_info, *chunks = chunks[count:]
    count = (size + 23) // 24
    backup = b''.join(chunks[:count])
    boundary, overrun, upload, *lighting = chunks[count:]
    base = [0x5221 if k == 255 else k for k in KEYS]
    if (backup_info != struct.pack('<IIBB', size, size, 0, 3 if writable else 1) or len(backup) != size or
            backup[:204] != struct.pack('<102H', *base) or backup[204:206] != b'\0|' or
            backup[-1] or boundary != backup[203:206] or overrun or upload):
        raise SystemExit(f'Incorrect PQP keymap backup: {backup.hex()}')
    if lighting != [bytes([v]) for v in (88, 33, 33, 88, 33, 33, 33)]:
        raise SystemExit(f'Incorrect PQP lighting preview/save/revert: {lighting}')
    print('Passed PQP discovery, full description, keymap, bounds and lighting settings.')
    return backup


def check_pqp_restore(cmd, loop, sense, scan, setup, raw_request, timer, original, symbols):
    """Drive the same HEX through USB, PWM, the confirmation chord and cold boots."""
    import binascii
    import struct

    changed = bytearray(original)
    changed[18] = 5  # A becomes B.
    changed[814:816] = b'\x34\x12'  # High byte, last position on layer 3.
    macro_pos = 2 * (len(KEYS) + KEYS.index(0x10))  # Fn+M
    changed[macro_pos:macro_pos + 2] = struct.pack('<H', 0x7700)
    changed[817:830] = b'Hello, world!'
    saved = cmd[:]
    image = ['fill rom 0xce00 0xedff 0']
    listing = (BUILD / f'obj_{TARGET}/platforms/mcs51/sh68f90/eeprom_sh68f90.rst').read_text()
    pc = int(re.search(r'^ +([A-F0-9]+) .*?mov\s+_IB_CON5,\s*#0x06', listing, re.M)[1], 16) + 7

    flash = [f'break {pc}',
             'commands 3 expression /x (0xab000000|(sfr[242]<<16)|(sfr[247]<<8)|sfr[251]);'
             'expression /x (0xac00|sfr[252]);expression rom[(sfr[247]<<8)|sfr[251]]=sfr[252];run']

    def replay_writes(output):
        writes = re.findall(r'^ab([0-9a-f]{2})([0-9a-f]{4})$', output, re.M)
        values = re.findall(r'^ac([0-9a-f]{2})$', output, re.M)
        # Replay every sector of a snapshot, including wraparound.
        for (op, addr), value in zip(writes, values, strict=True):
            if op == 'e6':
                start = int(addr, 16)
                image.append(f'fill rom {start} {start + 511} 0')
            elif op == '6e':
                image.append(f'set mem rom 0x{addr} 0x{value}')
        if writes:
            sectors = 4 if enabled('RGB_MATRIX_SLOT_ENABLE') else 2
            following = 0xce00 + (start + 512 - 0xce00) % 8192
            image.append(f'fill rom {following} {following + sectors * 512 - 1} 0')

        return bool(writes)

    start = ['expression uart0_on=0', INITIAL_P7, 'set mem sfr 0x88 56', f'break 0x{loop}']
    current = original
    cases = ['backup', 'map', 'macros', 'cancel', 'cold']
    if enabled('PQP_POWER_ENABLE'):
        cases.extend(['bt', 'dongle'])
    cases.append('bootmagic')
    for case in cases:
        radio = case in ('bt', 'dongle')
        if case == 'bootmagic':
            # Enter ISP with Esc held at power-on. Reboot from the resulting
            # journal and verify the default map and retained text separately.
            cmd[:] = image + start + [f'break {sense}'] + flash + ['break 0xff00']
            scan([0], 0)
            out = simulate(cmd + ['run', 'quit'])
            if not re.search(r'Stop at 0x0*ff00:', out, re.I):
                raise SystemExit('Bootmagic with saved settings missed ISP')
            if not replay_writes(out):
                raise SystemExit('Bootmagic failed to save the reset request')
            current = original[:817] + current[817:]
        cmd[:] = image + start + ['run', f'break {sense}']
        if radio:
            trace_radio(cmd, symbols)
            channel = 2 if case == 'bt' else 0
            radio_reply(cmd, channel, bars=7)
        else:
            cmd.extend(flash)
        pwm_stub(cmd, loop, 0xf200, 18)
        scan([], 10)
        setup('00 09 01 00 00 00 00 00')
        setup('21 0b 00 00 00 00 00 00')
        pwm = len(cmd)
        replies, typing = [], []

        def exchange(op, data=b'', status=0, expected=b'', sub=0):
            tag = struct.pack('<HBB', len(replies) + 1, sub, op)
            raw_request((b'\xf1\0' + tag + bytes([0, len(data)]) + data).ljust(32, b'\0'))
            replies.append((b'\xf1\1' + tag + bytes([status, len(expected)]) + expected).ljust(32, b'\0'))
            for _ in range(2):
                cmd.extend(['dx 0x1120 0x112f', 'set mem sfr 0x99 0', 'run'])

        def read(sub, blob, data):
            for i in range(0, len(data), 24):
                part = data[i:i+24]
                exchange(3, struct.pack('<BBIB', sub, blob, i, len(part)), expected=part)

        def key(usage):
            for positions, value in (([9], usage), ([], 0)):
                scan(positions, 12)
                cmd.append('dx 0x1180 0x1187')
                typing.append(bytes([0, 0, value, 0, 0, 0, 0, 0]))

        scan([], 50)
        advance_timer(cmd, timer, 10)
        scan([], 20)
        if case == 'cancel':
            # Exercise rollback of an incomplete upload, then reuse the region.
            exchange(11, struct.pack('<BBH', 2, 0, 817))
            exchange(12, b'\0\0abcd')
            advance_timer(cmd, timer, 41)
            scan([], 5)
            exchange(12, b'\4\0x', 2)
            read(2, 2, current)
        if radio:
            # The radio has not sampled the gauge yet. Tri-Mode can
            # report charger state independently, even without a gauge.
            if not SINK:
                cmd.append(CABLE_IN)
                exchange(0, sub=5, expected=bytes([2, 0, 255, 0, 2, 0]))
                cmd.append('expression sfr[248]&=127')
                exchange(0, sub=5, expected=bytes([2, 0, 255, 0, 1, 0]))
                cmd.extend(['expression sfr[248]|=128', CABLE_OUT])
            exchange(0, sub=5, expected=bytes([2, 0, 255, 0, 255 if SINK else 0, 0]))
            setting = bytes([5, 1, 0])
            exchange(4, setting, expected=struct.pack('<I', 60000))
            for value in (999, 1000, SLEEP_MAX_MS, SLEEP_MAX_MS + 1):
                raw = struct.pack('<I', value)
                if 1000 <= value <= SLEEP_MAX_MS:
                    exchange(5, setting + raw, expected=raw)
                else:
                    exchange(5, setting + raw, 2)
            exchange(4, setting, expected=struct.pack('<I', SLEEP_MAX_MS))
            for invalid in ((2, 0, 1), (3, 3, 0), (4, 1, 0), (5, 0, 0), (4, 0, 2)):
                exchange(1, bytes(invalid) + b'host', 2 if invalid[2] == 2 else 6, sub=5)
            request = bytes([3, 1, 1] if channel else [4, 0, 0])
            exchange(1, request + b'host', 4, sub=5)
            scan([], 140)
            exchange(10, b'host', 4, b'\1')
            scan([59], 12)
            scan([59, 86], 12)
            scan([], 24)
            # Even after the grace period the handoff needs a status read.
            advance_timer(cmd, timer, 1)
            exchange(0, sub=5, expected=bytes([2, 0, 255, 0, 255 if SINK else 0, 0]))
            exchange(10, b'host')
            exchange(0, sub=5, expected=bytes([2, 0, 255, 0, 255 if SINK else 0, 0]))
            advance_timer(cmd, timer, 1)
            scan([], 100)
            advance_timer(cmd, timer, 5)
            scan([], 20)
            scan([59], 12)
            scan([59, host_key(5)], 12)  # USB shortcut returns from the selected peer to USB.
            scan([], 30)
            exchange(0, sub=5, expected=bytes([2, int(bool(channel)), 70, 0, 255 if SINK else 0, 0]))
        elif case not in ('cold', 'bootmagic'):
            token = b'pqmk'
            if case == 'map':
                changed[18] = 6
            if case == 'macros':
                # Let PWM stop at zero brightness. The confirmation blink
                # must restart it and reach the LEDs before the chord works.
                exchange(5, b'\x03\x02\0\0', expected=b'\0')
                scan([], 20)
                changed[817:831] = b'new'.ljust(14, b'\0')
            blob = {'map': 0, 'macros': 1, 'cancel': 1, 'backup': 2}[case]
            data = (changed[:817], changed[817:], changed)[blob]
            if case == 'cancel':
                data = bytes(len(data))
            exchange(11, struct.pack('<BBH', 2, blob, len(data)))
            exchange(12, b'\1\0x', 2)
            for i in range(0, len(data), 22):
                part = struct.pack('<H', i) + data[i:i+22]
                exchange(12, part)
                if i == 0:
                    exchange(12, part)
                    exchange(12, b'\0\0x', 2)
                    exchange(12, b'\x15\0xx', 2)
            key(current[18])
            crc = binascii.crc_hqx(data, 0xffff)
            exchange(13, struct.pack('<H', crc ^ 1) + token, 2)
            exchange(13, struct.pack('<H', crc) + token, 4)
            exchange(12, b'\0\0x', 3)
            read(0, 1, data)
            read(2, 2, current)
            scan([], 140)
            exchange(10, token, 4, b'\1')
            if case == 'cancel':
                scan([9], 12)
            else:
                scan([59], 12)
                scan([59, 86], 12)
            scan([], 30)
            exchange(10, token, 5 if case == 'cancel' else 0)
            exchange(2, b'\0\1', expected=struct.pack('<IIBB', 0, 0, 0, 1))
            current = bytes(changed)
        read(2, 2, current)
        key(current[18])
        if case == 'backup':
            # Synchronous playback emits more reports than either FIFO holds.
            # ACK each EP2 packet as soon as the device arms it, even inside
            # one main-loop iteration. Check boot reports and the NKRO bitmap.
            ready = copies('EP2 ready', 'orl _EP2CON,#0x04', '.*', at=1)
            cmd.append(f'break {ready}')
            for protocol in (0, 1):
                if protocol:
                    setup('21 0b 01 00 00 00 00 00')
                scan([], 15)
                scan([59], 12)
                cmd.append(f'commands 4 dx 0x1180 {0x119f if protocol else 0x1187};expression sfr[0x9a]=0;run')
                scan([59, 46], 15, False)
                scan([], 15, False)
                cmd.append('commands 4 run')
        if case == 'cold':
            # Fn+Esc on a running keyboard must reach ISP without writing
            # the saved map or invalidating the journal.
            scan([59], 12)
            scan([59, 0], 0)
        # Keep USB active and run a complete real PWM interrupt cycle
        # between polls. s51 doesn't implement the EPWM peripheral.
        trace = cmd[:pwm]
        for line in cmd[pwm:]:
            if line == 'run':
                trace.extend(['expression xram[0xff80]|=(xram[0xff80]==0x85?32:0)',
                              'run 0xf200', 'expression sfr[0x92]|=8'])
            trace.append(line)
        if case == 'cold':
            trace.extend(['break 0xff00', 'delete 1', f'break 0x{loop} 100', 'run'])
        out = simulate(trace + ['state', 'quit'])
        if case == 'cold' and not re.search(r'Stop at 0x0*ff00:', out, re.I):
            raise SystemExit('Fn+Esc with saved settings missed ISP')
        rows = re.findall(r'^0x112[08] ((?:[0-9a-f]{2} ){8})', out, re.M)
        wire = bytes.fromhex(''.join(rows))
        for i, expected in enumerate(replies):
            actual = wire[32*i:32*i+32]
            if actual != expected:
                raise SystemExit(f'PQP restore {case} reply {i}: expected {expected.hex()}, got {actual.hex()}')
        if case == 'backup':
            # Shift down, H, Shift up, ello, world, Shift down, 1, Shift up.
            edges = [(2, 0), (2, 11), (2, 0), (0, 0)]
            for code in (8, 15, 15, 18, 54, 44, 26, 18, 21, 15, 7):
                edges.extend([(0, code), (0, 0)])
            edges.extend([(2, 0), (2, 30), (2, 0), (0, 0)])
            typing.extend(bytes([mods, 0, code]) + bytes(5) for mods, code in edges)
            for mods, code in edges:
                bits = (1 << code) if code else 0
                typing.append(bytes([6, mods]) + bits.to_bytes(30, 'little'))
        reports = re.findall(r'^0x11[89][08] ((?:[0-9a-f]{2} ){8})', out, re.M)
        if bytes.fromhex(''.join(reports)) != b''.join(typing):
            raise SystemExit(f'PQP restore typing mismatch {reports}')
        if radio:
            links = [e for e in radio_events(out) if e[0] in ('link', 'pair')]
            if links != [('pair', 2) if channel else ('link', 0)]:
                raise SystemExit(f'Unexpected PQP {case} handoff {links}')
            continue
        if replay_writes(out) and case in ('cancel', 'cold'):
            raise SystemExit(f'Unexpected PQP flash write during {case}')
    print('Passed Fn+Esc without flash writes and Esc Bootmagic restoring the default map with text retained.')
    cmd[:] = saved
    if enabled('PQP_POWER_ENABLE'):
        print('Passed PQP power, sleep settings, deferred BT2 pairing, dongle selection and cached gauge.')
    print('Passed 976-byte PQP restore, map and macro edits, live isolation, Fn+Delete, rollback and cold boot.')


def main():
    symbols = (BUILD / f'{TARGET}.map').read_text()
    stamp = check_mcc51_stamp() if 'mcc51_program' in symbols else {}
    pqp = args.keymap == 'pqp' or (args.keymap == 'default' and 'mcc51_program' in symbols)
    if enabled('PQP_ENABLE') != pqp or enabled('WIRELESS_DRIVER_BK3632') != WIRELESS:
        raise SystemExit('Unexpected PQP or wireless configuration')
    raw = enabled('RAW_ENABLE')
    dev = enabled('RAW_HID_BOOTLOADER_ENABLE')
    mouse = enabled('MOUSE_ENABLE')
    # The watchdog kick immediately before reading USBIF1 marks each
    # foreground pass, even when protocol_pre_task has been inlined.
    loop = probe('USB poll', 'mov _RSTSTAT,#0x00', 'mov .*,_USBIF1')
    sense = copies('matrix input', 'mov .*,_P7', 'anl .*,#0x0f')
    check_clock_delays(probe('Timer 2 init', 'mov _T2MOD,#0x00'))
    check_timer(loop)
    check_bootmagic(loop, sense)
    cmd = [INITIAL_P7, 'set mem sfr 0x88 56', f'break 0x{loop}', 'run',
           # P7.4 and P0.5 are extra drive lines only on the RK87 Tri-Mode.
           'expression /x (0xac00|(sfr[0xd1]&16)|(sfr[0xe1]&32))',
           'set mem sfr 0x92 1', 'run']
    checks = []
    indicators = []

    def locks(caps=False, win=False):
        if SINK:
            # 2101 drives P0.6/P0.7 low. Check direction and pull-ups too.
            cmd.append('expression /x (0xf7000000|((sfr[0xe1]&192)<<16)|((sfr[0xe9]&192)<<8)|(sfr[0x80]&192))')
            indicators.append(0xc0c000 | (0 if caps else 0x40) | (0 if win else 0x80))

    locks()

    def setup(packet, extra_flags=0):
        data = ' '.join(str(n) for n in bytes.fromhex(packet))
        cmd.extend([f'set mem xram 0x1100 {data}', f'set mem sfr 0x92 {16 | extra_flags}', 'run'])

    def ack():
        cmd.extend(['set mem sfr 0x93 1', 'run'])

    def check(address, expected, label):
        cmd.append(f'dx {address} {address + 7}')
        checks.append((address, expected, label))

    setup('80 06 00 01 00 00 40 00')
    check(0x1108, bytes.fromhex('12 01 10 01 00 00 00 08'), 'device descriptor')
    ack()
    pid = 'ff 01' if SINK else 'c3 00'
    check(0x1108, bytes.fromhex(f'8a 25 {pid} 01 00 01 02'), 'VID/PID and name indices')
    ack()
    check(0x1108, bytes.fromhex('00 01'), 'last descriptor packet')
    setup('80 06 00 03 00 00 ff 00')
    check(0x1108, bytes.fromhex('04 03 09 04'), 'USB languages')
    control_checks = []

    def check_in(length):
        # Include IN_READY so a missing zero-length packet cannot pass.
        cmd.append('expression /x (0xae00|((sfr[0x97]&12)<<4)|(sfr[0x9b]&15))')
        control_checks.append(0x40 | length)

    check_in(4)
    for number, name in enumerate(('Royal Kludge', 'Sink87G RGB' if SINK else 'RK87 Tri-Mode'), 1):
        text = name.encode('utf-16le')
        descriptor = bytes([len(text) + 2, 3]) + text
        setup(f'80 06 {number:02x} 03 09 04 02 00')
        check(0x1108, descriptor[:2], 'short string request')
        check_in(2)
        setup(f'80 06 {number:02x} 03 09 04 ff 00')
        for offset in range(0, len(descriptor), 8):
            if offset:
                ack()
            chunk = descriptor[offset:offset + 8]
            check(0x1108, chunk, name)
            check_in(len(chunk))
        if len(descriptor) % 8 == 0:
            ack()
            check_in(0)
    for invalid in ('03 03 09 04', '01 03 09 05'):
        setup(f'80 06 {invalid} ff 00')
        cmd.append('expression /x (0xae00|(sfr[0x97]&10))')
        control_checks.append(0x0a)
    setup('00 05 07 00 00 00 00 00')
    cmd.append('expression /x (0xab00|sfr[0x96])')
    ack()
    cmd.append('expression /x (0xab00|sfr[0x96])')
    setup('80 06 00 02 00 00 ff 00')
    check(0x1108, bytes.fromhex('09 02 3b 00 02 01 00 a0'), 'configuration')
    for _ in range(3):
        ack()
    mouse_size = 57 if mouse else 0
    check(0x1108, bytes.fromhex(f'22 {0xa4 + mouse_size:02x} 00 07 05 82 03 20' if raw else '22 3f 00 07 05 81 03 08'), 'HID length and endpoint')
    ack()
    ack()
    check(0x1108, bytes.fromhex('00 00 00 09 21 11 01 00'), 'shared interface')
    ack()
    check(0x1108, bytes.fromhex('01 22 19 00 07 05 81 03' if raw else f'01 22 {0x63 + mouse_size:02x} 00 07 05 82 03'), 'shared HID and endpoint')
    ack()
    check(0x1108, bytes.fromhex('10 00 01' if raw else '20 00 01'), 'second endpoint size and interval')
    setup('81 06 00 21 01 00 09 00')
    check(0x1108, bytes.fromhex('09 21 11 01 00 01 22 19' if raw else f'09 21 11 01 00 01 22 {0x63 + mouse_size:02x}'), 'shared HID descriptor')
    setup('81 06 00 22 01 00 ff 00')
    check(0x1108, bytes.fromhex('06 60 ff 09 61 a1 01 15' if raw else '05 01 09 80 a1 01 85 03'), 'second report descriptor')
    setup('81 06 00 22 02 00 ff 00')
    cmd.append('expression /x (0xae00|(sfr[0x97]&10))')
    control_checks.append(0x0a)
    setup('81 06 00 22 00 00 ff 00')
    check(0x1108, bytes.fromhex('05 01 09 06 a1 01'), 'HID descriptor')
    setup('00 09 01 00 00 00 00 00')
    if raw:
        check(0x1180, bytes([1]) + bytes(7), 'initial keyboard report')
    else:
        check(0x1120, bytes(8), 'initial report')

    def raw_request(request):
        setup('21 09 00 02 01 00 20 00')
        for offset in range(0, 32, 8):
            chunk = ' '.join(map(str, request[offset:offset + 8]))
            cmd.extend([f'set mem xram 0x1100 {chunk}', 'set mem sfr 0x9e 8', 'set mem sfr 0x93 16', 'run'])

    if pqp:
        backup = check_pqp(cmd, raw_request)

    def shared_setup(packet):
        if raw:
            packet = packet[:12] + '00' + packet[14:]
        setup(packet)
    shared_setup('21 0a 00 03 01 00 00 00')  # Set all shared idle rates
    shared_setup('21 0a 06 07 01 00 00 00')
    # An unknown ID must stall without changing any of the valid rates.
    for packet in ('21 0a 7f 09 01 00 00 00', 'a1 02 7f 00 01 00 01 00'):
        shared_setup(packet)
        cmd.append('expression /x (0xae00|(sfr[0x97]&10))')
        control_checks.append(0x0a)
    for report_id, idle in [(3, 3), (4, 3), (6, 7)]:
        shared_setup(f'a1 02 {report_id:02x} 00 01 00 01 00')
        check(0x1108, bytes([idle]), 'per-ID idle')
    shared_setup('21 0a 00 00 01 00 00 00')
    setup('02 03 00 00 82 00 00 00')
    setup('82 00 00 00 82 00 02 00')
    check(0x1108, bytes([1, 0]), 'EP2 halt')
    setup('02 01 00 00 82 00 00 00')
    setup('82 00 00 00 82 00 02 00')
    check(0x1108, bytes(2), 'EP2 clear halt')
    shared_setup('21 09 06 02 01 00 02 00')
    cmd.extend(['set mem xram 0x1100 6 4', 'set mem sfr 0x9e 2', 'set mem sfr 0x93 16'])
    # Fork the replay so the watchpoint doesn't renumber scan breakpoints.
    # Hardware may reuse the OUT buffer as soon as firmware rearms EP0.
    led_out = len(cmd)
    cmd.append('run')
    shared_setup('a1 01 06 02 01 00 02 00')
    check(0x1108, bytes([6, 4]), 'NKRO LEDs')
    locks()  # Scroll Lock is independent of Win lock.
    early = cmd[:led_out] + ['break sfr w 0x97', 'run', 'delete 2', 'set mem xram 0x1100 6 0'] + cmd[led_out:]
    early += ['expression /x (0xabcd0000|(xram[0x1108]<<8)|xram[0x1109])', 'quit']
    if not re.search(r'^abcd0604$', simulate(early), re.MULTILINE):
        raise SystemExit('EP0 LED data lost when OUT was rearmed')
    for invalid in ('a1 03 00 00 01 00 01 00', 'a1 01 05 01 01 00 03 00'):
        setup(invalid)
        cmd.append('expression /x (0xae00|(sfr[0x97]&10))')
        control_checks.append(0x0a)
    setup('21 0b 00 00 00 00 00 00')
    setup('a1 03 00 00 00 00 01 00')
    check(0x1108, b'\x00', 'boot protocol')

    def boot_leds(value):
        setup('21 09 00 02 00 00 01 00')
        cmd.extend([f'set mem xram 0x1100 {value}', 'set mem sfr 0x9e 1', 'set mem sfr 0x93 16', 'run'])

    boot_leds(2)
    setup('a1 01 00 02 00 00 01 00')
    check(0x1108, b'\x02', 'LED output readback')
    locks(caps=True)
    cmd.append(f'break {sense}')

    # Debounce runs on the millisecond clock, so a fixed number of passes
    # falls short once passes get faster. Time 40 idle passes, then give a
    # scan without a pass count enough passes for DEBOUNCE + 2 ms, plus two
    # to report the change, and never fewer than five.
    timer = data_object('timer_count')
    clock = f'(({timer(1)}<<8)|{timer()})'
    timed = simulate(cmd + ['commands 2 run', f'expression /x (0xab000000|{clock})'] + ['run'] * 40 +
                     [f'expression /x (0xab000000|{clock})', 'quit'])
    start, end = (int(v, 16) for v in re.findall(r'^ab00([0-9a-f]{4})$', timed, re.MULTILINE)[-2:])
    passes = 5
    if end != start:
        passes = max(5, -(-40 * (option('DEBOUNCE', 5) + 2) // ((end - start) & 0xffff)) + 2)

    def scan(positions, ticks=None, consume=True):
        if ticks is None:
            ticks = passes
        # s51 has no SH68F90 GPIO model. Just before each pin read, pull
        # low only those inputs whose corresponding output is selected.
        levels = ['((sfr[0xf8]&240)|15)', '24']
        for pos in positions:
            row, col = divmod(pos, 6)
            port, bit = DRIVES[row]
            pin = col if col < 4 else col - 1
            levels[col >= 4] += f'^((sfr[{port}]&{1 << bit})?0:{1 << pin})'
        cmd.append(f'commands 2 expression sfr[0xf8]={levels[0]};expression sfr[0x88]=(sfr[0x88]&231)|({levels[1]});run')
        for _ in range(ticks):
            if consume:
                cmd.append('set mem sfr 0x9a 0')
            cmd.append('run')

    if pqp:
        if enabled('PQP_EEPROM_SHADOW'):
            check_pqp_restore(cmd, loop, sense, scan, setup, raw_request, timer, backup, symbols)
        # Sample each scan. s51 aliases EP1CON with SBUF and can advance
        # to the next half of a report even without an explicit ACK.
        start = len(cmd)
        scan([])
        raw_request(bytes.fromhex('f1 00 01 00 00 09 00 02 01 00').ljust(32, b'\0'))
        for _ in range(2):
            cmd.extend(['set mem sfr 0x99 0', 'run'])
        for positions in ([59], []):
            for _ in range(passes + 2):
                scan(positions, 1)
                cmd.extend(['dx 0x1120 0x112f', 'set mem sfr 0x99 0'])
            if positions:
                # Suspend cancels the subscription before Fn is released.
                cmd.extend(['set mem sfr 0x92 2', 'run', 'set mem sfr 0x92 4', 'run'])
        output = simulate(cmd + ['quit'])
        rows = re.findall(r'^0x112[08] ((?:[0-9a-f]{2} ){8})', output, re.M)
        wire = bytes.fromhex(''.join(rows[-4 * (passes + 2):]))
        events = [wire[i:i + 16] for i in range(0, len(wire), 16) if wire[i] == 0xf1]
        if events != [bytes.fromhex('f1 02 00 00 06 01 00 05 01 02').ljust(16, b'\0')]:
            raise SystemExit(f'Incorrect PQP layer events across suspend: {events}')
        del cmd[start:]
        print('Passed PQP layer event and subscription cancellation.')

    # Replay the configured boot keyboard separately. s51 does not time WKUP,
    # so clear it by hand and verify we issue only one pulse per suspend.
    start = len(cmd)
    scan([])
    suspend, resume, sof = 2, 4, 8
    # The last SOF before idle may still be latched at suspend. Only a
    # subsequent SOF should wake the keyboard without explicit bus activity.
    expected_wake = []
    for enable, entry, exit_flags in ((False, suspend, resume), (True, suspend, resume),
                                      (True, suspend | sof, sof), (False, suspend, resume)):
        expected_wake.extend([2, 3, 1, 0] if enable else [0, 1, 1, 0])
        setup(f'00 {3 if enable else 1:02x} 01 00 00 00 00 00')
        setup('80 00 00 00 00 00 02 00')
        cmd.append('expression /x (0xabcd0000|xram[0x1108])')
        cmd.extend([f'set mem sfr 0x92 {entry}', 'run'])
        scan([9], passes * 3)
        cmd.append('expression /x (0xabcd0000|(sfr[0x91]&3))')
        cmd.append('expression sfr[0x91]&=253')
        scan([])
        scan([9])
        cmd.append('expression /x (0xabcd0000|(sfr[0x91]&3))')
        cmd.extend([f'set mem sfr 0x92 {exit_flags}', 'run'])
        scan([])
        cmd.append('expression /x (0xabcd0000|(sfr[0x91]&3))')
    # RESUME and SETUP take precedence even when all three flags overlap.
    cmd.extend([f'set mem sfr 0x92 {suspend | sof | resume}', 'run'])
    cmd.append('expression /x (0xabcd0000|(sfr[0x91]&3))')
    setup('80 00 00 00 00 00 02 00', extra_flags=suspend | sof)
    cmd.append('expression /x (0xabcd0000|(sfr[0x91]&3))')
    expected_wake.extend([0, 0])
    wake = re.findall(r'^abcd([0-9a-f]{4})$', simulate(cmd + ['quit']), re.M)
    if [int(v, 16) for v in wake] != expected_wake:
        raise SystemExit(f'Incorrect host-controlled USB wake: {wake}')
    del cmd[start:]
    print('Passed USB remote wake, overlapping suspend/SOF, RESUME and SETUP.')

    def transitions(values):
        return [x for i, x in enumerate(values) if not i or values[i - 1] != x]

    if args.actions:
        if raw:
            raise SystemExit('Use the standard USB endpoints for --actions')
        # Observe every scan during release. A tap can occupy just one report.
        def sample():
            cmd.append('expression /x (0xabcd0000|(xram[0x1120]<<8)|xram[0x1122])')

        def settle():
            advance_timer(cmd, timer, 1)
            scan([], passes * 2)

        def layer():
            cmd.append(f'expression /x (0xabcd8000|{data_object("layer_state")()})')

        expected = []
        for pos, usage in [(3, 0x39), (35, 0x2c)]:
            scan([pos])
            sample()
            for _ in range(2 * passes):
                scan([], 1)
                sample()
            settle()
            sample()
            expected.extend([0, usage, 0])
            scan([pos])
            advance_timer(cmd, timer, 1)
            scan([pos])
            if pos == 3:
                sample()
                scan([pos, 9])
                sample()
                expected.extend([0x100, 0x104])
            else:
                layer()
                expected.append(0x8002)
            settle()
            sample()
            layer()
            expected.extend([0, 0x8000])
        for pos, usage in [(10, 0x0204), (16, 0x0005)]:  # OSM(Shift), OSL(1)
            scan([pos])
            scan([])
            for _ in range(passes * 2):
                scan([9], 1)
                sample()
            settle()
            sample()
            layer()
            scan([9])
            sample()
            settle()
            sample()
            expected.extend([0, usage, 0, 0x8000, 4, 0])
        output = simulate(cmd + ['quit'])
        actual = [int(x, 16) for x in re.findall(r'^abcd([0-9a-f]{4})$', output, re.M)]

        if transitions(actual) != transitions(expected):
            raise SystemExit(f'Incorrect dual-role reports: {actual} vs {expected}')
        print('Passed Caps/Ctrl and Space/Fn tap, hold and release, one-shot Shift and Fn.')
        return

    if enabled('DYNAMIC_MACRO_ASYNC'):
        start = len(cmd)
        address = 0x1180 if raw else 0x1120

        def macro_chord(pos):
            scan([59])
            scan([59, pos])
            scan([59])
            scan([])

        def watch_macro():
            cmd.append(f'expression /x (0xabcd0000|(xram[{address}]<<8)|xram[{address + 2}])')

        for slot, pos in [(10, 9), (16, 15)]:  # Record A D and S D
            macro_chord(slot)
            scan([pos])
            scan([])
            scan([21])
            scan([])
            macro_chord(22)
        for play in (28, 40):
            macro_chord(play)
            for _ in range(8):
                watch_macro()
                advance_timer(cmd, timer, 1)
                scan([], 1)

        # Interrupt playback while its first key is down. The real key
        # must take over, then no delayed macro event may appear.
        macro_chord(28)
        scan([27])
        watch_macro()
        scan([])
        for _ in range(5):
            advance_timer(cmd, timer, 1)
            scan([], 1)
            watch_macro()
        reports = [int(x, 16) for x in re.findall(r'^abcd([0-9a-f]{4})$', simulate(cmd + ['quit']), re.M)]
        actual, tail = reports[:-6], reports[-6:]
        if transitions(actual) != [4, 0, 7, 0, 22, 0, 7, 0]:
            raise SystemExit(f'Incorrect dynamic macro replay: {actual}')
        if tail != [9, 0, 0, 0, 0, 0]:
            raise SystemExit(f'Incorrect dynamic macro interruption: {tail}')
        del cmd[start:]
        # Start with both slots empty each time. Fill through the last
        # event in either direction and check that one extra tap is ignored.
        if enabled('DYNAMIC_MACRO_COMPACT'):
            capacity = option('DYNAMIC_MACRO_SIZE', 64)
            for slot, play in ((10, 28), (16, 40)):
                macro_chord(slot)
                for i in range(capacity // 2):
                    scan([15 if i % 2 else 9])  # alternate S and A
                    scan([])
                scan([21])
                scan([])
                macro_chord(22)
                macro_chord(play)
                for _ in range(capacity + 4):
                    watch_macro()
                    advance_timer(cmd, timer, 1)
                    scan([], 1)
                output = simulate(cmd + ['quit'])
                replay = [int(x, 16) for x in re.findall(r'^abcd([0-9a-f]{4})$', output, re.M)]
                expected = [v for i in range(capacity // 2) for v in (22 if i % 2 else 4, 0)]
                if transitions(replay) != expected:
                    raise SystemExit(f'Incorrect full macro replay for slot {slot}: {replay}')
                del cmd[start:]
        print('Passed two-slot dynamic macro recording, capacity, playback, release and interruption.')

    boot = True

    def keys(positions, usage=0, mods=0):
        scan(positions)
        if boot or not raw:
            check(0x1180 if raw else 0x1120, bytes([mods, 0, usage, 0, 0, 0, 0, 0]), f'keys {positions}')

    for pos, usage in enumerate(KEYS):
        if not usage or usage == 0xff:
            continue
        if usage >= 0xe0:
            keys([pos], mods=1 << (usage - 0xe0))
        else:
            keys([pos], usage)
        keys([])
    keys([4, 9], 4, 2)  # Shift + A
    keys([])
    keys([59])
    keys([59, 15])  # Fn+S selects Mac.
    keys([])
    keys([11], mods=4)
    keys([])
    keys([17], mods=8)
    keys([])
    keys([53], mods=0x80)
    keys([])
    for pos in range(12, 84, 6):
        keys([pos], KEYS[pos])
        keys([])
    keys([59])
    keys([59, 24], 0x52, 1)  # Ctrl+Up
    keys([59])
    keys([59, 30], 7, 8)  # Command+D
    keys([59])
    keys([59, 9])  # Fn+A returns to Windows.
    keys([])
    if SINK:
        keys([82], mods=0x20)
        keys([82, 0], 0x29, 0x20)  # Right Shift + Esc
        keys([])
        keys([59])
        keys([59, 82], mods=0x20)  # Fn + Right Shift
        keys([])
        for mods in (0, 8):  # Fn+Win locks and unlocks the GUI key.
            keys([59])
            keys([59, 11])
            keys([])
            locks(caps=not mods, win=not mods)
            if not mods:
                cmd.extend(['set mem sfr 0x92 2', 'run'])  # Suspend with both lit.
                locks()
                cmd.extend(['set mem sfr 0x92 4', 'run'])
                locks(caps=True, win=True)
                boot_leds(1)  # Num Lock only, leaving the Win indicator on.
                locks(win=True)
            keys([11], mods=mods)
            keys([])
    keys([59])  # Fn
    keys([59, 9])  # Fn+A selects Windows.
    keys([59])
    for pos in (25, 31, 37, 43, 49, 55, 67, 73):
        keys([59, pos], KEYS[pos])
        keys([59])
    for arrow, usage in [(89, 0x4a), (94, 0x4b), (95, 0x4e), (101, 0x4d)]:
        keys([59, arrow], 0 if enabled('RK87_PWM') else usage)
        keys([59])
    keys([])
    keys([89], 0x50)  # Back to Left
    keys([])
    def shared(data, label):
        cmd.append('expression /x (0xae00|(sfr[0x9d]&127))')
        control_checks.append(len(data))
        for offset in range(0, len(data), 8):
            check(0x1180 + offset, data[offset:offset + 8], label)

    def bitmap(positions):
        result = bytearray(32)
        result[0] = 6
        for pos in positions:
            code = KEYS[pos]
            if code >= 224:
                result[1] |= 1 << (code - 224)
            else:
                result[2 + code // 8] |= 1 << (code % 8)
        return bytes(result)

    # Report protocol is the power-on default. The other keyboard interface
    # must stay released while NKRO is in use.
    setup('21 0b 01 00 00 00 00 00')
    boot = False
    chord = [4, 9, 15, 21, 27, 45, 51, 57, 63]  # Shift + ASDFJKL;
    for positions in (chord, chord[1:], [], [65], []):
        scan(positions, 12)
        shared(bitmap(positions), f'NKRO {positions}')
        if not raw:
            check(0x1120, bytes(8), 'no duplicate boot keys')
    # Left lives in the second EP0 packet. Releasing it while the
    # transfer is in progress must not alter the original snapshot.
    scan([9, 89])
    shared_setup('a1 01 06 01 01 00 20 00')
    for offset in range(0, 32, 8):
        if offset == 8:
            scan([9])
        if offset:
            ack()
        check(0x1108, bitmap([9, 89])[offset:offset + 8], 'GET_REPORT NKRO')
    # Change protocol with A held. It must not reappear after returning.
    setup('21 0b 00 00 00 00 00 00')
    boot = True
    keys([])
    if not raw:
        shared(bitmap([]), 'NKRO release on boot protocol')
    keys([15], 0x16)
    keys([])
    setup('21 0b 01 00 00 00 00 00')
    boot = False
    scan([15])
    shared(bitmap([15]), 'clean return to NKRO')
    scan([])
    usages = [0x194, 0x223, 0x18a, 0x183, 0xb6, 0xb5, 0xcd, 0xb7, 0xe9, 0xea, 0xe2, 0x192]
    if not SINK:
        usages = [0x194, 0x223, 0x18a, 0x192, 0x183, 0xb7, 0xb6, 0xcd, 0xb5, 0xe2, 0xea, 0xe9]
    scan([59])
    scan([59, 15])  # Mac
    scan([])
    scan([59])
    for n, usage in enumerate([0x70, 0x6f, None, None, *usages[4:]], 1):
        if usage is None:  # Keyboard chords already checked in boot protocol.
            continue
        scan([59, 6 * (n + 1)])
        shared(bytes([4, usage & 255, usage >> 8]), f'Mac Fn+F{n}')
        scan([59])
        shared(bytes([4, 0, 0]), f'Mac Fn+F{n} release')
    scan([59, 9])  # Windows
    scan([])
    scan([59])
    for n, usage in enumerate(usages, 1):
        scan([59, 6 * (n + 1)])
        shared(bytes([4, usage & 255, usage >> 8]), f'Fn+F{n}')
        if n == 1:
            # Read back all three IDs with a nonzero 16-bit usage.
            for payload in (bytes([3, 0, 0]), bytes([4, 0x94, 1]), bitmap([])):
                shared_setup(f'a1 01 {payload[0]:02x} 01 01 00 20 00')
                for offset in range(0, len(payload), 8):
                    if offset:
                        ack()
                    check_in(min(8, len(payload) - offset))
                    check(0x1108, payload[offset:offset + 8], 'independent HID reports')
        scan([59])
        shared(bytes([4, 0, 0]), f'Fn+F{n} release')
    scan([])
    if WIRELESS and mouse:
        scan([59])
        for pos, button in ((44, 1), (56, 2)):  # U and O
            scan([59, pos])
            shared(bytes([2, button, 0, 0, 0, 0]), 'mouse button')
            scan([59])
            shared(bytes([2, 0, 0, 0, 0, 0]), 'mouse release')
        scan([59, 57])  # Fn+L
        cmd.append('expression /x (0xae00|((xram[0x1180]==2)&&(xram[0x1182]>0)&&(xram[0x1182]<128)))')
        control_checks.append(1)
        # Repeat movement after the initial delay, then leave the endpoint
        # untouched for the same interval once the movement key is up.
        cmd.append('set mem xram 0x1180 0')
        advance_timer(cmd, timer, 1)
        scan([59, 57])
        cmd.append('expression /x (0xae00|xram[0x1180])')
        control_checks.append(2)
        shared_setup('a1 01 02 01 01 00 06 00')
        check(0x1108, bytes([2, 0, 0, 0, 0, 0]), 'no repeated mouse motion')
        scan([])
        cmd.append('set mem xram 0x1180 0')
        advance_timer(cmd, timer, 1)
        scan([])
        cmd.append('expression /x (0xae00|xram[0x1180])')
        control_checks.append(0)
    # Hold the endpoint busy while a full tap is generated.
    cmd.append('set mem sfr 0x9a 4')
    scan([9], consume=False)
    scan([], consume=False)
    scan([], 1)
    shared(bitmap([9]), 'buffered tap')
    scan([], 1)
    shared(bitmap([]), 'buffered release')
    request = bytes([0xf1]) + bytes(31) if pqp else bytes([11, *range(1, 32)])
    if WIRELESS:
        timer = data_object('timer_count')

        def pair():
            keys([59])
            keys([59, 62])  # Fn + P
            advance_timer(cmd, timer, 12)
            keys([59, 62])
            keys([59])
            keys([])

        poll_link = trace_radio(cmd, symbols)
        for channel in CHANNELS:
            caps = SINK and channel in (0, 2)
            radio_reply(cmd, channel, state=0x1a if caps else 0x18)
            keys([59])
            keys([59, host_key(channel or 4)])
            keys([])
            if channel == CHANNELS[0]:
                # Set both names before the first Bluetooth link request.
                for _ in range(3):
                    advance_timer(cmd, timer, 1)
                    keys([])
            # The first link poll is timer-driven. A fixed number of foreground
            # loops can end before the radio accepts key events. Stop at the
            # poll, then re-enable the loop breakpoint and finish the poll.
            cmd.extend(['commands 1 run', f'tbreak 0x{poll_link}', 'run', 'commands 1', 'run'])
            keys([9])
            shared(bitmap([]), 'no NKRO while wireless')
            locks(caps=caps)
            if dev or pqp:
                raw_request(request)
                cmd.append('expression /x (0xae00|(sfr[0x9c]&31))')
                control_checks.append(0)
            keys([])
            keys([59])
            keys([59, 60 if SINK else 78])  # Volume up
            keys([59])
            keys([])
            if channel == 1:
                pair()
        pair()  # Dongle pairing must never write Bluetooth names.
        keys([59])
        keys([59, host_key(5)])  # USB shortcut returns to USB
        keys([])
        scan([9])
        shared(bitmap([9]), 'NKRO after returning from radio')
        locks()  # The dongle reported Caps, the USB host did not.
        scan([])
        shared(bitmap([]), 'NKRO release after radio')
    if dev:
        # The transfer must contain all 32 bytes. A new SETUP cancels it.
        setup('21 09 00 02 01 00 20 00')
        cmd.extend(['set mem xram 0x1100 11', 'set mem sfr 0x9e 1', 'set mem sfr 0x93 16', 'run',
                    'expression /x (0xae00|(sfr[0x97]&10))'])
        control_checks.append(0x0a)
        setup('21 09 00 02 01 00 20 00')
        cmd.extend(['set mem xram 0x1100 11', 'set mem sfr 0x9e 8', 'set mem sfr 0x93 16', 'run'])
        setup('80 08 00 00 00 00 01 00')
        cmd.append('break 0xff00')
        cmd.extend(['run'] * 55)
        raw_request(request)
        for offset in (0, 16):
            if offset:
                cmd.extend(['set mem sfr 0x99 0', 'run'])
            cmd.append('expression /x (0xae00|(sfr[0x9c]&31))')
            control_checks.append(16)
            check(0x1120, request[offset:offset + 8], 'raw HID echo')
            check(0x1128, request[offset + 8:offset + 16], 'raw HID echo')
        cmd.extend(['delete 1', 'run', 'expression /x (0xaf000000|(sfr[224]<<16)|(sfr[240]<<8)|(sfr[168]&128))'])
    cmd.extend(['state', 'quit'])

    output = simulate(cmd)
    actual = [int(x, 16) for x in re.findall(r'^f7([0-9a-f]{6})$', output, re.MULTILINE)]
    if actual != indicators:
        raise SystemExit(f'Incorrect Caps/Win indicators: {actual} vs {indicators}')
    if SINK:
        print('Passed active-low Caps and Win indicators, USB suspend and resume.')
    if re.findall(r'^ac[0-9a-f]{2}$', output, re.MULTILINE) != ['ac00' if SINK else 'ac30']:
        raise SystemExit('Incorrect extra matrix drive directions')
    if dev:
        if not re.search(r'^af5aa500$', output, re.MULTILINE) or 'Stop at 0x00ff00' not in output:
            raise SystemExit('Incorrect raw HID ISP handoff')
        print('Passed raw HID ISP handoff.')
    reads = re.findall(r'^0x(1108|1120|1128|1180|1188|1190|1198) ((?:[0-9a-f]{2} ){8})', output, re.MULTILINE | re.IGNORECASE)
    for (addr, expected, label), (actual_addr, data) in zip(checks, reads, strict=True):
        if int(actual_addr, 16) != addr or not bytes.fromhex(data).startswith(expected):
            raise SystemExit(f'{label} expected {expected.hex(" ")}, got {data}')
    if re.findall(r'^ab[0-9a-f]{2}$', output, re.MULTILINE) != ['ab00', 'ab07']:
        raise SystemExit('SET_ADDRESS must take effect only after its status ACK')
    if [int(v, 16) for v in re.findall(r'^ae([0-9a-f]{2})$', output, re.MULTILINE)] != control_checks:
        raise SystemExit('Incorrect USB length, terminator or stall')
    if WIRELESS:
        events = radio_events(output)
        expected_events = RADIO_NAMES.copy()
        for peer in CHANNELS:
            expected_events.extend([('link', peer), ('key', 4), ('key', 0), ('media', 0xe9), ('media', 0)])
            if peer == 1:
                expected_events.append(('pair', 1))
        expected_events.extend([('pair', 0), ('idle', 1)])
        if events != expected_events:
            raise SystemExit(f'Unexpected wireless events {events}')
        print(f'Passed SPI timing, framing, channels {CHANNELS}, pairing request and return to USB.')
    check_reboot(cmd, loop, sense, scan, setup, timer)
    check_qk_boot(cmd, loop, sense, scan, setup, timer)
    if WIRELESS:
        # Start again without a single USB event. TCON.5 on the simulated
        # 8052 aliases P5.5, so inject the switch at the actual pin read.
        switch = probe('USB switch', 'jn?b _mode_usb,.*|mov c,_mode_usb')
        if enabled('RK87_PWM'):
            check_pwm(cmd, symbols, loop, sense, scan, setup, stamp.get('xpage', False))
        check_storage(cmd, symbols, loop, sense, switch, timer, scan)
        cmd = [INITIAL_P7, 'set mem sfr 0x88 24', f'break 0x{loop}', 'run', f'break {sense}']
        trace_radio(cmd, symbols)
        radio_reply(cmd, 0)
        cmd.append(f'break 0x{switch}')
        for level in ('&=223', '|=32', '&=223'):
            cmd.append(f'commands 7 expression sfr[136]{level};run')
            scan([], 50, consume=False)
            scan([9], consume=False)
            scan([], consume=False)
        cmd.extend(['state', 'quit'])
        cold = simulate(cmd)
        # Only the two low periods should produce wireless typing.
        typing = [('link', 0), ('key', 4), ('key', 0)]
        if radio_events(cold) != typing + [('idle', 1)] + typing:
            raise SystemExit('Incorrect wireless cold boot or mode switch routing')
        print('Passed dongle startup without USB and both switch transitions.')
        check_standby(cmd, symbols, loop, sense, switch, timer, scan, setup)
    peak = re.search(r'Most value of stack pointer= (0x[0-9a-f]+)', output)[1]
    print(f'Passed USB control transfers, 87 keys, boot, NKRO, media and Fn layer. Peak simulated SP {peak}.')


if __name__ == '__main__':
    main()
