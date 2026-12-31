#!/usr/bin/env python
"""Offband #2874: on nRF52, nothing but the heartbeat and the RGB driver writes the status LED.

Why this exists
---------------
On nRF52 the status LED (PIN_STATUS_LED) is #275's heartbeat: NRF52Board::heartbeatTick()
drives it from the main loop, so a hung loop freezes it. The MeshTracker X1's RGB green channel
is the same pin. ui-orig's RGB status code wrote all three channels with analogWrite, which put
the heartbeat pin on PWM; from then on the heartbeat's digitalWrite never reached it, and a hung
radio looked like a working one (#2819). A comment in userLedHandler() already said UITask must
not write this pin on nRF52. A comment didn't hold the rule, so this check does.

What it checks
--------------
1. In examples/companion_radio/ui-*/, a digitalWrite, analogWrite or pinMode whose first
   argument is PIN_STATUS_LED, PIN_STATUS_LED_R, _G or _B fails unless it sits in a preprocessor
   region that excludes NRF52_PLATFORM.
2. Anywhere under src/ or examples/, an analogWrite on one of those pins fails unless it is in
   the RGB driver's own file (src/helpers/nrf52/RgbStatusLed.h), whatever region it is in:
   PWM on the heartbeat pin is the defect, and only the driver may own it.
3. src/helpers/nrf52/SerialBLEInterface.cpp calls Bluefruit.autoConnLed(false) in code, not in
   a comment (#2889). Bluefruit's default connection LED digitalWrites LED_BLUE from its own
   timer; on the X1 that is the RGB driver's blue pin, and the writes landed after the pins were
   released before SYSTEM_OFF, so the radio powered off with blue lit.

How a region is judged: the script keeps a stack of nested #if / #ifdef / #ifndef / #elif /
#else / #endif branches. Each branch's condition is evaluated with NRF52_PLATFORM defined, in
three values: true, false, or unknown (anything that depends on another macro). An #elif or an
#else is judged by its own condition AND the negation of every earlier branch in its group, and
by its parents. A region excludes NRF52_PLATFORM only when some branch on the stack is
definitely false. Unknown is not excluded, so a write in `#ifdef STATUS_LED_RGB` fails.

Limits, stated so nobody leans on this past them
------------------------------------------------
It checks direct uses of the pin macros only. A pin passed through a variable or another macro
(`uint8_t p = PIN_STATUS_LED; digitalWrite(p, 1);`) is not caught. The real guard is the driver's
sole ownership: NRF52Board owns the pins and UITask only asks it for a color. This check stops
the specific regression #2819 was.

Comments and string literals are blanked before matching, so text in them is never taken for a
write. Fails closed: if no ui-* source is found, that is reported.

Run:  python scripts/check_heartbeat_pin_writers.py [--root DIR] [--verbose]
Exit: 0 clean, 1 on any finding or if nothing was scanned.
"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
UI_PARENT = os.path.join("examples", "companion_radio")
WIDE_DIRS = ("src", "examples")
DRIVER_FILE = os.path.join("src", "helpers", "nrf52", "RgbStatusLed.h")
EXTS = (".h", ".hpp", ".c", ".cpp", ".ino")

PIN = r"PIN_STATUS_LED(?:_[RGB])?"
UI_WRITE = re.compile(r"\b(digitalWrite|analogWrite|pinMode)\s*\(\s*(" + PIN + r")\b")
PWM_WRITE = re.compile(r"\b(analogWrite)\s*\(\s*(" + PIN + r")\b")
DIRECTIVE = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)$")


# ---- source cleaning ---------------------------------------------------------------------

def blank_comments_and_strings(text):
    """Comments, string and char literals become spaces; newlines are kept so line numbers hold."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if c == "/" and nxt == "/":
            while i < n and text[i] != "\n":
                out.append(" ")
                i += 1
        elif c == "/" and nxt == "*":
            out.append("  ")
            i += 2
            while i < n and not (text[i] == "*" and i + 1 < n and text[i + 1] == "/"):
                out.append("\n" if text[i] == "\n" else " ")
                i += 1
            if i < n:
                out.append("  ")
                i += 2
        elif c in "\"'":
            quote = c
            out.append(" ")
            i += 1
            while i < n and text[i] != quote and text[i] != "\n":
                if text[i] == "\\" and i + 1 < n:
                    out.append("  ")
                    i += 2
                    continue
                out.append(" ")
                i += 1
            if i < n and text[i] == quote:
                out.append(" ")
                i += 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


