# /// script
# requires-python = ">=3.10"
# dependencies = ["unicorn==2.1.4", "pyelftools==0.33"]
# ///
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run the R87 Pro ELF's raw RX and TX callbacks with a simulated Linker module."""

import sys
from pathlib import Path
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_CODE
from unicorn.arm_const import (
    UC_ARM_REG_R0,
    UC_ARM_REG_R1,
    UC_ARM_REG_R2,
    UC_ARM_REG_R3,
    UC_ARM_REG_LR,
    UC_ARM_REG_SP,
    UC_ARM_REG_PC,
)

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "lib/python/qmk"))
from pqp.client import Client, ProtocolError
from pqp.rules import encode


class Linker:
    instruction_limit = 100_000

    target = "royal_kludge_r87pro_tri_mode_default"

    def __init__(self, elf_path=root / ".build" / f"{target}.elf"):
        self.machine = u = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        u.mem_map(0x08000000, 0x20000)
        u.mem_map(0x20000000, 0x10000)
        with elf_path.open("rb") as f:
            elf = ELFFile(f)
            for segment in elf.iter_segments():
                if segment["p_type"] == "PT_LOAD" and segment["p_filesz"]:
                    u.mem_write(segment["p_vaddr"], segment.data())
            self.symbols = {
                s.name: s["st_value"]
                for s in elf.get_section_by_name(".symtab").iter_symbols()
            }
        self.active = True
        self.now = 3000
        self.usb = False
        self.size = 32
        self.busy = False
        u.mem_write(self.symbols["rgb_matrix_config"], bytes([1]))
        for name in (
            "host_get_active_driver",
            "connection_get_host_driver",
            "md_send_raw",
            "timer_read32",
            "send_raw_hid",
            "rgb_matrix_set_color",
            "smsg_is_busy",
        ):
            address = self.symbols[name] & ~1
            u.hook_add(UC_HOOK_CODE, self.stub, name, address, address)

    def stub(self, u, address, size, name):
        if name in ("md_send_raw", "send_raw_hid"):
            assert self.usb == (name == "send_raw_hid")
            assert u.reg_read(UC_ARM_REG_R1) == self.size
            self.reply = bytes(u.mem_read(u.reg_read(UC_ARM_REG_R0), self.size))
        result = self.symbols["p2g4_driver"]
        if name == "smsg_is_busy":
            result = int(self.busy)
        elif name == "timer_read32":
            result = self.now
        elif name == "host_get_active_driver":
            if self.usb:
                result = self.symbols["chibios_driver"]
            if not self.active:
                result = 0
        u.reg_write(UC_ARM_REG_R0, result)
        u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))

    def call(self, symbol, *args):
        u = self.machine
        for reg, value in zip([UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2], args):
            u.reg_write(reg, value)
        u.reg_write(UC_ARM_REG_SP, 0x20007000)
        u.reg_write(UC_ARM_REG_LR, 0x801FFF1)
        u.emu_start(self.symbols[symbol] | 1, 0x801FFF0, count=self.instruction_limit)
        assert u.reg_read(UC_ARM_REG_PC) == 0x801FFF0
        return u.reg_read(UC_ARM_REG_R0)

    def idle(self, seconds):
        self.now += round(seconds * 1000)
        self.call("confirmation_indicators")
        self.call("confirmation_flushed")
        self.call("confirmation_task", 1)
        self.call("pqp_task")

    def sample(self, level):
        self.machine.mem_write(self.call("md_getp_bat"), bytes([level]))
        self.now += 1001
        self.call("battery_task")

    def chord(self):
        matrix = self.symbols["matrix"]
        self.machine.mem_write(matrix, (1 << 13).to_bytes(4, "little"))
        self.machine.mem_write(matrix + 20, (1 << 9).to_bytes(4, "little"))
        self.call("confirmation_task", 1)
        self.machine.mem_write(matrix, bytes(24))

    def exchange(self, packet, skip=None):
        self.reply = None
        self.machine.mem_write(0x20008000, packet)
        if self.usb:
            self.call(
                "raw_hid_receive_from",
                self.symbols["chibios_driver"],
                0x20008000,
                self.size,
            )
        else:
            self.call("md_receive_raw_cb", 0x20008000, 32)
        return self.reply


class PowerLinker(Linker):
    """Use the real selector policy and host dispatch with simulated radio I/O."""

    def __init__(self):
        super().__init__()
        self.colors = {}
        self.suspended = False
        self.selector = 3  # MODE_SWITCH_2G4
        self.actions = []
        for name in (
            "mode_switch_read",
            "connection_get_host",
            "connection_set_host_noeeprom",
            "host_task",
            "connection_unpair",
            "connection_host_is_suspended",
            "suspend_power_down_quantum",
            "low_power_enter_kb",
        ):
            address = self.symbols[name] & ~1
            self.machine.hook_add(UC_HOOK_CODE, self.stub, name, address, address)

    def stub(self, u, address, size, name):
        arg = u.reg_read(UC_ARM_REG_R0)
        if name == "rgb_matrix_set_color":
            self.colors[arg] = tuple(u.reg_read(reg) for reg in (UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3))
            result = 0
        elif name == "connection_get_host_driver" and arg == 3:
            result = self.symbols["bt_driver"]
        elif name == "connection_host_is_suspended":
            result = int(self.suspended)
        elif name in ("suspend_power_down_quantum", "low_power_enter_kb"):
            result = 0
        elif name == "mode_switch_read":
            result = self.selector
        elif name == "connection_get_host":
            result = 4
        elif name in ("connection_set_host_noeeprom", "host_task", "connection_unpair"):
            self.actions.append((name, None if name == "host_task" else arg))
            result = 0
        else:
            return super().stub(u, address, size, name)
        u.reg_write(UC_ARM_REG_R0, result)
        u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))


