#!/usr/bin/env python3
"""Every device env must run the version injection script (#2383).

Run: python scripts/check_version_injection.py
Self-test: python scripts/test_offband_version.py (the pure half; this file
needs a resolved PlatformIO config, so it is its own config-lint step).

WHY THIS EXISTS
---------------
Since #2383 `FIRMWARE_VERSION` is the composed Offband-first string, emitted at
build time by `scripts/inject_offband_version.py` into a force-included header.
The role headers keep an `#ifndef FIRMWARE_VERSION` fallback for host test
builds, which run no extra_script.

So an env that does NOT run the injection script compiles and links perfectly
and ships an image reporting `host-v1.17.0`. Nothing fails. That is the shape of
every defect in this family: the surface reports a plausible-looking version
that is not the one the device is running, and it is found months later by
somebody reading a dashboard.

There are ~679 envs across ~114 variant files, and a new board is added by
copying a neighbouring variant's section. Leaving the extra_scripts line out of
one copy is a single-line omission with no symptom, which is precisely what a
config check is for (#199 is the same argument for the NimBLE rule).

Verified at the time of writing: 667 device envs run it; the only 12 that do not
are the `native*` host-test envs, where the fallback is the intended behavior.
"""
import json
import re
import subprocess
import sys

# Host test envs legitimately run no extra_script: `pio test -e native` builds
# src/ directly and the role headers' #ifndef fallback is the point. Matched on
# the documented naming convention rather than a hand-maintained list, so a new
# host env does not need this file edited.
HOST_ENV_RE = re.compile(r"^native(_|$)")

INJECTOR = "inject_offband_version"


def resolve_envs():
    """Every [env:*] section with its resolved options, via PlatformIO itself.

    Resolved, not parsed from the ini: `extra_scripts` is almost always
    inherited from a shared base section (`[esp32_base]` and friends), so
    reading the variant files directly would report nearly every env as missing.
    """
    out = subprocess.run(
        ["pio", "project", "config", "--json-output"],
        capture_output=True, text=True,
    )
    if out.returncode != 0:
        sys.stderr.write(
            "cannot resolve the PlatformIO config; `pio project config` exited "
            "%d:\n%s\n" % (out.returncode, out.stderr[-2000:])
        )
        sys.exit(2)
    return json.loads(out.stdout)


def main():
    data = resolve_envs()
    checked, missing = 0, []
    for section, options in data:
        if not section.startswith("env:"):
            continue
        name = section[len("env:"):]
        if HOST_ENV_RE.match(name):
            continue
        checked += 1
        opts = dict(options)
        scripts = opts.get("extra_scripts") or []
        if isinstance(scripts, str):
            scripts = [scripts]
        if not any(INJECTOR in str(s) for s in scripts):
            missing.append(name)

    if missing:
        sys.stderr.write(
            "%d device env(s) do not run scripts/%s.py, so they would report\n"
            "the role header's host-build fallback instead of the real version\n"
            "(#2383). Add the extra_scripts line to the env or its base section:\n\n"
            % (len(missing), INJECTOR)
        )
        for m in missing:
            sys.stderr.write("  - %s\n" % m)
        return 1

    print("check_version_injection: %d device env(s) run %s.py" % (checked, INJECTOR))
    return 0


if __name__ == "__main__":
    sys.exit(main())