# ---- three-valued evaluation of a preprocessor condition with NRF52_PLATFORM defined ----

T, F, U = "T", "F", "U"


def _not(v):
    return {T: F, F: T, U: U}[v]


def _and(a, b):
    if a == F or b == F:
        return F
    if a == T and b == T:
        return T
    return U


def _or(a, b):
    if a == T or b == T:
        return T
    if a == F and b == F:
        return F
    return U


TOKEN = re.compile(r"\s*(defined|\(|\)|!|&&|\|\||[A-Za-z_]\w*|\d+\w*|\S)")


def evaluate(cond):
    """Value of an #if condition with NRF52_PLATFORM defined: T, F or U."""
    toks = TOKEN.findall(cond)
    pos = [0]

    def peek():
        return toks[pos[0]] if pos[0] < len(toks) else None

    def take():
        t = peek()
        pos[0] += 1
        return t

    def primary():
        t = take()
        if t is None:
            return U
        if t == "!":
            return _not(primary())
        if t == "(":
            v = expr()
            if peek() == ")":
                take()
            return v
        if t == "defined":
            paren = peek() == "("
            if paren:
                take()
            name = take()
            if paren and peek() == ")":
                take()
            return T if name == "NRF52_PLATFORM" else U
        if re.match(r"^\d", t):
            return F if re.match(r"^0+[uUlL]*$", t) else T
        # A bare macro name or anything else: its value depends on configuration.
        # Skip a following comparison so `X == 1` doesn't derail the parse.
        while peek() is not None and peek() not in (")", "&&", "||"):
            take()
        return U

    def conj():
        v = primary()
        while peek() == "&&":
            take()
            v = _and(v, primary())
        return v

    def expr():
        v = conj()
        while peek() == "||":
            take()
            v = _or(v, conj())
        return v

    try:
        return expr()
    except Exception:  # an unparseable condition is configuration-dependent, never excluded
        return U


# ---- the region walk --------------------------------------------------------------------

def excluded_lines(text):
    """For each 1-based line, whether it sits in a region that excludes NRF52_PLATFORM."""
    lines = text.split("\n")
    # Each frame: [value of the active branch, list of values of earlier branches in the group]
    stack = []
    result = {}
    skip = 0
    for no, line in enumerate(lines, 1):
        if skip:   # a continuation line of the directive above, already joined into it
            skip -= 1
            result[no] = True
            continue
        if DIRECTIVE.match(line):
            # A directive continued with a trailing backslash: join it, so the condition is
            # judged whole (found by the Gemini review of #2874).
            while line.rstrip().endswith("\\") and no + skip < len(lines):
                line = line.rstrip()[:-1] + " " + lines[no + skip]
                skip += 1
        m = DIRECTIVE.match(line)
        if m:
            kind, rest = m.group(1), m.group(2).strip()
            if kind == "if":
                stack.append([evaluate(rest), []])
            elif kind == "ifdef":
                stack.append([T if rest.split()[:1] == ["NRF52_PLATFORM"] else U, []])
            elif kind == "ifndef":
                stack.append([F if rest.split()[:1] == ["NRF52_PLATFORM"] else U, []])
            elif kind in ("elif", "else") and stack:
                frame = stack[-1]
                frame[1].append(frame[0])
                none_before = T
                for prev in frame[1]:
                    none_before = _and(none_before, _not(prev))
                own = evaluate(rest) if kind == "elif" else T
                frame[0] = _and(none_before, own)
            elif kind == "endif" and stack:
                stack.pop()
            result[no] = True   # a directive line is never a write
            continue
        result[no] = any(frame[0] == F for frame in stack)
    return result


