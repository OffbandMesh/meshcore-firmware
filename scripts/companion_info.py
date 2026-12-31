#!/usr/bin/env python3
"""Connect to a companion with meshcore_py and print what it reports about itself (#2938).

usage: python scripts/companion_info.py ble AA:BB:CC:DD:EE:FF
       python scripts/companion_info.py serial COMn
Prints only non-identifying fields: no keys, no coordinates, no PIN, no name.
Guide: docs/diagnostics/companion-drive.md
"""
import asyncio
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from companion_link import connect  # noqa: E402

SELF_INFO_SAFE = ("adv_type", "tx_power", "max_tx_power", "radio_freq", "radio_bw", "radio_sf", "radio_cr")
DEVICE_INFO_SAFE = ("fw ver", "fw_build", "model", "ver")


def safe_fields(payload, keys):
    """Only the named fields: SELF_INFO and DEVICE_INFO also carry the key, position and PIN."""
    return {k: payload[k] for k in keys if k in (payload or {})}


async def main(kind, target):
    from meshcore import EventType

    mc = await connect(kind, target)
    if mc is None:
        print("connect failed")
        return 1
    try:
        print("self_info:", safe_fields(mc.self_info, SELF_INFO_SAFE))
        r = await mc.commands.send_device_query()
        print("device_query:", "error" if r.type == EventType.ERROR else safe_fields(r.payload, DEVICE_INFO_SAFE))
        r = await mc.commands.get_contacts()
        print("contacts:", "error" if r.type == EventType.ERROR else len(r.payload or {}))
    finally:
        await mc.disconnect()
    return 0


if __name__ == "__main__":
    if len(sys.argv) != 3 or sys.argv[1] not in ("ble", "serial"):
        sys.exit(__doc__)
    sys.exit(asyncio.run(main(sys.argv[1], sys.argv[2])))
