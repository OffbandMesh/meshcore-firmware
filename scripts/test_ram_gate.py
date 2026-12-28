#!/usr/bin/env python
"""Self-test for the internal-RAM gate (#2746, #2740). Positive and negative cases.

The ELFs here are built in memory: a minimal 32-bit little-endian file carrying
only a section table, which is all the gate reads.
"""

import json
import os
import shutil
import struct
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ram_gate_core as core  # noqa: E402

FAILURES = []
GUI_DEFINES = [("OFFBAND_GUI", "1"), "ESP32"]

# Section sizes from real builds of the R8 GUI diag env.
TODAY = {  # 76f030c3 + #2740's instrument: WR8 booted with 120,244 bytes free
    ".iram0.vectors": 1028, ".iram0.text": 98951, ".iram0.text_end": 117,
    ".iram0.data": 0, ".iram0.bss": 0, ".dram0.dummy": 83712, ".dram0.data": 21142,
    ".noinit": 2, ".dram0.bss": 89320, ".dram0.heap_start": 0,
    ".flash.text": 1500000, ".flash.rodata": 400000, ".ext_ram.dummy": 1900512,
}
TODAY_BYTES = 210560
DEC26 = dict(TODAY, **{  # 8be1868: the contact tables in internal RAM; 9,704 bytes free at boot
    ".iram0.text": 98331, ".iram0.text_end": 225, ".dram0.dummy": 83200, ".dram0.bss": 199440,
})
DEC26_BYTES = 320168


def expect(condition, label):
    print("  %s  %s" % ("pass" if condition else "FAIL", label))
    if not condition:
        FAILURES.append(label)


def raises(fn):
    try:
        fn()
    except core.GateError as exc:
        return str(exc)
    return None


def make_elf(sections, symbols=None):
    """A 32-bit little-endian ELF with a section table and nothing else, plus a
    symbol table (.symtab and its .strtab) when symbols is a list of names."""
    extra = [".strtab", ".symtab"] if symbols is not None else []
    names = b"\0"
    offsets = []
    for name in list(sections) + extra + [".shstrtab"]:
        offsets.append(len(names))
        names += name.encode("ascii") + b"\0"
    ehsize, shentsize = 52, 40
    str_off = ehsize
    blob = names + b"\0" * ((-(ehsize + len(names))) % 4)
    tables = []  # (type, offset, size, link, entsize) for .strtab and .symtab
    if symbols is not None:
        strings, entries = b"\0", b"\0" * 16  # symbol 0 is the null symbol
        for sym in symbols:
            sym, shndx = sym if isinstance(sym, tuple) else (sym, 1)  # 0 = an undefined reference
            entries += struct.pack("<IIIBBH", len(strings), 0, 0, 0x12, 0, shndx)  # global function
            strings += sym.encode("ascii") + b"\0"
        strings += b"\0" * ((-len(strings)) % 4)
        strtab_off = ehsize + len(blob)
        blob += strings
        symtab_off = ehsize + len(blob)
        blob += entries
        strtab_index = len(sections) + 1
        tables = [(3, strtab_off, len(strings), 0, 0), (2, symtab_off, len(entries), strtab_index, 16)]
    shoff = ehsize + len(blob)
    count = len(sections) + len(extra) + 2  # the null section, the sections, extras, .shstrtab
    header = bytearray(ehsize)
    header[0:4] = b"\x7fELF"
    header[4], header[5], header[6] = 1, 1, 1
    struct.pack_into("<HHI", header, 0x10, 2, 94, 1)  # ET_EXEC, EM_XTENSA, version
    struct.pack_into("<I", header, 0x20, shoff)
    struct.pack_into("<HHHHHH", header, 0x28, ehsize, 0, 0, shentsize, count, count - 1)
    table = b"\0" * shentsize
    for (name, size), name_off in zip(sections.items(), offsets):
        table += struct.pack("<IIIIIIIIII", name_off, 8, 3, 0, 0, size, 0, 0, 4, 0)
    for (kind, off, size, link, entsize), name_off in zip(tables, offsets[len(sections):]):
        table += struct.pack("<IIIIIIIIII", name_off, kind, 0, 0, off, size, link, 0, 4, entsize)
    table += struct.pack("<IIIIIIIIII", offsets[-1], 3, 0, 0, str_off, len(names), 0, 0, 1, 0)
    return bytes(header) + blob + table


