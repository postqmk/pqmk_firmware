// SPDX-License-Identifier: GPL-2.0-or-later
// One 3 flash and loader handoff. No command targets LDROM itself.
#include QMK_KEYBOARD_H
#include "atomic_util.h"
#include "usb_device_state.h"
#include "wear_leveling.h"
#include "ducky_dip.h"
#include "wear_leveling_internal.h"
#include "rgb.h"
#include "flash_layout.h"

#ifdef ONE3_DATA_FLASH
static uint32_t store_base;
#    define EEPROM_START (store_base + DUCKY_EEPROM_OFFSET)
#    define OWNER (store_base + DUCKY_OWNER_OFFSET)
#    define STORE_READY 0x59444152u // RADY
#    define SCRIPT_DONE 0x454e4f44u
#    define MARKER (store_base + DUCKY_RESERVED - DUCKY_PAGE)
_Static_assert(WEAR_LEVELING_BACKING_SIZE == 6 * DUCKY_PAGE && WEAR_LEVELING_LOGICAL_SIZE == 1536, "CSF1 geometry changed");
_Static_assert(DUCKY_OWNER_OFFSET + DUCKY_PAGE < DUCKY_RESERVED, "Marker overlap");
#    ifdef SUPERLUMI_ENABLE
_Static_assert((DUCKY_META_A + 1) * DUCKY_PAGE <= DUCKY_EEPROM_OFFSET && DUCKY_EEPROM_OFFSET + WEAR_LEVELING_BACKING_SIZE <= DUCKY_DATA_A * DUCKY_PAGE, "Script overlap");
#    endif
#else
#    define store_base DUCKY_OLD_AREA
#    define EEPROM_START (store_base + DUCKY_PAGE)
#    define MARKER (DUCKY_SG_SIZE - DUCKY_PAGE)
_Static_assert(WEAR_LEVELING_BACKING_SIZE % DUCKY_PAGE == 0 && WEAR_LEVELING_BACKING_SIZE <= 7 * DUCKY_PAGE, "Script overlap");
#endif
#define EEPROM_END (EEPROM_START + WEAR_LEVELING_BACKING_SIZE)
#define WORD(a) (*(const volatile uint32_t *)(a))
#define PROGRAM 0x21u
#define ERASE 0x22u
#define WRITE_FLAGS (FMC_ISPCTL_ISPEN_Msk | FMC_ISPCTL_APUEN_Msk)

_Static_assert(BACKING_STORE_WRITE_SIZE == 4, "Change the store ID if changing page geometry");
static bool owned;
static bool failed;

static bool blank(uint32_t addr, uint32_t end) {
    for (; addr < end; addr += 4)
        if (WORD(addr) != UINT32_MAX) return false;
    return true;
}

static bool unlock_registers(void) {
    for (unsigned retry = 0; retry < 8 && !(SYS->REGLCTL & 1); ++retry) {
        SYS->REGLCTL = 0x59;
        SYS->REGLCTL = 0x16;
        SYS->REGLCTL = 0x88;
    }
    return SYS->REGLCTL & 1;
}

static bool command(uint32_t cmd, uint32_t addr, uint32_t data) {
    if (FMC->ISPTRG & 1u) return false;
    FMC->ISPCMD  = cmd;
    FMC->ISPADDR = addr;
    FMC->ISPDAT  = data;
    FMC->ISPTRG  = 1;
    __ISB();
    for (unsigned left = 12000000; left && (FMC->ISPTRG & 1u); --left) {
    }
    return !(FMC->ISPTRG & 1u) && !(FMC->ISPCTL & FMC_ISPCTL_ISPFF_Msk);
}

static bool enable_isp(uint32_t flags) {
    if (FMC->ISPTRG & 1u) return false;
    FMC->ISPCTL = flags | FMC_ISPCTL_ISPFF_Msk;
    if (!(FMC->ISPCTL & 0x7fu)) FMC->ISPCTL = flags | FMC_ISPCTL_ISPFF_Msk;
    return (FMC->ISPCTL & 0x7fu) == flags;
}

