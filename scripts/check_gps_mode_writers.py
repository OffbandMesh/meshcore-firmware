#!/usr/bin/env python
"""Offband #2430: the GPS setting has named writers, and nothing else writes it.

Why this exists
---------------
The owner's rule (2026-12-01): the GPS setting (Off, On or Power save) changes only
when the user selects a value. On 2026-12-01 tdeck-pro-1 went from Power save to Off
with nobody choosing it.

The companion keeps the setting in two prefs fields, `gps_enabled` and `gps_mode`. After
boot, `MyMesh::setGpsMode()` and `MyMesh::setGpsEnabled()` are their only writers: both
record the user's selection, and a guard in the main loop restores and logs anything
else that changes them. That guard catches a stray write at run time; this check keeps
a new direct write from being added at all.

What it checks
--------------
Every C/C++ source under examples/companion_radio/, src/ and variants/, with comments
removed, for a write to a member named `gps_enabled` or `gps_mode`. CommonCLI is left
out: its prefs are the repeater, room server and sensor's own, set by an admin's
`gps on|off`, and the companion does not link it (#395). Looked for:
- an assignment or compound assignment (`=`, `+=`, `|=`, ...), never `==`;
- an increment or decrement;
- its address taken (`&x.gps_enabled`), which is how a file read fills it;
- a serializer binding, `def("...", x.gps_mode)`, which fills it on load;
- a call to `gpsSelectionRestore(...)`, which writes through references;
- the whole prefs struct overwritten: memset/memcpy/memmove onto it, or `*prefs = ...`.

Comments, string literals, char literals and raw strings are blanked first, so text
inside them is never taken for code and never hides the code after it. A line that ends
on the field is read together with the next line of code, so an assignment split before
its `=` is still seen. A write the
patterns can't see (pointer arithmetic, a new alias) is still caught at run time by the
guard in MyMesh::loop(), which logs an ERROR and restores the selection.

A line carrying the marker `gps-writer: <reason>` in a comment is a reviewed writer and
is allowed. Every other hit fails the check. The marker is on the line itself, so a new
write anywhere has to be argued in review rather than slipping in.

Fails closed: no source found, or no marked writer found (the known writers must still
be there), is reported.

Run:  python scripts/check_gps_mode_writers.py
Exit: 0 clean, 1 on any finding.
"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCAN_DIRS = (os.path.join("examples", "companion_radio"), "src", "variants")
# CommonCLI's prefs are the repeater's, room server's and sensor's own struct, set by an
# admin's `gps on|off`; the companion does not link CommonCLI (#395). This check is the
# companion's setting, the one a user selects on the radio or from the app.
OTHER_ROLE_FILES = {os.path.join("src", "helpers", "CommonCLI.h"),
                    os.path.join("src", "helpers", "CommonCLI.cpp")}
EXTS = (".h", ".hpp", ".c", ".cpp", ".ino")
MARKER = re.compile(r"gps-writer:\s*\S")

FIELD = r"\bgps_(?:enabled|mode)\b"
PATTERNS = [
    ("assignment", re.compile(FIELD + r"\s*(?:[-+*/%|&^]|<<|>>)?=(?!=)")),
    ("increment or decrement", re.compile(r"(?:\+\+|--)\s*[\w.\->\[\]]*" + FIELD + r"|" + FIELD + r"\s*(?:\+\+|--)")),
    # `(uint8_t *)&_prefs.gps_enabled` is how DataStore's legacy load fills it, so a `)`
    # before the `&` still counts; `&&` and an identifier's bitwise and do not.
    ("address taken", re.compile(r"(?<![&\w\]])&(?!&)\s*[\w.\->\[\]()]*" + FIELD)),
    ("serializer binding", re.compile(r"\bdef\s*\([^;]*" + FIELD)),
    ("restore through references", re.compile(r"\bgpsSelectionRestore\s*\(")),
    # The whole prefs struct overwritten at once writes both fields without naming them:
    # a memset/memcpy/memmove onto it, or a copy through the pointer the UIs hold.
    ("whole prefs struct overwritten",
     re.compile(r"\b(?:memset|memcpy|memmove)\s*\(\s*(?:\(\s*\w+\s*\*\s*\)\s*)?&?\s*\*?\s*_?(?:node_)?prefs\s*[,)]"
                r"|(?:^|[;{}])\s*\*\s*_?(?:node_)?prefs\s*=(?!=)")),   # a statement, not `NodePrefs* p =`
]
# The field as the last code on its line, so a write split across lines is read whole.
TRAILING_FIELD = re.compile(FIELD + r"\s*$")
RAW_STRING = re.compile(r'(?:u8|u|U|L)?R"([^()\\\s]{0,16})\(')
# The pure rule's own definition writes through its parameters, not these fields.
DEFINITION_FILES = {os.path.join("src", "helpers", "GpsPowerMode.h")}


def strip_comments(text):
    """Blank out // and /* */ comments and string literals, keeping line breaks."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        raw = RAW_STRING.match(text, i)
        if raw and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == "_")):
            # R"delim( ... )delim": quotes and // inside are text, so skip to the real end.
            end = text.find(")" + raw.group(1) + '"', raw.end())
            j = n if end < 0 else end + len(raw.group(1)) + 2
            out.append("".join("\n" if ch == "\n" else " " for ch in text[i:j]))
            i = j
        elif text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("".join("\n" if ch == "\n" else " " for ch in text[i:j]))
            i = j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            j = min(j + 1, n)
            out.append(c + " " * max(0, j - i - 2) + (c if j - i >= 2 else ""))
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def check_source(rel_path, text):
    """Findings for one file: (line_no, kind, raw_line) for each unmarked write."""
    if rel_path in DEFINITION_FILES or rel_path in OTHER_ROLE_FILES:
        return [], 0
    raw_lines = text.split("\n")
    code_lines = strip_comments(text).split("\n")
    findings, marked = [], 0
    for no, (raw, code) in enumerate(zip(raw_lines, code_lines), start=1):
        # A field that ends its line may have its operator on the next one
        # (`_prefs.gps_mode\n    = 0;`). Read on to the next line with code, and accept the
        # marker on either line, since it usually goes at the end of the statement.
        if TRAILING_FIELD.search(code):
            for k in range(no, len(code_lines)):
                if code_lines[k].strip():
                    code = code + " " + code_lines[k]
                    raw = raw + " " + raw_lines[k]
                    break
        for kind, pat in PATTERNS:
            if pat.search(code):
                if MARKER.search(raw):
                    marked += 1
                else:
                    findings.append((no, kind, raw.strip()))
                break
    return findings, marked


