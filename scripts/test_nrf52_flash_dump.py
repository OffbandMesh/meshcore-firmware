#!/usr/bin/env python3
"""Tests for scripts/nrf52_flash_dump.py against a fake dump-image device (#2734)."""
import io
import json
import sys
import tempfile
import unittest
import zlib
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import nrf52_flash_dump as dump  # noqa: E402

DEVICEID = "1234ABCD5678EF90"   # made up; never a real unit's ID


class FakeDevice:
    """Speaks the dump image's protocol over an in-memory 'port'."""

    def __init__(self, flash=8192, qspi=8192, deviceid=DEVICEID, corrupt_once=None, drift=False):
        self.mem = {"F": bytes((i * 7) & 0xFF for i in range(flash)),
                    "Q": bytes((i * 13) & 0xFF for i in range(qspi))}
        self.ficr = bytes(range(256)) * 4
        self.uicr = b"\xff" * 0x400
        self.flash, self.qspi, self.deviceid = flash, qspi, deviceid
        self.corrupt_once = set(corrupt_once or [])
        self.drift = drift      # change memory between passes
        self.reads = 0
        self.out = bytearray()
        self.timeout = 2

    def _data(self, region, addr, n):
        if region == "F" and addr >= 0x10001000:
            return self.uicr[addr - 0x10001000:addr - 0x10001000 + n]
        if region == "F" and addr >= 0x10000000:
            return self.ficr[addr - 0x10000000:addr - 0x10000000 + n]
        return self.mem[region][addr:addr + n]

    def write(self, b):
        line = b.decode().strip()
        if line == "I":
            self.out += (f"ID deviceid={self.deviceid} jedec=856015 flash={self.flash} "
                         f"qspi={self.qspi} proto=1\n").encode()
            return
        _, region, addr, n = line.split()
        addr, n = int(addr, 16), int(n)
        self.reads += 1
        data = bytearray(self._data(region, addr, n))
        crc = zlib.crc32(bytes(data)) & 0xFFFFFFFF
        if (region, addr) in self.corrupt_once:
            self.corrupt_once.discard((region, addr))
            data[0] ^= 0xFF                      # bad payload, good-looking CRC
        if region == "F" and addr == 0:
            self.zero_reads = getattr(self, "zero_reads", 0) + 1
        if self.drift and region == "F" and addr == 0 and self.zero_reads >= 2:  # second pass
            data[1] ^= 0x01
            crc = zlib.crc32(bytes(data)) & 0xFFFFFFFF
        self.out += f"D {addr:08X} {n} {crc:08X}\n".encode() + bytes(data)

    def read(self, n):
        chunk = bytes(self.out[:n])
        del self.out[:n]
        return chunk

    def reset_input_buffer(self):
        self.out.clear()

    def close(self):
        pass


def run(dev, expect=DEVICEID):
    tmp = tempfile.mkdtemp()
    hist = Path(tmp) / "hist.jsonl"
    argv = ["x", "--port", "COMX", "--name", "unit", "--expect-deviceid", expect,
            "--out-dir", str(Path(tmp) / "out")]
    with mock.patch.object(dump.serial, "Serial", return_value=dev), \
         mock.patch.object(dump.offband_state, "flash_history_path", return_value=hist), \
         mock.patch.object(dump.time, "sleep"), \
         mock.patch.object(sys, "argv", argv), \
         redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
        rc = dump.main()
    return rc, Path(tmp) / "out", hist


class TestFlashDump(unittest.TestCase):
    def test_good_dump_writes_every_region_and_manifest(self):
        dev = FakeDevice()
        rc, out, hist = run(dev)
        self.assertEqual(rc, 0)
        self.assertEqual((out / "internal.bin").read_bytes(), dev.mem["F"])
        self.assertEqual((out / "qspi.bin").read_bytes(), dev.mem["Q"])
        self.assertEqual((out / "ficr.bin").read_bytes(), dev.ficr)
        self.assertEqual((out / "uicr.bin").read_bytes(), dev.uicr)
        m = json.loads((out / "manifest.json").read_text())
        self.assertEqual(m["deviceid"], DEVICEID)
        self.assertEqual(set(m["regions"]), {"internal", "ficr", "uicr", "qspi"})
        self.assertTrue(all(r["two_pass_match"] for r in m["regions"].values()))
        self.assertIn("backup-nrf52-dump", hist.read_text())

    def test_corrupted_chunk_is_retried_not_saved(self):
        dev = FakeDevice(corrupt_once=[("F", 4096), ("Q", 0)])
        rc, out, _ = run(dev)
        self.assertEqual(rc, 0)
        self.assertEqual((out / "internal.bin").read_bytes(), dev.mem["F"])
        self.assertEqual((out / "qspi.bin").read_bytes(), dev.mem["Q"])

    def test_wrong_device_is_refused_before_any_read(self):
        dev = FakeDevice(deviceid="FFFF0000FFFF0000")
        rc, out, hist = run(dev)
        self.assertEqual(rc, 2)
        self.assertEqual(dev.reads, 0)
        self.assertFalse(out.exists())
        self.assertFalse(hist.exists())

    def test_passes_that_disagree_fail_the_backup(self):
        dev = FakeDevice(drift=True)
        rc, out, _ = run(dev)
        self.assertEqual(rc, 3)
        self.assertFalse((out / "internal.bin").exists())

    def test_device_id_compare_ignores_case(self):
        rc, _, _ = run(FakeDevice(), expect=DEVICEID.lower())
        self.assertEqual(rc, 0)


if __name__ == "__main__":
    unittest.main()