def check_sleep_timeout():
    client = Client(PowerLinker())
    power = next(s for s in client.describe()["subsystems"] if s["id"] == 5)
    sleep = next(s for s in power["settings"] if s["name"] == "sleep_ms")
    # Stop on the R87 Pro is due after five minutes, even at maximum Sleep.
    assert (sleep["min"], sleep["max"]) == (1000, 300000)
    for value in (1000, 300000):
        assert client.setting("set", 5, "sleep_ms", value) == value
    for value in (999, 300001, 600000):
        try:
            client.request("set", bytes([5, 1, 0]) + value.to_bytes(4, "little"))
        except ProtocolError as error:
            assert error.status == 2  # BAD_REQUEST
        else:
            raise AssertionError(f"Accepted out-of-range sleep timeout {value}")
        assert client.setting("get", 5, "sleep_ms") == 300000
    print("PASS advertised and enforced Sleep range respects Stop")


def check_transaction_sleep():
    def level(io):
        io.call("low_power_task")
        return io.call("low_power_get_level")

    for end in ("timeout", "suspend", "request", "cancel"):
        io = PowerLinker()
        client = Client(io)
        client.setting("set", 5, "sleep_ms", 1000)
        io.call("last_matrix_activity_trigger")
        if end == "cancel":
            # A standalone physical confirmation has no staged blob.
            assert client.request("watch", b"test")[0] == 4
        else:
            client.call("blob_begin", 4, 0, 10)
        io.idle(1.1)
        assert level(io) == 0
        if end == "timeout":
            io.idle(9)
        elif end == "suspend":
            io.suspended = True
        elif end == "request":
            io.call("low_power_request", 1)
        else:
            io.call("confirmation_lighting_off")
        assert level(io) == 1
        assert not io.call("confirmation_waiting") and client.read(0, 1) == b""
    print("PASS staging and confirmation defer idle Sleep, but allow host suspend and power requests")


def check_followup_sleep():
    sys.path.insert(0, str(root / "lib/python"))
    from qmk.superlumi.language import compile_source

    image = compile_source((root / "quantum/superlumi/examples/chomper.slumi").read_text()).to_bytes()
    for end in ("save", "expiry", "suspend", "request", "watch"):
        io = PowerLinker()
        io.instruction_limit = 3000000  # verify the whole script in one call
        client = Client(io)
        client.setting("set", 5, "sleep_ms", 1000)
        if end == "watch":
            client.confirm("watch", io.chord)
        else:
            client.upload(4, 0, image, io.chord)
        io.call("last_matrix_activity_trigger")
        io.idle(1.1)
        io.call("low_power_task")
        assert io.call("low_power_get_level") == 0, end
        if end == "save":
            io.idle(1)
            assert client.read(4, 0) == image
            io.call("low_power_task")
            assert io.call("low_power_get_level") == 0
            assert client.request("script_save", b"save")[0] == 4
            io.idle(1.1)
            io.call("low_power_task")
            assert io.call("low_power_get_level") == 0
            io.call("confirmation_lighting_off")
        elif end == "suspend":
            io.suspended = True
        elif end == "request":
            io.call("low_power_request", 1)
        else:
            # Even active host polling cannot extend the window indefinitely.
            for _ in range(12):
                io.idle(1)
                client.call("power")
        io.call("low_power_task")
        assert io.call("low_power_get_level") == 1, end
    print("PASS confirmed uploads allow readback and save, observation expires, suspend wins")


def check_power():
    io = PowerLinker()
    client = Client(io)
    # USB boot precedes any BATVOL packet. Test the actual battery cache
    # and both PQP paths, including a real full battery and a missed reply.
    io.usb = True
    io.call("battery_init")
    assert client.call("power")[2] == 255 and io.call("battery_get_percent") == 100
    io.usb = False
    client.call("subscribe", 4)
    for level in (255, 100, 64):
        if level != 255:
            io.sample(level)
        io.reply = None
        io.idle(0.1)
        assert io.reply and io.reply[4:6] == bytes([5, 1]) and io.reply[9] == level
        assert client.call("power")[2] == level
    client.call("subscribe", 0)
    io.sample(255)
    io.machine.mem_write(io.symbols["bt_profile"], b"\x02")
    io.machine.mem_write(io.symbols["last_wake"], b"\x01")
    for cable, full, charge in ((0, 0, 0), (1, 0, 1), (1, 1, 2)):
        io.machine.mem_write(io.symbols["cable_connected"], bytes([cable]))
        io.machine.mem_write(io.symbols["battery_full"], bytes([full]))
        assert client.call("power") == (4, 2, 64, 0, charge, 1)

    for host in (2, 3):
        try:
            client.request("select_host", bytes([host, 0, 0]) + b"test")
        except ProtocolError as error:
            assert error.status == 6  # LOCKED by the physical selector
        else:
            raise AssertionError("Selector override accepted")

    # Recheck the switch at consent even if it allowed the original request.
    def switch_before_chord():
        io.selector = 1
        io.chord()

    try:
        client.confirm("select_host", switch_before_chord, bytes([4, 0, 1]))
    except ProtocolError as error:
        assert error.status == 6
    else:
        raise AssertionError("Selector change during confirmation ignored")
    io.idle(2.1)
    assert not io.actions

    # A session ending between the chord and first status poll cancels
    # the deferred action. A new subscription must not revive the token.
    def disconnect_after_chord():
        io.chord()
        io.call("confirmation_cancel_upload")
        client.call("subscribe", 1)

    io.selector = 3
    try:
        client.confirm("select_host", disconnect_after_chord, bytes([4, 0, 1]))
    except ProtocolError as error:
        assert error.status == 5
    else:
        raise AssertionError("Cancelled host change reported success")
    io.idle(2.1)
    assert not io.actions

    # Confirmed handoffs no longer depend on the blink. Switch RGB off
    # before the status request and keep it off through the grace period.
    def confirm_then_dark():
        io.chord()
        io.call("rgb_matrix_disable_noeeprom")

    # A switch movement during the reply grace period must veto pairing.
    for move in (True, False):
        io.selector = 3
        client.confirm(
            "select_host", io.chord if move else confirm_then_dark, bytes([4, 0, 1])
        )
        io.idle(0.1)
        assert not io.actions
        if move:
            io.selector = 1  # MODE_SWITCH_USB
        io.idle(0.2)
        if move:
            assert not io.actions
            io.idle(2.1)
    assert io.actions == [
        ("connection_set_host_noeeprom", 4),
        ("host_task", None),
        ("connection_unpair", 4),
    ]
    print("PASS R87 Pro power fields, physical selector veto and deferred pairing")


