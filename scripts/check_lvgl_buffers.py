#!/usr/bin/env python
"""Offband #2515: where each GUI panel gets LVGL's two draw buffers.

Why this exists
---------------
`lvglBegin()` (src/helpers/gui/hw/LvglPort.cpp) allocates two draw buffers of
`width x kDrawBufLines` pixels, 15,360 bytes each on a 240-wide panel.

- **E-paper panels (`GUI_PANEL_EINK`)** must take them from PSRAM. The e-paper
  flush copies pixels into the panel's frame buffer with the CPU, so nothing
  DMAs from them. On pioarduino 55.03.311 the T-Deck Pro has about 32 KB of
  internal RAM left once BLE has started, with a largest block of 24.5 KB, so
  two internal buffers don't fit and the GUI never starts. That is #2515,
  measured on tdeck-pro-1 on 2026-12-13.
- **Colour panels** must keep internal DMA-capable buffers, because the ST7789
  driver DMAs straight from them. A PSRAM buffer there would be a DMA fault, not
  a saving.

- **A missing second buffer must not stop the GUI (#2651).** One buffer
  draws, a little slower. Refusing to start without both left the color T-Deck
  dark when internal RAM fell 15 KB short.

Each mistake compiles, links and passes every other check. Only a boot on
the board shows it, so this check holds the choice in place.

What it cannot check
--------------------
Whether the buffers can actually be allocated at boot. That depends on the
internal heap left after BLE starts, 64 KB of which is allocated at run time
and is invisible to the linker. Only the boot-stage probe (`OFFBAND_HEAP_STAGES`)
on a board measures it.

Matching
--------
Comments are removed first. The body of `lvglBegin()` is split at its
`#ifdef GUI_PANEL_EINK` / `#else` / `#endif`; each branch must assign both
`b1` and `b2`, and every one of those assignments is checked. Fails closed:
a missing file, function or branch is a finding.

Run:  python scripts/check_lvgl_buffers.py
Exit: 0 clean, 1 on any finding.
"""

import os
import re
import sys

LVGL_PORT = os.path.join("src", "helpers", "gui", "hw", "LvglPort.cpp")

_COMMENT = re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|//[^\n]*|/\*.*?\*/', re.S)
_FUNC = re.compile(r"\bbool\s+lvglBegin\s*\(\s*GuiPanel\s*&\s*\w*\s*\)\s*\{")
_ALLOC = re.compile(r"\b(b[12])\s*=\s*([^;]*);")


def strip_comments(text):
    """Blank out comments, keeping newlines. Literals pass through unchanged."""
    def blank(m):
        s = m.group(0)
        if s[0] in "\"'":
            return s
        return "\n" * s.count("\n") or " "
    return _COMMENT.sub(blank, text)


def function_body(code):
    """The text between lvglBegin()'s braces, or None."""
    m = _FUNC.search(code)
    if not m:
        return None
    depth, i = 1, m.end()
    while i < len(code) and depth:
        if code[i] == "{":
            depth += 1
        elif code[i] == "}":
            depth -= 1
        i += 1
    return code[m.end():i - 1] if depth == 0 else None


def split_eink(body):
    """(eink_branch, colour_branch) from the body's GUI_PANEL_EINK block, or None."""
    m = re.search(r"^[ \t]*#\s*ifdef\s+GUI_PANEL_EINK\b(.*?)^[ \t]*#\s*else\b(.*?)^[ \t]*#\s*endif\b",
                  body, re.S | re.M)
    return (m.group(1), m.group(2)) if m else None


def allocations(branch):
    """{'b1': [rhs, ...], 'b2': [...]} for every assignment in the branch."""
    found = {}
    for name, rhs in _ALLOC.findall(branch):
        found.setdefault(name, []).append(" ".join(rhs.split()))
    return found


_PREFER = re.compile(r"heap_caps_malloc_prefer\s*\(\s*[^,]+,\s*\d+\s*,\s*([^,]+),")


