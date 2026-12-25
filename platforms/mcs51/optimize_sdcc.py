# SPDX-License-Identifier: GPL-2.0-or-later
"""Conservative rewrites of SDCC 4.6 MCS-51 assembly before the first link."""
import argparse
import re
from collections import Counter, defaultdict
from pathlib import Path
from typing import NamedTuple

from collect_sdcc import COMMENTS, GLOBAL, REGISTER, blocks, collect


def functions(source, protected):
    """Treat unknown blocks and functions with hand-written code or tables as opaque."""
    for name, body in blocks(source):
        if (name in protected or '__asm' in body or '__endasm' in body or '__interrupt' in body
                or re.search(r'(?m)^[ \t]*(?:jmp\s+@|\.(?:db|byte)\b)', body)):
            name = None
        yield name, body


def instruction(line):
    return ' '.join(line.partition(';')[0].split()).replace(', ', ',')


def fold_empty(sources, protected):
    # A RET can also be an identity function (argument already in DPL/DPH).
    # Fold only direct transfers. Leave address-taken definitions for GC.
    definitions = Counter(sym for text in sources.values() for sym in re.findall(r'(?m)^(_\w+):', text))
    empty = set()
    for text in sources.values():
        public = set(GLOBAL.findall(text))
        for name, body in functions(text, protected):
            if name in public and definitions[name] == 1:
                if COMMENTS.sub('', REGISTER.sub('', body)).split() == [name + ':', 'ret']:
                    empty.add(name)

    def replace(match):
        if match[2] not in empty:
            return match[0]
        return '\tret' if match[1] == 'ljmp' else ''

    direct = re.compile(r'(?m)^[ \t]*(lcall|ljmp)[ \t]+(_\w+)[ \t]*$')
    return {path: ''.join(direct.sub(replace, body) if name else body
                          for name, body in functions(text, protected))
            for path, text in sources.items()}


LOAD = re.compile(r'mov dptr,#(?:(_\w+)|\((_\w+) \+ (0x[\da-fA-F]+)\))')
# Whitelist destinations. Numeric direct writes can also alias DPL or DPH.
PRESERVE = re.compile(
    r'movx (?:@dptr,a|a,@dptr)|movc a,@a\+dptr|clr [ac]|'
    r'(?:mov|anl|orl|xrl|add|addc|subb) (?:a|r[0-7]|b),[^,]+|'
    r'(?:inc|dec) (?:a|r[0-7])|push (?:acc|ar[0-7])'
)


def step_dptr(body):
    """Replace redundant three-byte loads within one straight-line basic block."""
    symbol, pos = None, 0
    lines = body.splitlines(True)
    for i, line in enumerate(lines):
        op = instruction(line)
        if not op:
            continue
        load = LOAD.fullmatch(op)
        if load:
            name = load[1] or load[2]
            offset = int(load[3] or '0', 16)
            if symbol == name and 0 <= offset - pos < 3:
                lines[i] = '\tinc\tdptr\n' * (offset - pos)
            symbol, pos = name, offset
        elif op == 'inc dptr':
            pos += 1
        elif not PRESERVE.fullmatch(op):
            symbol = None
    return ''.join(lines)


# No local symbols, branch targets, or expressions in a shared suffix.
OPERAND = r'(?:a|r[0-7]|ar[0-7]|@r[01]|dpl|dph|sp|acc|b|c|@dptr|dptr|#0x[0-9a-f]+)'
STRAIGHT = re.compile(
    r'(?:mov|movx|movc|add|addc|subb|anl|orl|xrl|clr|setb|pop|push|inc|dec|rlc|rrc|rl|rr|swap|cpl) '
    + OPERAND + '(?:,' + OPERAND + ')?'
)
DIRECT = re.compile(r'\b(?:sp|acc|dph|dpl|ar[0-7]|b)\b|#')


def cost(op, public):
    """Lower bound on instruction length, or zero to stop matching."""
    if op == 'ret':
        return 1
    if op.startswith('lcall ') and op[6:] in public:
        return 3
    if STRAIGHT.fullmatch(op):
        return 2 if DIRECT.search(op) else 1
    return 0


class Suffix(NamedTuple):
    lines: list
    start: int
    end: int
    size: int


def suffixes(body, public):
    run = []
    for i, line in enumerate(body):
        op = instruction(line)
        if not op:
            continue
        size = cost(op, public)
        if not size:
            run.clear()
            continue
        run.append((i, op, size))
        if op == 'ret':
            # Bound work for large blocks. Never share across a label.
            total = 0
            key = ()
            for start, insn, length in reversed(run[-32:]):
                total += length
                key = (insn,) + key
                if total > 3:
                    yield key, Suffix(body, start, i, total)
            run.clear()


def share_tails(sources, protected):
    """Jump to an existing RET suffix without adding another return address."""
    candidates = defaultdict(list)
    chunks = {}
    if any('__pqtail' in text for text in sources.values()):
        return sources  # The private assembler namespace is already in use.
    for path, text in sources.items():
        public = set(GLOBAL.findall(text))
        # Direct arN references must mean the same thing in both modules.
        bank_zero = all(int(value, 16) == int(reg) for reg, value in
                        re.findall(r'(?m)^[ \t]*ar([0-7])\s*=\s*(0x\w+)', text))
        chunks[path] = []
        for name, body in functions(text, protected):
            lines = body.splitlines(True)
            chunks[path].append(lines)
            if name and bank_zero:
                for key, suffix in suffixes(lines, public):
                    candidates[key].append(suffix)

    # Longest first. Once an exit is used, no shorter match may rewrite it.
    used = set()
    serial = 0
    for group in sorted(candidates.values(), key=lambda g: -g[0].size):
        group = [s for s in group if (id(s.lines), s.end) not in used]
        if len(group) < 2:
            continue
        label = f'__pqtail{serial}'
        serial += 1
        for index, (lines, start, end, _) in enumerate(group):
            used.add((id(lines), end))
            if index == 0:
                # A global equate preserves ASxxxx's numeric local label scope.
                lines[start] = label + ' == .\n' + lines[start]
            else:
                for i in range(start, end + 1):
                    if instruction(lines[i]):
                        lines[i] = ''
                lines[start] = f'\t.globl {label}\n\tljmp\t{label}\n'
    return {path: ''.join(''.join(body) for body in units) for path, units in chunks.items()}


def optimize(sources, passes, keep=()):
    protected = {'_' + name for name in keep}
    sources = dict(collect(sources, keep))
    if 'empty' in passes:
        # Removing a tail jump may expose a new single-RET wrapper.
        while True:
            folded = fold_empty(sources, protected)
            if folded == sources:
                break
            sources = dict(collect(folded, keep))
    if 'step' in passes:
        sources = {path: ''.join(step_dptr(body) if name else body
                                 for name, body in functions(text, protected))
                   for path, text in sources.items()}
    if 'tails' in passes:
        sources = share_tails(sources, protected)
    return sources


def write_asm(output, text):
    data = text.encode('utf-8', 'surrogateescape')
    if not output.exists() or output.read_bytes() != data:
        output.write_bytes(data)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--keep', action='append', default=[])
    parser.add_argument('--pass', dest='passes', action='append', default=[],
                        choices=('empty', 'step', 'tails', 'page'))
    parser.add_argument('inputs', nargs='+', type=Path)
    args = parser.parse_args()
    sources = {path: path.read_bytes().decode('utf-8', 'surrogateescape') for path in args.inputs}
    suffix = '.wide.asm' if 'page' in args.passes else '.asm'
    for path, text in optimize(sources, args.passes, args.keep).items():
        write_asm(path.with_suffix(suffix), text)
