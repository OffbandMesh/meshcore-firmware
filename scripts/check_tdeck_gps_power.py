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

Once the power goes through `board.gps_power`, the core's `initBasicGPS()` start-then-
stop at boot is a real power cut too, and on tdeck-pro-1 one cut cost the module its
time and satellites: 35 minutes to a fix instead of 13 s (#2364). `PERSISTANT_GPS`
is the core's switch that skips that stop. Dropping it compiles and boots, and every
boot is a cold start.

What it checks
--------------
In `variants/lilygo_tdeck_pro/target.cpp`, with comments removed:
- every `MicroNMEALocationProvider` construction passes `-1` as `pin_en` (the 4th
  argument) and `&board.gps_power` as the power object (the 5th);
- there is at least one, since the variant enables GPS.

In `variants/lilygo_tdeck_pro/platformio.ini`, with `;` comments removed:
- `[LilyGo_TDeck_Pro_hw]` defines `PERSISTANT_GPS` in its build_flags;
- it defines `DEFAULT_GPS_ENABLED=1`, so a fresh install starts On on every build
  (owner, 2026-11-30, #2360), and no section sets it to anything else;
- every `[env:...]` extends that section and pulls in its build_flags, so a new env
  cannot leave the flag behind;
- nothing unflags it.

Fails closed: a missing file, no construction found, or no env found is reported.

Run:  python scripts/check_tdeck_gps_power.py
Exit: 0 clean, 1 on any finding.
"""

import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from check_no_rtc_autodiscover import strip_comments  # noqa: E402

TARGET = os.path.join("variants", "lilygo_tdeck_pro", "target.cpp")
INI = os.path.join("variants", "lilygo_tdeck_pro", "platformio.ini")
POWER_OBJECT = "&board.gps_power"
HW_SECTION = "LilyGo_TDeck_Pro_hw"
HW_FLAGS_REF = "${%s.build_flags}" % HW_SECTION
_PERSIST = re.compile(r"-D\s*PERSISTANT_GPS\b")
_PERSIST_NAME = re.compile(r"\bPERSISTANT_GPS\b")
# Every definition's value: `-D DEFAULT_GPS_ENABLED=1` gives "1", a bare define gives "".
_DEFAULT_ON = re.compile(r"-D\s*DEFAULT_GPS_ENABLED\b(?:=(\S*))?")
_DEFAULT_ON_NAME = re.compile(r"\bDEFAULT_GPS_ENABLED\b")
_SECTION = re.compile(r"^\s*\[([^\]]+)\]\s*$")
# PlatformIO keys can carry dots and dashes (`board_build.partitions`).
_KEY = re.compile(r"^([\w.\-]+)\s*=(.*)$")
# PlatformIO's configparser takes `;` as a comment only at the start of a line or after
# whitespace, so `-D X="a;b"` keeps its value. Match that, not a blind split.
_COMMENT = re.compile(r"(?:^|\s);.*$")
# Every key a define can reach the compiler through.
_FLAG_KEYS = ("build_flags", "build_src_flags")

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


def ini_sections(text):
    """{section: {key: value}} for a PlatformIO ini, `;` comments removed.

    A key's value runs over its indented continuation lines, as PlatformIO reads it.
    """
    sections, cur, key = {}, None, None
    for raw in text.splitlines():
        line = _COMMENT.sub("", raw).rstrip()
        m = _SECTION.match(line)
        if m:
            cur, key = m.group(1).strip(), None
            sections.setdefault(cur, {})
            continue
        if cur is None or not line.strip():
            continue
        km = _KEY.match(line)
        if km and not raw[:1].isspace():
            key = km.group(1)
            sections[cur][key] = km.group(2).strip()
        elif key is not None:
            sections[cur][key] += "\n" + line.strip()
    return sections


def check_ini(text, label=INI):
    """Return findings for the variant's platformio.ini; empty means clean."""
    findings = []
    sections = ini_sections(text)
    hw = sections.get(HW_SECTION)
    if hw is None:
        findings.append("%s: no [%s] section, so PERSISTANT_GPS could not be confirmed"
                        % (label, HW_SECTION))
    else:
        if not _PERSIST.search(hw.get("build_flags", "")):
            findings.append(
                "%s: [%s] does not define PERSISTANT_GPS, so every boot cuts the GPS power "
                "and the module cold-starts" % (label, HW_SECTION))
        if not any(v == "1" for v in _DEFAULT_ON.findall(hw.get("build_flags", ""))):
            findings.append(
                "%s: [%s] does not define DEFAULT_GPS_ENABLED=1, so a fresh install "
                "starts with GPS Off instead of On" % (label, HW_SECTION))
    for name, keys in sections.items():
        for flag_key in _FLAG_KEYS:
            for value in _DEFAULT_ON.findall(keys.get(flag_key, "")):
                if value != "1":
                    findings.append(
                        "[%s] in %s sets DEFAULT_GPS_ENABLED=%s in %s; every T-Deck Pro "
                        "build starts On (=1)" % (name, label, value or "<empty>", flag_key))
    envs = [s for s in sections if s.startswith("env:")]
    if not envs:
        findings.append("%s: no [env:...] found, so no build line could be confirmed" % label)
    for env in envs:
        keys = sections[env]
        if keys.get("extends", "").strip() != HW_SECTION:
            findings.append("[%s] in %s does not extend %s, so it may not get PERSISTANT_GPS"
                            % (env, label, HW_SECTION))
        if HW_FLAGS_REF not in keys.get("build_flags", ""):
            findings.append("[%s] in %s does not pull in %s, so it does not get PERSISTANT_GPS"
                            % (env, label, HW_FLAGS_REF))
    for name, keys in sections.items():
        if _PERSIST_NAME.search(keys.get("build_unflags", "")):
            findings.append("[%s] in %s unflags PERSISTANT_GPS" % (name, label))
        if _DEFAULT_ON_NAME.search(keys.get("build_unflags", "")):
            findings.append("[%s] in %s unflags DEFAULT_GPS_ENABLED" % (name, label))
    return findings


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    findings = []
    for rel, check in ((TARGET, check_source), (INI, check_ini)):
        path = os.path.join(root, rel)
        if not os.path.isfile(path):
            print("FAIL: %s not found" % rel, file=sys.stderr)
            return 1
        with open(path, encoding="utf-8") as f:
            findings += check(f.read())
    if findings:
        print("FAIL: the T-Deck Pro's GPS power path:", file=sys.stderr)
        for line in findings:
            print("  - %s" % line, file=sys.stderr)
        return 1
    print("OK: the T-Deck Pro's GPS provider holds no enable pin and powers through %s; "
          "every env keeps PERSISTANT_GPS and starts On." % POWER_OBJECT)
    return 0


if __name__ == "__main__":
    sys.exit(main())