class TapLinker(Linker):
    def __init__(self):
        super().__init__()
        self.sent = []
        for name in ("register_code16", "unregister_code16", "send_keyboard_report", "chThdSleep"):
            address = self.symbols[name] & ~1
            self.machine.hook_add(UC_HOOK_CODE, self.stub, name, address, address)

    def stub(self, u, address, size, name):
        if name in ("register_code16", "unregister_code16"):
            self.sent.append((name, u.reg_read(UC_ARM_REG_R0)))
        elif name not in ("send_keyboard_report", "chThdSleep"):
            return super().stub(u, address, size, name)
        u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))

    def idle(self, seconds):
        super().idle(seconds)
        self.call("tap_dance_task")

    def tap(self):
        for pressed in (1, 0):
            # keyrecord_t.event.pressed on the ARM build
            self.machine.mem_write(0x20008100, bytes(5) + bytes([pressed]) + bytes(10))
            self.call("process_tap_dance", 0x5700, 0x20008100)  # TD(0)


def check_rule_outputs():
    io = Linker()
    client = Client(io)
    # Modified basic keys work in both registration paths. A combo can
    # additionally invoke MC_4 through the full action pipeline.
    rules = encode(dict(tap_dances=[[0x0204, 5, 0]], combos=[[4, 5, 0x7704]], overrides=[[8, 1, 0x0107]]))
    client.upload(8, 0, rules, io.chord)
    assert client.read(8, 0) == rules
    assert client.directory[8][2] == 1  # Extra keys, no mouse keys on this build.
    # CM_OFF and KO_OFF are independent of the installed rule set.
    for combos, overrides in ((False, True), (True, False), (False, False), (True, True)):
        io.idle(2.1)
        io.call("combo_enable" if combos else "combo_disable")
        io.call("key_override_on" if overrides else "key_override_off")
        client.upload(8, 0, rules, io.chord)
        assert io.call("is_combo_enabled") == combos
        assert io.call("key_override_is_enabled") == overrides
    # Bypass the host encoder to exercise validation on the actual device.
    # MC_4 cannot be a tap or replacement. MO(1), Shift and shifted A
    # cannot be re-registered as ordinary triggers on modifier release.
    for offset, code in (
        (1, 0x7704), (3, 0x7704), (55, 0x7704), (51, 0x5221), (51, 0xE1), (51, 0x0204),
        (1, 1), (3, 0x1FFF), (55, 0x0200), (55, 0xC3), (55, 0xD1), (51, 0xD1), (30, 0xD1),
    ):
        io.idle(10.1)
        bad = bytearray(rules)
        bad[offset : offset + 2] = code.to_bytes(2, "little")
        try:
            client.upload(8, 0, bad, io.chord)
        except ProtocolError as error:
            assert error.status == 2  # BAD_REQUEST
        else:
            raise AssertionError(f"Accepted {code:#x} at rule offset {offset}")
        assert client.read(8, 0) == rules
    print("PASS rules reject unsupported triggers and outputs and allow macro combos")


def action_trace(io):
    reports = []

    def sent(cpu, address, size, name):
        if name == "host_keyboard_nkro_send":
            # Normalize the combined 8-byte boot prefix and NKRO bitmap
            # to the same report ID, modifiers and bitmap as the split report.
            raw = bytes(cpu.mem_read(cpu.reg_read(UC_ARM_REG_R0), 14))
            reports.append(bytes(1) + raw[:1] + raw[8:])
        elif name == "host_nkro_send":
            reports.append(bytes(cpu.mem_read(cpu.reg_read(UC_ARM_REG_R0), 8)))
        cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))

    sender = "host_keyboard_nkro_send" if "host_keyboard_nkro_send" in io.symbols else "host_nkro_send"
    for name in (sender, "chThdSleep"):
        address = io.symbols[name] & ~1
        io.machine.hook_add(UC_HOOK_CODE, sent, name, address, address)

    def key(position, pressed):
        # ARM keyevent_t packs column, row, time, type and pressed.
        io.now += 20
        io.call("action_exec", (io.now << 16) | position, 1 | (pressed << 8))

    return key, reports


def check_override_release():
    io = reset_linker()
    io.call("eeconfig_read_keymap", io.symbols["keymap_config"])
    rules = encode(dict(tap_dances=[], combos=[], overrides=[[4, 1, 7]]))  # Ctrl+A -> D
    client = Client(io)
    mapping = bytearray(client.read(2, 0))
    offset = 2 * (3 * 17 + 2)
    mapping[offset : offset + 2] = (0x7C5F).to_bytes(2, "little")  # S -> KO_OFF
    client.upload(2, 0, mapping, io.chord)
    io.idle(2.1)
    client.upload(8, 0, rules, io.chord)
    io.idle(2.1)
    key, reports = action_trace(io)
    ctrl, a = 0x0500, 0x0301
    for first, last in ((ctrl, a), (a, ctrl)):
        key(ctrl, True)
        key(a, True)
        assert reports[-1][2] == 1 << 7  # D
        key(first, False)
        io.idle(1)
        io.call("key_override_task")
        assert reports[-1][2] == (1 << 4 if last == a else 0)
        key(last, False)
        io.idle(1)
        io.call("key_override_task")
        assert not any(reports[-1][1:])  # No modifiers or held keys.

    # Ctrl release scheduled A. Disabling while A is down must cancel
    # that replay even though the override is no longer active.
    off = 0x0302
    key(ctrl, True)
    key(a, True)
    key(ctrl, False)
    key(off, True)
    key(off, False)
    key(a, False)
    io.idle(1)
    io.call("key_override_task")
    assert not io.call("key_override_is_enabled") and not any(reports[-1][1:])

    # The release while disabled must not leave a trigger behind when
    # re-enabling after a rule upload. Ctrl alone must never produce D.
    client.upload(8, 0, rules, io.chord)
    io.call("key_override_on")
    key(ctrl, True)
    io.idle(1)
    io.call("key_override_task")
    assert reports[-1][1] == 1 and not any(reports[-1][2:])
    key(ctrl, False)
    print("PASS override releases in both orders and clears deferred triggers on disable")


