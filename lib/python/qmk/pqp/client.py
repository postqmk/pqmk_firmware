# SPDX-License-Identifier: GPL-2.0-or-later
"""PQP transport and client. A transport only needs exchange(packet, skip)."""

import binascii
import hashlib
import json
import secrets
import struct
import time
import zlib

from .bindings import BLOB_FORMATS, COMMANDS, STATUS


class ProtocolError(ValueError):
    def __init__(self, message, status=None):
        self.status = status
        super().__init__(message)


def report_size(descriptor):
    """Count bits in the unnumbered input and output reports of the raw collection."""
    pos = 0
    size = count = 0
    bits = {0x80: 0, 0x90: 0}
    while pos < len(descriptor):
        item = descriptor[pos]
        width = (0, 1, 2, 4)[item & 3]
        pos += 1
        if pos + width > len(descriptor) or item == 254:
            raise ProtocolError('Malformed or unsupported HID descriptor')
        value = int.from_bytes(descriptor[pos:pos + width], 'little')
        pos += width
        kind = item & 0xFC
        if kind == 0x74:
            size = value
        elif kind == 0x94:
            count = value
        elif kind in bits:
            bits[kind] += size * count
        elif kind in (0x84, 0xA4, 0xB4):
            raise ProtocolError('Expected an unnumbered raw HID interface')
    length = bits[0x80]
    if length != bits[0x90] or length % 8 or not 32 <= length // 8 <= 65535:
        raise ProtocolError('Incompatible HID report sizes')
    return length // 8


class Hid:
    def __init__(self, device):
        self.device = device
        self.size = report_size(self._io(device.get_report_descriptor)) if hasattr(device, 'get_report_descriptor') else 32

    @staticmethod
    def _io(function, *args):
        import hid

        try:
            return function(*args)
        except hid.HIDException as error:
            raise OSError(str(error)) from error

    def exchange(self, packet, skip):
        self._io(self.device.write, b'\0' + packet)
        deadline = time.monotonic() + 2
        while time.monotonic() < deadline:
            reply = bytes(self._io(self.device.read, self.size, 100))
            if reply and not skip(reply):
                return reply
        raise ProtocolError('PQP response timed out')


def decode(data, encoding, length, digest):
    if not 0 < length <= 1024 * 1024 or len(data) > 1024 * 1024:
        raise ProtocolError('Description exceeds client limit')
    if hashlib.sha256(data).digest()[:12] != digest:
        raise ProtocolError('Description digest mismatch')
    if encoding == 1:
        decoder = zlib.decompressobj(31)
        data = decoder.decompress(data, length + 1)
        if not decoder.eof or decoder.unused_data:
            raise ProtocolError('Incomplete or oversized description')
    if encoding not in (0, 1) or len(data) != length:
        raise ProtocolError('Invalid description encoding or size')
    return json.loads(data)


