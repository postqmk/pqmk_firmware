# SPDX-License-Identifier: GPL-2.0-or-later
"""Build a directory and an immutable description from the same feature selection."""

import gzip
import hashlib
import json
import struct
from pathlib import Path

import hjson
import jsonschema

from qmk.info import info_json


def specification():
    root = Path('data/pqp')
    spec = hjson.loads((root / 'protocol.hjson').read_text())
    jsonschema.validate(spec, json.loads((root / 'schema.json').read_text()))
    for collection in ('commands', 'blobs', 'events'):
        rows = spec[collection]
        if len(set((s, i) for s, i, *_ in rows)) != len(rows) or len({r[2] for r in rows}) != len(rows):
            raise ValueError(f'Duplicate {collection}')
        for row in rows:
            if str(row[0]) not in spec['subsystems']:
                raise ValueError(row)
    for row in spec['commands']:
        for fmt in row[3:5]:
            if struct.calcsize('<' + fmt.removesuffix('*')) > 24:
                raise ValueError(row)
    return spec


def lighting(spec, effects, maximum, base, label):
    choices = [[0, 'Off']]
    for name in effects:
        count = effects.count(name)
        title = name.replace('_', ' ').title()
        if count > 1:
            title += ' ' + str(len(choices) - effects.index(name))
        choices.append([len(choices), title])
    settings = []
    for index, name, kind in spec['settings']:
        if base and name == 'speed':
            # RGBLight encodes timing in the effect variant. Keep the ID gap.
            continue
        item = dict(id=base + index, name=('side_' if base else '') + name, type=kind, label=name.title(), access='persistent', consent='open')
        if kind == 'enum':
            item.update(choices=choices)
        else:
            item.update(visible_if=dict(setting=base + 1, op='ne', value=0))
            if kind == 'hsv':
                item['max_value'] = maximum
            elif kind == 'u8':
                item.update(min=0, max=maximum if index == 2 else 255, step=1)
        settings.append(item)
    return dict(label=label, settings=[s['id'] for s in settings]), settings


def add_commands(directory, commands, features):
    for sub, cmd, name, request, reply, consent, *feature in commands:
        if not features['upload'] and (consent in ('confirmed', 'watching') or name == 'stop'):
            continue
        if sub in directory and (not feature or features[feature[0]]):
            directory[sub].setdefault('commands', []).append(dict(id=cmd, name=name, request=request, reply=reply, consent=consent))


def description(spec, keyboard, keymap, meta):
    rows, cols, layers, enc, count, macros, script, shadow, r, c, r2, c2, limit, boot, wireless, tapping, dynamic, power, stop_ms, analog, extended = struct.unpack('<5BHH8BH2BI2B', meta.read_bytes())
    version, *effects = meta.with_suffix('.effects').read_bytes().rstrip(b'\0').decode().split('\0')
    split = effects.index('|')
    matrix, side = effects[:split], effects[split + 1:]
    info = info_json(keyboard)
    size = layers * (rows * cols + enc * 2) * 2 + 1
    map_capacity = size + macros if shadow else script
    capacity = max(map_capacity, script)
    if capacity > 65535 or (dynamic and script < 75):
        raise ValueError('Invalid PQP staging capacity')
    if not capacity:
        tapping = 0
        r = r2 = 255
    features = dict(extended=extended, boot=boot, wireless=wireless, power=power, analog=analog, script=script, upload=capacity)
    ids = [0, 1, 2, 6]
    ids += [i for i, enabled in ((3, matrix), (4, script), (5, power), (7, tapping), (8, dynamic), (9, analog)) if enabled]
    capabilities = {1: boot, 8: dynamic >> 1}
    directory = {i: dict(id=i, name=spec['subsystems'][str(i)], version=[1, 0], capabilities=capabilities.get(i, 0)) for i in sorted(ids)}
    add_commands(directory, spec['commands'], features)
    for sub, i, name, fmt in spec['blobs']:
        if name == 'macros' and not macros:
            continue
        if sub in directory and (name != 'staged' or capacity):
            maximum = {'keymap': size, 'macros': macros, 'backup': size + macros, 'rules': 75, 'script': script}.get(name, capacity)
            writable = sub != 0 and maximum <= (map_capacity if sub == 2 else script)
            item = dict(id=i, name=name, format=fmt, read=True, write=writable, consent='confirmed' if writable else 'open')
            if sub:
                item['max'] = maximum
            directory[sub].setdefault('blobs', []).append(item)
    for sub, i, name, group, fmt in spec['events']:
        if sub in directory and (name != 'log' or extended):
            directory[sub].setdefault('events', []).append(dict(id=i, name=name, group=group, format=fmt, consent='watching' if name == 'log' else 'open'))
    for names, maxval, base, title in ((matrix, limit, 0, 'Key lighting'), (side, 255, 4, 'Side light bar')):
        if names:
            group, settings = lighting(spec, names, maxval, base, title)
            directory[3].setdefault('groups', []).append(group)
            directory[3].setdefault('settings', []).extend(settings)
    # Idle Stop is checked only after entering Sleep. Zero disables Stop.
    sleep_max = 600000
    if stop_ms:
        sleep_max = min(sleep_max, stop_ms)
    if power and sleep_max >= 1000:
        directory[5]['settings'] = [dict(id=1, name='sleep_ms', label='Idle sleep', unit='ms', type='u32', min=1000, max=sleep_max, step=1, access='volatile', consent='open')]
    if tapping:
        directory[7]['settings'] = [dict(id=1, name='tapping_term', label='Tapping term', type='u16', min=1, max=tapping, step=1, unit='ms', access='volatile', consent='confirmed')]
    layouts = {k: v['layout'] for k, v in info['layouts'].items()}
    keys = [dict(value=0x7E00 + i, symbol=k['key'], label=k.get('label', k['key'])) for i, k in enumerate(info.get('keycodes', []))]
    doc = dict(
        schema=[1, 0],
        keyboard=dict(path=keyboard, name=info['keyboard_name'], manufacturer=info['manufacturer'], keymap=keymap, bootloader=info.get('bootloader')),
        matrix=dict(rows=rows, cols=cols),
        layouts=layouts,
        encoders=enc,
        leds=info.get('rgb_matrix', {}).get('layout', []),
        confirm=[p for p in ([r, c], [r2, c2]) if p[0] != 255],
        keymap=dict(layers=layers, version=version, custom=keys, macros=count, macro_bytes=macros),
        subsystems=list(directory.values()),
    )
    add_board_details(doc, meta, keyboard, keymap)
    validate(doc)
    return doc


