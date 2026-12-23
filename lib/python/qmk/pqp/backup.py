# SPDX-License-Identifier: GPL-2.0-or-later
"""Lossless VIA migration. Keep unknown keycodes numeric."""

import struct

from .client import ProtocolError


def identity(doc):
    return dict(
        format=1,
        keyboard=doc['keyboard']['path'],
        rows=doc['matrix']['rows'],
        cols=doc['matrix']['cols'],
        layers=doc['keymap']['layers'],
        encoders=doc['encoders'],
        slots=doc['keymap']['macros'],
    )


def snapshot(doc, data):
    info = identity(doc)
    words = info['layers'] * info['rows'] * info['cols']
    bindings = info['layers'] * info['encoders'] * 2
    end = 2 * (words + bindings)
    if len(data) != end + 1 + doc['keymap']['macro_bytes']:
        raise ProtocolError('Wrong backup length')
    keys = struct.unpack_from(f'<{words + bindings}H', data)
    return dict(info, keys=list(keys[:words]), knobs=list(keys[words:]), layout=data[end], macros=data[end + 1:].hex())


def restore(doc, backup):
    info = identity(doc)
    if not isinstance(backup, dict) or any(backup.get(k) != v for k, v in info.items()):
        raise ProtocolError('Backup targets a different board or geometry')
    if len(backup['keys']) != info['layers'] * info['rows'] * info['cols'] or len(backup['knobs']) != 2 * info['layers'] * info['encoders']:
        raise ProtocolError('Wrong number of keycodes')
    keys = backup['keys'] + backup['knobs']
    if any(type(k) is not int or not 0 <= k <= 65535 for k in keys):
        raise ProtocolError('Invalid keycode')
    if not 0 <= backup['layout'] < len(doc.get('layout_options', [0])):
        raise ProtocolError('Invalid layout')
    macros = bytes.fromhex(backup['macros'])
    if len(macros) > doc['keymap']['macro_bytes'] or macros[-1:] not in (b'', b'\0'):
        raise ProtocolError('Incompatible or unfinished macro buffer')
    return struct.pack(f'<{len(keys)}HB', *keys, backup['layout']) + macros.ljust(doc['keymap']['macro_bytes'], b'\0')


def via_export(transport, keyboard, rows, cols, encoders):
    def get(command, payload=b''):
        # VIA echoes the selector, direction or range. Other clients can
        # issue the same command on this interface while we are reading.
        prefix = bytes([command]) + payload
        return transport.exchange(prefix.ljust(32, b'\0'), skip=lambda r: len(r) != 32 or not r.startswith(prefix))

    def buffer(cmd, length):
        data = bytearray()
        for offset in range(0, length, 28):
            n = min(28, length - offset)
            prefix = struct.pack('>HB', offset, n)
            packet = get(cmd, prefix)
            data.extend(packet[4:4 + n])
        return data

    layers = get(0x11)[1]
    count = get(0x0C)[1]
    capacity = int.from_bytes(get(0x0D)[1:3], 'big')
    layout = int.from_bytes(get(2, b'\2')[2:6], 'big')
    if not 0 < layers <= 32 or not count or not capacity:
        raise ProtocolError('Invalid VIA geometry')
    words = layers * rows * cols
    keys = list(struct.unpack(f'>{words}H', buffer(0x12, 2 * words)))
    knobs = []
    for layer in range(layers):
        for encoder in range(encoders):
            for clockwise in (1, 0):
                knobs.append(int.from_bytes(get(0x14, bytes([layer, encoder, clockwise]))[4:6], 'big'))
    return dict(
        format=1,
        keyboard=keyboard,
        rows=rows,
        cols=cols,
        layers=layers,
        encoders=encoders,
        slots=count,
        keys=keys,
        knobs=knobs,
        layout=layout,
        macros=buffer(0x0E, capacity).hex(),
    )