#ifdef ONE3_DATA_FLASH
#    define CONFIG0_ADDR 0x300000u
#    define CONFIG1_ADDR (CONFIG0_ADDR + 4)
#    define CONFIG0_DUCKY 0xf7ffff7cu
#    define CONFIG_FLAGS (FMC_ISPCTL_ISPEN_Msk | FMC_ISPCTL_CFGUEN_Msk)
extern uint8_t  _settings_start;
static uint32_t pending_base;

static uint32_t flash_size(void) {
    switch (SYS->PDID) {
        case 0x01205212u:
            return DUCKY_SG_SIZE;
        case 0x01205213u:
            return DUCKY_SE_SIZE;
        default:
            return 0;
    }
}

static bool matches(uint32_t address, uint32_t expected) {
    return command(0, address, 0) && FMC->ISPDAT == expected;
}

static bool pair_matches(uint32_t base) {
    return matches(CONFIG0_ADDR, CONFIG0_DUCKY) && matches(CONFIG1_ADDR, base);
}

// Retry a blank word once. Never erase twice or program a partial word.
static bool restore_config(uint32_t addr, uint32_t value) {
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        if (!enable_isp(CONFIG_FLAGS) || !command(0, addr, 0)) continue;
        if (FMC->ISPDAT == value) return true;
        if (FMC->ISPDAT != UINT32_MAX) continue;
        if (!command(PROGRAM, addr, value) && !enable_isp(CONFIG_FLAGS)) continue;
        if (matches(addr, value)) return true;
    }
    return false;
}

// Do not change CONFIG for a board with an unknown settings format.
static bool claimable(uint32_t base) {
    uint32_t owner = base + DUCKY_OWNER_OFFSET;
    if (WORD(owner) == ONE3_STORE_ID) {
        // An interrupted import may leave either commit word erased.
        uint32_t ready  = WORD(owner + 4);
        uint32_t script = WORD(owner + 8);
        return (ready == UINT32_MAX || ready == STORE_READY) && (script == UINT32_MAX || script == SCRIPT_DONE) && blank(owner + 12, owner + DUCKY_PAGE);
    }
    bool empty = blank(owner, owner + DUCKY_PAGE);
    if ((WORD(owner - DUCKY_PAGE) & 0xffffu) == 0x015au && (empty || (WORD(owner) & 0xffffu) == 0x015au)) return true;
    return empty && blank(base + DUCKY_EEPROM_OFFSET, base + DUCKY_EEPROM_OFFSET + WEAR_LEVELING_BACKING_SIZE);
}

static bool check_partition(bool commit) {
    uint32_t size = flash_size();
    if (!size || (uintptr_t)&_settings_start != DUCKY_ROM_LIMIT || !enable_isp(FMC_ISPCTL_ISPEN_Msk)) return false;
    uint32_t target = size - DUCKY_RESERVED;
    if (!matches(CONFIG0_ADDR, CONFIG0_DUCKY) || !command(0, CONFIG1_ADDR, 0)) return false;
    uint32_t base  = FMC->ISPDAT;
    bool     stock = size == DUCKY_SE_SIZE ? base == 0x13200u : (base == 0x33200u || base == 0x32800u);
    if ((!stock && base != target) || !pair_matches(base)) return false;
    // Unaligned stock CONFIG1 may be rounded down by the controller.
    if (FMC->DFBA != base && FMC->DFBA != (base & ~(DUCKY_PAGE - 1u))) return false;
    if (!commit) {
        store_base   = target;
        pending_base = stock ? base : 0;
        return true;
    }
    if (!stock || pending_base != base || store_base != target || !claimable(target)) return false;
    if (!pair_matches(base) || !enable_isp(CONFIG_FLAGS)) return false;
    // CONFIG0 selects LDROM. Restore it first even on a reported erase error.
    bool erased = command(ERASE, CONFIG0_ADDR, 0);
    if (!restore_config(CONFIG0_ADDR, CONFIG0_DUCKY)) return false;
    if (!erased && !matches(CONFIG1_ADDR, UINT32_MAX)) return false;
    if (!restore_config(CONFIG1_ADDR, target)) return false;
    return enable_isp(FMC_ISPCTL_ISPEN_Msk) && pair_matches(target);
}

