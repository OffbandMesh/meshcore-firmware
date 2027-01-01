#!/usr/bin/env python
"""Self-test for check_nrf52_noinit_placement.py (#378). Positive and negative cases."""

import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_nrf52_noinit_placement as c  # noqa: E402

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
        h = ("  3 .bss          0002a020  20006444  000909b0  00076444  2**3\n"
             "                  ALLOC\n"
             "  4 .noinit       0000102c  20030464  000ba9d0  00076444  2**2\n"
             "                  ALLOC\n")
        self.assertEqual(c.noinit_bounds(h),
                         {"__start_noinit": 0x20030464, "__stop_noinit": 0x20031490,
                          "__noinit_contents": 0})

    def test_loaded_noinit_in_image_fails(self):
        # Placed after .bss but without NOLOAD: the image carries it.
        h = ("  4 .noinit       0000102c  20030464  000ba9d0  00076444  2**2\n"
             "                  CONTENTS, ALLOC, LOAD, DATA\n")
        s = {"__bss_start__": 0x20006444, "__bss_end__": 0x20030464, "__HeapBase": 0x20031490}
        s.update(c.noinit_bounds(h))
        self.assertIn("not NOLOAD", c.check_symbols(s)[0])

    def test_script_without_noload_fails(self):
        out = c.check_ld("SECTIONS\n{\n  .noinit : ALIGN(4) { } > RAM\n} INSERT AFTER .bss;\n")
        self.assertEqual(len(out), 1)
        self.assertIn("NOLOAD", out[0][1])

    def test_argparse_rejects_typo(self):
        with self.assertRaises(SystemExit):
            c.main(["--envs-check"])

    def test_no_noinit_in_section_table(self):
        self.assertEqual(c.noinit_bounds("  3 .bss  0002a020  20006444  000909b0\n"), {})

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
