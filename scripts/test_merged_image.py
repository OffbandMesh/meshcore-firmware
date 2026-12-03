#!/usr/bin/env python
"""Self-test for merged_image.py (#2303). Positive and negative cases, on
synthetic images, so it runs in config-lint with no build."""

import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import merged_image as mi  # noqa: E402

FAILURES = []
MODES = {"qio": 0, "qout": 1, "dio": 2, "dout": 3}


def expect(condition, label):
    print("  %s  %s" % ("pass" if condition else "FAIL", label))
    if not condition:
        FAILURES.append(label)


def image_header(chip_id, mode="dio", size_nibble=2, freq_nibble=0xF, min_full=0, max_full=199):
    h = bytearray(24)
    h[0] = 0xE9
    h[1] = 3
    h[2] = MODES[mode]
    h[3] = (size_nibble << 4) | freq_nibble
    struct.pack_into("<HBHH", h, 12, chip_id, 0, min_full, max_full)
    h[23] = 1
    return bytes(h)


def part_entry(ptype, subtype, offset, size, label):
    return b"\xaa\x50" + struct.pack("<BBII", ptype, subtype, offset, size) + \
        label.encode().ljust(16, b"\x00") + b"\x00" * 4


def merged(chip="esp32s3", boot_mode="dio", boot_chip=None, app_chip=None, app=None,
           table=True, app_off=0x10000, boot_off=None):
    cid = mi.CHIP_IDS[chip]
    boff = mi.BOOTLOADER_OFFSET.get(chip, 0) if boot_off is None else boot_off
    app = app if app is not None else image_header(cid if app_chip is None else app_chip) + b"APP" * 100
    data = bytearray(b"\xff" * (app_off + len(app)))
    boot = image_header(cid if boot_chip is None else boot_chip, mode=boot_mode)
    data[boff:boff + len(boot)] = boot
    if table:
        t = part_entry(1, 2, 0x9000, 0x5000, "nvs") + part_entry(1, 0, 0xE000, 0x2000, "otadata") + \
            part_entry(0, 0x10, app_off, 0x1B0000, "app0") + part_entry(0, 0x11, 0x1C0000, 0x1B0000, "app1")
        data[0x8000:0x8000 + len(t)] = t
    data[app_off:app_off + len(app)] = app
    return bytes(data), app


def main():
    print("sound merged images that must pass")
    for chip in ("esp32s3", "esp32c3", "esp32c6", "esp32"):
        data, app = merged(chip)
        f = mi.check_merged(data, chip, app)
        expect(f == [], "%s, DIO bootloader at its offset, app matches firmware.bin (got %r)" % (chip, f))
    data, app = merged("esp32s3", boot_mode="dout")
    expect(mi.check_merged(data, "esp32s3", app) == [], "a DOUT bootloader (the platform's mode for OPI flash)")
    data, _app = merged("esp32c6")
    expect(mi.check_merged(data, "esp32c6") == [], "without firmware.bin, the layout alone is checked")

    print("defects that must fail")
    data, app = merged("esp32s3", boot_mode="qio")
    f = mi.check_merged(data, "esp32s3", app)
    expect(len(f) == 1 and "QIO" in f[0], "a merged bootloader whose header says QIO (got %r)" % f)
    data, app = merged("esp32c3", boot_mode="qout")
    f = mi.check_merged(data, "esp32c3", app)
    expect(len(f) == 1 and "QOUT" in f[0], "a QOUT bootloader (got %r)" % f)
    data, app = merged("esp32", boot_off=0x0)
    f = mi.check_merged(data, "esp32", app)
    expect(any("bootloader" in x and "0x1000" in x for x in f),
           "a classic ESP32 bootloader at 0x0 instead of 0x1000 (got %r)" % f)
    data, app = merged("esp32c6", boot_chip=mi.CHIP_IDS["esp32c3"])
    f = mi.check_merged(data, "esp32c6", app)
    expect(len(f) == 1 and "bootloader" in f[0] and "chip ID 5" in f[0], "a C3 bootloader in a C6 image (got %r)" % f)
    data, app = merged("esp32s3", app_chip=mi.CHIP_IDS["esp32"])
    f = mi.check_merged(data, "esp32s3", app)
    expect(len(f) == 1 and f[0].startswith("app at 0x10000"), "an app built for another chip (got %r)" % f)
    data, app = merged("esp32s3", table=False)
    f = mi.check_merged(data, "esp32s3", app)
    expect(len(f) == 1 and "no partition table" in f[0], "no partition table at 0x8000 (got %r)" % f)
    data, app = merged("esp32s3")
    other = app[:-1] + b"X"
    f = mi.check_merged(data, "esp32s3", other)
    expect(len(f) == 1 and "byte-for-byte" in f[0], "the merged app differs from firmware.bin (got %r)" % f)
    data, app = merged("esp32s3", app_off=0x20000)
    data = data[:0x10000]
    f = mi.check_merged(data, "esp32s3")
    expect(len(f) == 1 and "app (app0)" in f[0], "the image ends before the app (got %r)" % f)
    f = mi.check_merged(b"", "esp32s99")
    expect(f == ["unknown chip 'esp32s99'"], "an unknown chip is a finding, not a pass")

    print("header decoding")
    h = mi.header(image_header(0x0D, mode="dio", size_nibble=2, freq_nibble=0xF, min_full=0, max_full=99))
    expect(h["chip_id"] == 13 and h["flash_mode"] == "dio" and h["flash_size"] == 2 and h["flash_freq"] == 15
           and h["max_chip_rev_full"] == 99, "fields decode as esp_image_header_t (got %r)" % h)
    try:
        mi.header(b"\x00" * 24)
        expect(False, "a wrong magic raises")
    except mi.ImageError:
        expect(True, "a wrong magic raises")

    if FAILURES:
        print("\n%d FAILED" % len(FAILURES))
        return 1
    print("\nall passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
