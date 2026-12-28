#!/usr/bin/env python3
"""Full read-only backup of an nRF52840 board running the flash dump image (#2734).

Flash tools/nrf52_flash_dump (env *_flashdump) app-only first, then run:

    python scripts/nrf52_flash_dump.py --port COM21 --name <device> --expect-deviceid <16 hex>

It reads the whole 1 MB internal flash (MBR, SoftDevice, application area,
settings/identity filesystems, bootloader), FICR, UICR and the external QSPI
chip, each in 4 KB chunks with a CRC32 per chunk, retrying a chunk that fails.
Every region is read TWICE and the two passes must match byte for byte, so a
flaky link cannot produce a silently wrong backup.

Output: <state dir>/flash-backups/<name>-<timestamp>/ with one .bin per region
and manifest.json (sizes, SHA-256, device ID, JEDEC ID). A flash-history entry
is appended. The device ID read from FICR must match --expect-deviceid, so the
backup cannot be taken from the wrong board.

Note: the application area of internal.bin holds the dump image itself, because
it had to be flashed to run. Take the bootloader drive's CURRENT.UF2 before
flashing the dump image to keep the original firmware.
"""
import argparse
import hashlib
import json
import sys
import time
import zlib
from pathlib import Path

import serial  # pyserial

sys.path.insert(0, str(Path(__file__).resolve().parent))
import offband_state  # noqa: E402

CHUNK = 4096
RETRIES = 4


class DumpError(RuntimeError):
    pass


def readline(port, timeout=3.0):
    end = time.time() + timeout
    buf = b""
    while time.time() < end:
        c = port.read(1)
        if not c:
            continue
        if c == b"\n":
            return buf.rstrip(b"\r").decode("ascii", "replace")
        buf += c
    raise DumpError(f"timeout waiting for a line (got {buf!r})")


def identify(port):
    port.reset_input_buffer()
    port.write(b"I\n")
    for _ in range(5):
        line = readline(port)
        if line.startswith("ID "):
            fields = dict(kv.split("=", 1) for kv in line[3:].split())
            return fields
    raise DumpError("no ID reply: is the dump image running on this port?")


def read_chunk(port, region, addr, length):
    last = None
    for attempt in range(RETRIES):
        try:
            port.reset_input_buffer()
            port.write(f"R {region} {addr:X} {length}\n".encode())
            hdr = readline(port)
            if hdr.startswith("E "):
                raise DumpError(f"device refused {region}@{addr:#x}: {hdr[2:]}")
            parts = hdr.split()
            if len(parts) != 4 or parts[0] != "D":
                raise DumpError(f"bad header {hdr!r}")
            if int(parts[1], 16) != addr or int(parts[2]) != length:
                raise DumpError(f"header mismatch {hdr!r}")
            data = port.read(length)
            if len(data) != length:
                raise DumpError(f"short read {len(data)}/{length} at {region}@{addr:#x}")
            if (zlib.crc32(data) & 0xFFFFFFFF) != int(parts[3], 16):
                raise DumpError(f"CRC mismatch at {region}@{addr:#x}")
            return data
        except DumpError as e:
            if "device refused" in str(e):
                raise
            last = e
            time.sleep(0.2)
    raise DumpError(f"{region}@{addr:#x} failed after {RETRIES} tries: {last}")


def read_region(port, region, base, size, label):
    out = bytearray()
    for off in range(0, size, CHUNK):
        n = min(CHUNK, size - off)
        out += read_chunk(port, region, base + off, n)
        if off % (64 * 1024) == 0:
            print(f"  {label}: {off // 1024} / {size // 1024} KB", flush=True)
    return bytes(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True)
    ap.add_argument("--name", required=True, help="device name for the backup folder")
    ap.add_argument("--expect-deviceid", required=True,
                    help="16-hex nRF52 DEVICEID (the USB serial number); refuse on mismatch")
    ap.add_argument("--out-dir", help="override the output folder")
    args = ap.parse_args()

    port = serial.Serial(args.port, 115200, timeout=2)
    time.sleep(0.3)
    ident = identify(port)
    print(f"Device: {ident}")
    got = ident.get("deviceid", "").upper()
    want = args.expect_deviceid.strip().upper()
    if got != want:
        print(f"REFUSED: device ID {got} does not match expected {want}", file=sys.stderr)
        return 2

    flash_size = int(ident["flash"])
    qspi_size = int(ident["qspi"])
    regions = [
        ("internal", "F", 0x00000000, flash_size),
        ("ficr", "F", 0x10000000, 0x400),
        ("uicr", "F", 0x10001000, 0x400),
    ]
    if qspi_size:
        regions.append(("qspi", "Q", 0, qspi_size))
    else:
        print("WARNING: device reports no QSPI chip; external flash not backed up", file=sys.stderr)

    stamp = time.strftime("%Y%m%d-%H%M%S")
    out_dir = Path(args.out_dir) if args.out_dir else offband_state.backups_dir() / f"{args.name}-{stamp}"
    out_dir.mkdir(parents=True, exist_ok=False)

    manifest = {
        "tool": "nrf52_flash_dump.py", "device": args.name, "port": args.port,
        "deviceid": got, "jedec": ident.get("jedec"), "timestamp": stamp, "regions": {},
    }
    for name, region, base, size in regions:
        print(f"Reading {name} ({size} bytes), pass 1")
        a = read_region(port, region, base, size, name)
        print(f"Reading {name}, pass 2")
        b = read_region(port, region, base, size, name)
        if a != b:
            diff = next(i for i in range(len(a)) if a[i] != b[i])
            print(f"FAILED: {name} differs between passes at offset {diff:#x}", file=sys.stderr)
            return 3
        path = out_dir / f"{name}.bin"
        path.write_bytes(a)
        sha = hashlib.sha256(a).hexdigest()
        manifest["regions"][name] = {"file": path.name, "base": hex(base), "size": size,
                                     "sha256": sha, "two_pass_match": True}
        print(f"  {name}: {size} bytes, sha256 {sha}")
    port.close()

    (out_dir / "manifest.json").write_text(json.dumps(manifest, indent=2))
    with open(offband_state.flash_history_path(), "a", encoding="utf-8") as h:
        h.write(json.dumps({"ts_unix": int(time.time()), "mode": "backup-nrf52-dump",
                            "device": args.name, "port": args.port, "deviceid": got,
                            "output_path": str(out_dir), "exit_code": 0}) + "\n")
    print(f"Backup complete: {out_dir}")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except DumpError as e:
        print(f"FAILED: {e}", file=sys.stderr)
        sys.exit(1)
