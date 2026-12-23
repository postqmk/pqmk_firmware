# /// script
# requires-python = ">=3.10"
# dependencies = ["unicorn==2.1.4", "pyelftools==0.33"]
# ///
# SPDX-License-Identifier: GPL-2.0-or-later
"""Seeded, valid-operation PQP conformance tests on local firmware ELFs."""

import argparse
import binascii
import gzip
import json
import random
import struct
import subprocess
import sys
import tempfile
from collections import Counter
from concurrent.futures import ProcessPoolExecutor
from contextlib import nullcontext
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

from linker import Linker, root
from pqp import client, rules
from pqp.backup import restore, snapshot
from pqp.bindings import COMMANDS
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0

names = {tuple(fields[:2]): name for name, fields in COMMANDS.items()}


class Reports:
    """Check the wire envelope independently and optionally feed TypeScript."""

    def __init__(self, io, trace):
        self.io = io
        self.size = getattr(io, "size", 32)
        self.idle = io.idle
        self.counts = Counter()
        self.trace = trace

    def exchange(self, packet, skip):
        assert len(packet) == self.size and packet[:2] == b"\xf1\0"
        assert packet[6] == 0 and packet[7] <= self.size - 8
        assert not any(packet[8 + packet[7] :])
        name = names[tuple(packet[4:6])]
        reply = self.io.exchange(packet, skip)
        assert reply and len(reply) == self.size
        assert reply[:6] == b"\xf1\1" + packet[2:6]
        assert reply[6] in (0, 4), (name, reply[6])
        assert reply[7] <= self.size - 8 and not any(reply[8 + reply[7] :])
        self.counts[name] += 1
        if self.trace:
            self.trace.write(packet + reply)
        return reply


class SideLight(Linker):
    """Run native RGBLight setters with a RAM settings record and no LED bus."""

    def __init__(self):
        super().__init__()
        self.record = bytes([5, 0, 255, 60, 10, 0, 0, 0])  # enabled, static
        self.machine.mem_write(self.symbols["rgblight_config"], self.record)
        for name in (
            "eeconfig_read_rgblight",
            "eeconfig_update_rgblight",
            "eeconfig_read_rgb_matrix",
            "rgblight_set",
            "timer_read",
        ):
            address = self.symbols[name] & ~1
            self.machine.hook_add(UC_HOOK_CODE, self.hardware, name, address, address)

    def hardware(self, u, address, size, name):
        ptr = u.reg_read(UC_ARM_REG_R0)
        if name == "eeconfig_read_rgblight":
            u.mem_write(ptr, self.record)
        elif name == "eeconfig_update_rgblight":
            self.record = bytes(u.mem_read(ptr, 8))
        elif name == "eeconfig_read_rgb_matrix":
            u.mem_write(ptr, bytes(8))
        elif name == "timer_read":
            u.reg_write(UC_ARM_REG_R0, self.now & 65535)
        u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))


def keyboard(board):
    if board == "side":
        return SideLight(), "royal_kludge_r87pro_tri_mode"
    if board in ("linker", "usb", "wide"):
        io = Linker()
        io.usb = board != "linker"
        io.size = 64 if board == "wide" else 32
        return io, "royal_kludge_r87pro_tri_mode"
    sys.path.insert(0, str(root.parent / "lab"))
    from ducky_chibios.check import RT

    revision, kib = board.split("-")
    target = "ducky_one3_" + revision
    io = RT(root / ".build" / f"{target}_pqp.elf", revision == "full", True, int(kib))
    io.connect()
    return io, target


