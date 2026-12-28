#!/usr/bin/env python3
"""Offband #2761 (A9): no firmware env boots above its own TX maximum.

Why this exists
---------------
A board that sets MAX_LORA_TX_POWER has a hardware reason for it: Station G2
(19, "max output without burning out the PA"), Meshnology W12 (4, a GC1109
front end that saturates at 3-4 dBm), the Wio Tracker L1 Pro 1W (22 on its
table's user scale). A9 makes every save path and the radio wrapper keep a
request at or under that maximum. One path doesn't go through either: the
radio's begin() applies LORA_TX_POWER at boot straight to the chip. So an env
whose LORA_TX_POWER is above its MAX_LORA_TX_POWER would boot above the limit
the rest of the firmware enforces, and nothing at run time would catch it.

This check fails any such env. Envs that set no MAX_LORA_TX_POWER are skipped:
they have no hardware limit to break.

The RESOLVED config is checked (not the .ini text), as check_psram_tables.py
does, because flags arrive through `extends` and ${...} chains.

Run from the repo root:  python scripts/check_tx_power_max.py
Exit: 0 clean, 1 on any finding, 2 if the config could not be read.
"""

import json
import subprocess
import sys

DEFAULT = "LORA_TX_POWER"
MAXIMUM = "MAX_LORA_TX_POWER"


def flatten(value):
    if value is None:
        return ""
    if isinstance(value, (list, tuple)):
        return "\n".join(str(v) for v in value)
    return str(value)


def tokens(value):
    out = []
    for line in flatten(value).splitlines():
        out.extend(line.split(";", 1)[0].split())
    return out


def defines(flags):
    """name -> value for every -D, last one wins and -U removes, as for the compiler."""
    out = {}
    for i, t in enumerate(flags):
        d = None
        if t == "-D" and i + 1 < len(flags):
            d = flags[i + 1]
        elif t.startswith("-D") and len(t) > 2:
            d = t[2:]
        elif t == "-U" and i + 1 < len(flags):
            out.pop(flags[i + 1], None)
            continue
        elif t.startswith("-U") and len(t) > 2:
            out.pop(t[2:], None)
            continue
        if d is None:
            continue
        name, _, val = d.partition("=")
        out[name] = val if val else "1"
    return out


def as_int(value):
    v = value.strip()
    if v.lstrip("+-").isdigit():
        return int(v)
    return None


def evaluate(config):
    """Return (checked, findings) for a `pio project config --json-output` list."""
    findings, checked = [], 0
    for section, options in config:
        if not section.startswith("env:"):
            continue
        opts = dict(options)
        # Firmware images only: native host-test envs set their own test values.
        if flatten(opts.get("platform")).strip() == "native":
            continue
        name = section[4:]
        d = defines(tokens(opts.get("build_flags")))
        # build_unflags strips a flag before the compiler sees it, so a -D NAME
        # (with any value) listed there is not defined for the build.
        for gone in defines(tokens(opts.get("build_unflags"))):
            d.pop(gone, None)
        if MAXIMUM not in d:
            continue
        checked += 1
        maximum = as_int(d[MAXIMUM])
        if maximum is None:
            findings.append("%s: %s=%s is not a plain integer; the boot check can't read it."
                            % (name, MAXIMUM, d[MAXIMUM]))
            continue
        if DEFAULT not in d:
            findings.append("%s: sets %s=%d but no %s, so its boot power is unknown here."
                            % (name, MAXIMUM, maximum, DEFAULT))
            continue
        default = as_int(d[DEFAULT])
        if default is None:
            findings.append("%s: %s=%s is not a plain integer; the boot check can't read it."
                            % (name, DEFAULT, d[DEFAULT]))
            continue
        if default > maximum:
            findings.append("%s: boots at %s=%d, above its own %s=%d. begin() applies the boot "
                            "value without the limit, so this board would start above it."
                            % (name, DEFAULT, default, MAXIMUM, maximum))
    return checked, findings


def load_config():
    raw = subprocess.check_output(["pio", "project", "config", "--json-output"],
                                  stderr=subprocess.STDOUT)
    return json.loads(raw.decode("utf-8", "replace"))


def main():
    try:
        config = load_config()
    except (subprocess.CalledProcessError, OSError, ValueError) as exc:
        out = getattr(exc, "output", b"")
        if isinstance(out, bytes):
            out = out.decode("utf-8", "replace")
        print("ERROR: could not read PlatformIO config:\n%s" % (out or exc))
        return 2
    checked, findings = evaluate(config)
    if checked == 0:
        print("FAIL: no env sets %s, so nothing was checked." % MAXIMUM)
        return 1
    if findings:
        for f in findings:
            print("FAIL  " + f)
        print("%d finding(s) across %d env(s)." % (len(findings), checked))
        return 1
    print("OK: %d env(s) set %s, and none boots above it." % (checked, MAXIMUM))
    return 0


if __name__ == "__main__":
    sys.exit(main())
