#!/usr/bin/env python3
"""Check or save a companion's stored BLE PIN over BLE. Never prints the PIN (#2938).

usage: python scripts/companion_pin.py state AA:BB:CC:DD:EE:FF
       python scripts/companion_pin.py set   AA:BB:CC:DD:EE:FF [pin-file]

state: DEVICE_QUERY carries _prefs.ble_pin. 0 means none saved, so a display build
       draws a new random PIN every boot.
set:   CMD_SET_DEVICE_PIN, saved to /prefs.json (key "pin"), then read back.
       DISPLAY radios only. Headless boards keep their build-time BLE_PIN_CODE.
Guide: docs/diagnostics/companion-drive.md
"""
import asyncio
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from companion_pin_source import load_pin, parse_address  # noqa: E402
from companion_link import connect  # noqa: E402


async def main(action, addr, pin_file=None):
    from meshcore import EventType

    parse_address(addr)
    pin = int(load_pin(pin_file)) if action == "set" else None
    mc = await connect("ble", addr)
    if mc is None:
        print("connect failed (not paired? run companion_ble_pair_win.py)")
        return 1
    try:
        if action == "set":
            r = await mc.commands.set_devicepin(pin)
            print("set_devicepin:", "ERROR" if r.type == EventType.ERROR else r.type.name)
        r = await mc.commands.send_device_query()
        stored = (r.payload or {}).get("ble_pin")
        if action == "set":
            print("readback:", "stored PIN matches" if stored == pin else
                  ("none stored" if not stored else "stored PIN differs"))
            return 0 if stored == pin else 1
        print("ble_pin:", "0 (none stored: random each boot)" if not stored else "stored (survives restart)")
        return 0
    finally:
        await mc.disconnect()


if __name__ == "__main__":
    if len(sys.argv) not in (3, 4) or sys.argv[1] not in ("state", "set"):
        sys.exit(__doc__)
    sys.exit(asyncio.run(main(*sys.argv[1:4])))
