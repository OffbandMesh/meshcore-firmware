# Driving a companion radio from a PC (BLE and serial)

How a session or a developer talks to a companion radio directly: scan for it, pair it over
Bluetooth in code, set its PIN, and read its settings, contacts and battery, with no phone app and no
person at the radio. Added in #2938 (Epic #412, the companion-protocol test harness).

The scripts are in `scripts/`. They use the community MeshCore Python library (meshcore_py) for the
stock companion protocol. The repo's own `scripts/companion_harness.py` covers the Offband-only
commands (caplog `0xC4`, FEM/LNA `0xC3`); its Bluetooth transport is #1334.

## What you need

- Windows with a working Bluetooth adapter. Pairing in code uses the WinRT API, so
  `companion_ble_pair_win.py` is Windows-only. On Linux, meshcore_py answers the PIN itself
  (`create_ble(..., pin=...)`).
- Python with the pinned tooling set, `requirements-tooling.txt`. It holds `meshcore`, `bleak` (plus
  `winrt-runtime` on Windows) alongside the rest of the tooling. Install it into a venv:

  ```
  python -m venv .venv
  .venv\Scripts\python -m pip install -r requirements-tooling.txt
  ```

  Use a venv on any host that also runs ESPHome: ESPHome's `smpclient` needs `bleak` below 3.0, and
  the pin is 3.x, so installing over a user-wide ESPHome breaks it.
- If you install into user site-packages instead, run the scripts with plain `python`,
  **not `python -I`**. Isolated mode hides user site-packages, so the packages then read as "not installed".
- Set `PYTHONUTF8=1`: node names often carry emoji.

## Where the PIN comes from

No PIN is ever typed on a command line, printed, or committed. The scripts read it from one of two places:

1. **The bench PIN** (default): the heading `## Uniform bench BLE PIN: \`NNNNNN\`` in the primary clone's
   `HARDWARE.local.md`. That file is gitignored, so it exists only in the primary clone; the scripts find
   it from any worktree through `git rev-parse --git-common-dir`. Set `OFFBAND_HARDWARE_LOCAL` to read
   another file.
