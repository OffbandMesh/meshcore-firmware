#!/usr/bin/env python
"""Tests for tools/gui/make_color_icons.py (Epic Look #2623, Look-1b #2672).

    python scripts/test_make_color_icons.py
"""
import importlib.util
import os
import struct
import sys
import unittest
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
_spec = importlib.util.spec_from_file_location("mci", os.path.join(ROOT, "tools", "gui", "make_color_icons.py"))
mci = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(mci)


def paeth(a, b, c):
    # RFC 2083 6.6, written independently of the decoder under test.
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def png(w, h, pixels, filt=0, ctype=6, trim=0):
    """A minimal PNG from [(r,g,b,a)] row-major, every row with filter `filt`
    (0 None, 1 Sub, 2 Up, 3 Average, 4 Paeth). `trim` drops bytes from the
    end of the decompressed data, to make a truncated image."""
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    raw, prev = b"", bytes(w * 4)
    for y in range(h):
        row = b"".join(bytes(p) for p in pixels[y * w:(y + 1) * w])
        enc = bytearray(len(row))
        for i in range(len(row)):
            a = row[i - 4] if i >= 4 else 0
            b, c = prev[i], (prev[i - 4] if i >= 4 else 0)
            pred = {0: 0, 1: a, 2: b, 3: (a + b) // 2, 4: paeth(a, b, c)}[filt]
            enc[i] = (row[i] - pred) & 0xFF
        raw += bytes((filt,)) + bytes(enc)
        prev = row
    if trim:
        raw = raw[:-trim]
    ihdr = struct.pack(">IIBBBBB", w, h, 8, ctype, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")


class Decode(unittest.TestCase):
    # 3x3 with varied values, so every filter's prediction (including Paeth's
    # three-way choice and Average's rounding) is exercised on real neighbors.
    PX = [(10, 20, 30, 255), (200, 100, 50, 128), (0, 0, 0, 0),
          (255, 255, 255, 255), (7, 250, 3, 9), (128, 129, 127, 200),
          (90, 60, 30, 0), (1, 2, 3, 4), (250, 5, 125, 255)]

    def test_round_trips_every_filter_type(self):
        for filt in (0, 1, 2, 3, 4):
            w, h, rows = mci.decode_png(png(3, 3, self.PX, filt))
            self.assertEqual((w, h), (3, 3))
            self.assertEqual(b"".join(bytes(r) for r in rows), b"".join(bytes(p) for p in self.PX),
                             f"filter {filt}")

    def test_rejects_truncated_image_data(self):
        with self.assertRaises(ValueError):
            mci.decode_png(png(3, 3, self.PX, trim=5))

    def test_rejects_anything_but_8bit_rgba(self):
        with self.assertRaises(ValueError):
            mci.decode_png(png(1, 1, [(0, 0, 0)], ctype=2))
        with self.assertRaises(ValueError):
            mci.decode_png(b"GIF89a....")


class Resample(unittest.TestCase):
    def rows(self, w, h, px):
        return [bytearray(b"".join(bytes(p) for p in px[y * w:(y + 1) * w])) for y in range(h)]

    def test_a_flat_color_stays_that_color_at_any_size(self):
        for size in (1, 3, 5):   # 6 -> 5 doesn't divide evenly
            out = mci.resample(6, 6, self.rows(6, 6, [(40, 80, 160, 255)] * 36), size)
            self.assertEqual(set(out), {(40, 80, 160, 255)}, f"size {size}")

    def test_halving_averages_a_two_by_two_block(self):
        px = [(0, 0, 0, 255), (100, 100, 100, 255), (200, 200, 200, 255), (100, 100, 100, 255)]
        self.assertEqual(mci.resample(2, 2, self.rows(2, 2, px), 1), [(100, 100, 100, 255)])

    def test_transparent_pixels_color_does_not_bleed(self):
        # Half opaque red, half fully transparent "green": the result is red at
        # half alpha, not a red-green mix (the premultiplied-alpha guarantee).
        px = [(255, 0, 0, 255), (0, 255, 0, 0)]
        self.assertEqual(mci.resample(2, 1, self.rows(2, 1, px), 1), [(255, 0, 0, 128)])

    def test_fully_transparent_is_zero(self):
        self.assertEqual(mci.resample(2, 2, self.rows(2, 2, [(9, 9, 9, 0)] * 4), 1), [(0, 0, 0, 0)])

    def test_box_weights_sum_to_one(self):
        for src, dst in ((128, 24), (128, 16), (7, 3)):
            for ws in mci.box_weights(src, dst):
                self.assertAlmostEqual(sum(f for _, f in ws), 1.0, places=9)


class Outline(unittest.TestCase):
    """The white-outlined set for filled tiles (owner 2026-12-26, option C)."""

    def rows(self, w, h, px):
        return [bytearray(b"".join(bytes(p) for p in px[y * w:(y + 1) * w])) for y in range(h)]

    def dot(self):
        # An 8x8 source: opaque red in the middle 4x4, clear around it.
        return self.rows(8, 8, [(255, 0, 0, 255) if 2 <= x < 6 and 2 <= y < 6 else (0, 0, 0, 0)
                                for y in range(8) for x in range(8)])

    def test_the_art_keeps_its_color_and_a_solid_white_ring_surrounds_it(self):
        out = mci.outlined(8, 8, self.dot(), 12, 8, 2.0)
        self.assertEqual(out[6 * 12 + 6], (255, 0, 0, 255))   # inside the art: untouched red
        self.assertEqual(out[6 * 12 + 3], (255, 255, 255, 255))   # 1 px outside its left edge: solid white
        self.assertEqual(out[0], (0, 0, 0, 0))   # far corner: clear

    def test_an_icon_with_nothing_solid_is_refused_not_written_without_a_ring(self):
        faint = self.rows(8, 8, [(255, 0, 0, 10)] * 64)
        with self.assertRaises(ValueError):
            mci.outlined(8, 8, faint, 12, 8, 2.0)


class Pack(unittest.TestCase):
    def test_rgb565_high_byte_first_then_alpha(self):
        self.assertEqual(mci.pack_rgb565a8_swapped([(255, 0, 0, 255)]), b"\xF8\x00\xFF")
        self.assertEqual(mci.pack_rgb565a8_swapped([(0, 255, 0, 7)]), b"\x07\xE0\x07")
        self.assertEqual(mci.pack_rgb565a8_swapped([(0, 0, 255, 0)]), b"\x00\x1F\x00")
        self.assertEqual(mci.pack_rgb565a8_swapped([(255, 255, 255, 128)]), b"\xFF\xFF\x80")


class Committed(unittest.TestCase):
    def test_every_source_png_exists(self):
        for name, cp in mci.ICONS:
            self.assertTrue(os.path.exists(os.path.join(mci.SRC_DIR, f"emoji_u{cp:x}.png")), name)

    def test_license_ships_beside_the_artwork(self):
        with open(os.path.join(mci.SRC_DIR, "OFL.txt"), encoding="utf-8") as f:
            self.assertIn("SIL Open Font License", f.read())

    def test_generated_files_are_up_to_date(self):
        self.assertEqual(mci.main(["--check"]), 0, "run tools/gui/make_color_icons.py and commit the result")


class Check(unittest.TestCase):
    """--check against copies in a temp dir, so the committed files are never touched."""

    def setUp(self):
        import tempfile
        self.dir = tempfile.mkdtemp()
        self.saved = (mci.OUT_H, mci.OUT_CPP)
        h, cpp = mci.render()
        mci.OUT_H, mci.OUT_CPP = os.path.join(self.dir, "ids.h"), os.path.join(self.dir, "data.cpp")
        self.h, self.cpp = h, cpp

    def tearDown(self):
        import shutil
        mci.OUT_H, mci.OUT_CPP = self.saved
        shutil.rmtree(self.dir)

    def write(self, path, text, newline="\n"):
        with open(path, "w", encoding="utf-8", newline=newline) as f:
            f.write(text)

    def test_passes_on_exact_output_and_on_a_crlf_checkout(self):
        for nl in ("\n", "\r\n"):
            self.write(mci.OUT_H, self.h, nl)
            self.write(mci.OUT_CPP, self.cpp, nl)
            self.assertEqual(mci.main(["--check"]), 0, repr(nl))

    def test_fails_on_one_changed_pixel_byte_or_a_missing_file(self):
        self.write(mci.OUT_H, self.h)
        self.write(mci.OUT_CPP, self.cpp.replace("0x", "0X", 1))
        self.assertEqual(mci.main(["--check"]), 1)
        os.remove(mci.OUT_CPP)
        self.assertEqual(mci.main(["--check"]), 1)


if __name__ == "__main__":
    unittest.main(verbosity=1)
