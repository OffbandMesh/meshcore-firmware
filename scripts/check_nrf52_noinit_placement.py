#!/usr/bin/env python
"""Offband #378: on nRF52, the retained .noinit section sits outside both startup loops.

Why this exists
---------------
CrashLog's ring and ResetTrace's record live in .noinit (#361) so they survive a soft or
watchdog reset. On every reset, before any of our code runs, the Adafruit core's Reset_Handler
(cores/nRF5/linker/gcc_startup_nrf52.S) runs two loops over RAM:

  - a COPY loop from flash over __data_start__ .. __bss_start__ (the .data initializers), and
  - a ZERO loop over __bss_start__ .. __bss_end__.

#361 placed .noinit with `INSERT AFTER .data`. That kept it out of the zero loop but put it
inside the copy loop, so every reset filled it from the flash past the end of the image. That
flash is erased, so it read 0xFFFFFFFF, and no record survived a reset on any nRF52 board
between #361 and #378. The comment above the section said it was safe, and nothing checked it.

What it checks
--------------
1. Every linker script an nRF52 env names (`board_build.ldscript = boards/...` under variants/)
   exists, and every boards/nrf52*.ld defines .noinit exactly once.
2. The SECTIONS block that defines .noinit ends `INSERT AFTER .bss;`. After .bss is outside
   both loops: the copy loop stops at __bss_start__ and the zero loop at __bss_end__.
3. With `--elf <firmware.elf>`, a built image's symbols are checked as well:
   __start_noinit >= __bss_end__ (and so >= __bss_start__), and __stop_noinit <= __HeapBase,
   so malloc can't hand the section out either. This is the ground truth; rule 2 is what CI
   can check without building.

Limits
------
Rule 2 reads the script's text: comments are blanked, then SECTIONS { ... } blocks are matched
by brace depth. It does not run the linker. A script that places .noinit some other way, for
example with an explicit address, is reported as unrecognized and fails rather than passing.
"""

import os
import re
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), os.pardir))
BOARDS = "boards"
VARIANTS = "variants"

LDSCRIPT_RE = re.compile(r"^\s*board_build\.ldscript\s*=\s*(boards/\S+\.ld)\s*$", re.M)
COMMENT_RE = re.compile(r"/\*.*?\*/", re.S)
SECTIONS_RE = re.compile(r"\bSECTIONS\s*\{")
INSERT_RE = re.compile(r"\s*INSERT\s+(AFTER|BEFORE)\s+(\.[A-Za-z0-9_.]+)\s*;")
NOINIT_RE = re.compile(r"(?<![A-Za-z0-9_])\.noinit\s*(\([^)]*\))?\s*:")


def blank_comments(text):
    """Replaces each /* ... */ with spaces and keeps its newlines, so line numbers hold."""
    return COMMENT_RE.sub(lambda m: re.sub(r"[^\n]", " ", m.group(0)), text)


def sections_blocks(text):
    """Yields (start, end, insert) for each SECTIONS { ... } block.

    `insert` is ("AFTER", ".bss") when the block is followed by an INSERT, else None. `end` is
    the offset just past the closing brace.
    """
    for m in SECTIONS_RE.finditer(text):
        depth = 1
        i = m.end()
        while i < len(text) and depth:
            if text[i] == "{":
                depth += 1
            elif text[i] == "}":
                depth -= 1
            i += 1
        if depth:
            yield m.start(), len(text), None
            return
        ins = INSERT_RE.match(text, i)
        yield m.start(), i, (ins.group(1), ins.group(2)) if ins else None


def line_of(text, offset):
    return text.count("\n", 0, offset) + 1


def check_ld(text):
    """Returns a list of (line, message) for one linker script's text."""
    clean = blank_comments(text)
    defs = list(NOINIT_RE.finditer(clean))
    if not defs:
        return [(1, "defines no .noinit section; CrashLog and ResetTrace need one (#361)")]
    if len(defs) > 1:
        return [(line_of(clean, d.start()), ".noinit is defined %d times; expected once"
                 % len(defs)) for d in defs]
    at = defs[0].start()
    line = line_of(clean, at)
    for start, end, insert in sections_blocks(clean):
        if not start <= at < end:
            continue
        if insert is None:
            return [(line, ".noinit's SECTIONS block has no INSERT; this check can't tell where "
                           "it lands, so it fails (#378)")]
        where, after = insert
        if where == "AFTER" and after == ".bss":
            return []
        return [(line, ".noinit's block is INSERT %s %s; it must be INSERT AFTER .bss. "
                       "Reset_Handler copies flash over __data_start__..__bss_start__ and zeroes "
                       "__bss_start__..__bss_end__, so anywhere before .bss is overwritten on "
                       "every reset (#378)" % (where, after))]
    return [(line, ".noinit is outside any SECTIONS block; unrecognized placement (#378)")]