def check_term_shortcuts():
    io = reset_linker()
    client = Client(io)
    mapping = bytearray(client.read(2, 0))
    offset = 2 * (3 * 17 + 3)
    mapping[offset : offset + 4] = bytes.fromhex("727c717c")  # D: DT_DOWN, F: DT_UP
    client.upload(2, 0, mapping, io.chord)
    key, _ = action_trace(io)
    term = next(s for s in client.describe()["subsystems"] if s["id"] == 7)["settings"][0]
    assert (term["min"], term["max"]) == (1, 1000)
    for start, position, expected in ((4, 0x303, 1), (997, 0x304, 1000)):
        io.idle(2.1)
        client.setting("set", 7, "tapping_term", start, io.chord)
        for _ in range(2):
            key(position, True)
            key(position, False)
            actual = client.setting("get", 7, "tapping_term")
            assert actual == expected, (start, position, actual)
    print("PASS tapping term shortcuts saturate at the advertised PQP limits")


def check_pending_dance():
    def rules(key):
        return encode(dict(tap_dances=[[key, 5, 0]] if key else [], combos=[], overrides=[]))

    for replacement in (6, None):
        io = TapLinker()
        client = Client(io)
        client.upload(8, 0, rules(4), io.chord)
        io.idle(2.1)
        client.setting("set", 7, "tapping_term", 1000, io.chord)
        io.idle(2.1)
        io.tap()
        try:
            client.upload(8, 0, rules(replacement), io.chord)
        except ProtocolError as error:
            assert error.status == 3  # BUSY
        else:
            raise AssertionError("Replaced a pending tap dance")
        assert client.read(8, 0) == rules(4) and not client.read(0, 1)
        io.idle(2.1)
        client.upload(8, 0, rules(replacement), io.chord)
        if not replacement:
            io.idle(2.1)
            client.upload(8, 0, rules(6), io.chord)
        io.idle(2.1)
        assert io.sent == [("register_code16", 4), ("unregister_code16", 4)]
    print("PASS pending tap dance survives replacement and removal attempts")


def check_watch_display():
    def rejected(status, function, *args):
        try:
            function(*args)
        except ProtocolError as error:
            assert error.status == status, error
        else:
            raise AssertionError(f"Expected status {status} for {args}")

    token = b"test"
    for end in ("display", "timeout", "stop", "dark", "disconnect"):
        io = Linker()
        client = Client(io)
        assert client.request("watch", token)[0] == 4
        for _ in range(6):
            io.idle(0.1)
        # Last blink was dark. A late blink flush cannot start observation.
        assert client.request("confirm_status", token) == (4, b"\x01")
        io.call("confirmation_indicators")
        io.chord()
        io.call("confirmation_flushed")
        rejected(6, client.call, "matrix")
        assert client.request("confirm_status", token) == (4, b"\x00")
        rejected(6, client.call, "bounce", 0)
        rejected(6, client.call, "led_read", 0, 1)
        rejected(3, client.setting, "set", 3, "effect", 1)
        io.call("confirmation_indicators")
        rejected(6, client.call, "matrix")  # Drawn but not flushed.
        if end == "timeout":
            io.now += 2000
        elif end == "stop":
            client.call("stop")
        elif end == "dark":
            io.call("confirmation_lighting_off")
        elif end == "disconnect":
            io.call("confirmation_cancel_upload")
        else:
            io.now += 300
        io.call("confirmation_flushed")
        if end == "display":
            assert client.request("confirm_status", token) == (0, b"")
            assert client.setting("set", 3, "effect", 1) == 1
            io.now += 9999
            assert client.call("matrix") == bytes(24)
            io.now += 1
        else:
            rejected(5, client.request, "confirm_status", token)
        rejected(6, client.call, "matrix")
    print("PASS observation starts at the steady indicator flush and ignores late frames")


def reset_linker():
    io = PowerLinker()
    io.instruction_limit = 20_000_000  # Full EEPROM initialization and map rebuild
    io.machine.mem_map(0x40000000, 0x100000)

    def peripheral(cpu, address, size, name):
        cpu.reg_write(UC_ARM_REG_R0, io.now & 0xFFFF if name == "timer_read" else 1)
        cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))

    for name in (
        "backing_store_write",
        "backing_store_write_bulk",
        "backing_store_erase",
        "backing_store_unlock",
        "backing_store_lock",
        "rgblight_set",
        "timer_read",
    ):
        address = io.symbols[name] & ~1
        io.machine.hook_add(UC_HOOK_CODE, peripheral, name, address, address)

    io.call("eeconfig_init")
    io.call("pqp_init")
    io.call("rgb_record_init")
    return io


def check_battery_overlay():
    io = reset_linker()
    io.usb = True
    io.call("battery_init")
    client = Client(io)

    def number_row():
        io.colors.clear()
        io.call("rgb_matrix_indicators_advanced_kb", 0, 121)
        return [io.colors.get(i, (0, 0, 0)) for i in range(52, 62)]

    client.setting("set", 128, "show_battery", 1)
    assert client.call("power")[2] == 255
    assert number_row() == [(48, 24, 0)] * 10
    io.usb = False
    green, red, off = (0, 150, 0), (150, 0, 0), (0, 0, 0)
    for level, count, color in ((100, 10, green), (30, 3, green), (29, 2, red), (0, 1, red), (64, 6, green)):
        io.sample(level)
        assert number_row() == [color] * count + [off] * (10 - count)
    io.sample(255)  # A missed reply keeps the last good sample.
    assert number_row() == [green] * 6 + [off] * 4

    # The PQP overlay yields to the editor and returns after saving.
    io.call("rgb_record_show", 0)
    io.call("rgb_record_toggle_edit")
    io.call("rgb_record_cycle_key", 3, 1)  # A
    io.call("rgb_record_render", 0, 88)
    edited = io.colors[22]
    assert any(edited)
    io.call("rgb_matrix_indicators_advanced_kb", 0, 121)
    assert io.colors[22] == edited
    io.call("rgb_record_toggle_edit")
    assert number_row() == [green] * 6 + [off] * 4
    print("PASS battery overlay distinguishes unknown charge and yields to slot editing")


