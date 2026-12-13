#!/usr/bin/env python3
"""Unit tests for pio-flash's esptool chip choice (#2470).

Self-contained (no pytest needed):  python scripts/test_pio_flash_chip.py

`erase-region` and `factory-reset` passed a fixed `--chip esp32s3` to esptool, so
both refused every C3, C6 and classic ESP32 (found erasing a Photon-1W, a C6).
They now take the chip from the device's registry `mcu`, refuse an entry that
records none, and `factory-reset`, whose erase range is the 16 MB S3 layout's,
refuses any non-S3 device. No device or esptool is touched: subprocess, identity
resolution and history logging are replaced with fakes.
"""
from __future__ import annotations

import argparse
import importlib.util
import pathlib
import re

SCRIPT = pathlib.Path(__file__).resolve().parent / "pio-flash.py"
spec = importlib.util.spec_from_file_location("pio_flash", SCRIPT)
pio_flash = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pio_flash)

FAILURES = []
PORT = {"com": "COM99", "deviceid_full": "USB\\TEST", "vid_pid": "303A:1001", "instance_hash": "x"}


def expect(condition, label):
    print("  %s  %s" % ("pass" if condition else "FAIL", label))
    if not condition:
        FAILURES.append(label)


class Fakes:
    """Swap the module's device-touching calls for recorders; restore on exit."""

    def __init__(self, entry):
        self.entry = entry
        self.calls = []
        self.verified = False

    def __enter__(self):
        self.saved = {n: getattr(pio_flash, n) for n in
                      ("resolve_device", "_verify_bridge_mac", "log_history", "out", "err")}
        self.saved_call = pio_flash.subprocess.call
        pio_flash.resolve_device = lambda name, reg, *a, **k: (PORT, self.entry)
        pio_flash._verify_bridge_mac = lambda *a, **k: setattr(self, "verified", True)
        pio_flash.log_history = lambda *a, **k: None
        pio_flash.out = lambda *a, **k: None
        pio_flash.err = lambda *a, **k: None
        pio_flash.subprocess.call = lambda cmd, **k: self.calls.append(cmd) or 0
        return self

    def __exit__(self, *exc):
        for n, v in self.saved.items():
            setattr(pio_flash, n, v)
        pio_flash.subprocess.call = self.saved_call
        return False


def refused(fn):
    """True when fn() refuses (pio-flash's refuse() exits)."""
    try:
        fn()
    except SystemExit as exc:
        return exc.code != 0
    return False


def erase(entry):
    args = argparse.Namespace(device="dev", offset=0x0, size=0x400000)
    with Fakes(entry) as f:
        r = refused(lambda: pio_flash.cmd_erase_region(args, {}))
    return f.calls, r


def factory(entry):
    args = argparse.Namespace(device="dev", env="some_env")
    with Fakes(entry) as f:
        r = refused(lambda: pio_flash.cmd_factory_reset(args, {}))
    return f.calls, r, f.verified


def chip_of(cmd):
    return cmd[cmd.index("--chip") + 1]


def main():
    print("the helper")
    for mcu in ("esp32", "esp32s3", "esp32c3", "esp32c6", "ESP32C6 "):
        expect(pio_flash.esptool_chip({"mcu": mcu}) == mcu.strip().lower(), "mcu %r -> its own chip" % mcu)
    for bad in (None, "", "nrf52840", "esp32;rm", {"x": 1}):
        expect(pio_flash.esptool_chip({"mcu": bad}) is None, "mcu %r is no chip" % (bad,))
    expect(pio_flash.esptool_chip({}) is None and pio_flash.esptool_chip(None) is None,
           "an entry with no mcu, or no entry, is no chip")

    print("erase-region")
    for mcu in ("esp32s3", "esp32c6", "esp32c3", "esp32"):
        calls, r = erase({"mcu": mcu})
        expect(not r and len(calls) == 1 and chip_of(calls[0]) == mcu,
               "a %s device is erased with --chip %s (got %r)" % (mcu, mcu, calls))
    calls, r = erase({"mcu": "esp32c6"})
    expect("erase-region" in calls[0] and "erase_region" not in calls[0],
           "uses esptool's current subcommand spelling")
    for bad in ({}, {"mcu": "nrf52840"}):
        calls, r = erase(bad)
        expect(r and calls == [], "registry %r: refused, esptool never run" % bad)

    print("factory-reset")
    for mcu in ("esp32c6", "esp32c3", "esp32", None):
        calls, r, verified = factory({"mcu": mcu})
        expect(r and calls == [] and not verified,
               "a %r device is refused before anything touches it" % mcu)

    print("no fixed chip left in an esptool command")
    src = SCRIPT.read_text(encoding="utf-8")
    expect(not re.search(r'"--chip",\s*"esp32', src), 'no `"--chip", "esp32..."` literal in pio-flash.py')

    if FAILURES:
        print("\n%d FAILED" % len(FAILURES))
        return 1
    print("\nall passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
