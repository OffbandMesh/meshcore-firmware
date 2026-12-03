#!/usr/bin/env python
"""Offband #2391: every ESP32 repeater, room server and sensor compiles Wi-Fi OTA.

Why this exists
---------------
`src/helpers/ESP32Board.cpp` compiles the OTA server only
`#if defined(ADMIN_PASSWORD) && !defined(DISABLE_WIFI_OTA)`. Upstream set
`DISABLE_WIFI_OTA=1` on every C6 board on the first day of C6 support, with no
reason given, and our C6 variants copied it. So until #2391 no C6 repeater or room
server could be updated over the air, while every classic, S3 and C3 one could.
Nothing failed: `start ota` just replied `Error` on the bench.

Turning the flag off is not enough by itself. An env whose `lib_deps` lack the OTA
libraries fails to compile (`AsyncTCP.h: No such file`), so both are checked.

What it checks, on the resolved config (`pio project config --json-output`)
--------------------------------------------------------------------------
For every env whose platform names espressif32 and whose build flags define
`ADMIN_PASSWORD` (the roles the OTA server is for):
1. No build flag defines `DISABLE_WIFI_OTA`, unless `build_unflags` removes it.
2. Its `lib_deps` hold the OTA libraries `[esp32_ota]` names: ESPAsyncWebServer
   and AsyncElegantOTA.
And at least one env is checked, so the check is about something.

It reads flag NAMES only and never prints a flag's value: `ADMIN_PASSWORD` can come
from the per-host secrets file.

Exit: 0 clean, 1 on any finding, 2 if the config can't be read.
"""

import json
import re
import subprocess
import sys

DEFINE = r"-D\s*%s(?:=|\s|$)"
OTA_LIBS = ("ESPAsyncWebServer", "AsyncElegantOTA")


def flatten(value):
    """Resolved options come back as either a string or a list of strings."""
    if value is None:
        return ""
    if isinstance(value, (list, tuple)):
        return "\n".join(str(v) for v in value)
    return str(value)


def defines(flags, name):
    """True when the build flags define `name`, with or without a value or a space."""
    return re.search(DEFINE % re.escape(name), flags) is not None


def check_config(config):
    """config: the parsed `pio project config --json-output` list of [section, options].
    Returns (findings, envs checked)."""
    findings = []
    checked = 0
    for name, opts in config:
        if not name.startswith("env:"):
            continue
        opts = dict(opts)
        if "espressif32" not in flatten(opts.get("platform")).lower():
            continue
        flags = flatten(opts.get("build_flags"))
        if not defines(flags, "ADMIN_PASSWORD"):
            continue
        checked += 1
        env = name[4:]
        if defines(flags, "DISABLE_WIFI_OTA") and "DISABLE_WIFI_OTA" not in flatten(opts.get("build_unflags")):
            findings.append("%s: DISABLE_WIFI_OTA is defined, so this env has no Wi-Fi OTA" % env)
        deps = flatten(opts.get("lib_deps"))
        missing = [lib for lib in OTA_LIBS if lib not in deps]
        if missing:
            findings.append("%s: lib_deps lack %s; add ${esp32_ota.lib_deps}" % (env, " and ".join(missing)))
    if checked == 0:
        findings.append("no ESP32 env defines ADMIN_PASSWORD, so the check found nothing to check")
    return findings, checked


def main():
    try:
        raw = subprocess.check_output(["pio", "project", "config", "--json-output"],
                                      stderr=subprocess.STDOUT)
        config = json.loads(raw.decode("utf-8", "replace"))
    except (subprocess.CalledProcessError, OSError, ValueError) as exc:
        out = getattr(exc, "output", b"")
        if isinstance(out, bytes):
            out = out.decode("utf-8", "replace")
        # A failed parse can echo config lines; print only the error lines.
        tail = [l for l in (out or str(exc)).splitlines() if "-D" not in l][-10:]
        print("ERROR: could not read PlatformIO config:\n%s" % "\n".join(tail))
        return 2

    findings, checked = check_config(config)
    if findings:
        print("FAIL: every ESP32 repeater, room server and sensor must compile Wi-Fi OTA.\n")
        for f in findings:
            print("  " + f)
        print("\nDon't set DISABLE_WIFI_OTA on a board, and list ${esp32_ota.lib_deps} in each such env.")
        return 1
    print("OK  %d ESP32 envs with ADMIN_PASSWORD, all compiling Wi-Fi OTA" % checked)
    return 0


if __name__ == "__main__":
    sys.exit(main())
