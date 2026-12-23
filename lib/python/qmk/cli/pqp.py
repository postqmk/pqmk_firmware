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


def prompt():
    cli.log.info('Release the blinking keys, then press them together. Any other key cancels.')


def open_client(device, path):
    from qmk.cli.bootloader import find_keyboard
    from qmk.pqp.client import Hid, Client
    import hid

    dev = find_keyboard(hid, device, path)
    try:
        opened = hid.Device(path=dev['path'])
    except hid.HIDException as error:
        raise OSError(str(error)) from error
    try:
        return Client(Hid(opened))
    except Exception:
        opened.close()
        raise


def execute(client, args):
    import json
    from qmk.pqp.backup import snapshot, restore

    op = args.action
    if op in ('restore', 'set_rules') and not args.file:
        raise ValueError('Specify --file PATH')
    if op == 'discover':
        return dict(version=client.version, size=client.size, window=client.window, chunk=client.chunk, capacity=client.capacity, subsystems=client.directory)
    if op == 'describe':
        return client.describe()
    if op == 'device':
        import struct

        response = client.call(op)
        return dict(uptime=struct.unpack_from('<I', response)[0], build=response[4:].decode())
    if op in ('get', 'set', 'save', 'revert'):
        if not args.setting:
            raise ValueError('Specify --setting NAME')
        val = json.loads(args.value) if args.value is not None else None
        if op == 'save' and val is None:
            val = client.setting('get', args.subsystem, args.setting)
        return client.setting(op, args.subsystem, args.setting, val, prompt)
    if op in ('backup', 'keymap', 'macros'):
        data = snapshot(client.describe(), client.read(2, 2))
        if op == 'macros':
            return data['macros']
        if op == 'keymap':
            del data['macros']
        return data
    if op == 'restore':
        data = restore(client.describe(), json.loads(args.file.read_text()))
        client.upload(2, 2, data, prompt)
        if client.read(2, 2) != data:
            raise ValueError('Restore readback mismatch')
        return 'restored'
    if op in ('reset_map', 'restart', 'reset', 'watch', 'restart_bootloader', 'script_save', 'script_erase'):
        client.confirm(op, prompt)
        return 'confirmed'
    return feature_command(client, args)


def feature_command(client, args):
    import json

    op = args.action
    if op in ('rules', 'set_rules'):
        from qmk.pqp.rules import encode, decode

        if op == 'set_rules':
            capabilities = client.directory.get(8, (0, 0, 0))[2]
            client.upload(8, 0, encode(json.loads(args.file.read_text()), capabilities), prompt)
        return decode(client.read(8, 0))
    if op in ('bounce', 'host_values', 'led_read', 'analog_read', 'analog_config', 'select_host', 'calibrate'):
        import struct
        from qmk.pqp.bindings import COMMANDS

        values = json.loads(args.value or '[]')
        if op in ('select_host', 'analog_config', 'calibrate'):
            client.confirm(op, prompt, struct.pack('<' + COMMANDS[op][2][:-1], *values))
            return 'confirmed'
        return list(client.call(op, *values))
    if op == 'subscribe':
        import time

        client.call('subscribe', int(args.value or '7', 0))
        for _ in range(90):
            client.call('echo', b'')
            time.sleep(0.1)
        return [r.hex() for r in client.events]
    result = client.call(op)
    return result.hex() if isinstance(result, bytes) else result


@cli.argument(
    'action',
    arg_only=True,
    choices=[
        'discover',
        'describe',
        'device',
        'get',
        'set',
        'save',
        'revert',
        'keymap',
        'macros',
        'backup',
        'restore',
        'via-export',
        'reset_map',
        'restart',
        'reset',
        'restart_bootloader',
        'script_info',
        'script_save',
        'script_erase',
        'power',
        'diagnostics',
        'watch',
        'matrix',
        'stop',
        'bounce',
        'subscribe',
        'rules',
        'set_rules',
        'analog_info',
        'analog_read',
        'analog_config',
        'calibrate',
        'host_values',
        'led_read',
        'select_host',
    ],
)
@cli.argument('-d', '--device', arg_only=True, help='VID:PID')
@cli.argument('--path', arg_only=True, help='HID path')
@cli.argument('-kb', '--keyboard', arg_only=True, help='Source keyboard for VIA export')
@cli.argument('--subsystem', type=int, default=3, arg_only=True)
@cli.argument('--setting', arg_only=True)
@cli.argument('--value', arg_only=True, help='JSON number or HSV triple')
@cli.argument('--file', type=normpath, arg_only=True, help='Backup file to restore')
@cli.subcommand('Discover and configure PQP keyboards. Output is JSON.')
def pqp(cli):
    import json
    import struct
    from qmk.cli.bootloader import find_keyboard, BootloaderError
    from qmk.pqp.client import Hid

    args = cli.args
    try:
        if args.action == 'via-export':
            import hid
            from qmk.pqp.backup import via_export
            from qmk.info import info_json

            if not args.keyboard:
                raise ValueError('VIA needs the source --keyboard')
            info = info_json(args.keyboard)
            dev = find_keyboard(hid, args.device, args.path)
            try:
                with hid.Device(path=dev['path']) as opened:
                    data = via_export(Hid(opened), args.keyboard, info['matrix_size']['rows'], info['matrix_size']['cols'], len(info.get('encoder', {}).get('rotary', [])))
            except hid.HIDException as error:
                raise OSError(str(error)) from error
        else:
            client = open_client(args.device, args.path)
            try:
                data = execute(client, args)
            finally:
                client.io.device.close()
        print(json.dumps(data, indent=2))
    except (ImportError, OSError, ValueError, KeyError, TypeError, struct.error, BootloaderError) as error:
        cli.log.error('%s', error)
        return False