def check_source(relpath, text):
    """Findings for one file: a list of (line_no, rule, line_text)."""
    clean = blank_comments_and_strings(text)
    excluded = excluded_lines(clean)
    rel = relpath.replace("/", os.sep)
    in_ui = rel.startswith(UI_PARENT + os.sep + "ui-")
    is_driver = rel == DRIVER_FILE
    raw = text.split("\n")
    findings = []
    for no, line in enumerate(clean.split("\n"), 1):
        if in_ui and not excluded.get(no, False):
            for m in UI_WRITE.finditer(line):
                findings.append((no, "ui-write %s(%s) outside an NRF52-excluding region"
                                 % (m.group(1), m.group(2)), raw[no - 1].strip()))
        if not is_driver:
            for m in PWM_WRITE.finditer(line):
                findings.append((no, "PWM on %s outside the RGB driver" % m.group(2),
                                 raw[no - 1].strip()))
    return findings


BLE_FILE = os.path.join("src", "helpers", "nrf52", "SerialBLEInterface.cpp")
BLE_LED_OFF = re.compile(r"\bBluefruit\s*\.\s*autoConnLed\s*\(\s*false\s*\)")


def check_ble_conn_led(text):
    """Rule 3 (#2889): the BLE setup switches Bluefruit's connection LED off, in code.

    Bluefruit's default connection LED digitalWrites LED_BLUE from its own timer. On the X1 that
    is the RGB driver's blue pin; the writes hide under the driver's PWM and land when the pins
    are released before SYSTEM_OFF, so the radio powered off with blue lit. A commented-out call
    is what the file had, so comments are blanked before matching."""
    if BLE_LED_OFF.search(blank_comments_and_strings(text)):
        return []
    return [(0, "Bluefruit.autoConnLed(false) is missing or commented out: Bluefruit's "
                "connection LED writes LED_BLUE, the RGB driver's pin on the X1 (#2889)", "")]


def iter_sources(root):
    for top in WIDE_DIRS:
        base = os.path.join(root, top)
        for dirpath, _dirs, files in os.walk(base):
            for f in files:
                if f.endswith(EXTS):
                    full = os.path.join(dirpath, f)
                    yield os.path.relpath(full, root), full


def main(argv):
    root = ROOT
    verbose = "--verbose" in argv
    if "--root" in argv:
        root = os.path.abspath(argv[argv.index("--root") + 1])
    findings = []
    ui_files = 0
    for rel, full in iter_sources(root):
        if rel.startswith(UI_PARENT + os.sep + "ui-"):
            ui_files += 1
        with open(full, encoding="utf-8", errors="replace") as fh:
            text = fh.read()
        for no, rule, line in check_source(rel, text):
            findings.append((rel, no, rule, line))
        if verbose:
            print("scanned %s" % rel)
    if ui_files == 0:
        print("check_heartbeat_pin_writers: no examples/companion_radio/ui-* source found under %s"
              % root)
        return 1
    ble_full = os.path.join(root, BLE_FILE)
    if not os.path.isfile(ble_full):
        print("check_heartbeat_pin_writers: %s not found under %s"
              % (BLE_FILE.replace(os.sep, "/"), root))
        return 1
    with open(ble_full, encoding="utf-8", errors="replace") as fh:
        for no, rule, line in check_ble_conn_led(fh.read()):
            findings.append((BLE_FILE, no, rule, line))
    for rel, no, rule, line in findings:
        print("%s:%d: %s\n    %s" % (rel.replace(os.sep, "/"), no, rule, line))
    if findings:
        print("\ncheck_heartbeat_pin_writers: %d finding(s). On nRF52 the status LED is the #275 "
              "heartbeat; only NRF52Board's heartbeat and the RGB driver may write it (#2874)."
              % len(findings))
        return 1
    print("check_heartbeat_pin_writers: clean (%d ui-* files)." % ui_files)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
