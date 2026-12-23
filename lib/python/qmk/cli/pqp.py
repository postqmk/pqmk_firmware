# SPDX-License-Identifier: GPL-2.0-or-later
from pathlib import Path
from milc import cli
from qmk.path import normpath


@cli.argument('-kb', '--keyboard', arg_only=True)
@cli.argument('-km', '--keymap', arg_only=True)
@cli.argument('--metadata', type=Path, arg_only=True)
@cli.argument('-o', '--output', type=Path, arg_only=True)
@cli.argument('--clients', action='store_true', arg_only=True)
@cli.argument('--check', action='store_true', arg_only=True)
@cli.subcommand('Build PQP metadata', hidden=True)
def generate_pqp(cli):
    from qmk.pqp.generate import generate, clients

    if cli.args.clients or cli.args.check:
        return clients(cli.args.check)
    if not all((cli.args.keyboard, cli.args.keymap, cli.args.metadata, cli.args.output)):
        cli.log.error('Specify --clients or --check, or supply build metadata and output')
        return False
    generate(cli.args.keyboard, cli.args.keymap, cli.args.metadata, cli.args.output)
