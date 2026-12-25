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
- `[LilyGo_TDeck_Pro_hw]` defines everything in REQUIRED in its build_flags:
  `PERSISTANT_GPS`; `DEFAULT_GPS_ENABLED=1`, so a fresh install starts On on every
  build (owner, 2026-11-30, #2360); since #2362 `ENV_INCLUDE_GPS=1`,
  `OFFBAND_GPS_POWER_SAVE`, `GPS_BAUD_RATE=38400` and `PIN_GPS_TX=44`; and since
  #2627 `OFFBAND_GPS_PROBE_ATTEMPT_MS=180000` and `OFFBAND_GPS_PROGRESS_CAP_MS=300000`,
  the Power save try length a cold-starting module needs;
- no section sets one of the valued flags to anything else, in build_flags or
  build_src_flags, and nothing unflags any of them;
- no section defines `PIN_GPS_RX` (FORBIDDEN): in MeshCore's naming that is the
  module's RX, the ESP32's TX to it, GPIO43, the boot ROM's and log mirror's TX;
- every `[env:...]` extends that section and pulls in its build_flags, so a new env
  cannot leave a flag behind.

In the variant's own sources (`.h`, `.cpp`), with comments removed: no `#define
PIN_GPS_RX`.

In `target.cpp`: an `#if ... defined(NAME)` / `#error` guard for every REQUIRED and
FORBIDDEN flag, so the compiler refuses a build that got a flag wrong from anywhere,
including places no config reader sees (an extra_script's CPPDEFINES, a response
file, a forced `-include`).

In PlatformIO's own resolved config (`pio project config`), for every
`env:LilyGo_TDeck_Pro_*`: the same REQUIRED and FORBIDDEN rules on the flags the
build actually gets, after extends, `${...}` and every extra_configs file (the root
ini, the host-local ini). A flag put in some other file cannot slip past.

Fails closed: a missing file, no construction found, no env found, no variant
source found, or PlatformIO unable to resolve the config is reported.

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
VARIANT_DIR = os.path.join("variants", "lilygo_tdeck_pro")

# What the shared hardware section must define, the value it must have (None: defined
# at all), and what a build without it does. Every env gets these from that section, and
# no section may set another value or unflag them (#2362).
REQUIRED = (
    ("PERSISTANT_GPS", None, "every boot cuts the GPS power and the module cold-starts"),
    ("DEFAULT_GPS_ENABLED", "1", "a fresh install starts with GPS Off instead of On"),
    ("ENV_INCLUDE_GPS", "1", "the GPS is not built at all"),
    ("OFFBAND_GPS_POWER_SAVE", None, "Power save is not built and the GPS row cannot offer it"),
    ("GPS_BAUD_RATE", "38400", "auto-baud tries another rate before the module's 38400"),
    ("PIN_GPS_TX", "44", "the module's TX (GPIO44) is not read as the GPS line"),
    ("OFFBAND_GPS_PROBE_ATTEMPT_MS", "180000",
     "a Power save retry gets 90 s, ends before a cold start can fix, and never recovers (#2627)"),
    ("OFFBAND_GPS_PROGRESS_CAP_MS", "300000",
     "a Power save try that is acquiring is cut off at its window (#2627)"),
)
# PIN_GPS_RX is the MODULE's RX in MeshCore's naming: the ESP32's TX to it, GPIO43. That
# pad is U0TXD, the boot ROM's and the log mirror's TX (plan P6). Defined anywhere, the
# core drives it as a GPS line and the side-port log goes dark.
FORBIDDEN = (("PIN_GPS_RX", "GPIO43 is the boot ROM's and the log mirror's TX; defined, "
                            "the core drives it as the GPS line and the side-port log goes dark"),)


def _define(name):
    """Every definition of `name` in a flags value: `-D X=1` gives "1", a bare `-D X` gives ""."""
    return re.compile(r"-D\s*%s\b(?:=(\S*))?" % re.escape(name))


def _named(name):
    return re.compile(r"\b%s\b" % re.escape(name))


# A `#define PIN_GPS_RX` in a variant header or source reaches the core too.
_HASH_DEFINE = re.compile(r"^\s*#\s*define\s+(\w+)", re.M)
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
        findings.append("%s: no [%s] section, so the GPS flags could not be confirmed"
                        % (label, HW_SECTION))
    else:
        hw_flags = hw.get("build_flags", "")
        for flag, want, without in REQUIRED:
            values = _define(flag).findall(hw_flags)
            if not values or (want is not None and want not in values):
                findings.append("%s: [%s] does not define %s%s, so %s"
                                % (label, HW_SECTION, flag, "" if want is None else "=" + want,
                                   without))
    for name, keys in sections.items():
        for flag_key in _FLAG_KEYS:
            flags = keys.get(flag_key, "")
            for flag, want, _ in REQUIRED:
                if want is None:
                    continue
                for value in _define(flag).findall(flags):
                    if value != want:
                        findings.append(
                            "[%s] in %s sets %s=%s in %s; every T-Deck Pro build needs =%s"
                            % (name, label, flag, value or "<empty>", flag_key, want))
            for flag, why in FORBIDDEN:
                if _define(flag).search(flags):
                    findings.append("[%s] in %s defines %s in %s: %s"
                                    % (name, label, flag, flag_key, why))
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
        for flag, _, _ in REQUIRED:
            if _named(flag).search(keys.get("build_unflags", "")):
                findings.append("[%s] in %s unflags %s" % (name, label, flag))
    return findings


def _guard(name):
    """`#if ... defined(NAME) ...` with an `#error` as the very next line."""
    return re.compile(r"^[ \t]*#[ \t]*if\b[^\n]*\bdefined[ \t]*\([ \t]*%s[ \t]*\)[^\n]*\n[ \t]*#[ \t]*error\b"
                      % re.escape(name), re.M)


def check_guards(text, label=TARGET):
    """target.cpp must carry a compile-time #error guard for every REQUIRED and FORBIDDEN
    flag. The compiler sees defines no config reader can (an extra_script's CPPDEFINES,
    a response file, a forced -include), so it is the last word (#2362)."""
    body = strip_comments(text)
    names = [f for f, _, _ in REQUIRED] + [f for f, _ in FORBIDDEN]
    return ["%s: no compile-time #error guard for %s, so a define from a file no check "
            "reads would build" % (label, n) for n in names if not _guard(n).search(body)]


TDECK_ENV_PREFIX = "env:LilyGo_TDeck_Pro_"


def _joined(value):
    """A resolved option, a list of lines or one string, as one string."""
    if value is None:
        return ""
    return " ".join(value) if isinstance(value, list) else str(value)


def check_resolved(config, label="pio project config"):
    """Findings for PlatformIO's own resolved config, `pio project config --json-output`.

    This is the build as PlatformIO will run it: extends followed, `${...}` expanded,
    and every extra_configs file merged in, the root platformio.ini, a host-local ini
    and whatever else is listed. The text checks above read one file; this one cannot
    be bypassed by putting a flag in another (#2362). For a flag defined twice, the
    compiler takes the last, so the last is what counts.
    """
    findings, envs = [], 0
    for section, options in config:
        if not section.startswith(TDECK_ENV_PREFIX):
            continue
        envs += 1
        o = dict(options)
        flags = _joined(o.get("build_flags"))
        src = _joined(o.get("build_src_flags"))
        unflags = _joined(o.get("build_unflags"))
        for flag, want, without in REQUIRED:
            values = _define(flag).findall(flags)
            if not values:
                findings.append("[%s] (%s) does not get %s, so %s" % (section, label, flag, without))
            elif want is not None and values[-1] != want:
                findings.append("[%s] (%s) builds with %s=%s; it must be =%s"
                                % (section, label, flag, values[-1] or "<empty>", want))
            for value in _define(flag).findall(src):
                if want is not None and value != want:
                    findings.append("[%s] (%s) sets %s=%s in build_src_flags; it must be =%s"
                                    % (section, label, flag, value or "<empty>", want))
            if _named(flag).search(unflags):
                findings.append("[%s] (%s) unflags %s" % (section, label, flag))
        for flag, why in FORBIDDEN:
            if _define(flag).search(flags + " " + src):
                findings.append("[%s] (%s) defines %s: %s" % (section, label, flag, why))
    if envs == 0:
        findings.append("%s: no [%s...] env found, so no build line could be confirmed"
                        % (label, TDECK_ENV_PREFIX))
    return findings


def resolved_config(root):
    """PlatformIO's resolved config for the project at root, or raise with why not."""
    import json
    import shutil
    import subprocess
    pio = shutil.which("pio") or shutil.which("platformio")
    if not pio:
        raise RuntimeError("PlatformIO (pio) not found; the resolved build could not be checked")
    out = subprocess.run([pio, "project", "config", "--json-output"], cwd=root,
                         capture_output=True, text=True)
    if out.returncode != 0:
        raise RuntimeError("pio project config failed: %s" % (out.stderr or out.stdout)[-400:])
    return json.loads(out.stdout)


def check_variant_defines(files):
    """Findings for {path: text} of the variant's sources: none may #define a FORBIDDEN pin."""
    findings = []
    for path, text in sorted(files.items()):
        body = strip_comments(text)
        for m in _HASH_DEFINE.finditer(body):
            for flag, why in FORBIDDEN:
                if m.group(1) == flag:
                    line = body.count("\n", 0, m.start()) + 1
                    findings.append("%s:%d: #define %s: %s" % (path, line, flag, why))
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
    with open(os.path.join(root, TARGET), encoding="utf-8") as f:
        findings += check_guards(f.read())
    sources = {}
    vdir = os.path.join(root, VARIANT_DIR)
    for name in os.listdir(vdir):
        if name.endswith((".h", ".hpp", ".cpp", ".c")):
            with open(os.path.join(vdir, name), encoding="utf-8") as f:
                sources[os.path.join(VARIANT_DIR, name)] = f.read()
    if not sources:
        findings.append("%s: no sources found, so PIN_GPS_RX could not be confirmed absent"
                        % VARIANT_DIR)
    findings += check_variant_defines(sources)
    try:
        findings += check_resolved(resolved_config(root))
    except (RuntimeError, ValueError) as e:   # fail closed: an unchecked build is a finding
        findings.append(str(e))
    if findings:
        print("FAIL: the T-Deck Pro's GPS power path:", file=sys.stderr)
        for line in findings:
            print("  - %s" % line, file=sys.stderr)
        return 1
    print("OK: the T-Deck Pro's GPS provider holds no enable pin and powers through %s; "
          "every env gets %s, and nothing defines %s."
          % (POWER_OBJECT, ", ".join(f if v is None else "%s=%s" % (f, v) for f, v, _ in REQUIRED),
             ", ".join(f for f, _ in FORBIDDEN)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