def add_board_details(doc, meta, keyboard, keymap):
    rows, cols = doc['matrix']['rows'], doc['matrix']['cols']
    packed = meta.with_suffix('.leds').read_bytes()
    if packed:
        grid, points = packed[:rows * cols], packed[rows * cols:]
        led_count = len(points) // 3
        doc['leds'] = [dict(x=points[i * 2], y=points[i * 2 + 1], flags=points[led_count * 2 + i]) for i in range(led_count)]
        for position, led in enumerate(grid):
            if led != 255:
                doc['leds'][led]['matrix'] = list(divmod(position, cols))
    extras = Path('keyboards') / keyboard / 'keymaps' / keymap / 'pqp.json'
    if extras.exists():
        extra = json.loads(extras.read_text())
        for i, symbol in enumerate(extra.get('custom', [])):
            doc['keymap']['custom'].append(dict(value=0x7E00 + i, symbol=symbol, label=extra['labels'][i]))
        doc.update(extra.get('description', {}))
        for extension in extra.get('extensions', []):
            if not 128 <= extension['id'] <= 255 or '.' not in extension['name']:
                raise ValueError('Invalid extension identity')
            doc['subsystems'].append(extension)
        doc['subsystems'].sort(key=lambda s: s['id'])
    if not doc['confirm']:
        doc.pop('confirm_legends', None)
    if 'LAYOUT_iso' in doc['layouts']:
        doc['layout_options'] = ['LAYOUT_ansi', 'LAYOUT_iso']


def validate(doc):
    for entries in [doc['subsystems'], *(s.get('settings', []) for s in doc['subsystems'])]:
        if len({s['id'] for s in entries}) != len(entries) or len({s['name'] for s in entries}) != len(entries):
            raise ValueError('Duplicate ID or name')
    for s in doc['subsystems']:
        if s['id'] >= 128 and any(s.get(key) for key in ('commands', 'blobs', 'events')):
            raise ValueError('Extensions currently support settings only')
        settings = {item['id']: item for item in s.get('settings', [])}
        for group in s.get('groups', []):
            if set(group['settings']) - settings.keys():
                raise ValueError('Unknown setting in group')
        for item in settings.values():
            if not 0 <= item['id'] <= 65535:
                raise ValueError('Invalid setting ID')
            if 'default' in item and item['type'] == 'bool' and type(item['default']) is not bool:
                raise ValueError('Invalid switch default')
            if 'default' in item and 'min' in item and not item['min'] <= item['default'] <= item['max']:
                raise ValueError('Invalid default')
            seen = set()
            while 'visible_if' in item:
                reference = item['visible_if']['setting']
                if reference in seen or reference not in settings:
                    raise ValueError('Cyclic or missing condition')
                seen.add(reference)
                item = settings[reference]


