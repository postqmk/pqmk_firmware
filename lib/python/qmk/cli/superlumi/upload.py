"""Upload a SuperLumi lighting script to a running keyboard.
"""
import re
import struct

from milc import cli

import qmk.path
from qmk.superlumi import bytecode
from qmk.superlumi.nodes import CompileError
from qmk.superlumi.language import compile_source
from qmk.superlumi.protocol import Keyboard, HidTransport, NotSuperLumiError, SuperLumiError, find_devices, CONFIRM_NONE, CONFIRM_KEY, CONFIRM_KEYS, CONFIRM_LOCKED, STATUS_NO_STORAGE


def _parse_device(device):
    """Returns (VID, PID) from 'VID:PID', both up to four hex digits; raises SuperLumiError otherwise."""
    parts = device.split(':')
    if len(parts) != 2 or not all(re.fullmatch('[0-9a-fA-F]{1,4}', part) for part in parts):
        raise SuperLumiError(f"'{device}' is not a USB ID; give --device as VID:PID in hex, e.g. 342d:e45c")
    return int(parts[0], 16), int(parts[1], 16)


def _path_text(dev):
    path = dev['path']
    return path.decode(errors='replace') if isinstance(path, bytes) else str(path)


def _open_keyboard(device, path=None, only_one=False):
    """Finds the keyboard to talk to; returns (Keyboard, transport, description, its info(), its HID path). With
    only_one, more than one keyboard to choose from is an error rather than a warning."""
    vid = pid = None
    if device:
        vid, pid = _parse_device(device)
    candidates = []
    problem = None  # why a keyboard with SuperLumi can't be used, such as another protocol version
    unopened = None  # why an interface couldn't be opened, in case no keyboard is found
    for dev in find_devices(vid, pid):
        if path is not None and _path_text(dev) != path:
            continue
        try:
            transport = HidTransport(dev['path'])
        except Exception as e:
            unopened = e
            continue
        keyboard = Keyboard(transport)
        try:
            info = keyboard.info()
        except NotSuperLumiError:
            transport.close()
            continue
        except SuperLumiError as e:
            problem = e
            transport.close()
            continue
        name = f"{dev.get('manufacturer_string') or ''} {dev.get('product_string') or ''}".strip()
        candidates.append((keyboard, transport, f"{name} ({dev['vendor_id']:04x}:{dev['product_id']:04x})", info, _path_text(dev)))
    if not candidates and problem:
        raise problem
    if not candidates and unopened:
        raise SuperLumiError(f'could not open a raw HID interface: {unopened}. On Linux, you may need udev rules to use the keyboard without root.')
    if not candidates and path is not None:
        raise SuperLumiError(f'no keyboard with SuperLumi at {path}; --info shows the path of each keyboard found.')
    if not candidates:
        raise SuperLumiError('no keyboard with SuperLumi found. Is it connected over USB or its 2.4 GHz dongle? (Bluetooth has no raw HID.)')
    if len(candidates) > 1:
        found = '; '.join(f'{candidate[2]} at {candidate[4]}' for candidate in candidates)
        for candidate in candidates[(0 if only_one else 1):]:
            candidate[1].close()
        if only_one:
            raise SuperLumiError(f'more than one keyboard found ({found}); pick one with --path.')
        cli.log.warning('More than one keyboard found (%s); using the first. Pick one with --path.', found)
    return candidates[0]


def _load_image(path, coord_range):
    """The compiled script: a .slb as it is, or source compiled (coord_range None for the default). Raises ValueError
    for a range given with a compiled script, which was compiled for its own."""
    data = path.read_bytes()
    if data[:2] == bytecode.MAGIC:
        if coord_range is not None:
            raise ValueError(f"{path.name} is already compiled; --range only applies when compiling, so leave it out")
        # A file cut short could be completed by another program on its way, and still read back as this file
        if len(data) < bytecode.HEADER_SIZE + 2 or struct.unpack_from('<H', data, 6)[0] != len(data) or bytecode.crc16(data[:-2]) != struct.unpack_from('<H', data, len(data) - 2)[0]:
            raise ValueError(f'{path.name} is damaged or incomplete: its length or checksum is wrong')
        return data
    # Up to what the bytecode allows: the keyboard says how much it takes (its SUPERLUMI_MAX_IMAGE), and _check_fits()
    # holds the script to that
    return compile_source(data.decode('utf-8-sig'), path, 100 if coord_range is None else coord_range, 0xFFFF).to_bytes()


def _check_fits(data, info, description, save):
    """Returns why the script can't go to this keyboard, or None; the keyboard checks the rest (such as whether its
    arrays fit) when it receives the script."""
    if info['confirm'] == CONFIRM_LOCKED:
        return f'{description} takes no uploads: its firmware has no confirm key (SUPERLUMI_CONFIRM_KEY) with an LED.'
    if info['bytecode'] != bytecode.VERSION:
        return f"{description} runs SuperLumi bytecode version {info['bytecode']}, this tool makes version {bytecode.VERSION}."
    if len(data) > info['max_image']:
        return f"The script is {len(data)} bytes; {description} takes up to {info['max_image']}."
    if save and not info['storage']:
        return f'{description} cannot save scripts; upload without --save.'
    return None


def _erase(keyboard, description):
    try:
        keyboard.erase()
    except SuperLumiError as e:
        if e.status != STATUS_NO_STORAGE:
            raise
        cli.log.info('Stopped the running script on %s; it cannot save scripts, so there was none to delete.', description)
        return
    cli.log.info('Stopped the running script and deleted the saved one on %s.', description)


