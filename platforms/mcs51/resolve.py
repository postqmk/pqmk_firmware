# SPDX-License-Identifier: GPL-2.0-or-later
"""Resolve PQMK defaults before SDCC can inline calls to them.

Input is sdcpp output with PQMK_WEAK in place of the GCC attribute. We
support the function hooks and brace-initialized objects used by the core.
The compiler still sees every declaration and checks the surviving bodies.
"""
import re
import sys
from pathlib import Path

# Ignore braces and semicolons in strings, character literals and #line.
TOKEN = re.compile(r'''^#[^\n]*|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|\bPQMK_WEAK\b|[{};]''', re.MULTILINE)
FUNCTION = re.compile(r'[\w\s*]+?\b(\w+)\s*\([^;{}]*\)(?:\s+__naked)?\s*$')
TABLE = re.compile(r'[\w\s*]+?\b(\w+)\s*(?:\[[^\]]*\]\s*)*=$')


def declarations(source):
    """Yield the spans of top-level prototypes, functions and initializers."""
    start = depth = 0
    for match in TOKEN.finditer(source):
        token = match[0]
        if token == '{':
            if not depth:
                body = match.start()
            depth += 1
        elif token == '}':
            depth -= 1
            if not depth:
                yield start, body, match.end()
                start = match.end()
        elif token == ';' and not depth:
            yield start, match.start(), None
            start = match.end()


def definitions(source):
    weak = set()
    for start, body, end in declarations(source):
        header = re.sub(r'^#.*$', '', source[start:body], flags=re.MULTILINE).strip()
        marked = 'PQMK_WEAK' in header.split()
        signature = header.replace('PQMK_WEAK', '').strip()
        table = TABLE.fullmatch(signature)
        decl = table or FUNCTION.fullmatch(signature)
        if not decl or 'static' in signature.split():
            if marked:
                raise ValueError(f'Unsupported weak declaration: {header}')
            continue

        name = decl[1]
        if marked:
            weak.add(name)
        if end:
            # Replace a losing function body with a semicolon. Tables already
            # have a trailing semicolon, and need an extern declaration.
            if table:
                yield name, name in weak, start, end, '\nextern ' + signature[:-1]
            else:
                yield name, name in weak, body, end, ';'


def resolve(paths):
    # sdcpp inserts raw 0x87 markers in multiline inline assembly. Preserve
    # these bytes exactly when handing the translation unit back to SDCC.
    sources = {path: path.read_bytes().decode('utf-8', 'surrogateescape') for path in paths}
    winners = {}
    defaults = []
    for path, source in sources.items():
        for name, weak, begin, end, replacement in definitions(source):
            if weak:
                defaults.append((path, name, begin, end, replacement))
                winners.setdefault(name, path)
            else:
                # Duplicate strong definitions remain a linker error.
                winners[name] = path

    for path, name, begin, end, replacement in reversed(defaults):
        if winners[name] != path:
            source = sources[path]
            padding = source[begin:end].count('\n') - replacement.count('\n')
            sources[path] = source[:begin] + replacement + '\n' * padding + source[end:]

    for path, source in sources.items():
        output = path.with_suffix('.resolved')
        content = TOKEN.sub(lambda match: '' if match[0] == 'PQMK_WEAK' else match[0], source)
        data = content.encode('utf-8', 'surrogateescape')
        if not output.exists() or output.read_bytes() != data:
            output.write_bytes(data)


if __name__ == '__main__':
    resolve(map(Path, sys.argv[1:]))