def generate(keyboard, keymap, meta, output):
    spec = specification()
    doc = description(spec, keyboard, keymap, meta)
    if len(doc['keymap']['custom']) != len({item['value'] for item in doc['keymap']['custom']}):
        raise ValueError('Duplicate custom keycode')
    raw = json.dumps(doc, separators=(',', ':'), sort_keys=True).encode()
    data = gzip.compress(raw, mtime=0)
    directory = b''.join(struct.pack('<BBBH', sub['id'], *sub['version'], sub['capabilities']) for sub in doc['subsystems'])
    lines = ['// Generated by pqmk generate-pqp', '#pragma once', f'#define PQP_DECODED {len(raw)}']
    capacity = max((b['max'] for s in doc['subsystems'] for b in s.get('blobs', []) if b['write']), default=0)
    lines.append(f'#define PQP_UPLOAD_CAPACITY {capacity}')
    config = json.dumps([keyboard, doc['matrix'], doc['encoders'], doc['keymap']['layers'], doc['keymap']['macro_bytes']], sort_keys=True)
    lines.append(f'#define PQP_STORAGE_ID 0x{hashlib.sha256(config.encode()).hexdigest()[:4]}')
    lines.append(f'#define PQP_LAYOUT_MAX {len(doc.get("layout_options", [0])) - 1}')
    for name, value in [('description', data), ('digest', hashlib.sha256(data).digest()[:12]), ('directory', directory)]:
        lines.append('static const uint8_t ' + name + '[] = {' + ','.join(map(str, value)) + '};')
    for index, name in enumerate(spec['statuses']):
        lines.append(f'#define PQP_{name} {index}')
    for sub, cmd, name, *_ in spec['commands']:
        lines.append(f'#define CMD_{name.upper()} {sub * 256 + cmd}')
    lines.append('static const struct {uint16_t command; uint8_t length;} requests[] = {')
    for s in doc['subsystems']:
        for cmd in s.get('commands', []):
            fmt = cmd['request']
            width = struct.calcsize('<' + fmt.rstrip('*')) | (128 if fmt.endswith('*') else 0)
            lines.append('{CMD_' + cmd['name'].upper() + ', ' + str(width) + '},')
    lines.append('};')
    handlers = []
    for s in doc['subsystems']:
        for item in s.get('settings', []):
            if s['id'] >= 128:
                if item['type'] != 'bool' or item['consent'] != 'open' or item['access'] != 'volatile':
                    raise ValueError('Only open volatile switches have an extension handler')
                name = f'pqp_switch_{s["id"]}_{item["id"]}'
                lines.append(f'extern bool {name}(bool set, bool value);')
                handlers.append('{' + f'{s["id"]},{item["id"]},{name}' + '}')
            elif item['type'] in ('enum', 'u8', 'u16', 'u32'):
                maximum = item['max'] if 'max' in item else len(item['choices']) - 1
                lines.append(f'#define MAX_{item["name"].upper()} {maximum}')
    if handlers:
        lines.append('#define PQP_SWITCHES')
        lines.append('static const struct {uint8_t sub; uint16_t id; bool (*apply)(bool,bool);} switches[] = {')
        lines.append(','.join(handlers))
        lines.append('};')
    meta.with_suffix('.json').write_bytes(raw)
    header = '\n'.join(lines) + '\n'
    if not output.exists() or output.read_text() != header:
        output.write_text(header)


def clients(check=False):
    """Update portable command bindings."""
    spec = specification()
    commands = {name: [sub, cmd, request, reply] for sub, cmd, name, request, reply, *_ in spec['commands']}
    formats = {f'{sub}:{blob}': fmt for sub, blob, _, fmt in spec['blobs'] if sub}
    statuses = spec['statuses']
    command_rows = ',\n'.join(f'    {json.dumps(name)}: {json.dumps(fields)}' for name, fields in commands.items())
    python = ('# Generated by pqmk generate-pqp --clients\n'
              f'COMMANDS = {{\n{command_rows}\n}}\n'
              f'BLOB_FORMATS = {formats!r}\n'
              f'STATUS = {statuses!r}\n')
    typescript = (
        '// Generated by pqmk generate-pqp --clients\n'
        f'export const commands = {json.dumps(commands, indent=2)} as const\n'
        f'export const blobFormats = {json.dumps(formats, indent=2)} as const\n'
        f'export const status = {json.dumps(statuses)} as const\n'
    )
    files = {Path(__file__).with_name('bindings.py'): python, Path('data/pqp/bindings.ts'): typescript}
    for path, contents in files.items():
        if check:
            if path.read_text() != contents:
                raise ValueError(f'Stale binding: {path}')
        else:
            path.write_text(contents)
