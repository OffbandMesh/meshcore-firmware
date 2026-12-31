#!/usr/bin/env python
"""Offband #2855: the vibration motor is reached only through the alert decision.

Why this exists
---------------
On the MeshTracker X1 the motor vibrated on every channel message with the notify scope set
to Self. UITask::newMsg() called vibration.trigger() unconditionally, and MyMesh calls
newMsg() for every stored message whatever the scope decided. Sound was right because it
hangs off notify() / notifyChannel(), which the scope gates. The scope rules themselves are
host-tested (test_notify_scope, test_channel_notify); this guards the wiring that let the
defect through.

What it checks
--------------
1. In every examples/companion_radio/ui-*/UITask.cpp, the body of UITask::newMsg() makes no
   vibration.trigger( call.
2. In examples/companion_radio/ui-orig/UITask.cpp, every vibration.trigger( call sits in the
   body of UITask::vibrateFor(), and that body tests the alert decision's `.vibrate`. So the
   motor is reached only from notify() / notifyChannel(), through helpers/ui/AlertOutput.h.

ui-new and ui-tiny trigger their motors from their own notify paths, which the scope also
gates, so rule 1 holds for them; they do not use the alert-output setting yet, so rule 2 is
ui-orig's only.

Comments and string literals are blanked before matching. Fails closed: if no ui-*
UITask.cpp, or no ui-orig vibrateFor(), is found, that is reported.

Run:  python scripts/check_vibration_wiring.py [--root DIR]
Exit: 0 clean, 1 on any finding or if nothing was scanned.
"""

import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from check_heartbeat_pin_writers import blank_comments_and_strings  # noqa: E402

ROOT = os.path.dirname(HERE)
UI_PARENT = os.path.join("examples", "companion_radio")
ORIG = os.path.join(UI_PARENT, "ui-orig", "UITask.cpp")
TRIGGER = re.compile(r"\bvibration\s*\.\s*trigger\s*\(")


def function_bodies(clean, name):
    """(start, end) offsets of each `UITask::<name>(...) {...}` body in blanked text."""
    out = []
    for m in re.finditer(r"\bUITask\s*::\s*" + re.escape(name) + r"\s*\(", clean):
        brace = clean.find("{", m.end())
        semi = clean.find(";", m.end())
        if brace < 0 or (0 <= semi < brace):
            continue   # a declaration or a call, not a definition
        depth = 0
        for i in range(brace, len(clean)):
            if clean[i] == "{":
                depth += 1
            elif clean[i] == "}":
                depth -= 1
                if depth == 0:
                    out.append((brace, i + 1))
                    break
    return out


def line_of(text, offset):
    return text.count("\n", 0, offset) + 1


def check_newmsg(text):
    clean = blank_comments_and_strings(text)
    findings = []
    for start, end in function_bodies(clean, "newMsg"):
        for m in TRIGGER.finditer(clean, start, end):
            findings.append((line_of(clean, m.start()),
                             "vibration.trigger() in UITask::newMsg(): newMsg runs for every "
                             "message whatever the notify scope said"))
    return findings


def check_orig(text):
    clean = blank_comments_and_strings(text)
    bodies = function_bodies(clean, "vibrateFor")
    if not bodies:
        return [(0, "no UITask::vibrateFor() definition found in ui-orig")]
    findings = []
    for start, end in bodies:
        if not re.search(r"\.\s*vibrate\b", clean[start:end]):
            findings.append((line_of(clean, start),
                             "UITask::vibrateFor() does not test the alert decision's .vibrate"))
    for m in TRIGGER.finditer(clean):
        if not any(s <= m.start() < e for s, e in bodies):
            findings.append((line_of(clean, m.start()),
                             "vibration.trigger() outside UITask::vibrateFor(): the motor must "
                             "be reached through the alert decision"))
    return findings


def main(argv):
    root = ROOT
    if "--root" in argv:
        root = os.path.abspath(argv[argv.index("--root") + 1])
    base = os.path.join(root, UI_PARENT)
    findings = []
    scanned = 0
    if os.path.isdir(base):
        for d in sorted(os.listdir(base)):
            path = os.path.join(base, d, "UITask.cpp")
            if d.startswith("ui-") and os.path.isfile(path):
                scanned += 1
                with open(path, encoding="utf-8", errors="replace") as fh:
                    text = fh.read()
                rel = os.path.relpath(path, root).replace(os.sep, "/")
                for no, msg in check_newmsg(text):
                    findings.append((rel, no, msg))
                if d == "ui-orig":
                    for no, msg in check_orig(text):
                        findings.append((rel, no, msg))
    if scanned == 0:
        print("check_vibration_wiring: no examples/companion_radio/ui-*/UITask.cpp under %s" % root)
        return 1
    if not os.path.isfile(os.path.join(root, ORIG)):
        print("check_vibration_wiring: %s not found" % ORIG.replace(os.sep, "/"))
        return 1
    for rel, no, msg in findings:
        print("%s:%d: %s" % (rel, no, msg))
    if findings:
        print("\ncheck_vibration_wiring: %d finding(s) (#2855)." % len(findings))
        return 1
    print("check_vibration_wiring: clean (%d ui-* UITask.cpp files)." % scanned)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
