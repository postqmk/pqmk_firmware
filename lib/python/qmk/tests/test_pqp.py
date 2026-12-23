# SPDX-License-Identifier: GPL-2.0-or-later
import gzip
import hashlib
import json
import struct
from pathlib import Path

import pytest

from qmk.pqp import backup, rules
from qmk.pqp.client import Client, ProtocolError, decode, report_size
from qmk.pqp.generate import clients, validate


class Keyboard:
    doc = {'schema': [1, 0], 'subsystems': [{'id': 0, 'version': [1, 0]}]}
    raw = json.dumps(doc).encode()
    data = gzip.compress(raw)
    digest = hashlib.sha256(data).digest()[:12]
    page = struct.pack('<HBB3BHB', 65535, 1, 6, 0, 1, 0, 0, 42)
    reads = 0

    def __init__(self, size=32):
        self.size = size

    def exchange(self, packet, skip):
        self.packet = packet
        assert len(packet) == self.size and skip(packet)
        header = b'\xf1\1' + packet[2:6]
        assert skip(header[:2] + bytes([packet[2] ^ 1]) + header[3:] + bytes(self.size - 6))
        command = packet[5]
        if command == 0:
            payload = struct.pack('<BBHBBI12s', 1, 0, self.size, 1, min(255, self.size - 8), 2048, self.digest)
        elif command == 1:
            payload = self.page
        elif command == 2:
            payload = struct.pack('<IIBB', len(self.data), len(self.raw), 1, 1)
        elif command == 3:
            at, count = struct.unpack_from('<IB', packet, 10)
            payload = self.data[at:at + count]
            self.reads += 1
        else:
            payload = packet[8:8 + packet[7]]
        return (header + bytes([0, len(payload)]) + payload).ljust(self.size, b'\0')


@pytest.mark.parametrize('size', [32, 64, 512])
def test_frames(size, monkeypatch):
    device = Keyboard(size)
    client = Client(device)
    for command, tag, data, expected in json.loads(Path('tests/pqp/vectors.json').read_text()):
        monkeypatch.setattr('qmk.pqp.client.secrets.token_bytes', lambda n: tag.to_bytes(n, 'little'))
        client.request(command, bytes.fromhex(data))
        assert device.packet == bytes.fromhex(expected).ljust(size, b'\0')
    with pytest.raises(ProtocolError):
        client.request('echo', bytes(min(255, size - 8) + 1))


def test_cache_and_retry():
    device = Keyboard()
    cache = {device.digest: (b'stale', 1, 5)}
    assert Client(device, cache).describe() == device.doc
    reads = device.reads
    assert reads > 0 and Client(device, cache).describe() == device.doc and device.reads == reads
    device.digest = bytes(12)
    with pytest.raises(ProtocolError, match='digest'):
        Client(device, cache).describe()
    assert device.reads == reads * 3
    with pytest.raises(ProtocolError):
        decode(device.data, 1, 1, Keyboard.digest)


@pytest.mark.parametrize('page', [b'', bytes(4), bytes.fromhex('000001050001000000'), bytes.fromhex('ffff020500010000000001000000')])
def test_directory(page):
    device = Keyboard()
    device.page = page
    with pytest.raises(ProtocolError):
        Client(device)


def test_descriptor():
    assert report_size(bytes.fromhex('7508954081029102')) == 64
    for hexdata in ('85', '85017508952081029102', '75089520810295409102'):
        with pytest.raises(ProtocolError):
            report_size(bytes.fromhex(hexdata))


@pytest.mark.parametrize('sub,blob,fmt', [(2, 2, 'map-macros-v1'), (8, 0, 'volatile-rules-v1'), (4, 0, 'slb')])
def test_blob_owner_and_format(sub, blob, fmt):
    device = Keyboard()
    client = Client(device)
    before = device.packet
    entry = dict(id=sub, version=[2, 0], blobs=[dict(id=blob, format=fmt)])
    client.description = dict(subsystems=[entry])
    for version, declared, reason in ((2, fmt, 'subsystem'), (1, 'future', 'format')):
        client.directory[sub] = (version, 0, 0)
        entry['version'][0] = version
        entry['blobs'][0]['format'] = declared
        with pytest.raises(ProtocolError, match=reason):
            client.read(sub, blob)
        with pytest.raises(ProtocolError, match=reason):
            client.upload(sub, blob, b'payload', lambda: pytest.fail('Unexpected prompt'))
        assert device.packet == before