def check_symbols(sym):
    """Checks a built image's symbol addresses. `sym` maps name -> int. Returns messages."""
    need = ("__start_noinit", "__stop_noinit", "__bss_start__", "__bss_end__", "__HeapBase")
    missing = [n for n in need if n not in sym]
    if missing:
        return ["image lacks symbol(s): %s" % ", ".join(missing)]
    out = []
    if sym["__start_noinit"] < sym["__bss_end__"]:
        out.append(".noinit starts at 0x%08x, before __bss_end__ 0x%08x: inside a startup loop"
                   % (sym["__start_noinit"], sym["__bss_end__"]))
    if sym["__stop_noinit"] > sym["__HeapBase"]:
        out.append(".noinit ends at 0x%08x, past __HeapBase 0x%08x: the heap overlaps it"
                   % (sym["__stop_noinit"], sym["__HeapBase"]))
    return out


def read_symbols(elf):
    """Symbol addresses from nm, plus .noinit's bounds from the section table.

    __start_noinit / __stop_noinit are PROVIDEd, so the linker only defines them when code
    references them, and nothing does. The section table always has .noinit, so its start and
    end come from objdump -h instead.
    """
    nm = os.environ.get("ARM_NM", "arm-none-eabi-nm")
    objdump = os.environ.get("ARM_OBJDUMP", nm[:-2] + "objdump" if nm.endswith("nm") else
                             "arm-none-eabi-objdump")
    sym = {}
    out = subprocess.run([nm, elf], capture_output=True, text=True, check=True).stdout
    for row in out.splitlines():
        parts = row.split()
        if len(parts) == 3:
            try:
                sym[parts[2]] = int(parts[0], 16)
            except ValueError:
                pass
    out = subprocess.run([objdump, "-h", elf], capture_output=True, text=True, check=True).stdout
    sym.update(noinit_bounds(out))
    return sym


def noinit_bounds(objdump_h):
    """{__start_noinit, __stop_noinit} from `objdump -h` text, or {} if there's no .noinit."""
    for row in objdump_h.splitlines():
        parts = row.split()
        # Idx Name Size VMA LMA File-off Algn
        if len(parts) >= 4 and parts[1] == ".noinit":
            size, vma = int(parts[2], 16), int(parts[3], 16)
            return {"__start_noinit": vma, "__stop_noinit": vma + size}
    return {}


def referenced_scripts(root):
    """The boards/*.ld paths named by any variant's platformio.ini."""
    found = set()
    vroot = os.path.join(root, VARIANTS)
    for dirpath, _, files in os.walk(vroot):
        for name in files:
            if name.endswith(".ini"):
                with open(os.path.join(dirpath, name), encoding="utf-8", errors="replace") as fh:
                    found.update(LDSCRIPT_RE.findall(fh.read()))
    return found


def main(argv):
    root = ROOT
    if "--root" in argv:
        root = os.path.abspath(argv[argv.index("--root") + 1])
    findings = []
    if "--elf" in argv:
        elf = argv[argv.index("--elf") + 1]
        for msg in check_symbols(read_symbols(elf)):
            findings.append("%s: %s" % (elf, msg))
    refs = referenced_scripts(root)
    bdir = os.path.join(root, BOARDS)
    own = set()
    if os.path.isdir(bdir):
        own = {"boards/" + n for n in os.listdir(bdir) if n.startswith("nrf52") and n.endswith(".ld")}
    scripts = sorted(refs | own)
    if not scripts:
        print("check_nrf52_noinit_placement: no nRF52 linker script found under %s" % root)
        return 1
    for rel in scripts:
        full = os.path.join(root, rel)
        if not os.path.isfile(full):
            findings.append("%s: named by a variant's board_build.ldscript, but missing" % rel)
            continue
        with open(full, encoding="utf-8", errors="replace") as fh:
            for line, msg in check_ld(fh.read()):
                findings.append("%s:%d: %s" % (rel, line, msg))
    for f in findings:
        print(f)
    if findings:
        print("\ncheck_nrf52_noinit_placement: %d finding(s)." % len(findings))
        return 1
    print("check_nrf52_noinit_placement: clean (%d linker scripts)." % len(scripts))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