2. **A PIN file** named as the last argument: one line, six digits from 100000 to 999999 (the range the
   firmware's `blePinValid()` accepts, so no leading zero). Use it for a board's fixed build PIN.
   Keep the file in your session's scratch folder and delete it afterward.

### Which radios get the bench PIN

- **Display radios handed over for testing get the bench PIN saved to their prefs, first thing.** A display
  build with no saved PIN (`ble_pin = 0`, built with `BLE_PIN_CODE=123456`) draws a **new random PIN every
  boot**, shown on its screen. A PIN read off the screen stops working at the next restart. A saved PIN goes
  into `/prefs.json` (key `pin`) and survives restarts. Saving one changes the PIN the owner's phone must use
  the next time it pairs, so say so when you set it.
- **Headless radios are never re-pinned** (the T1000-E family, the MeshTracker X1, and the like). They keep
  their fixed build-time `BLE_PIN_CODE`. Look it up in the variant's `platformio.ini` and pass it as a PIN file.
- Record each unit you set up (its BLE address, PIN state, and that it's paired with this host) in its
  `HARDWARE.local.md` section. Never in a committed file.

## The scripts

The address is the **Bluetooth** address from the scan, not the Wi-Fi MAC. On ESP32 boards it's the Wi-Fi MAC + 1.

| Script | Does |
|---|---|
| `companion_ble_scan.py [seconds]` | Passive scan (10 s default) for companions advertising the Nordic UART service, or named MeshCore or Offband |
| `companion_ble_pair_win.py <addr> [pin-file]` | Pairs the radio with Windows in code. An already-paired radio prints `paired=True` and stops. Success prints `pairing kinds asked: [4]; status: PAIRED` (kind 4 is PROVIDE_PIN) |
| `companion_pin.py state <addr>` | Says whether a PIN is saved or the radio is random-each-boot. Never prints the PIN |
| `companion_pin.py set <addr> [pin-file]` | Saves the PIN to the radio's prefs and reads it back. **Display radios only** |
| `companion_info.py ble <addr>` / `serial COMn` | Radio settings, firmware version, model and contact count. No key, position, name or PIN |
| `companion_batt.py ble <addr> [count] [interval_s]` | `CMD_GET_BATT_AND_STORAGE`: `{'level': mV, 'used_kb', 'total_kb'}` with a UTC time, `count` readings `interval_s` apart |
| `companion_pin_source.py` | The shared PIN loader and address parser the others import |
| `companion_link.py` | The shared connect step: one retry after 20 s, always reported on stderr, never silent |

`test_companion_drive.py` tests the PIN loader, the address parser, the safe-field filter and the connect
retry, with no radio. It runs in config-lint.

## Bringing up a radio, in order

1. **Find it:** `python scripts/companion_ble_scan.py`. Match the address to the unit's MAC in the host's
   device registry.
2. **Pair it:**
   - **Display radio:** pair with the PIN on its screen now (in a PIN file), then
     `companion_pin.py set <addr>` to save the bench PIN, then `companion_pin.py state <addr>` to confirm.
   - **Headless radio:** pair with its build PIN file, and stop there.
3. **Prove the link:** `python scripts/companion_info.py ble <addr>`.
4. **Record it** in the unit's `HARDWARE.local.md` section.

## From your own code

```python
import asyncio
from meshcore import MeshCore, EventType

async def main():
    mc = await MeshCore.create_ble("AA:BB:CC:DD:EE:FF", default_timeout=15)  # or create_serial("COMn", 115200)
    if mc is None:
        return
    try:
        r = await mc.commands.get_bat()
        if r.type != EventType.ERROR:
            print(r.payload["level"])        # millivolts
    finally:
        await mc.disconnect()

asyncio.run(main())
```

Other calls the scripts use: `send_device_query()`, `get_contacts()`, `set_devicepin(int)`; `mc.self_info`
holds the APP_START reply. `create_ble` also takes `auto_reconnect=True, max_reconnect_attempts=N`. That
hasn't been tried yet.

## Known behavior and traps

These were checked on a Heltec V3 running `offband-v1.7.1`, unless a line says otherwise.

- **An unpaired connect fails at the first write**: ATT `Protocol Error 0x05: Insufficient Authentication`,
  which meshcore_py reports as "No response from meshcore node". Pair first. Retrying doesn't help.
- **meshcore_py's `pin=` does nothing on Windows.** It answers the PIN through a BlueZ agent, which is
  Linux only (`meshcore/ble_pairing.py`, `is_supported_platform()`). That is why `companion_ble_pair_win.py`
  exists.
- **In the Python WinRT binding, the PIN call is `args.accept_with_pin(pin)`.** `args.accept(pin)` raises
  `TypeError: Invalid parameter count`, and the pairing then ends `REJECTED_BY_HANDLER`.
- **Never pass `debug=True`, or log meshcore_py at DEBUG.** It then prints the raw SELF_INFO and DEVICE_INFO
  replies, which hold the **PIN, the node's position and its public key**. The scripts print safe fields only,
  and `companion_link.py` holds the `meshcore` and `bleak` loggers at WARNING. Code of your own that
  imports meshcore_py directly gets none of that.
- **A connect can fail at random on Windows.** Under bleak 2 it shows as `OSError: [WinError -2147023673]
  The operation was canceled by the user`, raised inside `start_notify`. Under bleak 3 it shows as
  `BleakError: disconnected`. They are one event: bleak's WinRT backend documents that Windows cancels
  pending GATT operations when the link drops, and bleak 3 reports that cancel as a disconnect. It was seen
  five times on 2026-12-31, most often right after `companion_ble_pair_win.py` had run, and closing that
  script's device handle didn't stop it. Each time, a retry a little later worked. Why the link drops isn't
  known. `companion_link.connect()` retries either error once after 20 s and reports it on stderr. Only the
  tests have exercised that retry so far, not a radio. A drop after the connect, mid-command, is not retried.
- **meshcore_py decodes some Offband DEVICE_INFO fields differently.** It reported `max_contacts: 4` on a radio
  that returned 5 contacts. Which side is wrong hasn't been checked, so don't rely on `max_contacts` or
  `max_channels`.
- **The battery reading is the radio's own measurement**, not a meter. On USB power it means little: one radio
  on USB read 4069 mV, then 4436 mV five seconds later.
- **Serial:**
  - A USB companion build takes the same protocol over its COM port (`create_serial`).
  - A **Bluetooth** companion build carries the protocol over Bluetooth only. Its USB port is the debug console.
  - Boards with a USB-to-UART bridge chip (CP2102 and similar) **reset every time the port opens**, so every
    connection is a reboot and counts toward SafeBoot's rapid-boot count. Space them at least 60 s apart.
    Native-USB boards don't reset on open.
- **A Bluetooth link costs power.** For a battery runtime test, choose between holding one connection open and
  connecting for each reading, and record which you chose.

## Not yet tried

- Any nRF52 companion: T1000-E, RAK4631, GAT562, MeshTracker X1.
- A link held for hours, a forced disconnect, and `auto_reconnect`.

Those belong to #1334, and to the GAT562 30S runtime test (#2936) that depends on it.
