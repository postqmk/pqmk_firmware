"""SuperLumi: the language, an extension of LumiScript (https://github.com/YarmanKB/lumiscript).

A LumiScript script is a SuperLumi script and means the same, unless it uses one of SuperLumi's new keywords (const,
while, break, continue, return) as a name. SuperLumi adds, without changing what any other LumiScript name or value
means:

    const N = 4                      compile-time constants
    var v = 0                        mutable locals (let stays immutable)
    a += b, -=, *=, /=, %=           compound assignment
    while c { }, break, continue     loops; for loops with runtime bounds run as real loops
    return                           ends a section early
    else if                          chains
    a[i], k[i]                       runtime array indexes; a key var indexed with a key number reads another key
    global var g[rows][cols] = 0     arrays sized by the keyboard (keys, rows, cols)
    hue, sat, keys, index, hits, rows, cols, modifier, center_x, center_y
    key_x(k), key_y(k), key_pressed(k), key_at(r, c), hit_x(j), hit_y(j), hit_age(j), hit_key(j), atan2(y, x)

Numbers are 16.16 fixed point (65536 is 1.0), so results are close to LumiScript's floats but not identical, and values
beyond about +-32767 saturate or wrap. Key positions are scaled to 0..range (100 by default) on x, with y scaled by the
same factor; speed is 1.0 at RGB matrix speed 128, and the brightness setting scales the colours.

Compiling takes five steps, each in a module of its own:
    parser.py    the Parser builds a parse tree
    resolve.py   the Resolver checks names and structure, works out constants, unrolls constant loops, drops code that
                 never runs and decides which arrays need runtime indexes, giving a core tree
    infer.py     infer_kinds() works out which variables hold colours, 0/1 flags or numbers
    lower.py     Lowering turns the core tree into integer maths on the VM's values and functions (the lowered tree
                 described in qmk.superlumi.compiler), reporting colours where numbers belong and the other way round
    compiler.py  the Compiler generates the bytecode
builtins.py has the built-in values and functions that each step uses its part of.
"""
import sys

from qmk.superlumi import bytecode
from qmk.superlumi.builtins import hsv_color, rgb_color  # noqa: F401 for callers
from qmk.superlumi.compiler import Compiler
from qmk.superlumi.infer import infer_kinds
from qmk.superlumi.lower import Lowering
from qmk.superlumi.nodes import CompileError
from qmk.superlumi.parser import Parser
from qmk.superlumi.resolve import Resolver


def compile_source(source, filename='<script>', coord_range=100, max_image=bytecode.MAX_IMAGE):
    """Compiles SuperLumi (or LumiScript) source to an Image of at most max_image bytes (the keyboard's
    SUPERLUMI_MAX_IMAGE); raises CompileError."""
    filename = str(filename)
    if not 1 <= coord_range <= 32767:
        raise CompileError(f'the coordinate range must be 1 to 32767, not {coord_range}', 1, 1, filename)
    if not 1 <= max_image <= 0xFFFF:
        raise CompileError(f'the image size limit must be 1 to 65535 bytes, not {max_image}', 1, 1, filename)
    # Nested code recurses; the parser's limits (MAX_NESTING, MAX_OPERATORS) keep it within this
    limit = sys.getrecursionlimit()
    sys.setrecursionlimit(max(limit, 6000))
    try:
        program = Parser(source, filename).program()
        resolved = Resolver(program, filename).resolve()
        kinds, local_kinds = infer_kinds(resolved)
        return Compiler(filename, max_image).compile(*Lowering(resolved, kinds, local_kinds, filename, coord_range).lower())
    except RecursionError:
        raise CompileError('the script is nested too deeply', 1, 1, filename) from None
    finally:
        sys.setrecursionlimit(limit)