def sources(root):
    for d in SCAN_DIRS:
        for dirpath, _dirs, files in os.walk(os.path.join(root, d)):
            for f in files:
                if f.endswith(EXTS):
                    full = os.path.join(dirpath, f)
                    yield os.path.relpath(full, root), full


def main(root=ROOT):
    findings, marked, scanned = [], 0, 0
    for rel, full in sources(root):
        scanned += 1
        with open(full, encoding="utf-8", errors="replace") as fh:
            f, m = check_source(rel, fh.read())
        marked += m
        findings += [(rel,) + x for x in f]
    if scanned == 0:
        print("check_gps_mode_writers: no sources found under %s" % ", ".join(SCAN_DIRS))
        return 1
    if marked == 0:
        print("check_gps_mode_writers: no marked writer found; setGpsMode() and the boot load must be there")
        return 1
    for rel, no, kind, line in findings:
        print("%s:%d: unmarked GPS setting write (%s): %s" % (rel.replace(os.sep, "/"), no, kind, line))
    if findings:
        print("\n%d unmarked write(s). The GPS setting changes only through MyMesh::setGpsMode() or "
              "setGpsEnabled() (#2430). If this is a reviewed writer, mark the line "
              "'// gps-writer: <reason>'." % len(findings))
        return 1
    print("check_gps_mode_writers: %d files, %d marked writers, no unmarked write" % (scanned, marked))
    return 0


if __name__ == "__main__":
    sys.exit(main())
