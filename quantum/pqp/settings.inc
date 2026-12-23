// SPDX-License-Identifier: GPL-2.0-or-later
static uint8_t setting(uint16_t cmd, uint8_t *p, uint8_t n, uint8_t *len) {
    if (n < 3) return PQP_BAD_REQUEST;
    uint16_t id = get16(p + 1);
#if defined(DYNAMIC_TAPPING_TERM_ENABLE) && defined(CONFIRMATION_ENABLE)
    if (p[0] == 7 && id == 1) {
        if (cmd == CMD_GET && n == 3) {
            put16(p, g_tapping_term);
            *len = 2;
            return PQP_OK;
        }
        if (cmd != CMD_SET) return PQP_UNSUPPORTED;
        if (n != 9 || !get16(p + 3) || get16(p + 3) > MAX_TAPPING_TERM) return PQP_BAD_REQUEST;
        uint8_t status = arm(cmd, get32(p + 5));
        if (status == PQP_PENDING) argument = get16(p + 3);
        return status;
    }
#endif
#ifdef PQP_SWITCHES
    for (unsigned i = 0; i < ARRAY_SIZE(switches); i++) {
        if (p[0] != switches[i].sub || id != switches[i].id) continue;
        if (cmd != CMD_GET && cmd != CMD_SET) return PQP_UNSUPPORTED;
        if (cmd == CMD_SET && (n != 4 || p[3] > 1)) return PQP_BAD_REQUEST;
        p[0] = switches[i].apply(cmd == CMD_SET, cmd == CMD_SET && p[3]);
        *len = 1;
        return PQP_OK;
    }
#endif
#if defined(PQP_POWER_ENABLE) && defined(MAX_SLEEP_MS)
    if (p[0] == 5 && id == 1) {
        if (cmd == CMD_SET) {
            if (n != 7 || get32(p + 3) < 1000 || get32(p + 3) > MAX_SLEEP_MS) return PQP_BAD_REQUEST;
            low_power_set_sleep_timeout(get32(p + 3));
        } else if (cmd != CMD_GET)
            return PQP_UNSUPPORTED;
        put32(p, low_power_get_sleep_timeout());
        *len = 4;
        return PQP_OK;
    }
#endif
#ifndef RGB_MATRIX_ENABLE
    (void)id; // No setting providers in a minimal read-only build.
    return PQP_UNSUPPORTED;
#else
    _Static_assert(MAX_EFFECT + 1 == RGB_MATRIX_EFFECT_MAX, "PQP effect list must match RGB Matrix");
    // Side lighting uses RGBLight mode variants for speed. ID 7 is reserved.
    if (p[0] != 3 || !id || id == 7 || id > 8) return PQP_UNSUPPORTED;
    // Effect changes restart rendering. Let the first steady frame reach the LEDs.
    if (cmd != CMD_GET && (confirmation_waiting() || watch_state() == WATCH_STARTING)) return PQP_BUSY;
    bool side = id > 4;
#    ifndef RGBLIGHT_ENABLE
    if (side) return PQP_UNSUPPORTED;
#    endif
    uint8_t field = side ? id - 4 : id;
    uint8_t width = field == 1 ? 2 : field == 4 ? 3 : 1;
    if (n != 3 + ((cmd == CMD_SET || cmd == CMD_SAVE) ? width : 0)) return PQP_BAD_REQUEST;
    // A failed write can leave unsaved bytes in the wear-leveling cache.
    // Both SAVE and REVERT depend on a trustworthy saved record.
    if ((cmd == CMD_SAVE || cmd == CMD_REVERT) && storage_failed()) return PQP_NO_STORAGE;
    uint8_t     *v    = p + 3;
    rgb_config_t live = rgb_matrix_config, saved;
    eeconfig_read_rgb_matrix(&saved);
#    ifdef RGBLIGHT_ENABLE
    extern rgblight_config_t rgblight_config;
    rgblight_config_t        old;
    if (side) {
        eeconfig_read_rgblight(&old);
        live.raw     = rgblight_config.raw;
        saved.raw    = old.raw;
        live.enable  = rgblight_config.enable;
        saved.enable = old.enable;
        // A previous build may have offered more side effects. Match boot
        // only for REVERT, keeping the raw ID for unrelated saves.
        if (cmd == CMD_REVERT && field == 1) saved.mode = rgblight_clamp_mode(old.mode);
    }
#    endif
    uint8_t  mode    = side ? live.mode : rgb_matrix_get_mode();
    uint8_t  bytes[] = {live.enable ? mode : 0, 0, live.speed, live.hsv.h, live.hsv.s, live.hsv.v};
    uint8_t *current = bytes + (field == 1 ? 0 : field == 2 ? 5 : field == 3 ? 2 : 3);
    if (cmd == CMD_SAVE && memcmp(current, v, width)) return PQP_BUSY;
    if (cmd == CMD_REVERT) {
        if (field == 1) {
            // Restore the raw matrix ID just like boot. Report the effect
            // this build actually renders, even after a firmware downgrade.
            if (!side && saved.mode) {
                rgb_matrix_restore_mode_noeeprom(saved.mode);
                saved.mode = rgb_matrix_get_mode();
            }
            put16(v, saved.enable ? saved.mode : 0);
        }
        if (field == 2) v[0] = saved.hsv.v;
        if (field == 3) v[0] = saved.speed;
        if (field == 4) memcpy(v, &saved.hsv, 3);
    }
    if (cmd == CMD_GET)
        v = current;
    else {
        uint8_t maximum = MAX_EFFECT, brightness = MAX_BRIGHTNESS;
#    ifdef RGBLIGHT_ENABLE
        if (side) {
            maximum    = MAX_SIDE_EFFECT;
            brightness = 255;
        }
#    endif
        if ((field == 1 && get16(v) > maximum) || (field == 2 && *v > brightness) || (field == 4 && v[2] > brightness)) return PQP_BAD_REQUEST;
        rgb_config_t update = cmd == CMD_SAVE ? saved : live;
        if (field == 1) {
            update.enable = *v != 0;
            if (*v) update.mode = *v;
        }
        if (field == 2) update.hsv.v = *v;
        if (field == 3) update.speed = *v;
        if (field == 4) memcpy(&update.hsv, v, 3);
#    ifdef RGBLIGHT_ENABLE
        if (side) {
            if (cmd == CMD_SAVE) {
                bool velocity = old.velocikey;
                old.raw       = update.raw;
                old.velocikey = velocity;
                eeconfig_update_rgblight(&old);
            } else if (field == 1) {
                if (*v) {
                    rgblight_enable_noeeprom();
                    rgblight_mode_noeeprom(*v);
                } else {
                    // Off retains the mode that the next physical toggle restores.
                    if (cmd == CMD_REVERT) rgblight_config.mode = saved.mode;
                    rgblight_disable_noeeprom();
                }
            } else {
                // Breathing takes V from the config, rainbow effects take H
                // from it, and Off skips rendering altogether. Stage the full
                // preview before asking RGBLight to redraw the current effect.
                rgblight_config.hue = update.hsv.h;
                rgblight_config.sat = update.hsv.s;
                rgblight_config.val = update.hsv.v;
                rgblight_sethsv_noeeprom(update.hsv.h, update.hsv.s, update.hsv.v);
            }
        } else
#    endif
        {
            if (cmd == CMD_SAVE) {
                eeconfig_update_rgb_matrix(&update);
                if (storage_failed()) return PQP_NO_STORAGE; // Skip board-specific saves too.
            } else if (field == 1) {
                if (*v) {
                    rgb_matrix_enable_noeeprom();
                    if (cmd != CMD_REVERT) rgb_matrix_mode_noeeprom(*v);
                } else
                    rgb_matrix_disable_noeeprom();
            } else if (field == 3)
                rgb_matrix_set_speed_noeeprom(*v);
            else if (live.enable)
                rgb_matrix_sethsv_noeeprom(update.hsv.h, update.hsv.s, update.hsv.v);
            else
                // The native setter ignores changes while dark. Keep the
                // preview in RAM without turning on the LEDs or writing NVM.
                rgb_matrix_config.hsv = update.hsv;
            pqp_light_changed(field, cmd == CMD_SAVE ? PQP_LIGHT_SAVE : cmd == CMD_REVERT ? PQP_LIGHT_REVERT : PQP_LIGHT_PREVIEW);
        }
    }
    if (cmd == CMD_SAVE && storage_failed()) return PQP_NO_STORAGE;
    memmove(p, v, width);
    *len = width;
    return PQP_OK;
#endif
}
