#!/usr/bin/env python3
"""Pair (bond) a BLE companion with this Windows host in code, supplying its PIN (#2938).

meshcore_py answers the PIN only on Linux (a BlueZ agent). This uses WinRT custom
pairing, so no Settings dialog appears. The PIN is never printed.

usage: python scripts/companion_ble_pair_win.py AA:BB:CC:DD:EE:FF             # bench PIN
       python scripts/companion_ble_pair_win.py AA:BB:CC:DD:EE:FF <pin-file>  # any other PIN
Guide: docs/diagnostics/companion-drive.md
"""
import asyncio
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from companion_pin_source import load_pin, parse_address  # noqa: E402


async def main(addr, pin_file=None):
    from winrt.windows.devices.bluetooth import BluetoothLEDevice
    from winrt.windows.devices.enumeration import (
        DevicePairingKinds,
        DevicePairingProtectionLevel,
        DevicePairingResultStatus,
    )

    pin = load_pin(pin_file)
    dev = await BluetoothLEDevice.from_bluetooth_address_async(parse_address(addr))
    if dev is None:
        print("device not found (is it advertising? run companion_ble_scan.py)")
        return 3
    try:
        return await _pair(dev, pin, DevicePairingKinds, DevicePairingProtectionLevel, DevicePairingResultStatus)
    finally:
        dev.close()  # release the WinRT device handle; nothing else needs it


async def _pair(dev, pin, DevicePairingKinds, DevicePairingProtectionLevel, DevicePairingResultStatus):
    info = dev.device_information
    print(f"found, paired={info.pairing.is_paired} can_pair={info.pairing.can_pair}")
    if info.pairing.is_paired:
        return 0

    custom = info.pairing.custom
    kinds_seen = []

    def on_request(sender, args):
        # Runs on a WinRT thread-pool thread: an exception here would only show as
        # REJECTED_BY_HANDLER, so report its type and message (never the PIN) first.
        try:
            kinds_seen.append(int(args.pairing_kind))
            if args.pairing_kind == DevicePairingKinds.PROVIDE_PIN:
                args.accept_with_pin(pin)  # NOT accept(pin): "Invalid parameter count"
            else:
                args.accept()
        except Exception as e:
            print(f"pairing handler failed: {type(e).__name__}: {e}", file=sys.stderr, flush=True)

    token = custom.add_pairing_requested(on_request)
    try:
        kinds = (DevicePairingKinds.CONFIRM_ONLY | DevicePairingKinds.PROVIDE_PIN
                 | DevicePairingKinds.CONFIRM_PIN_MATCH | DevicePairingKinds.DISPLAY_PIN)
        result = await custom.pair_with_protection_level_async(
            kinds, DevicePairingProtectionLevel.ENCRYPTION_AND_AUTHENTICATION)
    finally:
        custom.remove_pairing_requested(token)
    status = result.status
    print(f"pairing kinds asked: {kinds_seen}; status: {DevicePairingResultStatus(status).name}")
    return 0 if status in (DevicePairingResultStatus.PAIRED, DevicePairingResultStatus.ALREADY_PAIRED) else 1


if __name__ == "__main__":
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    sys.exit(asyncio.run(main(*sys.argv[1:3])))
