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
4. With `--envs`, every nRF52 env in the resolved PlatformIO config names one of the
   boards/nrf52*.ld scripts. An env that names none silently gets the core's script, which
   has the defect, and rules 1-2 never see it.

Limits
------
Rule 2 reads the script's text: comments are blanked, then SECTIONS { ... } blocks are matched
by brace depth. It does not run the linker. A script that places .noinit some other way, for
example with an explicit address, is reported as unrecognized and fails rather than passing.
"""

import argparse
import json
import os
import re
import struct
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
    if re.sub(r"\s+", "", defs[0].group(1) or "") != "(NOLOAD)":
        return [(line, ".noinit is not (NOLOAD); it would get flash contents and a load "
                       "address, and the image would carry it (#378)")]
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
    if sym.get("__noinit_contents"):
        out.append(".noinit is not SHT_NOBITS in the image: it is not NOLOAD")
    if sym.get("__noinit_extra"):
        out.append("the image has %d other .noinit* output section(s); an orphan the script "
                   "didn't collect lands wherever the linker puts it" % sym["__noinit_extra"])
    if sym["__start_noinit"] < sym["__bss_end__"]:
        out.append(".noinit starts at 0x%08x, before __bss_end__ 0x%08x: inside a startup loop"
                   % (sym["__start_noinit"], sym["__bss_end__"]))
    if sym["__stop_noinit"] > sym["__HeapBase"]:
        out.append(".noinit ends at 0x%08x, past __HeapBase 0x%08x: the heap overlaps it"
                   % (sym["__stop_noinit"], sym["__HeapBase"]))
    return out


SHT_SYMTAB, SHT_NOBITS = 2, 8


class ElfError(Exception):
    pass


def read_elf32(path):
    """(sections, symbols) of a little-endian ELF32 image, read in pure Python.

    sections: list of (name, sh_type, addr, size). symbols: {name: value}.
    No toolchain is needed: the CI build leg has none on PATH (#378), and nm/objdump from
    the wrong architecture would misread the file. Raises ElfError for anything unreadable.
    """
    try:
        with open(path, "rb") as fh:
            data = fh.read()
    except OSError as exc:
        raise ElfError("cannot read %s: %s" % (path, exc))
    if len(data) < 52 or data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        raise ElfError("%s is not a little-endian ELF32 image" % path)

    def u(fmt, off):
        size = struct.calcsize(fmt)
        if off < 0 or off + size > len(data):
            raise ElfError("truncated ELF at 0x%x" % off)
        return struct.unpack_from("<" + fmt, data, off)

    shoff, = u("I", 0x20)
    shentsize, shnum, shstrndx = u("HHH", 0x2E)
    if not shoff or not shnum or shstrndx >= shnum:
        raise ElfError("%s has no usable section table" % path)
    raw = [u("IIIIIIIIII", shoff + i * shentsize) for i in range(shnum)]

    def cstr(base, off):
        end = data.find(b"\x00", base + off)
        if end < 0:
            raise ElfError("unterminated string at 0x%x" % (base + off))
        return data[base + off:end].decode("utf-8", "replace")

    names_at = raw[shstrndx][4]
    sections = [(cstr(names_at, s[0]), s[1], s[3], s[5]) for s in raw]
    symbols = {}
    for s in raw:
        if s[1] != SHT_SYMTAB or not s[9]:
            continue
        if s[6] >= shnum:
            raise ElfError("symtab links to missing section %d" % s[6])
        strtab = raw[s[6]][4]
        for i in range(s[5] // s[9]):
            st_name, st_value = u("II", s[4] + i * s[9])
            if st_name:
                symbols[cstr(strtab, st_name)] = st_value
    return sections, symbols


def read_symbols(elf):
    """Symbol values plus .noinit's bounds and type, from the image itself.

    __start_noinit / __stop_noinit are PROVIDEd, so the linker only defines them when code
    references them, and nothing does. The section table always has .noinit, so its bounds
    come from there.
    """
    sections, sym = read_elf32(elf)
    sym.update(noinit_bounds(sections))
    return sym


def noinit_bounds(sections):
    """.noinit's bounds from (name, type, addr, size) rows, or {} if there's no .noinit.

    A NOLOAD section is SHT_NOBITS; anything else means the image carries its contents.
    """
    found, extra = {}, 0
    for name, sh_type, addr, size in sections:
        if not name.startswith(".noinit"):
            continue
        if name != ".noinit" or found:
            extra += 1
            continue
        found = {"__start_noinit": addr, "__stop_noinit": addr + size,
                 "__noinit_contents": int(sh_type != SHT_NOBITS)}
    if found and extra:
        found["__noinit_extra"] = extra
    return found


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


def unscripted_envs(config, own):
    """nRF52 envs whose resolved board_build.ldscript is not one of the repo's own scripts.

    `config` is `pio project config --json-output`: a list of [section, [[key, value], ...]].
    An env that names no script gets the one its board JSON names, resolved against the
    core's linker directory. That core script has .noinit after .data, inside the copy loop,
    so those envs keep the #378 defect while every script in boards/ passes rule 2. 42 envs
    were in that state when this rule was added.
    """
    out = []
    for section, options in config:
        if not section.startswith("env:"):
            continue
        opts = dict(options)
        if "nordicnrf52" not in str(opts.get("platform", "")):
            continue
        script = str(opts.get("board_build.ldscript") or "").replace("\\", "/")
        if script not in own:
            out.append((section[4:], script or None))
    return out


def env_platform(config, env):
    """The resolved platform of `env`, or None if the config has no such env."""
    for section, options in config:
        if section == "env:" + env:
            return str(dict(options).get("platform", ""))
    return None


def read_config(root):
    """The resolved PlatformIO config of the project at `root`, or None.

    On failure the subprocess output is NOT echoed: it is the fully interpolated config,
    gitignored secrets sections included (#638).
    """
    try:
        raw = subprocess.check_output(["pio", "project", "config", "--json-output"],
                                      stderr=subprocess.DEVNULL, cwd=root)
    except (subprocess.CalledProcessError, OSError) as exc:
        print("ERROR: could not read the PlatformIO config (%s). Output withheld (#638)."
              % type(exc).__name__, file=sys.stderr)
        return None
    return json.loads(raw.decode("utf-8", "replace"))


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--root", default=ROOT, help="project root (default: this repo)")
    ap.add_argument("--elf", help="also check this built image's section placement")
    ap.add_argument("--env", help="check .pio/build/<env>/firmware.elf; a non-nRF52 env passes")
    ap.add_argument("--envs", action="store_true",
                    help="also require every nRF52 env to name a boards/nrf52*.ld script")
    args = ap.parse_args(argv)
    root = os.path.abspath(args.root)
    findings = []
    config = None
    elf = args.elf
    if args.env:
        config = read_config(root)
        if config is None:
            return 2
        platform = env_platform(config, args.env)
        if platform is None:
            print("check_nrf52_noinit_placement: no env %r in the config" % args.env)
            return 1
        if "nordicnrf52" not in platform:
            print("check_nrf52_noinit_placement: %s is not nRF52; no image to check." % args.env)
        elif elf:
            ap.error("--env and --elf name two images; pass one")
        else:
            elf = os.path.join(root, ".pio", "build", args.env, "firmware.elf")
    if elf:
        if not os.path.isfile(elf):
            print("check_nrf52_noinit_placement: no image at %s" % elf)
            return 2
        try:
            sym = read_symbols(elf)
        except ElfError as exc:
            print("check_nrf52_noinit_placement: could not read %s (%s)" % (elf, exc))
            return 2
        for msg in check_symbols(sym):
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
    if args.envs:
        config = config or read_config(root)
        if config is None:
            return 2
        for env, script in unscripted_envs(config, own):
            findings.append("env:%s: board_build.ldscript is %s, not a boards/nrf52*.ld script; "
                            "the core's script places .noinit inside the startup copy loop "
                            "(#378)" % (env, script or "unset"))
    for f in findings:
        print(f)
    if findings:
        print("\ncheck_nrf52_noinit_placement: %d finding(s)." % len(findings))
        return 1
    print("check_nrf52_noinit_placement: clean (%d linker scripts)." % len(scripts))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
