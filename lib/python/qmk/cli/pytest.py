"""QMK Python Unit Tests

QMK script to run unit and integration tests against our python code.
"""
from subprocess import DEVNULL

from milc import cli


@cli.argument('-t', '--test', arg_only=True, action='append', default=[], help="A test file or node ID to run, like lib/python/qmk/tests/test_qmk_path.py::test_normpath - https://docs.pytest.org/en/stable/how-to/usage.html#specifying-which-tests-to-run")
@cli.subcommand('QMK Python Unit Tests', hidden=False if cli.config.user.developer else True)
def pytest(cli):
    """Run several linting/testing commands.
    """
    tests = cli.run(['pytest', '-v', '-p', 'no:cacheprovider', *(cli.args.test or ['lib/python'])], capture_output=False, stdin=DEVNULL)
    flake8 = cli.run(['flake8', 'lib/python'], capture_output=False, stdin=DEVNULL)

    return flake8.returncode | tests.returncode
