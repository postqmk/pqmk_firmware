# SPDX-License-Identifier: GPL-2.0-or-later
import struct

KINDS = ('tap_dances', 'combos', 'overrides')
EXTRAKEY = 1
MOUSEKEY = 2


def encode(rules, capabilities=0):
    def output(code):
        key = code & 0xFF
        if not 0 <= code <= 0x1FFF:
            return False
        if 0xA5 <= key <= 0xC2:
            return bool(capabilities & EXTRAKEY)
        if 0xCD <= key <= 0xDF:
            return bool(capabilities & MOUSEKEY)
        return 0x04 <= key <= 0xA4 or 0xE0 <= key <= 0xE7

    if set(rules) != set(KINDS):
        raise ValueError('Expected tap_dances, combos and overrides')
    data = bytearray(75)
    for i, kind in enumerate(KINDS):
        slots = rules[kind]
        if len(slots) > 4:
            raise ValueError('Only four slots per kind')
        data[25 * i] = len(slots)
        for j, words in enumerate(slots):
            struct.pack_into('<HHH', data, 25 * i + 1 + 6 * j, *words)
            # Combo results use the full action path. The other outputs
            # can only register basic keys and QK_MODS (0x0100..0x1fff).
            if kind == 'tap_dances' and not all(output(code) for code in words[:2]):
                raise ValueError('Tap dance outputs must be supported basic or modified basic keycodes')
            if kind == 'combos':
                if not all(words):
                    raise ValueError('Combo inputs and result must be nonzero')
                if words[2] <= 0x1FFF and not output(words[2]):
                    raise ValueError('Unsupported combo result keycode')
                if words[0] == words[1]:
                    raise ValueError('Combo inputs must be distinct')
            if kind == 'overrides':
                # QMK may replay the trigger as a single non-modifier key.
                if words[0] > 0xDF or not output(words[0]):
                    raise ValueError('Override triggers must be supported non-modifier keys')
                if not 1 <= words[1] <= 0xFF:
                    raise ValueError('Override modifier mask must be in the range 1 to 255')
                if not output(words[2]):
                    raise ValueError('Override replacements must be supported basic or modified basic keycodes')
    return bytes(data)


def decode(data):
    if len(data) != 75 or any(data[i] > 4 for i in (0, 25, 50)):
        raise ValueError('Invalid rules')
    return {kind: [list(struct.unpack_from('<HHH', data, 25 * i + 1 + 6 * j)) for j in range(data[25 * i])] for i, kind in enumerate(KINDS)}
