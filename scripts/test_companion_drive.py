#!/usr/bin/env python3
"""Tests for the companion drive scripts' pure parts (#2938). No radio, no BLE stack.

Run: python scripts/test_companion_drive.py
"""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import asyncio  # noqa: E402

import companion_pin_source as src  # noqa: E402
import companion_info as info  # noqa: E402
import companion_link as link  # noqa: E402
import companion_batt as batt  # noqa: E402

DOC = "# HARDWARE\n\n> banner\n\n## Uniform bench BLE PIN: `123987`\n\nOwner rule ...\n"


class PinFromHeading(unittest.TestCase):
    def test_reads_the_heading(self):
        self.assertEqual(src.pin_from_heading(DOC), "123987")

    def test_heading_anywhere_in_the_file(self):
        self.assertEqual(src.pin_from_heading("x\n" * 500 + DOC), "123987")

    def test_no_heading_fails(self):
        with self.assertRaises(src.PinError):
            src.pin_from_heading("# HARDWARE\n\nno pin here\n")

    def test_five_digits_fails(self):
        with self.assertRaises(src.PinError):
            src.pin_from_heading("## Uniform bench BLE PIN: `12398`\n")

    def test_seven_digits_fails(self):
        with self.assertRaises(src.PinError):
            src.pin_from_heading("## Uniform bench BLE PIN: `1239870`\n")

    def test_leading_zero_heading_fails(self):
        # The firmware's blePinValid() takes 100000-999999; 012345 would arrive as 12345.
        with self.assertRaises(src.PinError):
            src.pin_from_heading("## Uniform bench BLE PIN: `012345`\n")

    def test_heading_must_start_the_line(self):
        with self.assertRaises(src.PinError):
            src.pin_from_heading("see ## Uniform bench BLE PIN: `123987`\n")

    def test_error_never_carries_a_pin(self):
        try:
            src.pin_from_heading("## Uniform bench BLE PIN: `12398`\n")
        except src.PinError as e:
            self.assertNotIn("12398", str(e))


class PinFromFile(unittest.TestCase):
    def test_trailing_newline_ignored(self):
        self.assertEqual(src.pin_from_file_text("654321\n"), "654321")

    def test_letters_fail(self):
        with self.assertRaises(src.PinError):
            src.pin_from_file_text("65432a")

    def test_leading_zero_fails(self):
        with self.assertRaises(src.PinError):
            src.pin_from_file_text("012345")

    def test_range_ends_pass(self):
        self.assertEqual(src.pin_from_file_text("100000"), "100000")
        self.assertEqual(src.pin_from_file_text("999999"), "999999")

    def test_empty_fails(self):
        with self.assertRaises(src.PinError):
            src.pin_from_file_text("\n")

    def test_non_ascii_digits_fail(self):
        with self.assertRaises(src.PinError):
            src.pin_from_file_text("\u0661\u0662\u0663\u0664\u0665\u0666")  # Arabic-Indic digits

    def test_error_never_carries_the_text(self):
        try:
            src.pin_from_file_text("98765")
        except src.PinError as e:
            self.assertNotIn("98765", str(e))