def check_slot_keycodes():
    io = reset_linker()
    client = Client(io)
    mapping = bytearray(client.read(2, 0))
    bindings = [17 * 6 + 17 + n for n in (1, 2, 3)] + [17 * 6 + 14]
    assert [int.from_bytes(mapping[i * 2:i * 2 + 2], "little") for i in bindings] == list(range(0x784F, 0x7853))
    key, reports = action_trace(io)

    def chord(pos):
        key(0x0509, True)
        key(pos, True)
        key(pos, False)
        key(0x0509, False)

    colors = io.symbols["slot_colors"]
    # New keycodes, then a saved map using the original REC_SL1..REC_TOG.
    for slot in (2, 3):
        chord(0x0100 + slot)
        before = io.machine.mem_read(colors, 204)
        assert any(before)
        chord(0x0204)  # Fn+R is inert outside the editor.
        chord(0x000E)
        assert io.machine.mem_read(colors, 204) == before
        assert io.call("rgb_record_is_editing")
        key(0x0301, True)
        key(0x0301, False)
        before[104:106] = (0x55FF if slot == 2 else 0x2BFF).to_bytes(2, "little")
        chord(0x000E)
        io.call("rgb_record_init")
        assert io.machine.mem_read(colors, 204) == before
        chord(0x000E)
        chord(0x0204)
        assert io.call("rgb_record_is_editing") and not any(io.machine.mem_read(colors, 204))
        for _ in range(slot - 1):
            key(0x0301, True)
            key(0x0301, False)
        chord(0x000E)
        assert not io.call("rgb_record_is_editing")
        saved = io.machine.mem_read(colors, 204)
        assert int.from_bytes(saved[104:106], "little") == (0x00FF if slot == 2 else 0x55FF)
        io.call("linker_bt_profile_changed_kb", 2)
        io.call("rgb_record_init")
        assert io.machine.mem_read(colors, 204) == saved
        chord(0x0101)
        assert io.machine.mem_read(colors, 204) != saved
        chord(0x0100 + slot)
        assert io.machine.mem_read(colors, 204) == saved
        if slot == 2:
            for i, index in enumerate(bindings):
                mapping[index * 2:index * 2 + 2] = (0x7E03 + i).to_bytes(2, "little")
            client.upload(2, 0, mapping, io.chord)
            io.idle(2.1)
    assert not any(any(report[1:]) for report in reports)
    print("PASS generic and legacy slot bindings, independent Bluetooth and colour persistence")


def check_edit_actions():
    io = reset_linker()
    io.call("eeconfig_read_keymap", io.symbols["keymap_config"])
    client = Client(io)
    mapping = bytearray(client.read(2, 0))
    offset = 2 * (3 * 17 + 3)
    mapping[offset : offset + 2] = (0x5700).to_bytes(2, "little")  # D -> TD(0)
    client.upload(2, 0, mapping, io.chord)
    io.idle(2.1)
    rules = encode(dict(tap_dances=[[7, 8, 0]], combos=[[4, 22, 6]], overrides=[]))  # A+S -> C
    client.upload(8, 0, rules, io.chord)
    io.idle(2.1)
    io.call("rgb_record_show", 0)
    key, reports = action_trace(io)
    a, s, d, fn, print_screen = 0x0301, 0x0302, 0x0303, 0x0509, 0x000E

    def toggle():
        key(fn, True)
        key(print_screen, True)
        key(print_screen, False)
        key(fn, False)

    # A tap dance held across entry must see its release while editing.
    key(d, True)
    io.idle(0.4)
    io.call("tap_dance_task")
    assert reports[-1][2] == 1 << 7
    toggle()
    assert io.call("rgb_record_is_editing")
    key(d, False)
    assert not io.call("tap_dance_get_state", 0) and not any(reports[-1][1:])

    # Paint A and S, not the synthetic combo position (Esc). Hold the
    # last key across exit so its release also goes to the editor.
    count = len(reports)
    key(a, True)
    key(s, True)
    key(a, False)
    colors = io.symbols["slot_colors"]
    assert io.machine.mem_read(colors, 2) == bytes([0xFF, 0x55])  # Esc stays green.
    for col in (1, 2):
        assert io.machine.mem_read(colors + 2 * (3 * 17 + col), 2) == bytes([0xFF, 0xAA])
    toggle()
    key(s, False)
    assert not io.call("rgb_record_is_editing") and io.call("is_combo_enabled")
    assert len(reports) == count
    client.upload(8, 0, rules, io.chord)
    print("PASS per-key editing takes physical presses and only their matching releases")


def check_hidden_edit():
    for field, value in (("effect", 0), ("brightness", 0), ("colour", [42, 255, 0]), ("effect", 1)):
        io = reset_linker()
        io.call("smsg_init")
        io.call("rgb_record_show", 0)
        io.call("rgb_record_toggle_edit")
        assert io.call("rgb_record_is_editing")
        io.call("rgb_record_cycle_key", 3, 1)
        colors = io.symbols["slot_colors"]
        edited = io.machine.mem_read(colors, 6 * 17 * 2)
        assert any(edited)

        client = Client(io)
        assert client.setting("set", 3, field, value) == value
        io.call("rgb_record_task")
        assert not io.call("rgb_record_is_editing"), field
        io.call("rgb_record_toggle_edit")
        assert not io.call("rgb_record_is_editing"), field

        # A must reach ordinary key processing without changing the slot.
        io.machine.mem_write(0x20008100, bytes([1, 3, 0, 0, 1, 1]) + bytes(16))
        assert io.call("rgb_record_pre_process", 4, 0x20008100)
        assert io.call("process_record_kb", 4, 0x20008100)
        assert io.machine.mem_read(colors, len(edited)) == edited
        io.call("rgb_record_init")
        assert io.machine.mem_read(colors, len(edited)) == edited
    print("PASS hiding the per-key slot ends editing and restores typing")


