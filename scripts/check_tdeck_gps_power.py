#!/usr/bin/env python
"""Offband #2359: the T-Deck Pro's GPS provider must never hold the enable pin.

Why this exists
---------------
On the T-Deck Pro the MIA-M10Q's RX is GPIO43, which is also U0TXD: the boot ROM
and the log mirror transmit on it. `MicroNMEALocationProvider` drives `pin_en` in
its constructor, during static init and before any board setup, and its `stop()`
cuts `pin_en` with GPIO43 still attached. Either one drives a pin into a module
that is unpowered, which the data sheet forbids in hardware backup.

So the T-Deck target builds the provider with `pin_en = -1` and hands the power to
`board.gps_power`, which detaches and holds both pads before it cuts the supply
(plan §3.2). Passing `GPS_EN` or `PIN_GPS_EN` back compiles, boots and passes every
other check. The board just back-feeds its GPS each time it turns it off. Nothing
else would catch it.

What it checks
--------------
In `variants/lilygo_tdeck_pro/target.cpp`, with comments removed:
- every `MicroNMEALocationProvider` construction passes `-1` as `pin_en` (the 4th
  argument) and `&board.gps_power` as the power object (the 5th);
- there is at least one, since the variant enables GPS.

Fails closed: a missing file, or no construction found, is reported.

Run:  python scripts/check_tdeck_gps_power.py
Exit: 0 clean, 1 on any finding.
"""

import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from check_no_rtc_autodiscover import strip_comments  # noqa: E402

TARGET = os.path.join("variants", "lilygo_tdeck_pro", "target.cpp")
POWER_OBJECT = "&board.gps_power"

# Every construction, however it is written: `T name(args);`, `T name{args};`,
# `T name = T(args);`, `new T(args)`, `T(args)` as an argument. A bare type name with
# no argument list (`extern T nmea;`, `T& ref = ...`) is not a construction.
_CTOR = re.compile(r"\bMicroNMEALocationProvider\b\s*(?:\w+\s*)?([({])")
_CLOSE = {"(": ")", "{": "}"}


def ctor_args(body, open_at):
    """The text between the bracket at open_at and its match, or None if unclosed."""
    want, depth = _CLOSE[body[open_at]], 0
    for i in range(open_at, len(body)):
        ch = body[i]
        if ch in "({[":
            depth += 1
        elif ch in ")}]":
            depth -= 1
            if depth == 0:
                return body[open_at + 1:i] if ch == want else None
    return None


def split_args(text):
    """Split a call's arguments on top-level commas."""
    args, depth, cur = [], 0, []
    for ch in text:
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        if ch == "," and depth == 0:
            args.append("".join(cur).strip())
            cur = []
        else:
            cur.append(ch)
    if "".join(cur).strip():
        args.append("".join(cur).strip())
    return args


def check_source(text, label=TARGET):
    """Return a list of findings for one target.cpp's text; empty means clean."""
    findings = []
    body = strip_comments(text)
    found = 0
    for m in _CTOR.finditer(body):
        found += 1
        line = body.count("\n", 0, m.start()) + 1
        inner = ctor_args(body, m.start(1))
        if inner is None:
            findings.append("%s:%d: a MicroNMEALocationProvider construction could not be "
                            "parsed, so its pins could not be confirmed" % (label, line))
            continue
        args = split_args(inner)
        if len(args) < 4:
            findings.append(
                "%s:%d: MicroNMEALocationProvider takes its default pin_en (GPS_EN); "
                "pass -1 so the provider never drives the enable pin" % (label, line))
            continue
        if args[3].replace(" ", "") not in ("-1", "(-1)"):
            findings.append(
                "%s:%d: pin_en is %r; it must be -1, the power goes through %s"
                % (label, line, args[3], POWER_OBJECT))
        if len(args) < 5 or args[4].replace(" ", "") != POWER_OBJECT:
            findings.append(
                "%s:%d: the power object is %r; it must be %s, or nothing turns the GPS "
                "off safely" % (label, line, args[4] if len(args) > 4 else None, POWER_OBJECT))
    if found == 0:
        findings.append(
            "%s: no MicroNMEALocationProvider construction found, so nothing about the "
            "GPS power could be confirmed" % label)
    return findings


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    path = os.path.join(root, TARGET)
    if not os.path.isfile(path):
        print("FAIL: %s not found" % TARGET, file=sys.stderr)
        return 1
    with open(path, encoding="utf-8") as f:
        findings = check_source(f.read())
    if findings:
        print("FAIL: the T-Deck Pro's GPS power path:", file=sys.stderr)
        for line in findings:
            print("  - %s" % line, file=sys.stderr)
        return 1
    print("OK: the T-Deck Pro's GPS provider holds no enable pin and powers through %s."
          % POWER_OBJECT)
    return 0


if __name__ == "__main__":
    sys.exit(main())
