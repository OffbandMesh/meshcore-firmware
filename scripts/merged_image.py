#!/usr/bin/env python
"""Offband #2303: check a merged ESP32 release image, and read image headers.

Why this exists
---------------
A `-merged.bin` is what an owner writes over USB at 0x0: bootloader, partition
table and app in one file. On pioarduino 55.x the merge tool rewrites the
bootloader's header to whatever flash mode it is given, and `merge-bin.py` gave it
the board file's raw `qio`. The platform itself maps that to `dio`, so the merged
bootloader no longer matched the one the platform built, or today's release.
Nothing failed; the image just changed. This makes that a failure.

What `check_merged()` checks
----------------------------
1. A bootloader image (magic 0xE9) at the chip's bootloader offset, whose chip ID
   is this chip's, and whose flash mode is DIO or DOUT. QIO and QOUT fail.
2. A partition table (entry magic 0xAA 0x50) at 0x8000, with an app partition.
3. An app image at that partition's offset, with this chip's ID.
4. If the separate `firmware.bin` is given, the app in the merged image is
   byte-for-byte that file.

`header()` decodes the fields the plan compares across frameworks: chip ID,
minimum and maximum chip revision, and flash mode, frequency and size.

Usage
-----
    python scripts/merged_image.py MERGED.bin --chip esp32s3 [--app firmware.bin]
    python scripts/merged_image.py --header IMAGE.bin [--offset 0x10000]

Exit: 0 clean, 1 on any finding, 2 if the file can't be read.
"""

import argparse
import struct
import sys

IMAGE_MAGIC = 0xE9
PART_MAGIC = b"\xaa\x50"
PART_TABLE_OFFSET = 0x8000

CHIP_IDS = {"esp32": 0x0000, "esp32s2": 0x0002, "esp32c3": 0x0005, "esp32s3": 0x0009,
            "esp32c2": 0x000C, "esp32c6": 0x000D, "esp32h2": 0x0010, "esp32p4": 0x0012}
BOOTLOADER_OFFSET = {"esp32": 0x1000, "esp32s2": 0x1000, "esp32p4": 0x2000}  # others: 0x0
FLASH_MODES = {0: "qio", 1: "qout", 2: "dio", 3: "dout", 4: "fast_read", 5: "slow_read"}
SAFE_BOOT_MODES = {"dio", "dout"}


class ImageError(Exception):
    pass


def header(data, offset=0):
    """Decode an esp_image_header_t (24 bytes) at offset."""
    h = data[offset:offset + 24]
    if len(h) < 24:
        raise ImageError("no image header at 0x%x: the file ends first" % offset)
    if h[0] != IMAGE_MAGIC:
        raise ImageError("no image at 0x%x: magic 0x%02x, not 0x%02x" % (offset, h[0], IMAGE_MAGIC))
    chip_id, min_rev, min_full, max_full = struct.unpack_from("<HBHH", h, 12)
    return {
        "segments": h[1],
        "flash_mode": FLASH_MODES.get(h[2], "unknown(%d)" % h[2]),
        "flash_freq": h[3] & 0x0F,
        "flash_size": h[3] >> 4,
        "chip_id": chip_id,
        "min_chip_rev": min_rev,
        "min_chip_rev_full": min_full,
        "max_chip_rev_full": max_full,
        "hash_appended": h[23],
    }


def app_partitions(data):
    """(label, subtype, offset, size) for each app partition in the table at 0x8000."""
    out = []
    for i in range(PART_TABLE_OFFSET, PART_TABLE_OFFSET + 0xC00, 32):
        e = data[i:i + 32]
        if len(e) < 32 or e[:2] != PART_MAGIC:
            break
        ptype, subtype, off, size = struct.unpack_from("<BBII", e, 2)
        label = e[12:28].split(b"\x00", 1)[0].decode("ascii", "replace")
        if ptype == 0x00:
            out.append((label, subtype, off, size))
    return out


def check_merged(data, chip, app=None):
    """Returns a list of findings; empty means the merged image is sound."""
    if chip not in CHIP_IDS:
        return ["unknown chip %r" % chip]
    want = CHIP_IDS[chip]
    findings = []

    boff = BOOTLOADER_OFFSET.get(chip, 0x0)
    try:
        b = header(data, boff)
        if b["chip_id"] != want:
            findings.append("bootloader at 0x%x is for chip ID %d, not %s (%d)" % (boff, b["chip_id"], chip, want))
        if b["flash_mode"] not in SAFE_BOOT_MODES:
            findings.append("bootloader at 0x%x says flash mode %s; release bootloaders are DIO"
                            % (boff, b["flash_mode"].upper()))
    except ImageError as exc:
        findings.append("bootloader: %s" % exc)

    apps = app_partitions(data)
    if not apps:
        findings.append("no partition table with an app partition at 0x%x" % PART_TABLE_OFFSET)
        return findings
    # The image is written to the first app slot: factory if there is one, else ota_0.
    apps.sort(key=lambda a: (a[1] != 0x00, a[1] != 0x10, a[2]))
    label, _sub, aoff, asize = apps[0]
    try:
        a = header(data, aoff)
        if a["chip_id"] != want:
            findings.append("app at 0x%x (%s) is for chip ID %d, not %s (%d)" % (aoff, label, a["chip_id"], chip, want))
    except ImageError as exc:
        findings.append("app (%s): %s" % (label, exc))
        return findings
    if app is not None:
        got = data[aoff:aoff + len(app)]
        if got != app:
            findings.append("app at 0x%x is not byte-for-byte firmware.bin (%d bytes)" % (aoff, len(app)))
        if len(app) > asize:
            findings.append("firmware.bin is %d bytes, larger than %s (%d)" % (len(app), label, asize))
    return findings


def read(path):
    try:
        with open(path, "rb") as f:
            return f.read()
    except OSError as exc:
        raise ImageError("can't read %s: %s" % (path, exc))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("image")
    ap.add_argument("--chip")
    ap.add_argument("--app")
    ap.add_argument("--header", action="store_true", help="print the image header and exit")
    ap.add_argument("--offset", default="0", help="header offset (with --header)")
    args = ap.parse_args(argv)
    try:
        data = read(args.image)
        if args.header:
            for k, v in header(data, int(args.offset, 0)).items():
                print("%s=%s" % (k, v))
            return 0
        if not args.chip:
            print("ERROR: --chip is required to check a merged image")
            return 2
        app = read(args.app) if args.app else None
    except ImageError as exc:
        print("ERROR: %s" % exc)
        return 2
    findings = check_merged(data, args.chip, app)
    if findings:
        print("merged-image: FAIL  %s" % args.image)
        for f in findings:
            print("  " + f)
        return 1
    print("merged-image: OK  %s (%s)" % (args.image, args.chip))
    return 0


if __name__ == "__main__":
    sys.exit(main())