def check_reset():
    io = reset_linker()
    client = Client(io)
    colors = io.symbols["slot_colors"]
    defaults = io.machine.mem_read(colors, 6 * 17 * 2)
    assert any(defaults)
    io.machine.mem_write(io.symbols["layer_state"], bytes([1 << 4]))
    io.machine.mem_write(io.symbols["keymap_config"], bytes([1 << 4, 0]))  # no_gui
    io.call("eeconfig_update_keymap", io.symbols["keymap_config"])
    io.call("connection_set_profile", 3, 2)
    io.call("rgb_record_show", 0)
    io.call("rgb_record_toggle_edit")
    io.call("rgb_record_cycle_key", 3, 1)
    edited = io.machine.mem_read(colors, len(defaults))
    assert edited != defaults
    # A map-only reset must leave the live configuration alone.
    client.confirm("reset_map", io.chord)
    io.idle(2.1)
    assert io.call("layer_switch_get_layer", 0) == 4
    assert io.call("keycode_config", 0xE3) == 0  # KC_LGUI
    assert client.call("power")[1] == 2
    assert io.call("rgb_record_is_editing") and io.machine.mem_read(colors, len(defaults)) == edited

    # End the edit with the Caps LED lit while the host has Caps off.
    # GPIOA BSRR records the last set/reset command for PA9.
    caps = 0x40000018
    assert io.call("host_keyboard_leds") == 0
    io.now = (io.now // 500 + 1) * 500 + 250
    io.call("smsg_init")
    io.call("housekeeping_task_kb")
    assert int.from_bytes(io.machine.mem_read(caps, 4), "little") == 1 << 9
    client.confirm("reset", io.chord)
    assert int.from_bytes(io.machine.mem_read(caps, 4), "little") == 1 << (9 + 16)
    assert io.call("layer_switch_get_layer", 0) == 0
    assert io.call("keycode_config", 0xE3) == 0xE3
    assert client.call("power")[1] == 0
    assert not io.call("rgb_record_is_editing")
    assert io.machine.mem_read(colors, len(defaults)) == defaults
    io.call("rgb_record_stop_edit")  # housekeeping must not save the old edit
    io.call("rgb_record_init")
    assert io.machine.mem_read(colors, len(defaults)) == defaults
    print("PASS confirmed reset restores live layers, GUI, Bluetooth profile and recorded colours")


def check_side_reset():
    io = reset_linker()
    io.call("rgblight_init")
    client = Client(io)
    status = io.symbols["rgblight_status"]
    default = client.setting("get", 3, "side_effect")
    base, running = io.machine.mem_read(status, 2)
    assert base and running
    for mode in (0, 1, 2):  # off, static, breathing
        assert client.setting("set", 3, "side_effect", mode) == mode
        client.confirm("reset", io.chord)
        assert client.setting("get", 3, "side_effect") == default
        assert tuple(io.machine.mem_read(status, 2)) == (base, running), mode
        io.idle(2.1)
    print("PASS reset restores the side animation base and timer")


def check_disabled_side_revert():
    io = reset_linker()
    io.call("rgblight_init")
    client = Client(io)
    for mode in (2, 0):  # Save breathing, then switch it off.
        client.setting("set", 3, "side_effect", mode)
        client.setting("save", 3, "side_effect", mode)
    client.setting("set", 3, "side_effect", 4)
    assert client.setting("revert", 3, "side_effect") == 0
    assert client.setting("get", 3, "side_effect") == 0
    io.call("rgblight_toggle")
    assert client.setting("get", 3, "side_effect") == 2
    assert client.setting("revert", 3, "side_effect") == 2
    print("PASS toggling a reverted side light restores the saved effect")


def check_missing_side_effect():
    io = reset_linker()
    # Boot with a side mode from a build with more effects.
    record = bytes([63 << 2 | 1, 0, 255, 60, 10, 0, 0, 0])
    scratch = 0x20008100
    io.machine.mem_write(scratch, record)
    io.call("eeconfig_update_rgblight", scratch)
    io.call("rgblight_init")
    client = Client(io)
    fallback = client.setting("get", 3, "side_effect")
    assert 4 < fallback < 63
    assert client.setting("set", 3, "side_effect", 4) == 4
    assert client.setting("revert", 3, "side_effect") == fallback
    assert client.setting("get", 3, "side_effect") == fallback
    io.call("eeconfig_read_rgblight", scratch)
    assert io.machine.mem_read(scratch, len(record)) == record
    try:
        client.setting("set", 3, "side_effect", 63)
    except ProtocolError as error:
        assert error.status == 2  # BAD_REQUEST
    else:
        raise AssertionError("Unavailable side effect accepted as a preview")
    print("PASS side effect REVERT matches boot without rewriting EEPROM")


def check_bounce_wrap():
    for first in (65535, 65536, 65537):
        io = reset_linker()
        io.now = 64000
        client = Client(io)
        client.confirm("watch", io.chord)
        for offset, state in ((0, 1), (2, 0)):
            io.now = first + offset
            io.machine.mem_write(io.symbols["raw_matrix"], bytes([state]))
            io.call("pqp_sample_edges")
        assert client.call("bounce", 0)[0] == 1, first
    print("PASS bounce counts across the 16-bit timer wrap")


def check_effect_scratch():
    io = Linker()
    client = Client(io)
    doc = client.describe()
    frame_bytes = doc["matrix"]["rows"] * doc["matrix"]["cols"]
    lighting = next(s for s in doc["subsystems"] if s["id"] == 3)
    effects = next(s for s in lighting["settings"] if s["name"] == "effect")
    modes = {label: mode for mode, label in effects["choices"]}
    scratch = io.symbols["g_rgb_matrix_scratch"]
    u = io.machine

    # Exercise the real render loop, without the LED hardware.
    for name in (
        "rgb_matrix_set_color_all",
        "rgb_matrix_update_pwm_buffers",
        "rgb_matrix_indicators",
        "rgb_matrix_indicators_advanced",
    ):
        address = io.symbols[name] & ~1
        u.hook_add(UC_HOOK_CODE, io.stub, name, address, address)

    def select(label):
        client.setting("set", 3, "effect", modes[label])
        io.call("rgb_matrix_task")  # STARTING

    def render():
        io.call("rgb_matrix_task")

    def snapshot():
        return bytes(u.mem_read(scratch, frame_bytes))

    u.mem_write(io.symbols["rgb_matrix_config"], bytes([5, 85, 255, 128, 128, 255, 0, 0]))
    select("Pixel Flow")
    for _ in range(32):
        render()
        if u.mem_read(io.symbols["rgb_last_effect"], 1)[0] == modes["Pixel Flow"]:
            break
    else:
        raise AssertionError("Pixel Flow did not flush")
    assert any(snapshot())

    # A heatmap press while the previous effect still owns the array must
    # not scribble over it. Once rendering starts, later slices keep hits.
    before = snapshot()
    client.setting("set", 3, "effect", modes["Typing Heatmap"])
    io.call("rgb_matrix_handle_key_event", 0, 0, 1)
    assert snapshot() == before
    render()  # STARTING
    render()  # first slice
    assert not any(snapshot())
    io.call("rgb_matrix_handle_key_event", 0, 0, 1)
    render()
    assert any(snapshot())

    # Abort before flush. Pixel Flow is still the last displayed effect,
    # and its deadline is in the future. It must rebuild the array now.
    u.mem_write(scratch, bytes(frame_bytes))
    select("Pixel Flow")
    render()
    assert any(snapshot())
    print("PASS interrupted RGB effects reacquire scratch and retain mid-frame hits")


def check_missing_effect():
    io = Linker()
    client = Client(io)
    # Simulate a saved mode from a firmware build with more effects.
    missing = 63
    record = bytes([missing << 2 | 1, 0, 255, 90, 100, 255, 0, 0])

    def read(cpu, address, size, name):
        cpu.mem_write(cpu.reg_read(UC_ARM_REG_R0), record)
        cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))

    address = io.symbols["eeconfig_read_rgb_matrix"] & ~1
    io.machine.hook_add(UC_HOOK_CODE, read, None, address, address)
    config = io.symbols["rgb_matrix_config"]
    io.machine.mem_write(config, record)
    fallback = io.call("rgb_matrix_get_mode")
    assert 0 < fallback < missing
    assert client.setting("get", 3, "effect") == fallback
    preview = 2 if fallback == 1 else 1
    assert client.setting("set", 3, "effect", preview) == preview
    assert client.setting("revert", 3, "effect") == fallback
    assert client.setting("get", 3, "effect") == fallback
    assert io.machine.mem_read(config, 1)[0] == record[0]
    try:
        client.setting("set", 3, "effect", missing)
    except ProtocolError as error:
        assert error.status == 2  # BAD_REQUEST
    else:
        raise AssertionError("Unavailable effect accepted as a preview")
    print("PASS effect GET and REVERT match the renderer and retain the saved ID")


