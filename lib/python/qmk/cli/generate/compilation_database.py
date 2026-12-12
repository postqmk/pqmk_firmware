from milc import cli

from qmk.constants import CLI_NAME


@cli.argument('-kb', '--keyboard', help='[unused] The keyboard\'s name')
@cli.argument('-km', '--keymap', help='[unused] The keymap\'s name')
@cli.subcommand('[deprecated] Create a compilation database.')
def generate_compilation_database(cli):
    cli.log.error('This command is deprecated and has effectively been removed. Please use the `--compiledb` flag with `%s compile` instead.', CLI_NAME)
    return False