static bool partition(bool commit) {
    bool ok = false;
    ATOMIC_BLOCK_RESTORESTATE {
        if (!unlock_registers()) return false;
        uint32_t clocks = CLK->AHBCLK;
        CLK->AHBCLK     = clocks | CLK_AHBCLK_ISPCKEN_Msk;
        if ((CLK->AHBCLK & CLK_AHBCLK_ISPCKEN_Msk) && !(FMC->ISPCTL & 0x3fu) && !(FMC->ISPTRG & 1u)) {
            ok          = check_partition(commit);
            FMC->ISPCTL = FMC_ISPCTL_ISPFF_Msk;
        }
        CLK->AHBCLK = clocks;
        if (ok && commit) {
            SYS->IPRST0 = SYS_IPRST0_CHIPRST_Msk; // Reload CONFIG and DFBA.
            __DSB();
            for (;;) {
            }
        }
        SYS->REGLCTL = 0;
    }
    return ok;
}

static bool recognized(void) {
    return store_base && flash_size() == store_base + DUCKY_RESERVED;
}
#else
// DFBA is latched at reset. Read it with the FMC clock active, once.
static bool recognized(void) {
    static bool known;
    if (known) return true;
    if (SYS->PDID != 0x01205212u) return false;
    ATOMIC_BLOCK_RESTORESTATE {
        if (unlock_registers()) {
            uint32_t clocks = CLK->AHBCLK;
            CLK->AHBCLK     = clocks | CLK_AHBCLK_ISPCKEN_Msk;
            uint32_t base   = FMC->DFBA;
            known           = base == 0x30800u || base == 0x32800u || base == 0x33200u;
            CLK->AHBCLK     = clocks;
            SYS->REGLCTL    = 0;
        }
    }
    return known;
}

#endif

static bool script_page(uint32_t addr) {
#ifdef SUPERLUMI_ENABLE
    uint32_t page = (addr - store_base) / DUCKY_PAGE;
    return page == DUCKY_META_A || page == DUCKY_DATA_A || page == DUCKY_META_B || page == DUCKY_DATA_B;
#else
    return false;
#endif
}

// Only the deliberate loader path may write the first word of the last page.
static bool transaction(uint32_t cmd, uint32_t addr, uint32_t word, bool loader) {
    if ((cmd != ERASE && cmd != PROGRAM) || !recognized() || (addr & 3u)) return false;
    if (cmd == ERASE && (addr % DUCKY_PAGE)) return false;
    if (loader) {
        if (addr != MARKER || (cmd == PROGRAM && word != ONE3_LDROM_REQUEST)) return false;
#ifdef ONE3_DATA_FLASH
    } else if (pending_base) {
        return false;
    } else if (addr == OWNER) {
        if (owned || (cmd == PROGRAM && word != ONE3_STORE_ID)) return false;
    } else if (addr == OWNER + 4 || addr == OWNER + 8) {
        if (!owned || failed || cmd != PROGRAM || word != (addr == OWNER + 4 ? STORE_READY : SCRIPT_DONE)) return false;
#else
    } else if (addr == store_base) {
        if (cmd != PROGRAM || word != ONE3_STORE_ID || WORD(addr) != UINT32_MAX) return false;
#endif
    } else if (!owned || failed || !((addr >= EEPROM_START && addr < EEPROM_END) || script_page(addr))) {
        return false;
    }
    if (cmd == PROGRAM && WORD(addr) == word) return true;
    if (cmd == PROGRAM && WORD(addr) != UINT32_MAX) return false;

    bool ok = false;
    ATOMIC_BLOCK_RESTORESTATE {
        if (!unlock_registers()) return false;
        uint32_t clocks = CLK->AHBCLK;
        CLK->AHBCLK     = clocks | CLK_AHBCLK_ISPCKEN_Msk;
        if ((SYS->REGLCTL & 1) && (CLK->AHBCLK & CLK_AHBCLK_ISPCKEN_Msk) && !(FMC->ISPCTL & 0x3fu) && !(FMC->ISPTRG & 1u)) {
            ok          = enable_isp(WRITE_FLAGS) && command(cmd, addr, word);
            FMC->ISPCTL = FMC_ISPCTL_ISPFF_Msk;
        }
        CLK->AHBCLK  = clocks;
        SYS->REGLCTL = 0;
    }
    return ok && (cmd == ERASE ? blank(addr, addr + DUCKY_PAGE) : WORD(addr) == word);
}