def check_failed_save():
    for setting in ("brightness", "side_brightness"):
        io = Linker()
        writes = []
        fail = False

        def program(cpu, address, size, name):
            if name in ("backing_store_write", "pqp_store"):
                writes.append(address)
                cpu.reg_write(UC_ARM_REG_R0, int(not fail))
            elif name == "timer_read":
                cpu.reg_write(UC_ARM_REG_R0, io.now)
            cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))

        for name in ("backing_store_write", "pqp_store", "rgblight_set", "timer_read"):
            address = io.symbols[name] & ~1
            io.machine.hook_add(UC_HOOK_CODE, program, name, address, address)
        client = Client(io)
        assert client.setting("set", 3, setting, 60) == 60
        assert client.setting("save", 3, setting, 60) == 60 and writes
        assert client.setting("set", 3, setting, 30) == 30
        writes.clear()
        fail = True

        def refused(action, value=None):
            try:
                client.setting(action, 3, setting, value)
            except ProtocolError as error:
                assert error.status == 7  # NO_STORAGE
            else:
                raise AssertionError(f"{action} trusted a failed {setting} write")

        refused("save", 30)
        assert writes
        fail = False
        writes.clear()
        assert client.setting("set", 3, setting, 45) == 45
        refused("revert")
        assert client.setting("get", 3, setting) == 45
        refused("save", 45)
        # The script store is independent of the failed EEPROM. Neither
        # operation may reach it and then report the earlier failure.
        for command in ("script_save", "script_erase"):
            io.idle(2.1)
            try:
                client.confirm(command, io.chord)
            except ProtocolError as error:
                assert error.status == 7  # NO_STORAGE
            else:
                raise AssertionError(f"{command} ignored a failed {setting} write")
            assert not writes, command
    print("PASS failed lighting saves block persistence but leave previews usable")


def check_community_effects(path):
    client = Client(Linker(path))
    lighting = next(s for s in client.describe()["subsystems"] if s["id"] == 3)
    effects = next(s for s in lighting["settings"] if s["name"] == "effect")
    # The fixture adds Flow before the R87's custom effect and SuperLumi.
    tail = effects["choices"][-3:]
    assert [label.lower() for _, label in tail] == ["flow", "per key slot", "superlumi"]
    for mode, label in tail:
        assert client.setting("set", 3, "effect", mode) == mode
        assert client.call("script_info")[8] == (label.lower() == "superlumi")
    print("PASS community, keyboard and SuperLumi effect IDs match the firmware")


def check_custom_timing(path):
    # This ELF uses a 60 s confirmation timeout and a 3750 ms cooldown.
    class SlowUser(Linker):
        def idle(self, seconds):
            super().idle(seconds)
            if self.now == 45000:
                self.chord()

    io = SlowUser(path)
    io.now = 5000
    client = Client(io)
    prompts = []
    assert client.setting("set", 7, "tapping_term", 180, lambda: prompts.append(io.now)) == 180
    assert len(prompts) == 1 and io.now == 45000 and client.cooldown_ms == 3750
    io.idle(3.749)
    try:
        client.setting("set", 7, "tapping_term", 185, io.chord)
    except ProtocolError as error:
        assert error.status == 3  # BUSY
    else:
        raise AssertionError("Confirmation allowed during cooldown")
    io.idle(0.001)
    assert client.setting("set", 7, "tapping_term", 185, io.chord) == 185
    print("PASS 40-second user delay and custom confirmation cooldown")


