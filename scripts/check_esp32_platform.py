#!/usr/bin/env python
"""Offband #2304: every ESP32 env builds on one platform, with library archiving on.

Why this exists
---------------
Until #2302 the tree ran two ESP32 frameworks at once: `[esp32_base]` pinned
espressif32 6.11.0 (Arduino 2.0.17) and `[esp32c6_base]` overrode it with pioarduino
53 (Arduino 3.1.3). Nothing stopped an env from setting its own `platform`, so the
split went unnoticed until code that built on one failed on the other. #2302 moved
every ESP32 env to one pin; this keeps it there.

It also checks library archiving. pioarduino turns `lib_archive` OFF unless the
project sets it, and an unarchived library links every object whether anything calls
it or not: 81.5 KB on the C6 repeater. One env setting `lib_archive = no` would bring
that back for that env without a build error.

What it checks, on the resolved config (`pio project config --json-output`)
--------------------------------------------------------------------------
1. `[esp32_base]` sets a platform, and that platform is a versioned pioarduino release.
2. Every env whose platform names espressif32 resolves to exactly that platform.
3. Every such env resolves `lib_archive` to yes.
4. At least one env is an ESP32 env, so the check is about something.

Anything it can't confirm is a failure: a config it can't read, a missing section,
a platform with no version it can read.

Exit: 0 clean, 1 on any finding, 2 if the config can't be read.
"""

import json
import re
import subprocess
import sys

PIOARDUINO = re.compile(
    r"^https://github\.com/pioarduino/platform-espressif32/releases/download/([^/\s]+)/platform-espressif32\.zip$")

TRUE_VALUES = {"yes", "true", "1", "on"}


def flatten(value):
    """Resolved options come back as either a string or a list of strings."""
    if value is None:
        return ""
    if isinstance(value, (list, tuple)):
        return "\n".join(str(v) for v in value)
    return str(value)


def is_esp32_platform(platform):
    """Any platform string that names espressif32: the registry name, a URL, a fork."""
    return "espressif32" in platform.lower()


def check_config(config):
    """config: the parsed `pio project config --json-output` list of [section, options].
    Returns a list of human-readable findings; empty means clean."""
    sections = {name: dict(opts) for name, opts in config}

    base = sections.get("esp32_base")
    if base is None:
        return ["[esp32_base] is missing, so there is no pinned ESP32 platform to check against"]
    pinned = flatten(base.get("platform")).strip()
    if not pinned:
        return ["[esp32_base] sets no platform"]
    findings = []
    if not PIOARDUINO.match(pinned):
        # Keep going: the per-env findings below still say which envs disagree with it.
        findings.append("[esp32_base] platform %r is not a versioned pioarduino release URL" % pinned)
    esp32_envs = 0
    for name, opts in sorted(sections.items()):
        if not name.startswith("env:"):
            continue
        platform = flatten(opts.get("platform")).strip()
        if not is_esp32_platform(platform):
            continue
        esp32_envs += 1
        env = name[4:]
        if platform != pinned:
            findings.append("%s: platform %r, not the pinned %r" % (env, platform, pinned))
        archive = flatten(opts.get("lib_archive")).strip().lower()
        if archive not in TRUE_VALUES:
            findings.append("%s: lib_archive is %r, not yes" % (env, archive or "(unset)"))

    if esp32_envs == 0:
        findings.append("no env uses an espressif32 platform, so the check found nothing to check")
    return findings


def main():
    try:
        raw = subprocess.check_output(["pio", "project", "config", "--json-output"],
                                      stderr=subprocess.STDOUT)
        config = json.loads(raw.decode("utf-8", "replace"))
    except (subprocess.CalledProcessError, OSError, ValueError) as exc:
        out = getattr(exc, "output", b"")
        if isinstance(out, bytes):
            out = out.decode("utf-8", "replace")
        print("ERROR: could not read PlatformIO config:\n%s" % (out or exc))
        return 2

    findings = check_config(config)
    if findings:
        print("FAIL: every ESP32 env must build on the one pinned platform, with lib_archive = yes.\n")
        for f in findings:
            print("  " + f)
        print("\nSet the platform in [esp32_base] only, and don't turn lib_archive off in an env.")
        return 1
    sections = {name: dict(opts) for name, opts in config}
    count = sum(1 for n, o in sections.items()
                if n.startswith("env:") and is_esp32_platform(flatten(o.get("platform"))))
    print("OK  %d ESP32 envs on %s, lib_archive = yes"
          % (count, PIOARDUINO.match(flatten(sections["esp32_base"]["platform"]).strip()).group(1)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
