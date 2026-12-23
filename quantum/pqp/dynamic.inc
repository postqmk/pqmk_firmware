// SPDX-License-Identifier: GPL-2.0-or-later
// Per kind: count and up to four triples of 16-bit words. 75 bytes total.
#define RULES_SIZE 75
static uint8_t rules[RULES_SIZE];
uint16_t       tap_dance_count(void) {
    return rules[0];
}
uint16_t combo_count(void) {
    return rules[25];
}
uint16_t key_override_count(void) {
    return rules[50];
}

// Only advertise and accept keys the build can register and release.
// An override trigger can itself be replayed on modifier release.
static bool rule_key(uint8_t key) {
#ifdef EXTRAKEY_ENABLE
    if (IS_SYSTEM_KEYCODE(key) || IS_CONSUMER_KEYCODE(key)) return true;
#endif
#ifdef MOUSEKEY_ENABLE
    if (IS_MOUSE_KEYCODE(key)) return true;
#endif
    return IS_BASIC_KEYCODE(key) || IS_MODIFIER_KEYCODE(key);
}

static bool rule_output(uint16_t code) {
    return code <= QK_MODS_MAX && rule_key((uint8_t)code);
}

static bool rules_valid(const uint8_t *data) {
    for (uint8_t kind = 0; kind < 3; kind++, data += 25) {
        if (*data > 4) return false;
        for (uint8_t slot = 0; slot < *data; slot++) {
            const uint8_t *p = data + 1 + slot * 6;
            uint16_t       a = get16(p), b = get16(p + 2), c = get16(p + 4);
            if (!a || !b || (kind && !c)) return false;
            // Tap pairs and override replacements only register a basic
            // key plus modifiers. Combos go through process_record instead.
            if (kind == 0 && (!rule_output(a) || !rule_output(b))) return false;
            if (kind == 1 && (a == b || (c <= QK_MODS_MAX && !rule_output(c)))) return false;
            if (kind == 2) {
                if (a > 255 || IS_MODIFIER_KEYCODE(a) || !rule_key(a)) return false;
                if (b > 255 || !rule_output(c)) return false;
            }
        }
    }
    return true;
}

static uint8_t install_rules(const uint8_t *data) {
    // The confirmation chord bypasses tap dance. A released tap can still
    // be waiting for its timeout and must finish against its original slot.
    for (uint8_t i = 0; i < tap_dance_count(); ++i)
        if (tap_dance_get_state(i)) return PQP_BUSY;

    // Rebinding clears pending actions but must preserve CM_OFF and KO_OFF.
    bool combos    = is_combo_enabled();
    bool overrides = key_override_is_enabled();
    combo_disable();
    key_override_off();
    memcpy(rules, data, sizeof(rules));
    for (uint8_t kind = 0; kind < 3; kind++, data += 25) {
        for (uint8_t slot = 0; slot < *data; slot++) {
            const uint8_t *p = data + 1 + slot * 6;
            pqp_bind(kind, slot, get16(p), get16(p + 2), get16(p + 4));
        }
    }
    if (overrides) key_override_on();
    if (combos) combo_enable();
    return PQP_OK;
}
