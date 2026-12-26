# /// script
# requires-python = ">=3.10"
# dependencies = ["unicorn==2.1.4", "pyelftools==0.33", "milc"]
# ///
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run the actual firmware ELFs on the optional sibling lab's USB model."""

import os
import sys
from pathlib import Path
from unittest.mock import ANY, patch

w = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(w.parent / "lab"), str(w / "lib/python")]
from ducky_chibios.check import RT, TMR, bitmap
from qmk.pqp.client import Client, ProtocolError
from qmk.pqp.backup import snapshot, restore, via_export
from qmk.superlumi.language import compile_source


def exercise(revision, kib):
    full = revision == "full"

    def board(keymap):
        if keymap == "default":
            keymap += os.environ.get("PQP_SUFFIX", "")
        b = RT(w / ".build" / f"ducky_one3_{revision}_{keymap}.elf", full, True, kib)
        b.connect()
        return b

    b = board("default")
    k = Client(b)
    doc = k.describe()
    profile = os.environ.get("PQP_PROFILE", "default")
    assert profile in ("default", "boot", "analog", "core", "static", "dark")
    assert bool(k.directory[1][2] & 1) == (profile == "boot")
    assert (9 in k.directory) == (profile == "analog")
    read_only = profile in ("core", "static", "dark")
    assert (4 in k.directory) == (not read_only)
    fn, delete = ((5, 12), (2, 14)) if full else ((0, 10), (1, 14))
    if read_only:
        assert k.capacity == 0 and not doc["confirm"]
        assert k.call("blob_info", 2, 2)[3] == 1
        if profile == "dark":
            assert 3 not in k.directory
            assert not any(sub["id"] == 3 for sub in doc["subsystems"])
        if profile == "static":
            assert doc["keymap"]["layers"] == 6
            assert doc["keymap"]["macros"] == doc["keymap"]["macro_bytes"] == 0
            keys = k.read(2, 0)
            assert len(keys) == 2 * 6 * len(b.rows) * doc["matrix"]["cols"] + 1
            assert keys[-1] == 0 and k.read(2, 2) == keys
            offset = 2 * (3 * doc["matrix"]["cols"] + 1)
            assert keys[offset : offset + 2] == bytes([4, 0])  # A
            try:
                k.call("blob_info", 2, 1)
            except ProtocolError as error:
                assert error.status == 1  # UNSUPPORTED
            else:
                raise AssertionError("Static map exposed text macros")
        # Reset and suspend both end the subscription even without the
        # confirmation engine. Reuse the same USB driver and stay under 10s.
        for reset in (True, False):
            k.call("subscribe", 1)
            if reset:
                b.bus(1)
                b.control(5, 9)
                b.control(9, 1)
            else:
                b.bus(2)
                b.run(120)
                b.bus(4)
            b.run(270)
            assert k.call("echo", b"live") == b"live"
            b.run(55, fn)
            b.run(55)
            assert 5 not in b.ready
            k.call("subscribe", 1)
            b.run(55, fn)
            assert 5 in b.ready and b.io(5)[:6] == bytes([241, 2, 0, 0, 6, 1])
            k.call("subscribe", 0)
            b.run(55)
        print("PASS read-only map and USB session reset", revision, kib, flush=True)
        return
    assert k.call("echo", bytes(range(24))) == bytes(range(24))
    assert k.setting("get", 3, "brightness") == 192
    # Colour is editable while dark. SET and REVERT must agree with GET.
    effect = k.setting("get", 3, "effect")
    original = k.setting("get", 3, "colour")
    k.setting("set", 3, "effect", 0)
    k.setting("set", 3, "colour", [247, 181, 74])
    assert k.setting("get", 3, "colour") == [247, 181, 74]
    assert k.setting("get", 3, "brightness") == 74
    assert k.setting("revert", 3, "colour") == original
    assert k.setting("get", 3, "colour") == original
    assert k.setting("get", 3, "effect") == 0
    k.setting("set", 3, "effect", effect)
    k.setting("set", 3, "brightness", 80)
    k.setting("set", 3, "speed", 9)
    assert k.setting("save", 3, "brightness", 80) == 80
    assert k.setting("revert", 3, "speed") != 9
    legacy = board("via_test")
    legacy.via(5, 0, 3, 1, 0, 5)
    source = via_export(
        legacy, doc["keyboard"]["path"], len(b.rows), 16 if full else 15, 0
    )
    data = restore(doc, source)
    assert snapshot(doc, data) == source
    b.run(2100)

    def rejected(status, function, *args):
        try:
            function(*args)
        except ProtocolError as error:
            assert error.status == status, error
        else:
            raise AssertionError("Expected rejection")

    def confirm():
        rejected(3, k.call, "blob_begin", 4, 0, 12)
        rejected(3, k.call, "blob_write", 0, b"x")
        rejected(3, k.call, "blob_commit", 0, 1)
        b.run(25, fn)
        b.run(42, fn, delete)
        b.run(52)

    rejected(6, k.call, "matrix")
    if 9 in k.directory:
        import struct

        assert k.call("analog_info") == (len(b.rows) * (16 if full else 15), 4000)
        rejected(6, k.call, "analog_read", 2)
        rejected(2, k.request, "analog_config", struct.pack("<HHHI", 2, 5000, 100, 1))
        k.confirm("analog_config", confirm, struct.pack("<HHH", 2, 1400, 100))
        b.run(2100)
        k.confirm("watch", confirm)
        assert k.call("analog_read", 2) == (20,)
        k.call("stop")
        b.run(2100)
        k.confirm("calibrate", confirm)
        print("PASS synthetic analog", revision, kib, flush=True)
        return
    if k.directory[1][2] & 1:
        b.run(2100)

        def confirm_then_dark():
            confirm()
            k.setting("set", 3, "effect", 0)

        k.confirm("restart_bootloader", confirm_then_dark)
        assert not b.reset
        for _ in range(900):
            if b.reset:
                break
            b.tick()
        assert b.reset and b.ldrom_requested
        print(
            "PASS",
            revision,
            kib,
            "confirmed, acknowledged bootloader handoff",
            flush=True,
        )
        return
    rejected(1, k.request, "restart_bootloader", bytes([1, 0, 0, 0]))
    rejected(2, k.call, "subsystems", 0xFFFE)
    rejected(2, k.call, "blob_read", 0, 0, 0xFFFFFFFF, 1)
    rejected(2, k.call, "blob_begin", 4, 0, 2049)
    rejected(2, k.request, "set", bytes([3, 2, 0]))
    rejected(3, k.setting, "save", 3, "brightness", 81)
    k.call("blob_begin", 4, 0, 8)
    rejected(2, k.call, "blob_write", 1, b"x")
    k.call("blob_write", 0, b"abc")
    k.call("blob_write", 0, b"abc")
    rejected(2, k.call, "blob_write", 0, b"xyz")
    rejected(2, k.call, "blob_commit", 0, 1)
    assert k.read(0, 1) == b"abc" + bytes(5)
    b.bus(2)
    b.run(120)
    b.bus(4)
    b.run(230)
    b.bus(1)
    b.control(5, 9)
    b.control(9, 1)
    b.run(270)
    k = Client(b)
    assert k.read(0, 1) == b""
    # Fn was processed by the old map. Its release must reach that map
    # before the physical chord can replace Fn with KC_A.
    original_map = k.read(2, 0)
    changed = bytearray(original_map)
    pos = 2 * (fn[0] * doc["matrix"]["cols"] + fn[1])
    changed[pos : pos + 2] = bytes([4, 0])
    base = k.call("diagnostics")[1]
    b.run(42, fn)
    assert k.call("diagnostics")[1] != base

    def release_then_confirm():
        b.run(42, fn, delete)
        b.run(52)
        assert k.call("diagnostics")[1] == base
        assert k.read(2, 0) == original_map
        confirm()

    with patch.object(b, "idle", lambda seconds: b.run(int(seconds * 1000), *b.pressed)):
        k.upload(2, 0, bytes(changed), release_then_confirm)
    assert k.read(2, 0) == changed
    b.run(2100)
    k.upload(2, 2, data, confirm)
    assert k.read(2, 2) == data
    split = len(k.read(2, 0))
    for blob, part in enumerate((data[:split], data[split:])):
        b.run(2100)
        k.upload(2, blob, part, confirm)
        assert k.read(2, 2) == data
    b.run(2100)
    rejected(5, k.upload, 2, 2, bytes(len(data)), lambda: b.run(50, (3, 1)))
    assert not k.read(0, 1) and k.read(2, 2) == data
    b.run(2100)
    rejected(5, k.confirm, "reset_map", lambda: b.run(50, (3, 1)))
    b.run(2100)
    assert k.read(2, 2) == data
    k.confirm("watch", confirm)
    b.run(40, (3, 1))
    assert int.from_bytes(k.call("matrix")[6:8], "little") & 2
    k.call("stop")
    rejected(6, k.call, "matrix")
    b.run(2100)
    image = compile_source(
        (w / "quantum/superlumi/examples/chomper.slumi").read_text()
    ).to_bytes()
    k.upload(4, 0, image, confirm)
    assert k.read(4, 0) == image
    b.run(2100)
    k.setting("set", 3, "brightness", 31)
    k.confirm("script_save", confirm)
    script_effect = k.setting("get", 3, "effect")
    assert k.setting("get", 3, "brightness") == 31
    assert k.setting("revert", 3, "brightness") == 80
    b.run(100)
    b = b.cold()
    b.connect()
    k = Client(b)
    assert k.read(2, 2) == data and k.read(4, 0) == image
    assert k.setting("get", 3, "effect") == script_effect
    assert k.setting("get", 3, "brightness") == 80
    b.run(42, (3, 1))
    assert bitmap([5]) in b.shared_reports
    b.run(2100)
    k.setting("set", 3, "brightness", 29)
    k.confirm("script_erase", confirm)
    assert k.setting("get", 3, "brightness") == 29
    assert k.setting("revert", 3, "brightness") == 80
    assert not k.read(4, 0)
    b.run(2100)
    k.confirm("restart", confirm)
    # Loss of the indicator after the status reply must not undo the restart.
    k.setting("set", 3, "effect", 0)
    for _ in range(900):
        if b.reset:
            break
        b.tick()
    assert b.reset and not b.ldrom_requested

    if kib == 256:
        # A dropped flush is not a displayed blink. Hold off the LED timer
        # while normal scanning, rendering and USB traffic continue.
        b = board("default")
        k = Client(b)
        # On Full the next SuperLumi render can start while the previous
        # blink is still scanning out. It must not erase the queued phase.
        k.setting("set", 3, "effect", script_effect)
        b.run(2100)
        assert k.request("watch", b"test")[0] == 4
        for _ in range(750):
            b.reg[TMR] &= ~(1 << 30)
            b.tick()
        assert k.request("confirm_status", b"test") == (4, bytes([0]))
        b.reg[TMR] |= 1 << 30
        b.run(750)
        assert k.request("confirm_status", b"test") == (4, bytes([1]))
        # A permanent PDMA fault must withdraw even an already visible prompt.
        b.abort = True
        b.run(50)
        assert not b.abort
        rejected(5, k.request, "confirm_status", b"test")
        b.run(45, (3, 1))
        assert bitmap([4]) in b.shared_reports

    if not full and kib == 256:
        # Without a power cycle between reset and save the mode still
        # belongs to the current effect table, not the pre-0069 one.
        b = board("default")
        k = Client(b)
        b.run(2100)
        k.confirm("reset", confirm)
        b.run(2100)
        k.upload(4, 0, image, confirm)
        b.run(2100)
        k.confirm("script_save", confirm)
        b = b.cold()
        b.connect()
        k = Client(b)
        assert k.read(4, 0) == image
        assert k.setting("get", 3, "effect") == script_effect

        # Fail the first flash program. The wear-leveling cache can
        # still read back the bytes. A retry must not publish the map.
        b.run(2100)
        before = k.read(2, 2)
        assert before != data
        b.writes.clear()
        b.failure = ANY
        rejected(7, k.upload, 2, 2, data, confirm)
        assert b.writes
        b.run(2100)
        rejected(7, k.upload, 2, 2, data, confirm)
        k.setting("set", 3, "brightness", 33)
        rejected(7, k.setting, "save", 3, "brightness", 33)
        # A failed erase must not unload the running script even when
        # the board itself has already disabled flash access.
        b.failure = None
        b.writes.clear()
        for command in ("script_save", "script_erase"):
            b.run(2100)
            rejected(7, k.confirm, command, confirm)
            assert not b.writes and k.read(4, 0) == image
            assert k.setting("get", 3, "effect") == script_effect
        b = b.cold()
        b.connect()
        k = Client(b)
        assert k.read(2, 2) == before and k.read(4, 0) == image

        class FailProgram:
            def __init__(self, number):
                self.number = number

            def __eq__(self, address):
                return len(b.writes) == self.number

        # Both resets must invalidate the marker before changing any data.
        # Fail only the first program so a stray payload write would succeed.
        b = board("default")
        k = Client(b)
        b.run(2100)
        changed = bytearray(k.read(2, 0))
        offset = 2 * (3 * doc["matrix"]["cols"] + 1)
        changed[offset : offset + 2] = bytes([5, 1])  # A -> Ctrl+B
        k.upload(2, 0, bytes(changed), confirm)
        for command in ("reset_map", "reset"):
            b.run(2100)
            b.writes.clear()
            b.failure = FailProgram(1)
            rejected(7, k.confirm, command, confirm)
            b.run(2100)
            rejected(7, k.confirm, command, confirm)
            assert len(b.writes) == 1 and k.read(2, 0) == changed
            b = b.cold()
            b.connect()
            k = Client(b)
            assert k.read(2, 0) == changed

        # A -> Ctrl+B and S -> C. Fail after invalidation, partway through
        # the payload, and on the last program of the validity marker.
        # A failed write must never expose even half a keycode to scanning.
        for program in (2, 4, 6):
            b = board("default")
            k = Client(b)
            b.run(2100)
            before = k.read(2, 0)
            changed = bytearray(before)
            offset = 2 * (3 * doc["matrix"]["cols"] + 1)
            assert before[offset : offset + 4] == bytes([4, 0, 22, 0])
            changed[offset : offset + 4] = bytes([5, 1, 6, 0])
            b.writes.clear()
            b.failure = FailProgram(program)
            rejected(7, k.upload, 2, 0, bytes(changed), confirm)
            assert len(b.writes) == program
            assert k.read(2, 0) == before
            b.run(45, (3, 1))
            assert bitmap([4]) in b.shared_reports
            b = b.cold()
            b.connect()
            assert Client(b).read(2, 0) == before

        # Roll back a combined restore to a non-default live map, even
        # when the map write completed before the macro write failed.
        b = board("default")
        k = Client(b)
        b.run(2100)
        k.upload(2, 2, data, confirm)
        b.run(2100)
        changed = bytearray(data)
        changed[offset] = 6
        changed[split : split + 2] = b"Hi"
        b.writes.clear()
        b.failure = FailProgram(3)
        rejected(7, k.upload, 2, 2, bytes(changed), confirm)
        assert len(b.writes) == 3 and k.read(2, 2) == data
        b.run(45, (3, 1))
        assert bitmap([5]) in b.shared_reports

        # The SF's manual mix overrides the normal solid colour. Inspect
        # actual output, since the HSV getters cannot see this override.
        b = board("default")
        k = Client(b)

        def lighting(key):
            alt = (0, 2)
            b.run(35, fn)
            b.run(35, fn, alt)
            b.run(35, fn, alt, key)
            b.run(120)

        def pixel():
            b.run(120)
            return b.pixels[0][1]

        lighting((4, 5))  # V clears the mix
        lighting((4, 2))  # Z adds red
        red = pixel()
        assert red
        green = [90, 255, 192]
        k.setting("set", 3, "colour", green)
        preview = pixel()
        assert preview != red
        k.setting("revert", 3, "colour")
        assert pixel() == red
        k.setting("set", 3, "effect", 2)
        k.setting("revert", 3, "effect")
        assert pixel() == red
        k.setting("set", 3, "colour", green)
        k.setting("set", 3, "effect", 2)
        k.setting("revert", 3, "effect")
        assert pixel() == preview
        k.setting("revert", 3, "colour")
        assert pixel() == red
        k.setting("set", 3, "effect", 0)
        k.setting("set", 3, "colour", green)
        k.setting("save", 3, "colour", green)
        lighting((4, 14))  # Up toggles lighting back on
        assert pixel() == preview
        b = b.cold()
        b.connect()
        assert pixel() == preview
    print(
        "PASS",
        revision,
        kib,
        "VIA migration, settings, consent, monitoring, script, cold boot",
        flush=True,
    )


if __name__ == "__main__":
    for revision in sys.argv[1:] or ("sf", "full"):
        for kib in (128, 256):
            exercise(revision, kib)
