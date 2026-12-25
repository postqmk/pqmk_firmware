# SPDX-License-Identifier: GPL-2.0-or-later
"""Shorten MCS-51 direct transfers after a preliminary link and check the final link."""
import argparse
import re
from bisect import bisect_left
from pathlib import Path
from typing import NamedTuple

from optimize_sdcc import functions, write_asm

PAGE = 2048
# Ignore only declarations inserted by share_tails, preserving line numbers.
TAIL = re.compile(r'(?m)^(__pqtail\d+ == \.|[ \t]*\.globl __pqtail\d+)$')
TRANSFER = re.compile(
    r'\s+([0-9A-F]{6}) ((?:[0-9A-F]{2} )+)\s*\[\s*\d+\]\s+(\d+)\s+'
    r'([al](?:call|jmp))\s+(_\w+|\d+\$)\s*$'
)


class Branch(NamedTuple):
    pc: int
    target: int
    op: str
    symbol: str


def eligible(text, protected):
    pos = 1
    for name, body in functions(TAIL.sub(r'; \1', text), protected):
        end = pos + body.count('\n')
        if name:
            yield from range(pos, end)
        pos = end


def listing(text):
    """Decode destinations from relocated bytes, independently of symbol names."""
    for row in text.splitlines():
        match = TRANSFER.fullmatch(row)
        if not match:
            continue
        pc = int(match[1], 16)
        data = bytes.fromhex(match[2])
        line = int(match[3])
        op, symbol = match[4], match[5]
        if op.startswith('a'):
            if len(data) != 2 or data[0] & 31 != (17 if op == 'acall' else 1):
                raise ValueError(f'Bad short transfer at {pc:#x}')
            target = ((pc + 2) & 0xf800) | ((data[0] & 0xe0) << 3) | data[1]
        else:
            if len(data) != 3 or data[0] != (18 if op == 'lcall' else 2):
                raise ValueError(f'Bad long transfer at {pc:#x}')
            target = int.from_bytes(data[1:], 'big')
        yield line, Branch(pc, target, op, symbol)


def plan(branches):
    """Each shortening removes one byte. Recheck pages after every removal."""
    chosen = {key for key, b in branches.items() if abs(b.pc - b.target) < PAGE}
    while True:
        cuts = sorted(branches[key].pc for key in chosen)

        def relocate(addr):
            return addr - bisect_left(cuts, addr)

        def fits(branch):
            pc = relocate(branch.pc)
            # ACALL/AJMP use the page of PC+2. ASlink also checks the
            # instruction's page, so leave boundary-spanning transfers long.
            return pc // PAGE == (pc + 2) // PAGE == relocate(branch.target) // PAGE

        bad = {key for key in chosen if not fits(branches[key])}
        if not bad:
            break
        chosen -= bad

    for key, (pc, target, op, symbol) in branches.items():
        yield key, Branch(relocate(pc), relocate(target), 'a' + op[1:] if key in chosen else op, symbol)


def read(path):
    return path.read_bytes().decode('utf-8', 'surrogateescape')


def relax(map_file, inputs, protected, verify):
    match = re.search(r'^CSEG\s+([0-9A-F]+)\s+([0-9A-F]+)', read(map_file), re.M)
    if not match:
        raise ValueError(f'No CSEG in {map_file}')
    start, size = (int(value, 16) for value in match.groups())
    segment = range(start, start + size)
    sources = {}
    branches = {}
    for wide in inputs:
        path = wide.with_suffix('').with_suffix('.asm')
        text = read(wide)
        lines = sources[path] = text.splitlines(True)
        allowed = set(eligible(text, protected))
        for line, branch in listing(read(wide.with_suffix('.rst'))):
            if line not in allowed or branch.pc not in segment or branch.target not in segment:
                continue
            if lines[line - 1].split() != [branch.op, branch.symbol] or not branch.op.startswith('l'):
                raise ValueError(f'Unexpected preliminary listing at {wide}:{line}')
            branches[path, line] = branch

    expected = dict(plan(branches))
    if verify:
        for path in sources:
            for line, actual in listing(read(path.with_suffix('.rst'))):
                want = expected.pop((path, line), None)
                if want and actual != want:
                    raise ValueError(f'Incorrect relocation at {path}:{line}: {actual} expected {want}')
        if expected:
            raise ValueError(f'Missing final transfer at {next(iter(expected))}')
    else:
        for (path, line), branch in expected.items():
            if branch.op.startswith('a'):
                sources[path][line - 1] = f'\t{branch.op}\t{branch.symbol}\n'
        for path, lines in sources.items():
            write_asm(path, ''.join(lines))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--verify', action='store_true')
    parser.add_argument('--keep', action='append', default=[])
    parser.add_argument('map', type=Path)
    parser.add_argument('inputs', nargs='+', type=Path)
    args = parser.parse_args()
    relax(args.map, args.inputs, {'_' + name for name in args.keep}, args.verify)
