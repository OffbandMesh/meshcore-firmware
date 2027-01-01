#!/usr/bin/env python
"""Self-test for check_nrf52_noinit_placement.py (#378). Positive and negative cases."""

import os
import shutil
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_nrf52_noinit_placement as c  # noqa: E402


def make_elf32(sections, symbols):
    """A minimal little-endian ELF32: the given (name, type, addr, size) sections plus
    .shstrtab, .symtab and .strtab, so read_elf32 is tested on real bytes."""
    shstr = b"\x00"
    names = []
    for n in [s[0] for s in sections] + [".shstrtab", ".symtab", ".strtab"]:
        names.append(len(shstr))
        shstr += n.encode() + b"\x00"
    strtab, syms = b"\x00", struct.pack("<IIIBBH", 0, 0, 0, 0, 0, 0)
    for n, v in symbols.items():
        syms += struct.pack("<IIIBBH", len(strtab), v, 0, 0, 0, 0)
        strtab += n.encode() + b"\x00"
    body = shstr + syms + strtab
    off_shstr, off_sym, off_str = 52, 52 + len(shstr), 52 + len(shstr) + len(syms)
    shoff = 52 + len(body)
    n_user = len(sections)
    hdr = bytearray(52)
    hdr[0:6] = b"\x7fELF\x01\x01"
    struct.pack_into("<I", hdr, 0x20, shoff)
    struct.pack_into("<HHH", hdr, 0x2E, 40, n_user + 4, n_user + 1)
    table = bytes(40)  # the null section
    for (name, typ, addr, size), idx in zip(sections, names):
        table += struct.pack("<IIIIIIIIII", idx, typ, 3, addr, 0, size, 0, 0, 4, 0)
    table += struct.pack("<IIIIIIIIII", names[n_user], 3, 0, 0, off_shstr, len(shstr), 0, 0, 1, 0)
    table += struct.pack("<IIIIIIIIII", names[n_user + 1], c.SHT_SYMTAB, 0, 0, off_sym,
                         len(syms), n_user + 3, 0, 4, 16)
    table += struct.pack("<IIIIIIIIII", names[n_user + 2], 3, 0, 0, off_str, len(strtab), 0, 0, 1, 0)
    return bytes(hdr) + body + table

GOOD = """
SECTIONS
{
  .fs_data : { KEEP(*(.fs_data)) } > RAM
} INSERT AFTER .data;

/* .noinit (NOLOAD) : must not be read from this comment */
SECTIONS
{
  .noinit (NOLOAD) : ALIGN(4)
  {
    KEEP(*(.noinit))
  } > RAM
} INSERT AFTER .bss;
INCLUDE "nrf52_common.ld"
"""

# The #361 layout that wiped every record: inside the startup copy loop.
OLD = """
SECTIONS
{
  .fs_data : { KEEP(*(.fs_data)) } > RAM
  .noinit (NOLOAD) :
  {
    KEEP(*(.noinit))
  } > RAM
} INSERT AFTER .data;
"""


class LdText(unittest.TestCase):
    def test_after_bss_passes(self):
        self.assertEqual(c.check_ld(GOOD), [])

    def test_after_data_fails(self):
        out = c.check_ld(OLD)
        self.assertEqual(len(out), 1)
        self.assertIn("INSERT AFTER .data", out[0][1])
        self.assertEqual(out[0][0], 5)

    def test_before_bss_fails(self):
        self.assertTrue(c.check_ld(GOOD.replace("INSERT AFTER .bss", "INSERT BEFORE .bss")))

    def test_after_heap_passes_rule_only_for_bss(self):
        # Only .bss is accepted: anything else is reported, never assumed safe.
        self.assertTrue(c.check_ld(GOOD.replace("INSERT AFTER .bss", "INSERT AFTER .heap")))

    def test_missing_fails(self):
        out = c.check_ld("SECTIONS { .fs_data : {} > RAM } INSERT AFTER .data;")
        self.assertIn("defines no .noinit", out[0][1])

    def test_only_in_comment_counts_as_missing(self):
        out = c.check_ld("/* .noinit (NOLOAD) : */\nSECTIONS { .x : {} > RAM } INSERT AFTER .bss;")
        self.assertIn("defines no .noinit", out[0][1])

    def test_twice_fails(self):
        doubled = GOOD + GOOD.split("INCLUDE")[0]
        self.assertEqual(len(c.check_ld(doubled)), 2)

    def test_no_insert_fails(self):
        out = c.check_ld("SECTIONS\n{\n  .noinit (NOLOAD) : { } > RAM\n}\n")
        self.assertIn("no INSERT", out[0][1])

    def test_outside_sections_fails(self):
        out = c.check_ld(".noinit (NOLOAD) : { } > RAM\n")
        self.assertIn("outside any SECTIONS", out[0][1])