def branch_findings(label, branch, need, forbid, first_choice=None):
    """first_choice: a cap that must be in heap_caps_malloc_prefer's FIRST caps
    argument, so it is what's tried first, not the fallback."""
    findings = []
    allocs = allocations(branch)
    for name in ("b1", "b2"):
        if name not in allocs:
            findings.append("%s: %s is not allocated in this branch" % (label, name))
            continue
        for rhs in allocs[name]:
            missing = [c for c in need if c not in rhs]
            present = [c for c in forbid if c in rhs]
            if missing:
                findings.append("%s: %s = %s lacks %s" % (label, name, rhs, ", ".join(missing)))
            if present:
                findings.append("%s: %s = %s must not use %s" % (label, name, rhs, ", ".join(present)))
            if first_choice and not missing:
                m = _PREFER.search(rhs)
                if not m or first_choice not in m.group(1):
                    findings.append("%s: %s = %s must try %s first" % (label, name, rhs, first_choice))
    return findings


_IF = re.compile(r"\bif\s*\(")


def _balanced(text, i, open_ch, close_ch):
    """Index just past the bracket that closes the one opened before text[i], or None."""
    depth = 1
    while i < len(text) and depth:
        if text[i] == open_ch:
            depth += 1
        elif text[i] == close_ch:
            depth -= 1
        i += 1
    return i if depth == 0 else None


def _if_statements(body):
    """(condition, block) for every `if (...) {...}` and `if (...) stmt;`, at any depth.
    Parentheses and braces are matched, so `if (!(b1 && b2))` and a nested block
    inside the body are read whole."""
    out = []
    for m in _IF.finditer(body):
        end = _balanced(body, m.end(), "(", ")")
        if end is None:
            continue
        cond = body[m.end():end - 1]
        rest = body[end:]
        stripped = rest.lstrip()
        if stripped.startswith("{"):
            start = end + (len(rest) - len(stripped)) + 1
            close = _balanced(body, start, "{", "}")
            block = body[start:close - 1] if close else ""
        else:
            block = rest.split(";", 1)[0]
        out.append((cond, block))
    return out


def one_buffer_findings(body):
    """#2651: a missing second buffer must not fail lvglBegin(). One buffer
    draws (LVGL waits for each flush); refusing it left the color T-Deck with
    no GUI when only 15 KB of internal DMA RAM was short.

    Rule: no `if` whose condition mentions b2 at all may return false, in any
    spelling (`!b2`, `b2 == nullptr`, `!(b1 && b2)`, `(!b1) || (!b2)`). A
    failure that can happen in single-buffer mode must be tested on its own
    condition, not inside a b2 test; that deliberately rejects
    `if (!b2) { if (x) return false; }` as well."""
    findings = []
    for cond, block in _if_statements(body):
        if re.search(r"\bb2\b", cond) and re.search(r"\breturn\s+false\b", block):
            findings.append("%s: lvglBegin() returns false under a test of b2 (if (%s)); "
                            "one draw buffer is enough, so only a missing b1 may fail (#2651)"
                            % (LVGL_PORT, " ".join(cond.split())))
    return findings


def check_source(text):
    """Findings for the text of LvglPort.cpp; empty means clean."""
    body = function_body(strip_comments(text))
    if body is None:
        return ["%s: lvglBegin(GuiPanel&) not found" % LVGL_PORT]
    parts = split_eink(body)
    if parts is None:
        return ["%s: lvglBegin() has no #ifdef GUI_PANEL_EINK / #else / #endif around its "
                "buffers, so e-paper and colour panels would share one buffer source" % LVGL_PORT]
    eink, colour = parts
    findings = []
    # E-paper: PSRAM first, never DMA (#2515). Colour: internal DMA (ST7789 DMA).
    findings += branch_findings("e-paper (GUI_PANEL_EINK)", eink,
                                need=("heap_caps_malloc_prefer", "MALLOC_CAP_SPIRAM"),
                                forbid=("MALLOC_CAP_DMA",), first_choice="MALLOC_CAP_SPIRAM")
    findings += branch_findings("colour panel", colour,
                                need=("MALLOC_CAP_DMA", "MALLOC_CAP_INTERNAL"),
                                forbid=("MALLOC_CAP_SPIRAM",))
    findings += one_buffer_findings(body)
    return findings


def check_tree(repo_root):
    path = os.path.join(repo_root, LVGL_PORT)
    if not os.path.isfile(path):
        return ["%s: file not found, so nothing could be confirmed" % LVGL_PORT]
    with open(path, encoding="utf-8") as f:
        return check_source(f.read())


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    findings = check_tree(root)
    for f in findings:
        print("FAIL: " + f)
    if findings:
        return 1
    print("OK: e-paper LVGL buffers prefer PSRAM; colour panel buffers are internal DMA; "
          "one buffer is enough to start")
    return 0


if __name__ == "__main__":
    sys.exit(main())