bool ducky_partition_failed(void) {
    return failed || !owned;
}

#ifdef ONE3_DATA_FLASH
static bool legacy_store(void) {
    // Short-circuit before accessing the old SG-only APROM range.
    return store_base == DUCKY_SG_SIZE - DUCKY_RESERVED && WORD(DUCKY_OLD_AREA) == DUCKY_LEGACY_ID && blank(DUCKY_OLD_AREA + 4, DUCKY_OLD_AREA + DUCKY_PAGE);
}

bool ducky_script_import_pending(void) {
    return owned && WORD(OWNER + 8) == UINT32_MAX && legacy_store();
}

bool ducky_script_import_done(void) {
    return transaction(PROGRAM, OWNER + 8, SCRIPT_DONE, false);
}

// The old CSF1 source is never modified. Copy the entire log (including
// the consolidated checksum) before committing, so a reset can retry.
static bool prepare_store(void) {
    if (!claimable(store_base)) return false;
    if (WORD(OWNER) != ONE3_STORE_ID) {
        if (!blank(OWNER, OWNER + DUCKY_PAGE) && !transaction(ERASE, OWNER, 0, false)) return false;
        if (!transaction(PROGRAM, OWNER, ONE3_STORE_ID, false)) return false;
    }
    if (WORD(OWNER + 4) == STORE_READY) return true;
    owned = true;
    if (!backing_store_erase()) return false;
    if (legacy_store()) {
        for (uint32_t off = 0; off < WEAR_LEVELING_BACKING_SIZE; off += 4) {
            uint32_t word = WORD(DUCKY_OLD_AREA + DUCKY_PAGE + off);
            if (word != UINT32_MAX && !transaction(PROGRAM, EEPROM_START + off, word, false)) return false;
        }
    } else if (!ducky_script_import_done()) {
        return false;
    }
    return transaction(PROGRAM, OWNER + 4, STORE_READY, false);
}
#endif

bool backing_store_init(void) {
#ifdef ONE3_DATA_FLASH
    if (!partition(false) || pending_base) return false;
    owned = prepare_store();
#else
    if (!recognized()) return false;
#    ifdef ONE3_CLEAR_STALE_REQUEST
    // Some full-size loaders return to APROM without consuming our request.
    if (WORD(MARKER) == ONE3_LDROM_REQUEST && blank(MARKER + 4, MARKER + DUCKY_PAGE)) {
        if (!transaction(ERASE, MARKER, 0, true)) return false;
    }
#    endif
    if (WORD(store_base) == UINT32_MAX && blank(store_base, EEPROM_END)) {
        if (!transaction(PROGRAM, store_base, ONE3_STORE_ID, false)) return false;
    }
    owned = WORD(store_base) == ONE3_STORE_ID && blank(store_base + 4, EEPROM_START);
#endif
    return owned;
}

bool backing_store_unlock(void) {
    if (!owned || failed) return false;
    // Leave IRQs enabled until any in-flight PDMA burst completes.
    for (unsigned i = 0; i < 48000; ++i)
        if (ducky_rgb_pause_storage(false)) return true;
    return false;
}

bool backing_store_lock(void) {
    ducky_rgb_resume_storage();
    return true;
}