class Symbols(unittest.TestCase):
    # The real X1 diag image's addresses, before and after #378.
    AFTER = {"__start_noinit": 0x20030464, "__stop_noinit": 0x20031490,
             "__bss_start__": 0x20006444, "__bss_end__": 0x20030464, "__HeapBase": 0x20031490}
    BEFORE = {"__start_noinit": 0x20006444, "__stop_noinit": 0x20007470,
              "__bss_start__": 0x20007470, "__bss_end__": 0x2003148c, "__HeapBase": 0x2003148c}

    def test_fixed_image_passes(self):
        self.assertEqual(c.check_symbols(self.AFTER), [])

    def test_old_image_fails(self):
        out = c.check_symbols(self.BEFORE)
        self.assertEqual(len(out), 1)
        self.assertIn("before __bss_end__", out[0])

    def test_heap_overlap_fails(self):
        s = dict(self.AFTER, __HeapBase=0x20031000)
        self.assertIn("heap overlaps", c.check_symbols(s)[0])

    def test_noinit_bounds_from_section_table(self):
        rows = [(".bss", c.SHT_NOBITS, 0x20006444, 0x2a020),
                (".noinit", c.SHT_NOBITS, 0x20030464, 0x102c)]
        self.assertEqual(c.noinit_bounds(rows),
                         {"__start_noinit": 0x20030464, "__stop_noinit": 0x20031490,
                          "__noinit_contents": 0})

    def test_loaded_noinit_in_image_fails(self):
        # Placed after .bss but without NOLOAD: PROGBITS, the image carries it.
        rows = [(".noinit", 1, 0x20030464, 0x102c)]
        s = {"__bss_start__": 0x20006444, "__bss_end__": 0x20030464, "__HeapBase": 0x20031490}
        s.update(c.noinit_bounds(rows))
        self.assertIn("not NOLOAD", c.check_symbols(s)[0])

    def test_script_without_noload_fails(self):
        out = c.check_ld("SECTIONS\n{\n  .noinit : ALIGN(4) { } > RAM\n} INSERT AFTER .bss;\n")
        self.assertEqual(len(out), 1)
        self.assertIn("NOLOAD", out[0][1])

    def test_noload_lookalike_fails(self):
        # (expr) without the NOLOAD keyword is a VMA address: the section loads.
        out = c.check_ld("SECTIONS\n{\n  .noinit (NOLOAD_ADDR) : { } > RAM\n} INSERT AFTER .bss;\n")
        self.assertIn("NOLOAD", out[0][1])

    def test_orphan_noinit_section_fails(self):
        rows = [(".noinit.foo", 1, 0x200065b8, 0x10),
                (".noinit", c.SHT_NOBITS, 0x20030464, 0x102c)]
        s = {"__bss_start__": 0x20006444, "__bss_end__": 0x20030464, "__HeapBase": 0x20031490}
        s.update(c.noinit_bounds(rows))
        self.assertTrue(any("other .noinit" in m for m in c.check_symbols(s)))

    def elf(self, noinit_addr, noinit_type=None):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d)
        path = os.path.join(d, "firmware.elf")
        with open(path, "wb") as fh:
            fh.write(make_elf32(
                [(".bss", c.SHT_NOBITS, 0x20006444, 0x2a020),
                 (".noinit", noinit_type or c.SHT_NOBITS, noinit_addr, 0x102c)],
                {"__bss_start__": 0x20006444, "__bss_end__": 0x20030464,
                 "__HeapBase": 0x20031490}))
        return path

    def test_real_elf_reader_fixed_layout_passes(self):
        sections, sym = c.read_elf32(self.elf(0x20030464))
        self.assertIn((".noinit", c.SHT_NOBITS, 0x20030464, 0x102c), sections)
        self.assertEqual(sym["__bss_end__"], 0x20030464)
        self.assertEqual(c.check_symbols(c.read_symbols(self.elf(0x20030464))), [])

    def test_real_elf_reader_old_layout_fails(self):
        msgs = c.check_symbols(c.read_symbols(self.elf(0x20006444, noinit_type=1)))
        self.assertTrue(any("not NOLOAD" in m for m in msgs))
        self.assertTrue(any("inside a startup loop" in m for m in msgs))

    def test_not_an_elf_is_an_error(self):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d)
        path = os.path.join(d, "x.elf")
        with open(path, "wb") as fh:
            fh.write(b"not an elf at all, just bytes" * 4)
        with self.assertRaises(c.ElfError):
            c.read_elf32(path)

    def test_argparse_rejects_typo(self):
        with self.assertRaises(SystemExit):
            c.main(["--envs-check"])

    def test_no_noinit_in_section_table(self):
        self.assertEqual(c.noinit_bounds([(".bss", c.SHT_NOBITS, 0x20006444, 0x2a020)]), {})

    def test_missing_symbol_fails(self):
        s = dict(self.AFTER)
        del s["__HeapBase"]
        self.assertIn("lacks symbol", c.check_symbols(s)[0])