def test_via_export_ignores_interleaved_replies():
    class Via:
        def exchange(self, packet, skip):
            command = packet[0]
            reply = bytearray(packet)
            if command in (0x11, 0x0C):
                reply[1] = 1
            elif command == 0x0D:
                reply[2] = 2
            elif command == 2:
                assert skip(bytes.fromhex('020100001234').ljust(32, b'\0'))  # uptime
            elif command == 0x14:
                other = bytearray(packet)
                other[3] ^= 1
                assert skip(other)
                reply[5] = 129 - packet[3]
            else:
                assert command in (0x12, 0x0E)
                other = bytearray(packet)
                other[2] ^= 1
                assert skip(other)
            assert not skip(reply)
            return bytes(reply)

    result = backup.via_export(Via(), 'example', 1, 1, 1)
    assert result['layout'] == 0 and result['knobs'] == [128, 129]


def test_backup():
    doc = dict(keyboard=dict(path='test'), matrix=dict(rows=1, cols=1), encoders=1, keymap=dict(layers=1, macros=1, macro_bytes=3))
    data = bytes.fromhex('feff0100020000410000')
    result = backup.snapshot(doc, data)
    assert result['keys'] == [65534] and result['knobs'] == [1, 2]
    assert backup.restore(doc, result) == data
    for wrong in (dict(knobs=[]), dict(keys=[65536]), dict(macros='ffff'), dict(layout=2), dict(keyboard='other')):
        with pytest.raises(ProtocolError):
            backup.restore(doc, dict(result, **wrong))


def test_rules():
    example = dict(tap_dances=[[4, 5, 0]], combos=[[4, 5, 6]], overrides=[[8, 1, 7]])
    assert rules.decode(rules.encode(example)) == example
    with pytest.raises(ValueError):
        rules.encode(dict(example, overrides=[[8, 1, 7]] * 5))


def test_rule_operands():
    valid = dict(tap_dances=[[4, 5, 0]], combos=[[4, 5, 6]], overrides=[[8, 255, 7]])
    assert rules.decode(rules.encode(valid)) == valid
    for kind, (triple,) in valid.items():
        for index in range(2 if kind == 'tap_dances' else 3):
            missing = triple.copy()
            missing[index] = 0
            with pytest.raises(ValueError):
                rules.encode(dict(valid, **{kind: [missing]}))
    with pytest.raises(ValueError, match='distinct'):
        rules.encode(dict(valid, combos=[[4, 4, 6]]))
    with pytest.raises(ValueError, match='mask'):
        rules.encode(dict(valid, overrides=[[8, 256, 7]]))


def test_bindings():
    clients(check=True)
    item = dict(id=1, name='x', type='bool')
    for settings in ([item, item], [dict(item, visible_if=dict(setting=1))], [dict(item, default=5)]):
        with pytest.raises(ValueError):
            validate(dict(subsystems=[dict(id=128, name='example.test', settings=settings)]))


def test_registered_dispatch_cases():
    import re
    from qmk.pqp.bindings import COMMANDS

    source = Path('quantum/pqp/pqp.c').read_text().split('static uint8_t dispatch(')[1]
    cases = re.findall(r'case CMD_([A-Z_]+):', source)
    assert sorted(cases) == sorted(name.upper() for name in COMMANDS)


def test_confirm_does_not_prompt_on_readback_mismatch(monkeypatch):
    client = Client(Keyboard())
    monkeypatch.setattr(client, 'request', lambda *args: (4, b''))
    monkeypatch.setattr(client, 'read', lambda *args: b'different')
    with pytest.raises(ProtocolError, match='Do not confirm'):
        client.confirm('blob_commit', lambda: pytest.fail('Prompted for different content'), expected=b'expected')


def test_cache_does_not_override_new_directory():
    device = Keyboard()
    client = Client(device)
    assert client.describe() == device.doc
    device.page = struct.pack('<HBB3BHB', 65535, 1, 6, 0, 1, 1, 0, 42)
    client.connect()
    with pytest.raises(ProtocolError, match='Incompatible description'):
        client.describe()