class Scratch:
    def __init__(self):
        self.dir = tempfile.mkdtemp(prefix="ramgate_")
        self.budgets = 0

    def write(self, name, data):
        path = os.path.join(self.dir, name)
        with open(path, "wb" if isinstance(data, bytes) else "w") as fh:
            fh.write(data)
        return path

    def budget(self, envs):
        # One file per call: a shared name let a later budget overwrite an earlier
        # one that a case still pointed at.
        self.budgets += 1
        return self.write("budget%d.json" % self.budgets, json.dumps({"envs": envs}))

    def close(self):
        shutil.rmtree(self.dir, ignore_errors=True)


def main():
    s = Scratch()
    try:
        today = s.write("today.elf", make_elf(TODAY))
        dec26 = s.write("dec26.elf", make_elf(DEC26))
        ceiling = TODAY_BYTES + (120244 - 65536)
        budget = s.budget({"r8": {"max_bytes": ceiling, "evidence": "WR8 boot report"}})

        print("measuring")
        expect(core.internal_bytes(core.section_sizes(make_elf(TODAY))) == TODAY_BYTES,
               "today's R8 sections add up to %d" % TODAY_BYTES)
        expect(core.internal_bytes(core.section_sizes(make_elf(DEC26))) == DEC26_BYTES,
               "the Dec 26 R8 sections add up to %d" % DEC26_BYTES)
        expect(core.internal_bytes({".dram0.bss": 10, ".dram0.dummy": 999, ".flash.text": 999}) == 10,
               "the dummy and flash sections are not counted")
        expect(core.internal_bytes({".iram0.text": 7, ".dram0.data": 3, ".noinit": 1}) == 11,
               "IRAM, DRAM and .noinit are all counted")

        print("builds that must pass")
        ok, line = core.check("r8", GUI_DEFINES, today, budget)
        expect(ok and line.startswith("OK"), "today's R8 image is under its ceiling: %s" % line)
        exact = s.budget({"r8": {"max_bytes": TODAY_BYTES, "evidence": "x"}})
        expect(core.check("r8", GUI_DEFINES, today, exact)[0], "an image exactly at its ceiling passes")
        ok, line = core.check("repeater", ["ESP32", ("OFFBAND_GUI_PERF", None)], "missing.elf", budget)
        expect(ok and line.startswith("skip"), "a build without OFFBAND_GUI is skipped, even with no ELF")
        for shape in (["OFFBAND_GUI"], ["OFFBAND_GUI=1"], [("OFFBAND_GUI", "1")], [["OFFBAND_GUI"]]):
            expect(core.is_gui(shape), "OFFBAND_GUI is found in the shape %r" % (shape,))

        print("builds that must fail")
        ok, line = core.check("r8", GUI_DEFINES, dec26, budget)
        expect(not ok and "OVER" in line and format(ceiling, ",") in line,
               "the Dec 26 R8 image, which lost the TF card, fails its real ceiling: %s" % line)
        one_over = s.budget({"r8": {"max_bytes": TODAY_BYTES - 1, "evidence": "x"}})
        expect(not core.check("r8", GUI_DEFINES, today, one_over)[0], "one byte over the ceiling fails")
        msg = raises(lambda: core.check("new_gui_board", GUI_DEFINES, today, budget))
        expect(msg and "no internal-RAM budget" in msg, "a GUI env with no budget fails")
        expect(raises(lambda: core.check("r8", GUI_DEFINES, os.path.join(s.dir, "none.elf"), budget)),
               "a missing ELF fails")
        junk = s.write("junk.elf", b"not an elf at all, just bytes" * 4)
        expect(raises(lambda: core.check("r8", GUI_DEFINES, junk, budget)), "a file that is not an ELF fails")
        truncated = s.write("short.elf", make_elf(TODAY)[:80])
        expect(raises(lambda: core.check("r8", GUI_DEFINES, truncated, budget)), "a truncated ELF fails")
        no_dram = s.write("nodram.elf", make_elf({".text": 100, ".data": 10}))
        expect(raises(lambda: core.check("r8", GUI_DEFINES, no_dram, budget)), "an image with no .dram0 fails")
        elf64 = bytearray(make_elf(TODAY))
        elf64[4] = 2
        expect(raises(lambda: core.section_sizes(bytes(elf64))), "a 64-bit ELF fails")

        print("budgets that must fail")
        expect(raises(lambda: core.load_entry("r8", os.path.join(s.dir, "absent.json"))), "a missing budget file")
        expect(raises(lambda: core.load_entry("r8", s.write("bad.json", "{not json"))), "a budget that is not JSON")
        expect(raises(lambda: core.load_entry("r8", s.write("noenvs.json", "{}"))), "a budget with no envs")
        for label, entry in (("no evidence", {"max_bytes": 1}),
                             ("blank evidence", {"max_bytes": 1, "evidence": "  "}),
                             ("no max_bytes", {"evidence": "x"}),
                             ("zero max_bytes", {"max_bytes": 0, "evidence": "x"}),
                             ("negative max_bytes", {"max_bytes": -5, "evidence": "x"}),
                             ("text max_bytes", {"max_bytes": "265268", "evidence": "x"}),
                             ("fractional max_bytes", {"max_bytes": 1.5, "evidence": "x"}),
                             ("true as max_bytes", {"max_bytes": True, "evidence": "x"}),
                             ("entry not an object", 265268)):
            expect(raises(lambda: core.load_entry("r8", s.budget({"r8": entry}))), "an entry with %s" % label)

        print("the quad-PSRAM add-to-heap step (#2747)")
        tables = [("OFFBAND_TABLES_IN_PSRAM", "1"), "ESP32"]
        alloc = core.TABLE_ALLOC_PREFIX + "jPNS_10TablePlaceE"   # offband::tableAlloc on ESP32
        hooked = s.write("hooked.elf", make_elf(TODAY, ["loopTask", alloc, core.PSRAM_HOOK]))
        unhooked = s.write("unhooked.elf", make_elf(TODAY, ["loopTask", alloc, "psramAddToHeap"]))
        # A repeater or room server: quad, tables define set, but no table is ever built.
        tableless = s.write("tableless.elf", make_elf(TODAY, ["loopTask", "psramAddToHeap"]))
        ok, line = core.check_psram_hook(tables, "qio_qspi", tableless)
        expect(ok and "no tables" in line, "a quad build that builds no tables is skipped: %s" % line)
        with_only = s.write("with-only.elf", make_elf(TODAY, ["_ZN7offband14tableAllocWithERKNS_9TableHeapEjPNS_10TablePlaceE"]))
        ok, _ = core.check_psram_hook(tables, "qio_qspi", with_only)
        expect(ok, "tableAllocWith alone (a host test image) is not the allocator")
        ref_alloc = s.write("ref-alloc.elf", make_elf(TODAY, [(alloc, 0)]))
        ok, _ = core.check_psram_hook(tables, "qio_qspi", ref_alloc)
        expect(ok, "an allocator the image only refers to is not one it carries")
        expect(core.carries_tables({alloc}) and not core.carries_tables({"tableAlloc", "x"}),
               "only the mangled offband::tableAlloc counts as the allocator")
        stripped = s.write("stripped.elf", make_elf(TODAY))
        expect(core.symbol_names(make_elf(TODAY, ["a", "bb"])) == {"a", "bb"}, "symbol names are read back")
        ok, line = core.check_psram_hook(tables, "qio_qspi", hooked)
        expect(ok and line.startswith("OK"), "a quad build with the step passes: %s" % line)
        ok, line = core.check_psram_hook(tables, "qio_qspi", unhooked)
        expect(not ok and core.PSRAM_HOOK in line,
               "a quad build without the step fails, even with Arduino's own psramAddToHeap: %s" % line)
        expect(raises(lambda: core.check_psram_hook(tables, "qio_qspi", stripped)),
               "a quad build whose ELF has no symbol table fails")
        expect(raises(lambda: core.check_psram_hook(tables, "qio_qspi", os.path.join(s.dir, "none.elf"))),
               "a quad build with no ELF fails")
        ok, line = core.check_psram_hook(tables, "qio_opi", unhooked)
        expect(ok and line.startswith("skip"), "an octal build is skipped: %s" % line)
        ok, line = core.check_psram_hook(["ESP32"], "qio_qspi", "missing.elf")
        expect(ok and line.startswith("skip"), "a quad build with tables in internal RAM is skipped, even with no ELF")
        ok, _ = core.check_psram_hook([("OFFBAND_TABLES_IN_PSRAM", "0")], "qio_qspi", "missing.elf")
        expect(ok, "OFFBAND_TABLES_IN_PSRAM=0 is skipped")
        for shape in ([("OFFBAND_TABLES_IN_PSRAM", "1")], ["OFFBAND_TABLES_IN_PSRAM=1"],
                      ["OFFBAND_TABLES_IN_PSRAM"], [("OFFBAND_TABLES_IN_PSRAM", 1)]):
            expect(core.define_value(shape, "OFFBAND_TABLES_IN_PSRAM") == "1",
                   "the tables define reads 1 in the shape %r" % (shape,))
        referenced = s.write("referenced.elf", make_elf(TODAY, ["loopTask", alloc, (core.PSRAM_HOOK, 0)]))
        ok, line = core.check_psram_hook(tables, "qio_qspi", referenced)
        expect(not ok, "a quad build that only refers to the step, without defining it, fails: %s" % line)
        expect(core.symbol_names(make_elf(TODAY, ["a", ("b", 0)])) == {"a"}, "undefined references are not names")
        ok, line = core.check_psram_hook(tables, "qio_qspi", unhooked, boot_init=True)
        expect(ok and "BOOT_INIT" in line, "a quad build whose sdkconfig adds PSRAM at boot is skipped: %s" % line)
        ok, _ = core.check_psram_hook(tables, "qio_qspi", unhooked, boot_init=False)
        expect(not ok, "the same build without boot-init still fails")
        for text, on in (("#define CONFIG_SPIRAM_BOOT_INIT 1\n", True),
                         ("#define CONFIG_SPIRAM 1\n#define CONFIG_SPIRAM_BOOT_INIT_X 1\n", False),
                         ("#define CONFIG_SPIRAM_BOOT_INIT 0\n", False),
                         ("// #define CONFIG_SPIRAM_BOOT_INIT 1\n", False), ("", False), (None, False)):
            expect(core.sdkconfig_boot_init(text) == on, "sdkconfig %r reads boot-init %s" % (text, on))
        for shape in ({"OFFBAND_TABLES_IN_PSRAM": 1}, [{"OFFBAND_TABLES_IN_PSRAM": "1"}, "ESP32"],
                      [{"OFFBAND_TABLES_IN_PSRAM": None}], "OFFBAND_TABLES_IN_PSRAM=1",
                      [("OFFBAND_TABLES_IN_PSRAM", None)]):
            expect(core.define_value(shape, "OFFBAND_TABLES_IN_PSRAM") == "1",
                   "the tables define reads 1 in the shape %r" % (shape,))
        expect(core.define_value([{"OTHER": 1}], "OFFBAND_TABLES_IN_PSRAM") is None, "an absent define reads None")
        expect(core.is_gui({"OFFBAND_GUI": 1}) and core.is_gui([{"OFFBAND_GUI": None}]),
               "OFFBAND_GUI is found in dict shapes")
        expect(not core.is_gui({"OFFBAND_GUI_PERF": 1}), "OFFBAND_GUI_PERF alone is not a GUI build")
        for kind, quad in (("qio_qspi", True), ("QIO_QSPI", True), ("opi_opi", False), ("qio_opi", False),
                           ("", False), (None, False)):
            expect(core.is_quad_psram(kind) == quad, "memory type %r is %squad" % (kind, "" if quad else "not "))

        print("the committed budget")
        real = core.BUDGET_FILE
        with open(real, encoding="utf-8") as fh:
            envs = json.load(fh)["envs"]
        for name in sorted(envs):
            expect(raises(lambda: core.load_entry(name, real)) is None, "%s has a well-formed entry" % name)
        expect("heltec_v4_r8_tft_companion_radio_ble_gui_diag" in envs, "the measured WR8 diag env is budgeted")
        r8 = envs.get("heltec_v4_r8_tft_companion_radio_ble_gui_diag", {}).get("max_bytes", 0)
        expect(DEC26_BYTES > r8, "the committed WR8 ceiling would have failed the Dec 26 image")
    finally:
        s.close()

    print()
    if FAILURES:
        print("ram-gate self-test: %d FAILED" % len(FAILURES))
        for f in FAILURES:
            print("  - " + f)
        return 1
    print("ram-gate self-test: all passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