if __name__ == "__main__":
    if sys.argv[1:2] == ["--flow"]:
        check_community_effects(Path(sys.argv[2]))
        sys.exit(0)
    if sys.argv[1:2] == ["--timing"]:
        check_custom_timing(Path(sys.argv[2]))
        sys.exit(0)
    check_power()
    check_battery_overlay()
    check_sleep_timeout()
    check_transaction_sleep()
    check_followup_sleep()
    check_slot_keycodes()
    check_edit_actions()
    check_hidden_edit()
    check_effect_scratch()
    check_missing_effect()
    check_reset()
    check_side_reset()
    check_disabled_side_revert()
    check_missing_side_effect()
    check_bounce_wrap()
    check_term_shortcuts()
    check_pending_dance()
    check_rule_outputs()
    check_override_release()
    check_failed_save()
    check_watch_display()
    io = Linker()
    client = Client(io)
    doc = client.describe()
    assert doc["keymap"]["layers"] == 5 and doc["encoders"] == 1
    assert doc["keymap"]["macro_bytes"] == 351
    assert len(doc["leds"]) == 121
    lighting = next(s for s in doc["subsystems"] if s["id"] == 3)
    settings = {s["name"]: s for s in lighting["settings"]}
    assert settings["speed"]["id"] == 3 and settings["side_colour"]["id"] == 8
    assert settings["colour"]["max_value"] == settings["brightness"]["max"] == 140
    assert settings["side_colour"]["max_value"] == 255
    assert "side_speed" not in settings
    assert all(7 not in group["settings"] for group in lighting["groups"])
    try:
        client.call("get", 3, 7)
    except ProtocolError as error:
        assert error.status == 1
    else:
        raise AssertionError("RGBLight has no independent speed control")
    # The generated request table enforces exact sizes before dispatch.
    for command, width in (
        ("hello", 0),
        ("subsystems", 2),
        ("blob_info", 2),
        ("blob_read", 7),
        ("subscribe", 2),
        ("confirm_status", 4),
        ("blob_commit", 6),
        ("restart", 4),
    ):
        for size in ((width - 1, width + 1) if width else (1,)):
            try:
                client.request(command, bytes(size))
            except ProtocolError as error:
                assert error.status == 2, (command, size, error)
            else:
                raise AssertionError((command, size))
    assert client.setting("set", 128, "show_battery", 1) == 1
    assert client.setting("get", 128, "show_battery") == 1
    assert client.setting("set", 128, "show_battery", 0) == 0
    assert client.read(8, 0) == bytes(75)
    assert client.call("echo", b"hello") == b"hello"
    rules = encode(
        dict(tap_dances=[[4, 5, 0]], combos=[[4, 5, 6]], overrides=[[8, 1, 7]])
    )
    client.upload(8, 0, rules, io.chord)
    assert client.read(8, 0) == rules
    for func in ("combo_count", "tap_dance_count", "key_override_count"):
        assert io.call(func) == 1
    io.idle(2.1)
    assert client.setting("set", 7, "tapping_term", 180, io.chord) == 180
    # A rejected upload must not reserve the staging buffer for ten seconds.
    try:
        client.call("blob_begin", 8, 0, len(rules))
    except ProtocolError as error:
        assert error.status == 3
    else:
        raise AssertionError("Staging accepted during confirmation cooldown")
    assert client.read(0, 1) == b""
    io.idle(2.001)
    client.upload(8, 0, rules, io.chord)
    assert client.read(8, 0) == rules
    assert client.setting("set", 5, "sleep_ms", 30000) == 30000
    client.call("subscribe", 1)

    def layer_event(state, delay):
        io.machine.mem_write(io.symbols["layer_state"], state.to_bytes(4, "little"))
        io.reply = None
        io.idle(delay)
        return io.reply

    assert layer_event(2, 0.1)[:10] == bytes([241, 2, 0, 0, 6, 1, 0, 5, 1, 2])
    io.busy = True
    assert layer_event(4, 0.1) is None
    io.busy = False
    assert layer_event(8, 0.1)[8:10] == bytes([3, 8])
    assert layer_event(0, 10) is None

    # Losing the indicator ends observation, but ordinary events remain
    # subscribed on the same connection until their original deadline.
    io.idle(2.1)
    client.confirm("watch", io.chord)
    assert io.call("pqp_watching")
    io.sample(0)
    client.call("subscribe", 5)
    io.call("rgb_matrix_disable_noeeprom")
    assert not io.call("pqp_watching")
    layer = layer_event(2, 0.1)
    assert layer and layer[4:10] == bytes([6, 1, 0, 5, 4, 2])
    io.sample(73)
    io.call("confirmation_task", 0)
    battery = layer_event(2, 2.1)
    assert battery and battery[4:10] == bytes([5, 1, 0, 2, 5, 73])
    io.call("rgb_matrix_enable_noeeprom")
    client.call("blob_begin", 4, 0, 10)
    io.call("rgb_matrix_disable_noeeprom")
    assert client.read(0, 1) == b""
    assert layer_event(4, 6.7)[9] == 4
    assert layer_event(8, 0.1) is None
    client.call("subscribe", 5)  # subscribe with RGB already off
    assert layer_event(8, 0.1)[9] == 8
    io.call("rgb_matrix_enable_noeeprom")
    assert client.request("watch", b"test")[0] == 4
    io.call("confirmation_task", 0)  # temporarily no indicators
    assert not io.call("confirmation_waiting")
    assert layer_event(2, 0.1)[9] == 2
    io.call("confirmation_cancel_upload")  # disconnect
    assert layer_event(8, 0.1) is None
    io.idle(30.1)  # a non-key cancellation reserves the original consent window
    client.call("blob_begin", 4, 0, 10)
    io.idle(10.1)
    assert client.read(0, 1) == b""
    io.usb = True
    assert Client(io).describe() == doc
    # Exercise a larger report at the dispatcher, with a stub USB endpoint.
    io.size = 64
    large = Client(io)
    assert large.describe() == doc and large.call("echo", bytes(range(56))) == bytes(
        range(56)
    )
    large.call("subscribe", 1)
    wide = layer_event(16, 0.1)
    assert len(wide) == 64 and wide[4:8] == bytes([6, 1, 0, 5])
    assert wide[9:] == bytes([16]) + bytes(54)
    io.size = 32
    small = Client(io)
    small.call("subscribe", 1)
    assert len(layer_event(2, 0.1)) == 32
    io.usb = False
    io.active = False
    assert io.exchange(b"\xf1" + bytes(31)) is None
    print("PASS R87 Pro Linker and USB discovery, settings, rules, RGB-off events, inactive host")
