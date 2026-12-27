#!/usr/bin/env python3
"""Offband #2665: which variants keep their big tables in PSRAM.

Why this exists
---------------
`OFFBAND_TABLES_IN_PSRAM=1` moves the companion's contact table, its sort index
and the offline queue (about 111 KB) from internal RAM to PSRAM
(src/helpers/TableStorage.h). On the color T-Deck that is what lets BLE, the GUI
and both LVGL draw buffers fit.

It is turned on per variant, only where a unit's PSRAM has been confirmed. If an
image doesn't find PSRAM at run time, the tables fall back to internal RAM in
one large block, and that fallback has not been tested on every board. About
twenty board definitions set BOARD_HAS_PSRAM, including boards we own no unit
of, so the flag is never inferred from it.

Two edits would quietly break that, and neither fails a build:

* a variant not on the list turns the flag on (copied from a neighbor's ini);
* an env on a listed variant sets its own build_flags without the variant's
  base section and loses the flag, so that image gets its internal RAM back
  in fixed arrays and the GUI's second draw buffer stops fitting again.

To add a variant: confirm its PSRAM on a unit (esptool's chip read, or the boot
log's psram free=), add it to ALLOWED with the evidence, and add the flag to its
base section.

The RESOLVED config is checked (not the .ini text), as check_no_exceptions.py
does, because flags arrive through `extends` and ${...} chains.

Run from the repo root:  python scripts/check_psram_tables.py
Exit: 0 clean, 1 on any finding, 2 if the config could not be read.
"""

import json
import subprocess
import sys

FLAG = "OFFBAND_TABLES_IN_PSRAM"

# Variant directory -> where its PSRAM was confirmed.
ALLOWED = {
    "lilygo_tdeck": "8 MB octal; boot logs on tdeck-plus-1, 2026-12-26",
    "lilygo_tdeck_pro": "8 MB quad; boot logs on tdeck-pro-1, 2026-11-09",
    "heltec_v4": "V4-R2, 2 MB quad; esptool chip read, 2026-10-06",
    "heltec_v4_r8": "V4-R8, 8 MB octal; esptool chip read",
    "heltec_rc32": "RC32, 8 MB octal; esptool chip read on rc32-bench-1",
    "xiao_s3": "8 MB octal per Seeed; bench unit xiao-bench-1 owned, chip read pending",
    "xiao_s3_wio": "same XIAO ESP32-S3 module as xiao_s3",
}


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


def variant_of(flags):
    """The variants/<dir> an env includes first, or None."""
    for i, t in enumerate(flags):
        path = None
        if t == "-I" and i + 1 < len(flags):
            path = flags[i + 1]
        elif t.startswith("-I") and len(t) > 2:
            path = t[2:]
        if path:
            path = path.replace("\\", "/")
            while path.startswith("./"):
                path = path[2:]
            parts = path.strip("/").split("/")
            if len(parts) >= 2 and parts[0] == "variants":
                return parts[1]
    return None


def flag_value(flags):
    """The value the env gives FLAG (last one wins, as with the compiler), or None."""
    value = None
    for i, t in enumerate(flags):
        d = None
        if t == "-D" and i + 1 < len(flags):
            d = flags[i + 1]
        elif t.startswith("-D") and len(t) > 2:
            d = t[2:]
        elif t == "-U" and i + 1 < len(flags) and flags[i + 1] == FLAG:
            value = None
            continue
        elif t == "-U" + FLAG:
            value = None
            continue
        if d is None:
            continue
        name, _, val = d.partition("=")
        if name == FLAG:
            value = val if val else "1"
    return value


def evaluate(config, allowed=None):
    """Return (checked, findings) for a `pio project config --json-output` list."""
    allowed = ALLOWED if allowed is None else allowed
    findings, checked = [], 0
    seen_variants = set()
    for section, options in config:
        if not section.startswith("env:"):
            continue
        opts = dict(options)
        # Firmware images only: native host-test envs borrow variant include paths.
        if "espressif32" not in flatten(opts.get("platform")):
            continue
        name = section[4:]
        flags = tokens(opts.get("build_flags"))
        variant = variant_of(flags)
        value = flag_value(flags)
        checked += 1
        # Only a plain integer means what it looks like. The preprocessor reads
        # `false` (and any other identifier) as 0, so =false or =off would look
        # on here and be off in the build.
        if value is not None and not value.lstrip("+-").isdigit():
            findings.append(
                "%s: %s=%s is not a number; use 1 or 0." % (name, FLAG, value))
            continue
        on = value is not None and int(value) != 0
        if variant in allowed:
            seen_variants.add(variant)
            if not on:
                findings.append(
                    "%s: variant %s keeps its tables in PSRAM, but this env doesn't set %s=1. "
                    "An env's own build_flags must start from the variant's base section."
                    % (name, variant, FLAG))
        elif on:
            findings.append(
                "%s: sets %s but variant %s is not on the confirmed-PSRAM list in "
                "scripts/check_psram_tables.py. Confirm a unit's PSRAM first, then add it."
                % (name, FLAG, variant or "(none)"))
    for variant in sorted(set(allowed) - seen_variants):
        findings.append("%s is on the list but no env builds it; the list is stale." % variant)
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
        print("FAIL: no ESP32 env found, so nothing was checked.")
        return 1
    if findings:
        for f in findings:
            print("FAIL  " + f)
        print("%d finding(s) across %d env(s)." % (len(findings), checked))
        return 1
    print("OK: %d ESP32 env(s); PSRAM tables only on the %d confirmed variants, and on all their envs."
          % (checked, len(ALLOWED)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
