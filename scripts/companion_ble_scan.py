#!/usr/bin/env python3
"""Passive BLE scan: list MeshCore/Offband companions advertising nearby (#2938).

usage: python scripts/companion_ble_scan.py [seconds]
Guide: docs/diagnostics/companion-drive.md
"""
import asyncio
import sys

from bleak import BleakScanner

NUS = "6e400001-b5a3-f393-e0a9-e50e24dcca9e"  # Nordic UART service: the companion link


async def main(seconds):
    found = await BleakScanner.discover(timeout=seconds, return_adv=True)
    for addr, (dev, adv) in found.items():
        uuids = [u.lower() for u in (adv.service_uuids or [])]
        name = adv.local_name or dev.name or ""
        if NUS in uuids or "meshcore" in name.lower() or "offband" in name.lower():
            print(f"{addr}  rssi={adv.rssi}  name={name!r}")


if __name__ == "__main__":
    asyncio.run(main(float(sys.argv[1]) if len(sys.argv) > 1 else 10.0))