def _bad_arguments(args):
    if not (args.filename or args.erase or args.info):
        return 'Give a script to upload, or --erase or --info.'
    if args.filename and (args.erase or args.info):
        return f"--erase and --info don't take a script; leave out {args.filename}."
    if args.erase and args.info:
        return 'Give either --erase or --info, not both.'
    if not args.filename and args.save:
        return '--save saves an uploaded script; to keep what runs now, upload it again with --save.'
    if not args.filename and args.coord_range is not None:
        return '--range only applies to a script being uploaded.'
    return None


def _show_info(info, description, path):
    cli.log.info('%s at %s: %d LEDs, %d x %d matrix', description, path, info['leds'], info['rows'], info['cols'])
    cli.log.info('Scripts up to %d bytes with %d bytes of arrays; saving %s', info['max_image'], info['arena'], 'supported' if info['storage'] else 'not supported')
    cli.log.info('Script %s, effect %s, last runtime error: %s', 'loaded' if info['loaded'] else 'not loaded', 'selected' if info['active'] else 'not selected', info['runtime_error'])
    cli.log.info(
        'Uploads: %s', {
            CONFIRM_NONE: 'run straight away (SUPERLUMI_INSECURE)',
            CONFIRM_KEY: 'confirmed with a key on the keyboard',
            CONFIRM_KEYS: 'confirmed with two keys on the keyboard',
            CONFIRM_LOCKED: 'refused (no confirm key with an LED)'
        }.get(info['confirm'], info['confirm'])
    )


@cli.argument('--legacy', action='store_true', arg_only=True, help='Use the legacy SuperLumi v7 protocol explicitly')
@cli.argument('-d', '--device', arg_only=True, help='Select a keyboard by hexadecimal VID:PID. PQP requires a single matching raw HID interface.')
@cli.argument('--path', arg_only=True, help='Select by HID path to distinguish identical keyboards. Multiple matches list their paths.')
@cli.argument('-s', '--save', arg_only=True, action='store_true', help='Also save the script on the keyboard, so it runs after a restart')
@cli.argument('--range', dest='coord_range', arg_only=True, type=int, help='The x coordinate range the script expects (default: 100)')
@cli.argument('filename', nargs='?', arg_only=True, type=qmk.path.normpath, help='SuperLumi (.slumi), LumiScript (.lumi) or compiled script (.slb)')
@cli.argument('--erase', arg_only=True, action='store_true', help='Stop the running script and delete the saved one instead')
@cli.argument('--info', arg_only=True, action='store_true', help='Show the keyboard\'s SuperLumi details instead')
@cli.subcommand('Upload a SuperLumi lighting script to a running keyboard.')
def superlumi_upload(cli):
    problem = _bad_arguments(cli.args)
    if problem:
        cli.log.error('%s', problem)
        return False

    data = None
    if cli.args.filename:
        try:
            data = _load_image(cli.args.filename, cli.args.coord_range)
        except OSError as e:
            cli.log.error('Could not read %s: %s', cli.args.filename, e.strerror)
            return False
        except UnicodeDecodeError:
            cli.log.error('%s is neither a compiled script nor a text file (UTF-8)', cli.args.filename)
            return False
        except (CompileError, ValueError) as e:
            cli.log.error('%s', e)
            return False

    if not cli.args.legacy:
        return upload_pqp(cli, data)

    try:
        # Erasing needs no confirmation on the keyboard, so it mustn't pick one of several by guessing
        keyboard, transport, description, info, path = _open_keyboard(cli.args.device, cli.args.path, only_one=cli.args.erase)
    except (SuperLumiError, ImportError) as e:
        cli.log.error('%s', e)
        return False

    try:
        if cli.args.info:
            _show_info(info, description, path)
            return True

        if cli.args.erase:
            _erase(keyboard, description)
            return True

        problem = _check_fits(data, info, description, cli.args.save)
        if problem:
            cli.log.error('%s', problem)
            return False

        keys = 'the two blinking keys together' if info['confirm'] == CONFIRM_KEYS else 'the blinking key'
        keyboard.upload(data, waiting=lambda: cli.log.info('Press %s on %s to run the script; any other key cancels.', keys, description))
        if cli.args.save:
            keyboard.save(data)
        cli.log.info('Uploaded %s to %s (%d bytes)%s.', cli.args.filename.name, description, len(data), ' and saved it' if cli.args.save else '')
        return True
    except SuperLumiError as e:
        cli.log.error('%s', e)
        return False
    finally:
        transport.close()


def upload_pqp(cli, data):
    from qmk.cli.bootloader import BootloaderError
    from qmk.cli.pqp import open_client, prompt
    import time

    try:
        client = open_client(cli.args.device, cli.args.path)
        try:
            values = client.call('script_info')
            info = dict(zip(('max_image', 'arena', 'leds', 'rows', 'cols', 'loaded', 'runtime_error', 'storage', 'active', 'bytecode', 'confirm'), values))
            if cli.args.info:
                _show_info(info, 'PQP', cli.args.path or cli.args.device or 'raw HID')
            elif cli.args.erase:
                client.confirm('script_erase', prompt)
            else:
                problem = _check_fits(data, info, 'PQP', cli.args.save)
                if problem:
                    raise ValueError(problem)
                client.upload(4, 0, data, prompt)
                if cli.args.save:
                    time.sleep((client.cooldown_ms + 100) / 1000)  # allow one extra poll interval
                    if client.read(4, 0) != data:
                        raise ValueError('Running script changed before save')
                    client.confirm('script_save', prompt)
                cli.log.info('Uploaded %d bytes over PQP.', len(data))
        finally:
            client.io.device.close()
    except (ImportError, ValueError, OSError, BootloaderError) as error:
        cli.log.error('%s', error)
        return False
    return True