def test_override_triggers():
    for key in (4, 0xA4, 0xA5, 0xA9, 0xC2, 0xCD, 0xDF):
        valid = dict(tap_dances=[], combos=[], overrides=[[key, 1, 7]])
        assert rules.decode(rules.encode(valid, rules.EXTRAKEY | rules.MOUSEKEY)) == valid
    for key in (0, 1, 3, 0xC3, 0xCC, 0xE0, 0xE1, 0xE7, 0xFF, 0x0204, 0x5221):
        with pytest.raises(ValueError, match='Override trigger'):
            rules.encode(dict(tap_dances=[], combos=[], overrides=[[key, 1, 7]]))


@pytest.mark.parametrize('key,capability', [(0xA5, rules.EXTRAKEY), (0xC2, rules.EXTRAKEY), (0xD1, rules.MOUSEKEY)])
def test_rule_capabilities(key, capability):
    empty = dict(tap_dances=[], combos=[], overrides=[])
    for edits in (dict(tap_dances=[[4, key, 0]]), dict(combos=[[4, 5, key]]), dict(overrides=[[key, 1, 4]]), dict(overrides=[[4, 1, key]])):
        values = dict(empty, **edits)
        with pytest.raises(ValueError):
            rules.encode(values)
        assert rules.decode(rules.encode(values, capability)) == values


def test_rule_result_keycodes():
    valid = dict(tap_dances=[[0x0204, 5, 0]], combos=[[4, 5, 0x7704]], overrides=[[8, 1, 0x0107]])
    assert rules.decode(rules.encode(valid)) == valid
    for code in (1, 2, 3, 0xC3, 0xFF, 0x0200, 0x0101, 0x1FFF):
        with pytest.raises(ValueError):
            rules.encode(dict(valid, overrides=[[4, 1, code]]))
    for invalid in (dict(tap_dances=[[0x7704, 5, 0]]), dict(tap_dances=[[4, 0x2000, 0]]), dict(overrides=[[8, 1, 0x7704]])):
        with pytest.raises(ValueError, match='keycodes'):
            rules.encode(dict(valid, **invalid))


@pytest.mark.parametrize('timing,polls,cooldown', [(b'', 2, 2000), (struct.pack('<II', 60000, 3750), 400, 3750)])
def test_confirmation_timing(monkeypatch, timing, polls, cooldown):
    client = Client(Keyboard())
    waits = []
    prompts = []

    def request(name, data):
        if name == 'watch':
            return 4, timing
        assert name == 'confirm_status'
        return (4, b'\1') if len(waits) < polls else (0, b'')

    monkeypatch.setattr(client, 'request', request)
    monkeypatch.setattr(client.io, 'idle', waits.append, raising=False)
    client.confirm('watch', lambda: prompts.append(True))
    assert waits == [0.1] * polls and prompts == [True]
    assert client.cooldown_ms == cooldown


def test_bad_confirmation_timing(monkeypatch):
    client = Client(Keyboard())
    monkeypatch.setattr(client, 'request', lambda *args: (4, b'\1'))
    with pytest.raises(ProtocolError, match='Do not confirm'):
        client.confirm('watch', lambda: pytest.fail('Prompted with invalid timing'))


def test_script_save_waits_for_board_cooldown(monkeypatch):
    from unittest.mock import Mock
    from qmk.cli.superlumi.upload import upload_pqp
    from qmk.superlumi import bytecode

    cli = Mock()
    cli.args.info = cli.args.erase = False
    cli.args.save = True
    client = Mock(cooldown_ms=3750)
    client.call.return_value = (2048, 1024, 87, 6, 15, 0, 0, 1, 0, bytecode.VERSION, 1)
    client.read.return_value = b'script'
    pauses = []
    monkeypatch.setattr('qmk.cli.pqp.open_client', lambda *args: client)
    monkeypatch.setattr('time.sleep', pauses.append)
    assert upload_pqp(cli, b'script')
    assert pauses == [3.85]
    client.read.assert_called_once_with(4, 0)
    assert client.confirm.call_args.args[0] == 'script_save'