class Client:
    def __init__(self, transport, cache=None):
        self.io = transport
        self.size = getattr(transport, 'size', 32)
        self.cache = {} if cache is None else cache
        self.events = []
        self.description = None
        self.connect()

    def connect(self):
        self.cooldown_ms = 2000
        self.description = None
        self.events.clear()
        major, minor, size, self.window, self.chunk, self.capacity, self.digest = self.call('hello')
        if major != 1 or size != self.size or not self.window or not 0 < self.chunk <= size - 8:
            raise ProtocolError('Incompatible HELLO')
        self.version = (major, minor)
        self.directory = {}
        cursor = 0
        while cursor != 65535:
            page = self.call('subsystems', cursor)
            if len(page) < 4:
                raise ProtocolError('Short directory page')
            nxt, count, stride = struct.unpack_from('<HBB', page)
            if stride < 5 or not count or len(page) != 4 + count * stride or nxt not in (65535, cursor + count):
                raise ProtocolError('Malformed subsystem page')
            for offset in range(4, len(page), stride):
                sub, major, minor, caps = struct.unpack_from('<BBBH', page, offset)
                if self.directory and sub <= max(self.directory):
                    raise ProtocolError('Duplicate or unordered subsystem')
                self.directory[sub] = (major, minor, caps)
            cursor = nxt
        if self.directory.get(0, (0,))[0] != 1:
            raise ProtocolError('Incompatible Core')

    def request(self, name, data=b''):
        sub, cmd, *_ = COMMANDS[name]
        if sub and self.directory.get(sub, (0,))[0] != 1:
            raise ProtocolError(f'Unsupported subsystem for {name}')
        if len(data) > min(self.size - 8, 255):
            raise ProtocolError('Payload exceeds frame')
        tag = secrets.token_bytes(2)
        key = tag + bytes([sub, cmd])
        packet = (b'\xf1\0' + key + bytes([0, len(data)]) + data).ljust(self.size, b'\0')

        def skip(r):
            if len(r) == self.size and r[:4] == b'\xf1\2\0\0' and 1 <= r[7] <= self.size - 8:
                self.events.append(r[4:8 + r[7]])
                self.events = self.events[-64:]
            return len(r) != self.size or r[:2] != b'\xf1\1' or r[2:6] != key

        reply = self.io.exchange(packet, skip=skip)
        if not reply or skip(reply) or reply[7] > self.size - 8:
            raise ProtocolError('Invalid reply')
        status = reply[6]
        if status not in (0, 4):
            message = STATUS[status] if status < len(STATUS) else str(status)
            raise ProtocolError(f'{name}: {message}', status)
        return status, reply[8:8 + reply[7]]

    def call(self, name, *args):
        _, _, request, reply = COMMANDS[name]
        payload = struct.pack('<' + request.rstrip('*'), *(args[:-1] if request.endswith('*') else args))
        if request.endswith('*'):
            payload += args[-1]
        status, data = self.request(name, payload)
        if status:
            raise ProtocolError('Unexpected pending operation')
        fmt = '<' + reply.rstrip('*')
        if len(data) < struct.calcsize(fmt):
            raise ProtocolError('Short reply')
        if reply.endswith('*'):
            return data
        if name == 'hello' and len(data) != struct.calcsize(fmt):
            raise ProtocolError('Malformed HELLO')
        return struct.unpack_from(fmt, data)

    def _check_blob(self, sub, blob):
        # The transfer commands belong to Core, the payload to its owner.
        if not sub:
            return
        if self.directory.get(sub, (0,))[0] != 1:
            raise ProtocolError(f'Unsupported blob subsystem {sub}')
        expected = BLOB_FORMATS.get(f'{sub}:{blob}')
        if expected is None:
            return  # Opaque extensions have no built-in codec.
        for entry in self.describe()['subsystems']:
            if entry['id'] == sub and entry['version'][0] == 1:
                if [b['format'] for b in entry.get('blobs', []) if b['id'] == blob] == [expected]:
                    return
        raise ProtocolError(f'Incompatible blob format for {sub}:{blob}')

    def read(self, sub, blob, length=None):
        self._check_blob(sub, blob)
        if length is None:
            length = self.call('blob_info', sub, blob)[0]
        if not 0 <= length <= 1024 * 1024:
            raise ProtocolError('Blob exceeds client limit')
        result = bytearray()
        while len(result) < length:
            count = min(self.chunk, length - len(result))
            chunk = self.call('blob_read', sub, blob, len(result), count)
            if len(chunk) != count:
                raise ProtocolError('Incorrect chunk length')
            result.extend(chunk)
        return bytes(result)

    def describe(self):
        if self.description is not None:
            return self.description
        for attempt in range(2):
            try:
                if self.digest in self.cache:
                    raw, encoding, length = self.cache[self.digest]
                else:
                    n, length, encoding, access = self.call('blob_info', 0, 0)
                    if access != 1 or encoding not in (0, 1) or not 0 < length <= 1024 * 1024:
                        raise ProtocolError('Bad description metadata')
                    raw = self.read(0, 0, n)
                doc = decode(raw, encoding, length, self.digest)
                versions = {s['id']: s['version'] for s in doc['subsystems']}
                if doc['schema'][0] != 1 or len(doc['subsystems']) != len(versions) or versions != {k: list(v[:2]) for k, v in self.directory.items()}:
                    raise ProtocolError('Incompatible description')
                self.cache[self.digest] = raw, encoding, length
                self.description = doc
                return doc
            except (ValueError, KeyError, TypeError, IndexError, zlib.error) as error:
                if attempt:
                    raise ProtocolError(f'Invalid description: {error}') from error
                self.cache.pop(self.digest, None)
                self.connect()

    def confirm(self, name, waiting, prefix=b'', expected=None):
        token = secrets.token_bytes(4)
        if token == bytes(4):
            raise ProtocolError('Invalid confirmation token')
        pending, timing = self.request(name, prefix + token)
        if not pending:
            raise ProtocolError('Expected physical confirmation')
        if timing and len(timing) != 8:
            raise ProtocolError('Invalid confirmation timing. Do not confirm.')
        timeout_ms, self.cooldown_ms = struct.unpack('<II', timing) if timing else (30000, 2000)
        if expected is not None and self.read(0, 1) != expected:
            raise ProtocolError('Staged content differs. Do not confirm.')
        asked = False
        # Leave five seconds for the keyboard to report its final status.
        for _ in range((timeout_ms + 99) // 100 + 50):
            pending, data = self.request('confirm_status', token)
            if not pending:
                return
            if data == b'\1' and not asked:
                waiting()
                asked = True
            getattr(self.io, 'idle', time.sleep)(0.1)
        raise ProtocolError('Confirmation status unknown. Do not confirm or retry.')

    def upload(self, sub, blob, data, waiting):
        self._check_blob(sub, blob)
        if not 0 < len(data) <= self.capacity:
            raise ProtocolError('Upload exceeds staging capacity')
        data = bytes(data)
        self.call('blob_begin', sub, blob, len(data))
        step = min(255, self.size - 8) - 2
        for offset in range(0, len(data), step):
            self.call('blob_write', offset, data[offset:offset + step])
        self.confirm('blob_commit', waiting, struct.pack('<H', binascii.crc_hqx(data, 0xFFFF)), data)

    def setting(self, action, sub, name, value=None, waiting=None):
        items = [s for module in self.describe()['subsystems'] if module['id'] == sub for s in module.get('settings', []) if s['name'] == name]
        if len(items) != 1:
            raise ProtocolError('Unknown or ambiguous setting')
        item = items[0]
        allowed = {
            'read': ('get',),
            'volatile': ('get', 'set'),
            'persistent': ('get', 'set', 'save', 'revert')
        }
        if action not in allowed.get(item['access'], ()) or item['consent'] not in ('open', 'confirmed'):
            raise ProtocolError('Unsupported operation')
        fmt = '<' + {'bool': 'B', 'enum': 'H', 'u8': 'B', 'u16': 'H', 'i16': 'h', 'u32': 'I', 'hsv': 'BBB'}[item['type']]
        key = struct.pack('<BH', sub, item['id'])
        if action in ('set', 'save'):
            key += struct.pack(fmt, *(value if isinstance(value, list) else [value]))
        if action != 'get' and item['consent'] == 'confirmed':
            self.confirm(action, waiting, key)
            return self.setting('get', sub, name)
        status, data = self.request(action, key)
        if status:
            raise ProtocolError('Unexpected confirmation')
        result = struct.unpack(fmt, data)
        return list(result) if len(result) > 1 else result[0]
