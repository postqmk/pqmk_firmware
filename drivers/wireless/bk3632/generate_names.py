# SPDX-License-Identifier: GPL-2.0-or-later
"""Compile a pair of default radio names and their eeconfig fingerprint."""
import json
import sys


def fingerprint(names):
    """Match bk3632.c, including the selector and byte length of each name."""
    value = 2166136261
    for selector, name in enumerate(names):
        data = name.encode("utf-8")
        if not 1 <= len(data) <= 26:
            raise ValueError("BK3632 names must be 1 to 26 bytes")
        for byte in bytes((selector, len(data))) + data:
            value = ((value ^ byte) * 16777619) & 0xFFFFFFFF
    return value or 1


if __name__ == "__main__":
    with open(sys.argv[1], encoding="utf-8") as file:
        config = json.load(file)
    names = (config["ble"], config["classic"])
    # Keymaps overriding either name use the driver's runtime fingerprint.
    print("#if !defined(BK3632_NAME_BLE) && !defined(BK3632_NAME_CLASSIC)")
    print(f"#define BK3632_NAME_FINGERPRINT 0x{fingerprint(names):08x}UL")
    print("#endif")
    for kind, name in zip(("BLE", "CLASSIC"), names):
        print(f"#ifndef BK3632_NAME_{kind}")
        print(f"#define BK3632_NAME_{kind}", json.dumps(name, ensure_ascii=False))
        print("#endif")
