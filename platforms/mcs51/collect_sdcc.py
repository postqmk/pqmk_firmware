# SPDX-License-Identifier: GPL-2.0-or-later
"""Discard unreachable SDCC MCS-51 functions before assembling the project.

SDCC emits out-of-line copies of static inline helpers even when every use
was inlined. The linker takes a whole .rel at a time. Work on compiler
output, so inlining, constant folding and weak hook resolution are finished.
"""
import argparse
import re
from collections import defaultdict
from pathlib import Path

AREA = re.compile(r'(?m)(?=^[ \t]*\.area\b)')
HEADER = re.compile(r'(?m)^;[ \t]+function[ \t]+(\w+)[ \t]*\n;[ \t]*-+[ \t]*\n_\1:[ \t]*$')
GLOBAL = re.compile(r'(?m)^[ \t]*\.globl[ \t]+(_\w+)[ \t]*(?:;[^\n]*)?$')
REGISTER = re.compile(r'(?m)^[ \t]*ar[0-7][ \t]*=[ \t]*0x[0-9a-fA-F]+[ \t]*\n')
COMMENTS = re.compile(r';[^\n]*')
# Named labels, symbol assignments or directives other than switch tables.
UNUSUAL = re.compile(r'(?m)^[ \t]*(?:[a-zA-Z_.$][\w.$]*\s*[:=]|\.(?!db\b|byte\b))')
SYMBOL = re.compile(r'\b_\w+')
# The runtime can call these without an explicit reference in project code.
ROOTS = {'_main', '___sdcc_external_startup', '_putchar', '_getchar'}


def blocks(source):
    """Yield (symbol or None, text). Only ordinary CSEG functions may go."""
    for area in AREA.split(source):
        if not re.match(r'\s*\.area\s+CSEG\s+\(CODE\)', area):
            yield None, area
            continue

        headers = list(HEADER.finditer(area))
        if not headers:
            yield None, area
            continue
        prefix = area[:headers[0].start()]
        yield None, prefix
        # The area directive must be the only code before the first function.
        fallthrough = len(COMMENTS.sub('', prefix).strip().splitlines()) > 1
        for i, header in enumerate(headers):
            end = headers[i + 1].start() if i + 1 < len(headers) else len(area)
            body = area[header.start():end]
            # Keep naked functions, ISRs, aliases, and unfamiliar assembler
            # constructs. Numeric local labels and SDCC switch tables are
            # internal to a function. Never split off a second entry point.
            code = COMMENTS.sub('', REGISTER.sub('', area[header.end():end])).strip()
            last = code.split('\n')[-1].strip()
            terminal = re.match(r'(?:ret|[als]jmp)\b', last)
            if fallthrough or not terminal or 'naked function:' in body or UNUSUAL.search(code):
                yield None, body
            else:
                yield '_' + header[1], body
            fallthrough = not terminal and last != 'reti'


def collect(sources, keep=()):
    """Follow all symbol references, including addresses in code and tables."""
    units = {path: list(blocks(text)) for path, text in sources.items()}
    globals_ = {path: set(GLOBAL.findall(text)) for path, text in sources.items()}
    edges = defaultdict(set)
    live = {(None, name) for name in ROOTS}
    keep = {'_' + name for name in keep}

    for path, parts in units.items():
        local = {name for name, _ in parts if name} - globals_[path]

        def key(name):
            return (path if name in local else None, name)

        for name, text in parts:
            # Vectors, startup, data, and everything we cannot classify are
            # roots. A .globl declaration by itself is not a use.
            if name is None:
                refs = live
            else:
                node = key(name)
                if node in edges or name in keep:
                    live.add(node)  # Leave duplicate definitions for sdld.
                refs = edges[node]
            code = COMMENTS.sub('', GLOBAL.sub('', text))
            refs.update(key(symbol) for symbol in SYMBOL.findall(code))

    pending = list(live)
    while pending:
        for target in edges.get(pending.pop(), ()):
            if target not in live:
                live.add(target)
                pending.append(target)

    dead = edges.keys() - live
    for path, parts in units.items():
        def emit(name, text):
            if name and (None if name in globals_[path] else path, name) in dead:
                # The first function can also define register aliases shared
                # by the entire module, e.g. ar7 = 0x07.
                return ''.join(REGISTER.findall(text))
            return GLOBAL.sub(lambda m: '' if (None, m[1]) in dead else m[0], text)

        yield path, ''.join(emit(*part) for part in parts)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--keep', action='append', default=[], help='C function called only from outside the project')
    parser.add_argument('inputs', nargs='+', type=Path)
    args = parser.parse_args()
    sources = {path: path.read_bytes().decode('utf-8', 'surrogateescape') for path in args.inputs}
    for path, text in collect(sources, args.keep):
        output = path.with_suffix('.asm')
        data = text.encode('utf-8', 'surrogateescape')
        if not output.exists() or output.read_bytes() != data:
            output.write_bytes(data)