bool backing_store_read(uint32_t offset, backing_store_int_t *value) {
    if (!owned || (offset & 3) || offset >= WEAR_LEVELING_BACKING_SIZE) return false;
    *value = ~WORD(EEPROM_START + offset);
    return true;
}

bool backing_store_write(uint32_t offset, backing_store_int_t value) {
    if ((offset & 3) || offset >= WEAR_LEVELING_BACKING_SIZE) return false;
    if (!transaction(PROGRAM, EEPROM_START + offset, ~value, false)) failed = true;
    return !failed;
}

bool backing_store_erase(void) {
    if (!owned || failed) return false;
    for (uint32_t a = EEPROM_START; a < EEPROM_END; a += DUCKY_PAGE) {
        if (blank(a, a + DUCKY_PAGE)) continue;
        if (!transaction(ERASE, a, 0, false)) {
            failed = true;
            return false;
        }
    }
    return true;
}

#ifdef SUPERLUMI_ENABLE
uint32_t ducky_script_base(void) {
    return owned && !failed ? store_base : 0;
}
bool ducky_script_flash_word(uint32_t addr, uint32_t word) {
    return script_page(addr) && transaction(PROGRAM, addr, word, false);
}
bool ducky_script_flash_erase(uint32_t addr) {
    return script_page(addr) && transaction(ERASE, addr, 0, false);
}
#endif

static bool started;
void        keyboard_post_init_kb(void) {
#ifdef ONE3_DATA_FLASH
    // Allow Esc Bootmagic to run before any CONFIG erase. A successful
    // migration resets the chip. On failure keep the RAM-only session.
    if (pending_base && !failed && !partition(true)) failed = true;
#endif
    started = true;
#ifdef NKRO_ENABLE
    // Magic keys (including Win lock) reload the whole keymap config.
    // Keep that copy in sync so a held key stays on the same USB interface.
    bool nkro = NKRO_DEFAULT_ON;
    if (keymap_config.nkro != nkro) {
        keymap_config.nkro = nkro;
        eeconfig_update_keymap(&keymap_config);
    }
#endif
    keyboard_post_init_user();
}

void bootmagic_reset_eeprom(void) {}

static bool marker_ready(void) {
    if (!recognized() || !blank(MARKER + 16, MARKER + DUCKY_PAGE)) return false;
    uint32_t header = WORD(MARKER);
#ifndef ONE3_CLEAR_STALE_REQUEST
    if (header == 0x4c697553u) return true; // SuiL on cold plug
    // RuiL after ISP only on a running keyboard with a complete record.
    if (!started || header != 0x4c697552u || usb_device_state_get_configure_state() != USB_DEVICE_STATE_CONFIGURED) return false;
    for (unsigned off = 4; off < 16; off += 4)
        if (WORD(MARKER + off) == UINT32_MAX) return false;
    return true;
#else
    // The full-size stock application uses the dLuN request.
    return header == 0x4c697553u || header == ONE3_LDROM_REQUEST || blank(MARKER, MARKER + 16);
#endif
}

void bootloader_jump(void) {
    if (!marker_ready() || !transaction(ERASE, MARKER, 0, true) || !transaction(PROGRAM, MARKER, ONE3_LDROM_REQUEST, true)) {
        // Runtime QK_BOOT has already shut down the keyboard. If Bootmagic
        // returns, defer any pending CONFIG migration until a normal boot.
        if (started) NVIC_SystemReset();
#ifdef ONE3_DATA_FLASH
        if (pending_base) failed = true;
#endif
        return;
    }
    usbDisconnectBus(&USBD1);
    wait_ms(15);
    __disable_irq();
    if (!unlock_registers()) NVIC_SystemReset();
    CLK->AHBCLK |= CLK_AHBCLK_ISPCKEN_Msk;
    SYS->RSTSTS = SYS_RSTSTS_PORF_Msk | SYS_RSTSTS_PINRF_Msk;
    FMC->ISPCTL = FMC_ISPCTL_BS_Msk;
    NVIC_SystemReset();
}
