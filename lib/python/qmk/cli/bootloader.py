"""Restart a running keyboard in its bootloader over raw HID, for flashing.
"""
import re
import time

from milc import cli

RAW_USAGE_PAGE = 0xFF60
RAW_USAGE = 0x61
PACKET_SIZE = 32
BOOTLOADER_ID = 0x0B  # RAW_HID_BOOTLOADER_ID: VIA's id_bootloader_jump
VIA_UNHANDLED = 0xFF  # VIA's answer to a command it doesn't know


class BootloaderError(Exception):
    pass


def parse_device(device):
    """(VID, PID) from 'VID:PID' in hex; raises BootloaderError otherwise."""
    parts = device.split(':')
    if len(parts) != 2 or not all(re.fullmatch('[0-9a-fA-F]{1,4}', part) for part in parts):
        raise BootloaderError(f"'{device}' is not a USB ID; give --device as VID:PID in hex, e.g. 342d:e45c")
    return int(parts[0], 16), int(parts[1], 16)


def path_text(dev):
    path = dev['path']
    return path.decode(errors='replace') if isinstance(path, bytes) else str(path)


def describe(dev):
    name = f"{dev.get('manufacturer_string') or ''} {dev.get('product_string') or ''}".strip()
    return f"{name} ({dev['vendor_id']:04x}:{dev['product_id']:04x}) at {path_text(dev)}"


def find_keyboard(hid, device=None, path=None):
    """The one raw HID interface to restart. With more than one, it doesn't guess: restarting needs no confirmation."""
    vid, pid = parse_device(device) if device else (None, None)
    found = []
    # hidapi takes 0 for any ID, so an ID given as 0 is checked here too
    for dev in hid.enumerate(vid or 0, pid or 0):
        if dev.get('usage_page') != RAW_USAGE_PAGE or dev.get('usage') != RAW_USAGE:
            continue
        if device and (dev['vendor_id'], dev['product_id']) != (vid, pid):
            continue
        if path is not None and path_text(dev) != path:
            continue
        found.append(dev)
    if not found:
        raise BootloaderError(f'no keyboard with raw HID at {path}.' if path else 'no keyboard with raw HID found.')
    if len(found) > 1:
        raise BootloaderError(f"more than one keyboard found ({'; '.join(describe(dev) for dev in found)}); pick one with --device or --path.")
    return found[0]


def request_bootloader(opened, timeout=1.0):
    """Asks the keyboard to restart in its bootloader; raises BootloaderError unless it answered that it will. The
    keyboard answers before it restarts, so only its answer counts: not a lost connection, nor another protocol's
    answer that happens to start the same way."""
    request = bytes([BOOTLOADER_ID]).ljust(PACKET_SIZE, b'\0')
    try:
        # Whatever arrived before answers something else
        deadline = time.monotonic() + timeout
        while opened.read(PACKET_SIZE, 0):
            if time.monotonic() > deadline:
                raise BootloaderError('the keyboard keeps sending reports; is another program using it?')
        opened.write(b'\0' + request)  # hidapi wants the report ID first
        deadline = time.monotonic() + timeout
        while True:
            left = int((deadline - time.monotonic()) * 1000)
            reply = bytes(opened.read(PACKET_SIZE, left) if left > 0 else b'')
            if not reply:
                raise BootloaderError('no answer from the keyboard; was it built with RAW_HID_BOOTLOADER_ENABLE = yes?')
            if reply[:PACKET_SIZE] == request:
                return  # it restarts in a moment
            if reply[:PACKET_SIZE] == bytes([VIA_UNHANDLED]) + request[1:]:  # VIA: the request, marked unknown
                raise BootloaderError('the keyboard was built without RAW_HID_BOOTLOADER_ENABLE, so it cannot be restarted from here.')
            # Something else, such as an answer to another program
    except BootloaderError:
        raise
    except Exception as e:  # hidapi's errors, such as the keyboard being unplugged
        detail = str(e)
        reason = f': {detail}' if detail and detail.lower() != 'success' else ''
        raise BootloaderError(f'lost the connection to the keyboard before it answered{reason}') from e


@cli.argument('--legacy', action='store_true', arg_only=True, help='Use legacy unconfirmed raw HID restart explicitly')
@cli.argument('-d', '--device', arg_only=True, help='The keyboard to restart, as VID:PID in hex (default: the one keyboard with raw HID)')
@cli.argument('--path', arg_only=True, help='The keyboard to restart, by its HID path (to tell identical keyboards apart)')
@cli.subcommand('Restart a running keyboard in its bootloader over raw HID, for flashing (PQP by default).')
def bootloader(cli):
    try:
        import hid
    except ImportError as e:
        cli.log.error('%s', e)
        return False
    try:
        dev = find_keyboard(hid, cli.args.device, cli.args.path)
    except BootloaderError as e:
        cli.log.error('%s', e)
        return False
    try:
        opened = hid.Device(path=dev['path'])
    except Exception as e:
        cli.log.error('Could not open %s: %s. On Linux, you may need udev rules to use the keyboard without root.', describe(dev), e)
        return False
    try:
        if cli.args.legacy:
            request_bootloader(opened)
        else:
            from qmk.pqp.client import Client, Hid
            from qmk.cli.pqp import prompt
            client = Client(Hid(opened))
            if not client.directory.get(1, (0, 0, 0))[2] & 1:
                raise BootloaderError('PQP bootloader restart disabled. Build with PQP_BOOTLOADER_ENABLE=yes.')
            client.confirm('restart_bootloader', prompt)
    except (BootloaderError, ValueError, OSError) as e:
        cli.log.error('%s', e)
        return False
    finally:
        try:
            opened.close()
        except Exception:
            pass
    cli.log.info('Restarted %s in its bootloader; flash it now.', describe(dev))
    return True
