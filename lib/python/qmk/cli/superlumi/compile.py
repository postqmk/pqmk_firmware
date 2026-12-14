"""Compile a SuperLumi (or LumiScript) lighting script to bytecode.
"""
from milc import cli

import qmk.path

from qmk.superlumi import bytecode
from qmk.superlumi.nodes import CompileError
from qmk.superlumi.language import compile_source


@cli.argument('-o', '--output', arg_only=True, type=qmk.path.normpath, help='File to write (default: the script with .slb)')
@cli.argument('--range', dest='coord_range', arg_only=True, type=int, default=100, help='The x coordinate range the script expects (default: 100)')
@cli.argument('--max-size', dest='max_image', arg_only=True, type=int, default=bytecode.MAX_IMAGE, help=f'The largest script the keyboard takes, its SUPERLUMI_MAX_IMAGE (default: {bytecode.MAX_IMAGE})')
@cli.argument('filename', arg_only=True, type=qmk.path.normpath, help='SuperLumi (.slumi) or LumiScript (.lumi) source file')
@cli.subcommand('Compile a SuperLumi or LumiScript lighting script to bytecode.')
def superlumi_compile(cli):
    source_path = cli.args.filename
    try:
        source = source_path.read_text(encoding='utf-8-sig')
    except OSError as e:
        cli.log.error('Could not read %s: %s', source_path, e.strerror)
        return False
    except UnicodeDecodeError:
        cli.log.error('%s is not a text file (UTF-8)', source_path)
        return False

    try:
        image = compile_source(source, source_path, cli.args.coord_range, cli.args.max_image)
    except CompileError as e:
        cli.log.error('%s', e)
        return False

    data = image.to_bytes()
    output = cli.args.output or source_path.with_suffix('.slb')
    try:
        output.write_bytes(data)
    except OSError as e:
        cli.log.error('Could not write %s: %s', output, e.strerror)
        return False
    cli.log.info('Wrote {fg_cyan}%s{fg_reset} (%d bytes: %d of code, %d globals, %d arrays)', output, len(data), len(image.code), len(image.globals), len(image.arrays))
    return True
