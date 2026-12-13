#!/usr/bin/env python
"""Offband #2435: `ota end` and `ota status` are on every CommonCLI build.

Why this exists
---------------
`start ota` opens an open Wi-Fi network (`MeshCore-OTA`) with an upload page.
`ota end` is the way to shut it short of a reboot. Until #2435 both `ota end` and
`ota status` sat inside `#ifdef ENABLE_WIFI_TELEMETRY` in
src/helpers/CommonCLI.cpp, which only the Wi-Fi telemetry repeaters define. On
every other repeater, room server and sensor, `ota end` replied
`Unknown command` and the open network stayed up until a reboot. Found on the
Photon-1W bench (#2207).

What it checks
--------------
It reads CommonCLI.cpp with a stack of the open preprocessor conditions
(#if, #ifdef, #ifndef, #elif, #else, #endif). Each of the two handlers,
`memcmp(command, "ota end", ...)` and `memcmp(command, "ota status", ...)`,
must exist, and must not sit under any condition naming ENABLE_WIFI_TELEMETRY.
An #else of such a condition counts as naming it.

Exit: 0 clean, 1 on any finding, 2 if the file can't be read.
"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CLI = os.path.join(ROOT, "src", "helpers", "CommonCLI.cpp")
GATE = "ENABLE_WIFI_TELEMETRY"
VERBS = ("ota end", "ota status")
DIRECTIVE = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)$")


def check_source(text):
    """Returns a list of findings for CommonCLI.cpp source text."""
    stack = []          # condition text of each open #if level
    found = {v: [] for v in VERBS}
    findings = []
    for n, line in enumerate(text.splitlines(), 1):
        m = DIRECTIVE.match(line)
        if m:
            kind, rest = m.group(1), m.group(2).split("//")[0].strip()
            if kind in ("if", "ifdef", "ifndef"):
                stack.append(rest)
            elif kind == "elif":
                if stack:
                    # The branch still depends on the original condition being false.
                    stack[-1] = stack[-1] + " / elif " + rest
            elif kind == "else":
                if stack:
                    stack[-1] = "else of " + stack[-1]
            elif kind == "endif":
                if stack:
                    stack.pop()
            continue
        for verb in VERBS:
            if re.search(r'memcmp\s*\(\s*command\s*,\s*"%s"' % re.escape(verb), line):
                found[verb].append(n)
                gated = [c for c in stack if GATE in c]
                if gated:
                    findings.append('line %d: "%s" is under "#if %s", so builds without %s have no %s'
                                    % (n, verb, gated[0], GATE, verb))
    for verb in VERBS:
        if not found[verb]:
            findings.append('no handler for "%s" in CommonCLI.cpp' % verb)
    return findings


def main():
    try:
        with open(CLI, encoding="utf-8", errors="replace") as fh:
            text = fh.read()
    except OSError as exc:
        print("ERROR: can't read %s: %s" % (CLI, exc))
        return 2
    findings = check_source(text)
    if findings:
        print("FAIL: `ota end` and `ota status` must be on every CommonCLI build.\n")
        for f in findings:
            print("  " + f)
        print("\nKeep them outside any #if on %s (see #2435)." % GATE)
        return 1
    print("OK  `ota end` and `ota status` are outside every %s block" % GATE)
    return 0


if __name__ == "__main__":
    sys.exit(main())