class Tree(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp()
        os.makedirs(os.path.join(self.root, "boards"))
        os.makedirs(os.path.join(self.root, "variants", "x"))

    def tearDown(self):
        shutil.rmtree(self.root)

    def write(self, rel, text):
        with open(os.path.join(self.root, rel), "w") as fh:
            fh.write(text)

    def test_clean_tree(self):
        self.write("boards/nrf52840_a.ld", GOOD)
        self.write("variants/x/platformio.ini", "board_build.ldscript = boards/nrf52840_a.ld\n")
        self.assertEqual(c.main(["--root", self.root]), 0)

    def test_bad_script_fails(self):
        self.write("boards/nrf52840_a.ld", OLD)
        self.assertEqual(c.main(["--root", self.root]), 1)

    def test_named_but_missing_fails(self):
        self.write("boards/nrf52840_a.ld", GOOD)
        self.write("variants/x/platformio.ini", "board_build.ldscript = boards/nrf52840_b.ld\n")
        self.assertEqual(c.main(["--root", self.root]), 1)

    def test_empty_tree_fails(self):
        self.assertEqual(c.main(["--root", self.root]), 1)

    def with_config(self, cfg):
        real = c.read_config
        c.read_config = lambda root: cfg
        self.addCleanup(setattr, c, "read_config", real)

    def test_env_non_nrf52_still_checks_scripts(self):
        self.write("boards/nrf52840_a.ld", OLD)
        self.with_config([["env:esp", [["platform", "espressif32"]]]])
        self.assertEqual(c.main(["--root", self.root, "--env", "esp"]), 1)

    def test_env_nrf52_without_image_fails(self):
        self.write("boards/nrf52840_a.ld", GOOD)
        self.with_config([["env:rak", [["platform", NRF]]]])
        self.assertEqual(c.main(["--root", self.root, "--env", "rak"]), 2)

    def test_env_unknown_fails(self):
        self.write("boards/nrf52840_a.ld", GOOD)
        self.with_config([])
        self.assertEqual(c.main(["--root", self.root, "--env", "nope"]), 1)


OWN = {"boards/nrf52840_s140_v6.ld", "boards/nrf52840_s140_v7_extrafs.ld"}
NRF = "nordicnrf52@10.0.0"


class UnscriptedEnvs(unittest.TestCase):
    """Rule 4: an nRF52 env that names no repo-local script gets the core's broken one."""

    def test_repo_script_passes(self):
        cfg = [["env:a", [["platform", NRF], ["board_build.ldscript", "boards/nrf52840_s140_v6.ld"]]]]
        self.assertEqual(c.unscripted_envs(cfg, OWN), [])

    def test_unset_script_fails(self):
        # The live case: RAK_4631_repeater named none and linked .noinit after .data.
        cfg = [["env:RAK_4631_repeater", [["platform", NRF], ["board", "rak4631"]]]]
        self.assertEqual(c.unscripted_envs(cfg, OWN), [("RAK_4631_repeater", None)])

    def test_foreign_script_fails(self):
        cfg = [["env:a", [["platform", NRF], ["board_build.ldscript", "nrf52840_s140_v6.ld"]]]]
        self.assertEqual(c.unscripted_envs(cfg, OWN), [("a", "nrf52840_s140_v6.ld")])

    def test_windows_separators_pass(self):
        cfg = [["env:a", [["platform", NRF], ["board_build.ldscript", "boards\\nrf52840_s140_v6.ld"]]]]
        self.assertEqual(c.unscripted_envs(cfg, OWN), [])

    def test_env_platform_lookup(self):
        cfg = [["env:a", [["platform", NRF]]], ["env:esp", [["platform", "espressif32"]]]]
        self.assertEqual(c.env_platform(cfg, "a"), NRF)
        self.assertEqual(c.env_platform(cfg, "esp"), "espressif32")
        self.assertIsNone(c.env_platform(cfg, "missing"))

    def test_non_nrf52_and_non_env_ignored(self):
        cfg = [["env:esp", [["platform", "espressif32"]]],
               ["nrf52_base", [["platform", NRF]]]]
        self.assertEqual(c.unscripted_envs(cfg, OWN), [])


if __name__ == "__main__":
    unittest.main(verbosity=1)