class Exercise:
    def __init__(self, board, rng, trace):
        io, target = keyboard(board)
        self.rng = rng
        self.io = io
        self.transport = Reports(io, trace)
        self.k = client.Client(self.transport)
        metadata = root / ".build" / f"obj_{target}_pqp" / "src" / "pqp_meta.json"
        self.doc = json.loads(metadata.read_bytes())
        assert self.k.describe() == self.doc
        self.raw = self.k.read(0, 0)
        assert gzip.decompress(self.raw) == metadata.read_bytes()
        self.modules = self.doc["subsystems"]
        self.page_data = b"".join(
            struct.pack("<BBBH", s["id"], *s["version"], s["capabilities"])
            for s in self.modules
        )
        self.actions = [
            self.echo,
            self.page,
            self.description_range,
            self.host_values,
            self.cached_connect,
        ]
        if board == "side":
            self.start_lighting("side_")
        elif isinstance(io, Linker):
            self.actions.append(self.switch)
            power = next(s for s in self.modules if s["id"] == 5)
            for setting in power.get("settings", []):
                if setting["name"] == "sleep_ms":
                    self.sleep_range = setting["min"], setting["max"]
                    self.actions.append(self.sleep)
            self.actions += [self.term, self.rules, self.watch]
        else:
            self.start_lighting("")
            self.actions += [self.backup_range] * 2
            self.backup = self.k.read(2, 2)
            self.map_size = self.k.call("blob_info", 2, 0)[0]
            assert restore(self.doc, snapshot(self.doc, self.backup)) == self.backup

    def start_lighting(self, prefix):
        self.prefix = prefix
        self.fields = (
            ("effect", "brightness", "colour")
            if prefix
            else ("effect", "speed", "brightness", "colour")
        )
        self.live = self.read_lighting()
        self.saved = self.live.copy()
        self.actions += [self.lighting] * 6

    def read_lighting(self):
        return {f: self.k.setting("get", 3, self.prefix + f) for f in self.fields}

    def echo(self):
        data = self.rng.randbytes(self.rng.randint(0, self.k.chunk))
        assert self.k.call("echo", data) == data

    def page(self):
        start = self.rng.randrange(len(self.modules))
        n = min(len(self.modules) - start, (self.k.chunk - 4) // 5)
        end = start + n
        expected = struct.pack("<HBB", 65535 if end == len(self.modules) else end, n, 5)
        assert (
            self.k.call("subsystems", start)
            == expected + self.page_data[5 * start : 5 * end]
        )

    def read_range(self, sub, blob, data):
        length = self.rng.randint(1, min(self.k.chunk, len(data)))
        offset = self.rng.choice(
            (0, len(data) - length, self.rng.randint(0, len(data) - length))
        )
        assert (
            self.k.call("blob_read", sub, blob, offset, length)
            == data[offset : offset + length]
        )

    def description_range(self):
        self.read_range(0, 0, self.raw)

    def cached_connect(self):
        self.k.connect()
        assert self.k.describe() == self.doc

    def host_values(self):
        data = self.rng.randbytes(4)
        assert self.k.call("host_values", *data) == ()
        if isinstance(self.io, Linker):
            assert self.io.machine.mem_read(self.io.symbols["host_values"], 4) == data

    def switch(self):
        value = self.rng.randrange(2)
        assert self.k.setting("set", 128, "show_battery", value) == value
        assert self.k.setting("get", 128, "show_battery") == value

    def sleep(self):
        low, high = self.sleep_range
        value = self.rng.choice((low, high, self.rng.randint(low, high)))
        assert self.k.setting("set", 5, "sleep_ms", value) == value
        assert self.k.setting("get", 5, "sleep_ms") == value

    def term(self):
        self.io.idle(2.1)
        value = self.rng.randint(1, 1000)
        assert self.k.setting("set", 7, "tapping_term", value, self.io.chord) == value

    def watch(self):
        self.io.idle(2.1)
        self.k.confirm("watch", self.io.chord)
        row = self.rng.randrange(6)
        assert self.k.call("bounce", row) == bytes(17)
        assert self.k.call("matrix") == bytes(24)
        count = self.rng.randint(1, self.k.chunk // 3)
        assert (
            len(self.k.call("led_read", self.rng.randint(0, 121 - count), count))
            == 3 * count
        )
        self.k.call("stop")

    def rules(self):
        self.io.idle(2.1)
        values = {}
        for kind in rules.KINDS:
            slots = []
            for _ in range(self.rng.randrange(5)):
                a, b, c = self.rng.sample(range(4, 30), 3)
                if kind == "tap_dances":
                    c = 0
                elif kind == "overrides":
                    b = 1 << self.rng.randrange(8)
                slots.append([a, b, c])
            values[kind] = slots
        data = rules.encode(values)
        self.k.call("blob_begin", 8, 0, len(data))
        pos = 0
        while pos < len(data):
            size = self.rng.randint(1, min(len(data) - pos, self.k.chunk - 2))
            chunk = data[pos : pos + size]
            self.k.call("blob_write", pos, chunk)
            if self.rng.randrange(3) == 0:
                self.k.call("blob_write", pos, chunk)
            pos += size
        crc = struct.pack("<H", binascii.crc_hqx(data, 0xFFFF))
        self.k.confirm("blob_commit", self.io.chord, crc, data)
        assert rules.decode(self.k.read(8, 0)) == values
        for kind, function in zip(
            rules.KINDS, ("tap_dance_count", "combo_count", "key_override_count")
        ):
            assert self.io.call(function) == len(values[kind])

    def persist(self):
        """Apply one valid remap and text macro batch, then power cycle."""
        backup = snapshot(self.doc, self.backup)
        keys = backup["keys"]
        for index in self.rng.sample(range(len(keys)), self.rng.randint(1, 32)):
            keys[index] = self.rng.randrange(4, 30)
        backup["layout"] = self.rng.randrange(len(self.doc.get("layout_options", [0])))
        macros = bytes(
            self.rng.randrange(97, 123) for _ in range(self.rng.randint(1, 32))
        )
        macros = macros.ljust(self.doc["keymap"]["macro_bytes"], b"\0")
        backup["macros"] = macros.hex()
        expected = struct.pack(f"<{len(keys)}HB", *keys, backup["layout"]) + macros
        assert restore(self.doc, backup) == expected

        def chord():
            confirm, companion = map(tuple, self.doc["confirm"])
            self.io.run(25, companion)
            self.io.run(42, companion, confirm)
            self.io.run(52)

        if not self.live["effect"]:
            self.k.setting("set", 3, "effect", 1)
        self.io.run(2100)
        self.k.upload(2, 2, expected, chord)
        assert self.k.read(2, 2) == expected
        self.io.run(100)
        self.io = self.io.cold()
        self.io.connect()
        self.transport.io = self.io
        self.transport.idle = self.io.idle
        self.k.connect()
        assert self.k.read(2, 2) == expected
        observed = self.read_lighting()
        assert observed == self.saved, (observed, self.saved)

    def backup_range(self):
        blob = self.rng.randrange(3)
        data = (
            self.backup[: self.map_size],
            self.backup[self.map_size :],
            self.backup,
        )[blob]
        self.read_range(2, blob, data)

    @staticmethod
    def update(state, field, value):
        state[field] = value
        if field == "colour":
            state["brightness"] = value[2]
        if field == "brightness":
            state["colour"] = state["colour"][:2] + [value]

    def lighting(self):
        field = self.rng.choice(self.fields)
        action = self.rng.choice(("set", "set", "save", "revert"))
        settings = next(s["settings"] for s in self.modules if s["id"] == 3)
        item = next(s for s in settings if s["name"] == self.prefix + field)
        if action == "set":
            value = self.rng.randrange(256)
            if field == "effect":
                value = self.rng.choice(item["choices"])[0]
            elif field == "brightness":
                value = self.rng.randint(0, item["max"])
            elif field == "colour":
                value = [
                    value,
                    self.rng.randrange(256),
                    self.rng.randint(0, item["max_value"]),
                ]
            self.update(self.live, field, value)
        elif action == "save":
            self.update(self.saved, field, self.live[field])
        else:
            self.update(self.live, field, self.saved[field])
        value = None if action == "revert" else self.live[field]
        result = self.k.setting(action, 3, self.prefix + field, value)
        assert result == self.live[field], (
            action,
            field,
            result,
            self.live,
            self.saved,
        )
        observed = self.read_lighting()
        assert observed == self.live, (action, field, observed, self.live, self.saved)


def run(job):
    board, seed, steps, typescript, persist = job
    rng = random.Random(seed)
    tags = SimpleNamespace(token_bytes=random.Random(seed ^ 0x505150).randbytes)
    step, action = -1, "connect"
    try:
        with tempfile.TemporaryFile() if typescript else nullcontext() as trace:
            with patch.object(client, "secrets", tags):
                case = Exercise(board, rng, trace)
                for step in range(steps):
                    op = rng.choice(case.actions)
                    action = op.__name__
                    op()
                if persist:
                    action = "persist"
                    case.persist()
            if trace:
                action = "typescript"
                trace.seek(0)
                subprocess.run(
                    [
                        "node",
                        Path(__file__).with_name("replay.mjs"),
                        str(case.transport.size),
                    ],
                    stdin=trace,
                    check=True,
                )
            return case.transport.counts
    except Exception as error:
        raise RuntimeError(
            f"{board} seed={seed} step={step} action={action}"
        ) from error


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Assertions are required")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--boards",
        nargs="+",
        choices=[
            "linker",
            "usb",
            "wide",
            "side",
            "sf-128",
            "sf-256",
            "full-128",
            "full-256",
        ],
        default=["linker", "usb", "wide"],
    )
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--seeds", type=int, default=1)
    parser.add_argument("--steps", type=int, default=100)
    parser.add_argument("--jobs", type=int, default=1)
    parser.add_argument("--typescript", action="store_true")
    parser.add_argument(
        "--persist",
        action="store_true",
        help="End each One 3 run with a confirmed batch and cold boot",
    )
    args = parser.parse_args()
    if args.persist and any("-" not in board for board in args.boards):
        parser.error("--persist requires One 3 boards")
    if min(args.seeds, args.steps, args.jobs) < 1:
        parser.error("counts must be positive")
    jobs = [
        (board, seed, args.steps, args.typescript, args.persist)
        for seed in range(args.seed, args.seed + args.seeds)
        for board in args.boards
    ]
    total = Counter()
    with ProcessPoolExecutor(max_workers=args.jobs) as pool:
        for i, counts in enumerate(pool.map(run, jobs), 1):
            total.update(counts)
            if i % 10 == 0 or i == len(jobs):
                print(
                    f"{i}/{len(jobs)} runs, {i * args.steps} actions, {total.total()} reports",
                    flush=True,
                )
    print(json.dumps(total, sort_keys=True))
