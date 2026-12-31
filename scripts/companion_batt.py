#!/usr/bin/env python3
"""Read a companion's battery (CMD_GET_BATT_AND_STORAGE) over BLE or serial (#2938).

usage: python scripts/companion_batt.py ble AA:BB:CC:DD:EE:FF [count] [interval_s]
       python scripts/companion_batt.py serial COMn [count] [interval_s]
One line per reading: UTC ISO time, then {'level': millivolts, 'used_kb', 'total_kb'}.
This is the radio's own measurement, not a meter, and means little on USB power.
Guide: docs/diagnostics/companion-drive.md
"""
import asyncio
import datetime
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from companion_link import connect  # noqa: E402

BATTERY_SAFE = ("level", "used_kb", "total_kb")


def safe_battery(payload):
    """Only the battery and storage fields, whatever else a library version adds."""
    return {k: payload[k] for k in BATTERY_SAFE if k in (payload or {})}


async def main(kind, target, count="1", interval="60"):
    from meshcore import EventType

    n, gap = int(count), float(interval)
    mc = await connect(kind, target)
    if mc is None:
        print("connect failed")
        return 1
    try:
        for i in range(n):
            r = await mc.commands.get_bat()
            ts = datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds")
            print(ts, "ERROR" if r.type == EventType.ERROR else safe_battery(r.payload), flush=True)
            if i + 1 < n:
                await asyncio.sleep(gap)
    finally:
        await mc.disconnect()
    return 0


if __name__ == "__main__":
    if len(sys.argv) not in (3, 4, 5) or sys.argv[1] not in ("ble", "serial"):
        sys.exit(__doc__)
    sys.exit(asyncio.run(main(*sys.argv[1:5])))