class LoadPin(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.saved = os.environ.get("OFFBAND_HARDWARE_LOCAL")
        self.addCleanup(self._restore)

    def _restore(self):
        if self.saved is None:
            os.environ.pop("OFFBAND_HARDWARE_LOCAL", None)
        else:
            os.environ["OFFBAND_HARDWARE_LOCAL"] = self.saved

    def _write(self, name, text):
        path = os.path.join(self.dir.name, name)
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(text)
        return path

    def test_pin_file_wins(self):
        os.environ["OFFBAND_HARDWARE_LOCAL"] = self._write("hw.md", DOC)
        self.assertEqual(src.load_pin(self._write("pin", "111222\n")), "111222")

    def test_heading_file_from_env(self):
        os.environ["OFFBAND_HARDWARE_LOCAL"] = self._write("hw.md", DOC)
        self.assertEqual(src.load_pin(), "123987")

    def test_missing_hardware_local_fails(self):
        os.environ["OFFBAND_HARDWARE_LOCAL"] = os.path.join(self.dir.name, "absent.md")
        with self.assertRaises(src.PinError):
            src.load_pin()

    def test_default_path_is_the_primary_clone(self):
        os.environ.pop("OFFBAND_HARDWARE_LOCAL", None)
        path = src.hardware_local_path()
        self.assertTrue(os.path.isabs(path))
        self.assertEqual(os.path.basename(path), "HARDWARE.local.md")
        # The primary clone is the one whose .git is a DIRECTORY; a worktree's .git is a file.
        # So from a worktree or a plain clone alike, the path must land beside a .git directory.
        self.assertTrue(os.path.isdir(os.path.join(os.path.dirname(path), ".git")), path)


class ParseAddress(unittest.TestCase):
    def test_upper_and_lower_case(self):
        self.assertEqual(src.parse_address("AA:BB:CC:DD:EE:0F"), 0xAABBCCDDEE0F)
        self.assertEqual(src.parse_address("aa:bb:cc:dd:ee:0f"), 0xAABBCCDDEE0F)

    def test_bad_addresses_fail(self):
        for bad in ("", "AA:BB:CC:DD:EE", "AA-BB-CC-DD-EE-FF", "AABBCCDDEEFF", "GG:BB:CC:DD:EE:FF",
                    "AA:BB:CC:DD:EE:FF:00", None):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                src.parse_address(bad)


class SafeFields(unittest.TestCase):
    def test_drops_identity_fields(self):
        si = {"tx_power": 22, "public_key": "ab" * 32, "adv_lat": 1.0, "adv_lon": 2.0, "name": "n"}
        self.assertEqual(info.safe_fields(si, info.SELF_INFO_SAFE), {"tx_power": 22})

    def test_drops_the_pin(self):
        di = {"model": "Heltec V3", "ble_pin": 123456, "ver": "1.7.1"}
        out = info.safe_fields(di, info.DEVICE_INFO_SAFE)
        self.assertNotIn("ble_pin", out)
        self.assertEqual(out, {"model": "Heltec V3", "ver": "1.7.1"})

    def test_none_payload(self):
        self.assertEqual(info.safe_fields(None, info.SELF_INFO_SAFE), {})

    def test_safe_lists_hold_no_identity_key(self):
        for key in ("public_key", "adv_lat", "adv_lon", "name", "ble_pin"):
            self.assertNotIn(key, info.SELF_INFO_SAFE + info.DEVICE_INFO_SAFE)


class SafeBattery(unittest.TestCase):
    def test_keeps_battery_and_storage_only(self):
        p = {"level": 4069, "used_kb": 8, "total_kb": 1404, "extra": "x"}
        self.assertEqual(batt.safe_battery(p), {"level": 4069, "used_kb": 8, "total_kb": 1404})

    def test_none_payload(self):
        self.assertEqual(batt.safe_battery(None), {})


class Connect(unittest.TestCase):
    CANCELED = OSError("[WinError -2147023673] The operation was canceled by the user.")

    def _run(self, outcomes, retries=1):
        calls, logs = [], []

        async def factory(kind, target):
            calls.append((kind, target))
            out = outcomes[len(calls) - 1]
            if isinstance(out, Exception):
                raise out
            return out

        mc = asyncio.run(link.connect("ble", "AA:BB:CC:DD:EE:FF", retries=retries, wait_s=0,
                                      factory=factory, log=logs.append))
        return mc, calls, logs

    def test_first_try_is_silent(self):
        mc, calls, logs = self._run(["mc"])
        self.assertEqual((mc, len(calls), logs), ("mc", 1, []))

    def test_winrt_cancel_then_success_retries_and_says_so(self):
        mc, calls, logs = self._run([self.CANCELED, "mc"])
        self.assertEqual((mc, len(calls)), ("mc", 2))
        self.assertTrue(any("retrying" in m for m in logs))
        self.assertTrue(any("connected on retry 1" in m for m in logs))

    def test_no_response_then_success(self):
        mc, calls, logs = self._run([None, "mc"])
        self.assertEqual(mc, "mc")
        self.assertTrue(any("no response" in m for m in logs))

    def test_gives_up_and_reports(self):
        mc, calls, logs = self._run([self.CANCELED, self.CANCELED])
        self.assertIsNone(mc)
        self.assertEqual(len(calls), 2)
        self.assertTrue(any("failed after 2 attempt" in m for m in logs))

    def test_no_retry_when_retries_zero(self):
        mc, calls, logs = self._run([self.CANCELED], retries=0)
        self.assertIsNone(mc)
        self.assertEqual(len(calls), 1)

    def test_other_exceptions_are_not_swallowed(self):
        with self.assertRaises(KeyError):
            self._run([KeyError("bug")])

    def test_bleak_disconnected_is_retried(self):
        class FakeBleakError(Exception):
            pass

        calls = []

        async def factory(kind, target):
            calls.append(1)
            if len(calls) == 1:
                raise FakeBleakError("disconnected")
            return "mc"

        logs = []
        mc = asyncio.run(link.connect("ble", "x", wait_s=0, factory=factory, log=logs.append,
                                      retry_on=(OSError, FakeBleakError)))
        self.assertEqual((mc, len(calls)), ("mc", 2))
        self.assertTrue(any("FakeBleakError: disconnected" in m for m in logs))

    def test_default_retry_set_includes_oserror(self):
        self.assertIn(OSError, link.retryable_errors())

    def test_bad_kind_fails(self):
        with self.assertRaises(ValueError):
            asyncio.run(link.connect("wifi", "x", factory=None))


if __name__ == "__main__":
    unittest.main(verbosity=1)
