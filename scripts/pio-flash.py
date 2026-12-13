#!/usr/bin/env python3
"""
scripts/pio-flash.py - Offband flash-discipline wrapper (Python body)

Reads this host's hardware-devices.yaml (resolved by scripts/offband_state.py --
never a path inside a checkout, never C:/Dev/LoRa), enumerates present USB
serial ports via Windows PowerShell, and gates all device-touching
operations on:

  Tier 0  (free)         passive enumeration ('list' subcommand)
  Tier B  (identity-gate) port-opening read-only ('monitor', 'info')
  Tier A  (full gate)    state-changing ('upload', 'read-mac', 'bootstrap')
                          requires preview -> token -> confirm two-stage

Tracks: Strycher/LoRa#47 (A2, sub-task of Epic A #44)
Schema: <state dir>/hardware-devices.yaml (per-host; see offband_state.py, #1012)
Hook:   .claude/hooks/block-raw-flash.sh (A3 #48, pending)
Discipline: this repo's CLAUDE.md 'Flash discipline' + HARDWARE.md.

Usage:
    pio-flash list
    pio-flash preview  <device> --env <pio-env>
    pio-flash preview  <device> --artifact <path> [--erase]
    pio-flash confirm  <device> --token <token-file>
    pio-flash monitor  <device> [--env <env>] [--baud 115200]
    pio-flash info     <device>
    pio-flash read-mac <device>
    pio-flash backup   <device> [--output <path>] [--size <bytes>]
    pio-flash bootstrap <name> --port <COMx>

Exit codes:
    0  success
    1  error (registry, args, refusal, etc.)
    2  preview-only success (token written, did NOT flash)
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

# #849: `send` streams the device's reply straight to stdout, and three CLI keys
# return secrets. The patterns live in scripts/log_redact.py and are shared with
# _cap_serial.py and companion_harness.py -- a second copy is a copy that drifts,
# and the copy that drifts is the one that leaks (#667).
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from log_redact import redact_line  # noqa: E402
from typing import Any, NamedTuple, Optional

try:
    import yaml
except ImportError:
    print("FATAL: PyYAML not installed. Run: pip install PyYAML", file=sys.stderr)
    sys.exit(1)

# Sibling import of shared firmware_identity module (#200 / LoRa-wek).
# Force scripts/ onto sys.path so the import works regardless of CWD.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from firmware_identity import get_firmware_identity  # noqa: E402


# ---------------------------------------------------------------------------
# Constants
# ---------------------------------------------------------------------------
PROJECT_ROOT = Path(__file__).resolve().parent.parent

# ---------------------------------------------------------------------------
# Canonical per-host state directory (#1012).
#
# Durable per-host state MUST NOT be addressed through a checkout. PROJECT_ROOT
# is derived from THIS SCRIPT'S OWN LOCATION, and this script is committed to
# the repo -- so before #1012 every worktree that ran a flash silently forked
# the device registry, the flash history and the backups. Measured 2026-08-27:
# 80 worktrees, three registry copies (one 7 days stale), and the flash audit
# trail split 2805 / 6 records across two files.
#
# That is a safety problem, not untidiness: #503 made the registry the thing
# that decides WHICH PHYSICAL DEVICE gets written, and the history is the
# record of what was written to it.
#
# One location, outside every repo, that nothing copies or relocates.
# The resolution lives in ONE place -- scripts/offband_state.py -- because a
# second copy of the path logic is the same class of bug as a second copy of
# the registry. Override precedence is documented there.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from offband_state import (  # noqa: E402
    registry_path,
    flash_history_path,
    backups_dir as _backups_dir,
)

STATE_DIR = registry_path().parent
REGISTRY_PATH = registry_path()
FLASH_HISTORY_PATH = flash_history_path()
BACKUPS_DIR = _backups_dir()

# Where these lived before #1012. Used ONLY to produce an actionable error --
# never read as a fallback, because silently falling back to a checkout-local
# registry is the exact failure this change exists to remove.
_LEGACY_REGISTRY_PATH = PROJECT_ROOT / "hardware-devices.yaml"
# #500 OWNER RULING: tokens have NO wall-clock expiry. ONE APPROVAL = ONE
# FLASH; the owner's GO does not rot while he is away. A token is single-use
# (deleted on confirm) and hard-invalidates on real state drift — port,
# DeviceID, or artifact-sha change since preview. Time is not a safety
# property; never reintroduce a TTL on a human approval.

# Directory holding the firmware tree (platformio.ini + variants/) for build +
# upload + monitor invocations. Post-migration the Offband repo root IS the
# firmware tree, so the default is PROJECT_ROOT. Override per-host via the
# PIO_FLASH_FIRMWARE_DIR env var, or per-invocation via --firmware-dir.
# Precedence: --firmware-dir > PIO_FLASH_FIRMWARE_DIR > default. See #27.
FIRMWARE_DIR = Path(os.environ.get(
    "PIO_FLASH_FIRMWARE_DIR",
    str(PROJECT_ROOT),
))

# ESP32 OTA partition offsets. Universal across this repo's ESP32 partition
# tables (default*.csv / min_spiffs.csv / max_app_*.csv place the low region
# identically; only the high-region app/spiffs sizes vary). Verified against
# the partition table embedded in CI -merged.bin images (#29):
# nvs@0x9000, otadata@0xe000, app0(ota_0)@0x10000.
ESP32_APP0_OFFSET = 0x10000      # ota_0 (app) partition start
ESP32_OTADATA_OFFSET = 0xe000    # boot selector
ESP32_OTADATA_SIZE = 0x2000

# Bootloader-discovery (#34): native-USB boards change USB
# identity + COM number entering bootloader (ESP32-S3 303A:0002->303A:1001;
# nRF52/Adafruit 239A:8029->239A:00xx). After triggering bootloader entry on the
# verified running port, the wrapper re-enumerates and discovers the new port by
# vendor VID + a changed PID.
ESP32S3_VENDOR = "303A"
NRF52_VENDOR = "239A"
BOOTLOADER_DISCOVER_TIMEOUT = 20   # seconds to wait for re-enumeration

# USB-UART bridge chips (#273/#468): the USB identity belongs to the BRIDGE,
# not the SoC behind it. Consequences: (a) no bootloader re-enumeration -- the
# bridge keeps its COM/VID:PID while DTR/RTS reset the SoC into download mode,
# so the #34 discovery dance must be skipped; (b) passive identity is
# unavailable -- CH340 has no serial, CP2102 ships with the factory default
# below -- so board identity is the SoC MAC, verified actively at Tier-A time.
BRIDGE_VENDORS = {"10C4": "CP2102", "1A86": "CH340"}
# Factory-default serials shared by every unprogrammed chip of the family.
# NEVER identity: one recorded default would Tier-1-match any sibling chip.
DEFAULT_USB_SERIALS = {"0001"}


def bridge_chip(vid_pid: str) -> Optional[str]:
    """CP2102/CH340 name when vid_pid belongs to a USB-UART bridge, else None."""
    return BRIDGE_VENDORS.get((vid_pid or "").split(":")[0].upper())


_ESP32_MCU = re.compile(r"^esp32[a-z0-9]*$")


def esptool_chip(entry: dict) -> Optional[str]:
    """#2470: esptool's --chip for a registry entry, from its recorded `mcu`
    (esp32, esp32s3, esp32c3, esp32c6, ...). esptool then checks the connected chip
    is that one, which is the check a hard-coded "esp32s3" used to stand in for,
    wrongly for every other family. None when the entry records no ESP32 mcu: the
    caller refuses rather than guess."""
    mcu = str((entry or {}).get("mcu") or "").strip().lower()
    return mcu if _ESP32_MCU.match(mcu) else None


# #503 OWNER RULING: any resolution where VID:PID/port-path is the DECIDING
# factor requires an explicit, per-invocation human approval. Set only by the
# top-level --approve-class-match flag, which a session may pass only after
# the owner approves that specific invocation in chat. Serial matches and the
# #468 live-MAC verification are identity and never need this.
CLASS_MATCH_APPROVED = False


# ---------------------------------------------------------------------------
# Output helpers - uniform formatting so the agent can parse refusal messages.
# ---------------------------------------------------------------------------
def out(msg: str) -> None:
    print(msg)


def err(msg: str) -> None:
    print(f"ERROR: {msg}", file=sys.stderr)


def refuse(msg: str, *, exit_code: int = 1) -> "NoReturn":
    print(f"REFUSE: {msg}", file=sys.stderr)
    sys.exit(exit_code)


# ---------------------------------------------------------------------------
# Registry loading
# ---------------------------------------------------------------------------
def load_registry() -> dict:
    if not REGISTRY_PATH.exists():
        lines = [
            f"hardware-devices.yaml not found at {REGISTRY_PATH}.",
            "  This is the canonical per-host location (#1012); it is NOT "
            "inside any repo or worktree.",
        ]
        if _LEGACY_REGISTRY_PATH.exists():
            lines += [
                f"  A pre-#1012 registry still exists at {_LEGACY_REGISTRY_PATH}.",
                "  It is NOT used as a fallback -- a checkout-local registry is "
                "the bug #1012 fixed.",
                "  Migrate it deliberately:",
                f"    mkdir -p '{STATE_DIR}'",
                f"    mv '{_LEGACY_REGISTRY_PATH}' '{REGISTRY_PATH}'",
                "  If several copies exist, pick the newest by hand -- registries "
                "cannot be merged mechanically.",
            ]
        else:
            lines.append("  Run 'pio-flash bootstrap' to register the first device.")
        refuse(chr(10).join(lines))
    with REGISTRY_PATH.open(encoding="utf-8") as f:
        data = yaml.safe_load(f)
    if not isinstance(data, dict):
        refuse(f"registry at {REGISTRY_PATH} is not a YAML mapping")
    data.setdefault("devices", {})
    data.setdefault("foreign_devices", {})
    # #503 (Gemini MAJOR): with serial-first matching, a duplicate usb_serial
    # across entries is a direct wrong-device path -- resolving name A could
    # flash the board registered as B. Bootstrap refuses dupes at creation;
    # this catches hand-edited registries. Hard refusal, not a warning.
    seen: dict = {}
    for kind_key in ("devices", "foreign_devices"):
        for name, entry in (data.get(kind_key) or {}).items():
            if not isinstance(entry, dict):
                continue
            for s in entry_usb_serials(entry):
                if s in seen and seen[s] != name:
                    refuse(
                        f"registry integrity: usb_serial {s} appears on BOTH "
                        f"'{seen[s]}' and '{name}'. A duplicate serial makes "
                        "serial-first resolution ambiguous (wrong-device risk, "
                        "#503). Fix hardware-devices.yaml before any operation."
                    )
                seen[s] = name
    return data


# ---------------------------------------------------------------------------
# Port enumeration via Windows PowerShell Get-PnpDevice.
# Returns list of dicts: {com, vid_pid, instance_hash, deviceid_full, description}.
# vid_pid is "VVVV:PPPP" uppercase. instance_hash is the trailing "8&XXXXXXXX"
# portion of the DeviceID string.
# ---------------------------------------------------------------------------
PS_ENUMERATE = r"""
$ErrorActionPreference = 'Stop'
$ports = @(Get-PnpDevice -Class Ports -PresentOnly | Where-Object { $_.Status -eq 'OK' })
# #2356: every port's parent in ONE call. One Get-PnpDeviceProperty per port cost
# about 1 s each, ~12 s for 12 ports against the 15 s timeout below, so a busy host
# refused every flash. A port the batch misses falls back to its own lookup.
# SilentlyContinue, not Stop: one bad id must not discard the rest of the batch.
$parents = @{}
if ($ports.Count -gt 0) {
    try {
        Get-PnpDeviceProperty -InstanceId @($ports.InstanceId) -KeyName 'DEVPKEY_Device_Parent' -ErrorAction SilentlyContinue |
            ForEach-Object { $parents[$_.InstanceId] = $_.Data }
    } catch { }
}
$ports | ForEach-Object {
    $name = $_.FriendlyName
    $did  = $_.DeviceID
    $com  = ''
    if ($name -match '\(COM(\d+)\)') { $com = 'COM' + $matches[1] }
    $vid = ''; $prodid = ''
    if ($did -match 'VID_([0-9A-Fa-f]{4}).*PID_([0-9A-Fa-f]{4})') {
        $vid = $matches[1].ToUpper(); $prodid = $matches[2].ToUpper()
    }
    # LEGACY, PORT-PATH ONLY (#323). "8&1A77809D" identifies the USB SOCKET, not the
    # board: move a device to another port and this changes; plug another device into
    # that port and it inherits this value. Retained only as a weak fallback for
    # registry entries that predate usb_serial. NEVER treat it as identity.
    $inst = ''
    if ($did -match '\\([0-9A-Fa-f]+&[0-9A-Fa-f]+)(?:&[0-9A-Fa-f]+)*$') {
        $inst = $matches[1]
    }
    # IDENTITY (#323): the device-unique USB serial. A COM port is an interface
    # (…&MI_00\<port-path>); its PARENT is the USB device, whose instance id ends in
    # the serial: USB\VID_303A&PID_0002\441BF662448C. Port paths always contain '&',
    # serials do not -- that is how we tell them apart when a device is not composite
    # and the parent lookup returns another port-path.
    $serial = ''
    try {
        $parent = $parents[$_.InstanceId]
        if ($null -eq $parent) {
            $parent = (Get-PnpDeviceProperty -InstanceId $_.InstanceId -KeyName 'DEVPKEY_Device_Parent' -ErrorAction Stop).Data
        }
        if ($parent -is [array]) { $parent = $parent[0] }
        if ("$parent" -match '\\([^\\]+)$') {
            $tail = $matches[1]
            if ($tail -notmatch '&') { $serial = $tail.ToUpper() }
        }
    } catch { }
    # Non-composite devices (CP2102 and reprogrammed bridges) carry the serial in
    # their OWN InstanceId tail; the parent is just the hub (#468). Same rule:
    # serial-form tails contain no '&'.
    if (-not $serial) {
        if ($did -match '\\([^\\]+)$') {
            $tail = $matches[1]
            if ($tail -notmatch '&') { $serial = $tail.ToUpper() }
        }
    }
    # Emit one JSON line per port. ConvertTo-Json with -Compress is single-line.
    @{
        com = $com
        vid_pid = ($vid + ':' + $prodid)
        deviceid_full = $did
        instance_hash = $inst
        usb_serial = $serial
        description = $name
    } | ConvertTo-Json -Compress
}
"""


def enumerate_ports() -> list[dict]:
    try:
        result = subprocess.run(
            ["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", PS_ENUMERATE],
            capture_output=True, text=True, check=True, timeout=15,
        )
    except subprocess.CalledProcessError as e:
        refuse(f"PowerShell enumeration failed: {e.stderr or e}")
    except FileNotFoundError:
        refuse("powershell.exe not found. This wrapper is Windows-only in v1.")
    except subprocess.TimeoutExpired:
        refuse("PowerShell enumeration timed out (15s)")

    ports = []
    for line in result.stdout.splitlines():
        line = line.strip()
        if not line:
            continue
        try:
            d = json.loads(line)
        except json.JSONDecodeError:
            err(f"could not parse PowerShell output line: {line!r}")
            continue
        # Some ports (non-USB) won't have VID/PID. Skip those.
        if d.get("vid_pid") in (None, "", ":"):
            continue
        # #468: neutralize factory-default serials (e.g. CP2102 '0001') -- shared
        # by every unprogrammed chip of the family, so they are class markers,
        # not identity. Keep the raw value for display/transparency only.
        raw = norm_serial(d.get("usb_serial"))
        if raw in DEFAULT_USB_SERIALS:
            d["usb_serial_default"] = d.get("usb_serial")
            d["usb_serial"] = ""
        ports.append(d)
    return ports


# ---------------------------------------------------------------------------
# Registry lookup - given a port's VID:PID + instance hash, find the matching
# registered device (or foreign device). Returns (kind, name, entry) where
# kind is "device" / "foreign" / None.
# ---------------------------------------------------------------------------
def norm_serial(value: Any) -> str:
    """Normalise a USB serial for comparison (#323).

    The SAME board reports its serial differently depending on which USB endpoint
    it enumerates on -- observed on one ESP32-S3: 'E8:F6:0A:CA:4E:54' via one
    interface and 'E8F60ACA4E54' via the other. Comparing raw strings would fail
    precisely when the device changes mode (runtime vs bootloader), which is the
    moment identification matters most. Compare on alphanumerics only, uppercased.
    """
    return re.sub(r"[^0-9A-Za-z]", "", str(value or "")).upper()


def entry_usb_serials(entry: dict) -> list[str]:
    """Device-unique USB serial(s) recorded for a registry entry (#323).

    Accepted at either `usb_serial:` (top level) or
    `discriminators.windows.usb_serial`; a single value or a list. Returned
    normalised via norm_serial().

    NOTE (#468): factory-default serials (DEFAULT_USB_SERIALS, e.g. CP2102
    '0001') are FILTERED OUT here -- an entry recording one behaves as
    serial-less everywhere, including the bridge rival-entry check in
    resolve_device. If a YAML entry visibly carries `usb_serial: "0001"` yet
    acts unmatched/rival, this filter is why.
    """
    d = (entry.get("discriminators") or {}).get("windows") or {}
    vals = [entry.get("usb_serial"), d.get("usb_serial")]
    out = []
    for v in vals:
        if not v:
            continue
        if isinstance(v, (list, tuple)):
            out.extend(norm_serial(x) for x in v if x)
        else:
            out.append(norm_serial(v))
    # #468: a recorded factory-default serial must never act as identity --
    # it would Tier-1-match every unprogrammed chip of that family.
    return [s for s in out if s and s not in DEFAULT_USB_SERIALS]


def find_in_registry(
    registry: dict, vid_pid: str, instance_hash: str, usb_serial: str = ""
) -> tuple[Optional[str], Optional[str], Optional[dict]]:
    # #503 OWNER RULING: serial-first, GLOBAL, no VID:PID precondition.
    #
    # PASS 1 -- the port's usb_serial (chip DEVICEID / MAC-serial) is checked
    # against EVERY entry, devices and foreign alike, with VID:PID playing no
    # part. A board that changes USB identity (nRF52 app<->bootloader flips,
    # ESP32-S3 CDC<->JTAG modes) keeps resolving to its one entry. Foreign
    # matches return kind "foreign" exactly as before -- callers hard-refuse.
    # A serial-bearing port that matches nothing is honestly "unregistered":
    # it NEVER falls through to class matching. VID:PID is a device CLASS,
    # never an identity -- many identical boards share it on this bench.
    #
    # PASS 2 -- only for ports that expose NO serial (CH340/CP2102 bridge
    # class): the legacy unambiguous port-path-hash match, scoped to entries
    # that also have no serial (#323: an entry with a serial never matches a
    # port with a different -- or absent -- serial). vid_pid on entries is
    # observational metadata everywhere except this serial-less fallback.
    #
    # TIER 3 (unchanged, #323): entries with neither serial nor hash are never
    # candidates -- a class-only wildcard is how a garage-ceiling node was once
    # reported present on the bench.
    serial_up = norm_serial(usb_serial)
    if serial_up in DEFAULT_USB_SERIALS:
        serial_up = ""  # factory defaults are class markers, not identity (#468)

    if serial_up:
        for kind_key, kind_label in [("devices", "device"), ("foreign_devices", "foreign")]:
            for name, entry in (registry.get(kind_key) or {}).items():
                if serial_up in entry_usb_serials(entry):
                    return (kind_label, name, entry)
        return (None, None, None)

    legacy_candidates: list[tuple[Optional[str], Optional[str], Optional[dict]]] = []
    for kind_key, kind_label in [("devices", "device"), ("foreign_devices", "foreign")]:
        for name, entry in (registry.get(kind_key) or {}).items():
            if entry_usb_serials(entry):
                continue  # serial-bearing entry never matched by a serial-less port
            if vid_pid not in (entry.get("vid_pid") or []):
                continue
            d = (entry.get("discriminators") or {}).get("windows") or {}
            known_hashes = [
                d.get("runtime_deviceid_instance"),
                d.get("bootloader_deviceid_instance"),
            ]
            known_hashes = [h for h in known_hashes if h]
            if known_hashes and instance_hash in known_hashes:
                legacy_candidates.append((kind_label, name, entry))

    # A legacy hash match is accepted only when it is unambiguous. Note this is
    # weaker than a serial match and follows the socket, not the board.
    if len(legacy_candidates) == 1:
        return legacy_candidates[0]
    return (None, None, None)


# ---------------------------------------------------------------------------
# Resolve a device name to a present port. Used by every Tier A and Tier B mode.
# Returns the (port_info, entry) tuple on success; refuses cleanly on failure.
# ---------------------------------------------------------------------------
def resolve_device(name: str, registry: dict, known_port: str = None) -> tuple[dict, dict]:
    if name not in (registry.get("devices") or {}):
        if name in (registry.get("foreign_devices") or {}):
            refuse(
                f"'{name}' is registered as a FOREIGN device "
                "(do-not-touch). Refusing all device-touching operations."
            )
        refuse(
            f"'{name}' not registered in hardware-devices.yaml under 'devices:'. "
            "Did you mean to bootstrap it first? See 'pio-flash bootstrap'."
        )

    entry = registry["devices"][name]
    entry_vid_pids = set(entry.get("vid_pid") or [])
    if not entry_vid_pids:
        refuse(f"device '{name}' has no vid_pid in registry; cannot identify port")

    ports = enumerate_ports()

    # #323: identify by USB serial (device-unique, port-independent) when the entry
    # records one; fall back to the legacy port-path hash only for entries that
    # predate it; refuse outright when neither exists.
    serials = entry_usb_serials(entry)
    matches = []

    if serials:
        # Deliberately NOT filtered by vid_pid: the serial already identifies the
        # board, and a device in bootloader mode legitimately presents a different
        # PID than in runtime. Filtering on VID:PID here is what made a board
        # "disappear" when it enumerated on its other USB endpoint.
        matches = [p for p in ports if norm_serial(p.get("usb_serial")) in serials]
        if not matches:
            present_summary = ", ".join(
                f"{p['com']}={p['vid_pid']} serial={p.get('usb_serial') or '(none)'}"
                for p in ports
            ) or "(no ports)"
            refuse(
                f"no present port carries device '{name}' USB serial "
                f"{sorted(serials)} -- it is not attached to this host. "
                f"Present: {present_summary}"
            )
    else:
        d = (entry.get("discriminators") or {}).get("windows") or {}
        known_hashes = [
            d.get("runtime_deviceid_instance"),
            d.get("bootloader_deviceid_instance"),
        ]
        known_hashes = [h for h in known_hashes if h]
        if not known_hashes:
            # #273/#468: bridge-class entries (CP2102/CH340) can NEVER record a
            # usable passive discriminator -- the bridge hides the SoC and its
            # own serial is absent (CH340) or a shared factory default (CP2102).
            # For these, and ONLY these, allow a PROVISIONAL class match under
            # strict uniqueness: exactly one present port of the class, and this
            # entry is the only registry entry claiming it. The match is marked
            # provisional; Tier-A commands MUST then verify the SoC MAC before
            # touching flash (_verify_bridge_mac). This is not the #323 wildcard:
            # ambiguity in either direction still refuses.
            bridge = all(bridge_chip(vp) for vp in entry_vid_pids)
            if bridge and norm_serial(entry.get("mac")):
                # #503: candidates must be SERIAL-LESS ports. A port that carries
                # a real serial has identity; a serial-less bridge entry may never
                # claim it via class membership.
                cands = [
                    p for p in ports
                    if p["vid_pid"] in entry_vid_pids
                    and not norm_serial(p.get("usb_serial"))
                ]
                # #468/human-authority: an explicit --known-port lets the operator
                # ASSERT which present bridge candidate is this device when passive ID
                # cannot (shared/default serials, registry class-overlap). It bypasses
                # ONLY the passive-GUESS refusals (rivals / multi-candidate) below --
                # the named port must still be PRESENT and a serial-less candidate of
                # the entry's own bridge class, and Tier-A STILL MAC-verifies before
                # any write (_verify_bridge_mac, via bridge_provisional). The operator
                # names the port; the SoC MAC still decides. A port that carries a real
                # serial has identity and can never be claimed this way.
                if known_port:
                    kp = known_port.strip().upper()
                    named = [p for p in cands if p["com"].upper() == kp]
                    if not named:
                        present_summary = ", ".join(
                            f"{p['com']}={p['vid_pid']} serial={p.get('usb_serial') or '(none)'}"
                            for p in ports
                        ) or "(no ports)"
                        refuse(
                            f"--known-port {known_port} is not a present serial-less "
                            f"{sorted(entry_vid_pids)} bridge candidate for '{name}'. A "
                            "named port must be attached and of the device's bridge class; "
                            "the SoC MAC check still guards the flash. "
                            f"Present: {present_summary}"
                        )
                    port = dict(named[0])
                    port["bridge_provisional"] = True
                    # #503: operator_asserted marks that a HUMAN named this exact port,
                    # not that the tool guessed by VID:PID class. Read-only consumers that
                    # cannot MAC-verify (monitor/info) treat this as satisfying the
                    # owner-approval the #503 gate exists to force -- it is a MORE specific
                    # authorization than --approve-class-match ("approve a class guess"),
                    # so honoring it does not weaken the guard. Tier-A flash still
                    # MAC-verifies regardless (bridge_provisional stays true).
                    port["operator_asserted"] = True
                    err(
                        f"NOTE: '{name}' matched by operator-asserted --known-port "
                        f"{port['com']} (bridge class {bridge_chip(port['vid_pid'])}). "
                        "Passive guess-refusals bypassed by human authority; Tier-A will "
                        "verify the SoC MAC before touching flash (#468)."
                    )
                    return (port, entry)
                rivals = [
                    n for n, e in (registry.get("devices") or {}).items()
                    if n != name
                    and set(e.get("vid_pid") or []) & entry_vid_pids
                    and not entry_usb_serials(e)
                ]
                if len(cands) == 1 and not rivals:
                    port = dict(cands[0])
                    port["bridge_provisional"] = True
                    err(
                        f"NOTE: '{name}' matched PROVISIONALLY as the sole present "
                        f"{bridge_chip(port['vid_pid'])}-bridged candidate. Bridge "
                        "chips expose no board identity; Tier-A operations will "
                        "verify the SoC MAC before touching flash (#468)."
                    )
                    return (port, entry)
                if len(cands) > 1:
                    refuse(
                        f"device '{name}' is bridge-class and {len(cands)} ports of "
                        f"that class are present ({', '.join(p['com'] for p in cands)}). "
                        "Bridges cannot be told apart passively -- disconnect the "
                        "others and retry (#468)."
                    )
                if rivals:
                    refuse(
                        f"device '{name}' is bridge-class but other registry entries "
                        f"({', '.join(rivals)}) claim the same VID:PID class without a "
                        "serial. A provisional match would be a guess. Resolve the "
                        "registry overlap first (#468)."
                    )
                refuse(
                    f"no port of device '{name}' bridge class "
                    f"{sorted(entry_vid_pids)} is present -- it is not attached."
                )
            # Previously this accepted ANY port of the right VID:PID class -- the
            # defect behind #323. A chip-family match is not an identity.
            refuse(
                f"device '{name}' records neither usb_serial nor a DeviceID hash, so it "
                "cannot be identified -- only its VID:PID class, which every board of "
                "that chip family shares. Refusing rather than guessing (#323). "
                "Run 'pio-flash list' to read this board's usb_serial, then record it "
                "on the entry as 'usb_serial: <VALUE>'."
            )
        matches = [
            p for p in ports
            if p["vid_pid"] in entry_vid_pids and p["instance_hash"] in known_hashes
        ]
        # #503 OWNER RULING: a hash+class match where the PORT exposes a real
        # serial means a serial-bearing board is being identified by its USB
        # socket. That is a class-decided match and requires explicit human
        # approval (--approve-class-match) -- the honest fix is recording the
        # serial the port is already showing.
        serial_bearing = [m for m in matches if norm_serial(m.get("usb_serial"))]
        if serial_bearing and not CLASS_MATCH_APPROVED:
            m = serial_bearing[0]
            refuse(
                f"'{name}' would match {m['com']} only by legacy port-path hash, but "
                f"that port exposes usb_serial {m.get('usb_serial')} -- identity is "
                "available and this entry doesn't record it. Record "
                f"'usb_serial: {m.get('usb_serial')}' on the entry (permanent fix), or "
                "re-run with --approve-class-match after explicit owner approval in "
                "chat (#503)."
            )
        if not matches:
            present_summary = ", ".join(
                f"{p['com']}={p['vid_pid']} serial={p.get('usb_serial') or '(none)'}"
                for p in ports
            ) or "(no ports)"
            refuse(
                f"no present port matches device '{name}' by legacy DeviceID port-path "
                f"hash {sorted(known_hashes)}. NOTE: that hash identifies the USB SOCKET, "
                "not the board, so it stops matching whenever the device is moved to a "
                "different port. Record 'usb_serial:' on this entry to make it "
                f"port-independent (#323). Present: {present_summary}"
            )
        err(
            f"WARNING: '{name}' was matched by legacy DeviceID port-path hash, which "
            "identifies the USB socket rather than the board. Record "
            f"'usb_serial: {matches[0].get('usb_serial') or '<unavailable>'}' on this "
            "entry so identification survives a port change (#323)."
        )

    if len(matches) > 1:
        ports_list = ", ".join(p["com"] for p in matches)
        refuse(
            f"device '{name}' matches multiple present ports ({ports_list}). "
            "Refusing rather than guessing. Disconnect duplicates first."
        )

    # Now also confirm no UNREGISTERED port is enumerated that could be confusable.
    # If there's a port with an unknown VID:PID + instance, the user/agent needs
    # to know about it (it's a candidate for bootstrap or foreign registration).
    unregistered = []
    for p in ports:
        kind, _, _ = find_in_registry(
            registry, p["vid_pid"], p["instance_hash"], p.get("usb_serial", "")
        )
        if kind is None:
            unregistered.append(p)
    if unregistered:
        # Not an error, but a notification. Some unregistered ports are normal
        # (the user has dev boards plugged in we don't care about). Surface it.
        for p in unregistered:
            err(
                f"NOTE: unregistered port present: {p['com']} "
                f"VID:PID={p['vid_pid']} hash={p['instance_hash']} "
                f"desc={p['description']!r}. "
                "If this is a new LoRa device, run 'pio-flash bootstrap'."
            )

    return (matches[0], entry)


# ---------------------------------------------------------------------------
# Token handling for the preview -> confirm two-stage flow.
# ---------------------------------------------------------------------------
def token_path(device_name: str) -> Path:
    safe = re.sub(r"[^A-Za-z0-9_.-]", "_", device_name)
    return Path(tempfile.gettempdir()) / f"pio-flash-token-{safe}.json"


def sha256_of(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def write_token(device_name: str, payload: dict) -> Path:
    p = token_path(device_name)
    payload["created_unix"] = int(time.time())
    p.write_text(json.dumps(payload, indent=2), encoding="utf-8")
    return p


def read_token(path: Path) -> dict:
    if not path.exists():
        refuse(f"token file {path} does not exist (preview first?)")
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as e:
        refuse(f"token file {path} is not valid JSON: {e}")
    # #500: no age check. The owner's approval does not expire — the token is
    # consumed by exactly one confirm, and cmd_confirm re-verifies port,
    # DeviceID, and artifact sha against the previewed state before flashing.
    return data


def log_history(entry: dict) -> None:
    FLASH_HISTORY_PATH.parent.mkdir(parents=True, exist_ok=True)
    with FLASH_HISTORY_PATH.open("a", encoding="utf-8") as f:
        f.write(json.dumps(entry, separators=(",", ":")) + "\n")


# ---------------------------------------------------------------------------
# Subcommands
# ---------------------------------------------------------------------------
def cmd_list(args, registry):
    """Tier 0: enumerate present ports vs registry. No device touch."""
    ports = enumerate_ports()
    out(f"Present ports ({len(ports)}):")
    # usb_serial is the identity column (#323); instance is the legacy port-path and
    # is shown only so an operator can see what the old matcher was keying on.
    out(f"{'COM':<8} {'VID:PID':<12} {'usb_serial':<16} {'port-path':<12} {'match':<22} description")
    out("-" * 110)
    for p in ports:
        kind, name, _ = find_in_registry(
            registry, p["vid_pid"], p["instance_hash"], p.get("usb_serial", "")
        )
        if kind == "device":
            tag = f"device:{name}"
        elif kind == "foreign":
            tag = f"FOREIGN:{name}"
        else:
            tag = "unregistered"
            # #468: an unmatched bridge-class port with exactly one bridge-class
            # registry candidate is shown as that candidate -- explicitly marked
            # as unverifiable-until-flash-time, never presented as a match.
            if bridge_chip(p["vid_pid"]):
                cands = [
                    n for n, e in (registry.get("devices") or {}).items()
                    if p["vid_pid"] in (e.get("vid_pid") or [])
                    and not entry_usb_serials(e)
                    and norm_serial(e.get("mac"))
                ]
                if len(cands) == 1:
                    tag = f"bridge-cand:{cands[0]}"
        ser = p.get("usb_serial") or (
            f"{p['usb_serial_default']}(default)" if p.get("usb_serial_default")
            else "(none)"
        )
        out(
            f"{p['com']:<8} {p['vid_pid']:<12} {ser:<16} {p['instance_hash']:<12} "
            f"{tag:<22} {p['description']}"
        )
    if not ports:
        out("(no present serial ports)")
    return 0


# ---------------------------------------------------------------------------
# Artifact-flash (#29): flash a downloaded CI release
# artifact through the SAME resolve_device identity gate as an env flash.
# ESP32 default = NVS-preserving app-slot update (write app0 + reset otadata);
# --erase = full factory write of the -merged.bin at 0x0. nRF52 = serial DFU
# of the .zip (preserves the config filesystem).
# ---------------------------------------------------------------------------
ARTIFACT_RE = re.compile(
    r"-(v\d+\.\d+\.\d+(?:-rc\d+)?)-([0-9a-fA-F]{7,40})(?:-merged)?\.(?:bin|zip|uf2)$"
)


def _artifact_identity(artifact: Path) -> dict:
    """Identity from the CI artifact filename (<env>-<version>-<gitsha>[-merged].ext).

    Deliberately does NOT fall back to the current repo's git state - an
    artifact's identity is whatever the CI stamped into its name, never the
    checkout the wrapper happens to run from.
    """
    m = ARTIFACT_RE.search(artifact.name)
    if m:
        return {
            "offband_version": m.group(1),
            "offband_git_sha": m.group(2),
            "offband_branch": "unknown",
            "offband_build_date": "unknown",
            "firmware_identity_source": "ci-artifact-filename",
        }
    return {
        "offband_version": "unknown",
        "offband_git_sha": "unknown",
        "offband_branch": "unknown",
        "offband_build_date": "unknown",
        "firmware_identity_source": "artifact-filename-unparsed",
    }


def _classify_artifact(path: Path, erase: bool) -> tuple[str, str]:
    """Map an artifact path + --erase to (platform, flash_method). Refuses on
    unsupported combinations rather than guessing."""
    name = path.name.lower()
    suffix = path.suffix.lower()
    if suffix == ".zip":
        if erase:
            refuse(
                "nRF52 --erase is not supported: serial DFU cannot wipe the "
                "config filesystem. Re-run without --erase (DFU preserves it)."
            )
        return ("nrf52", "nrfutil_dfu")
    if suffix == ".uf2":
        refuse(
            "nRF52 .uf2 drive-copy is not supported through the wrapper (it "
            "bypasses the identity gate). Use the .zip DFU package instead."
        )
    if suffix == ".bin":
        is_merged = "merged" in name
        if erase:
            if not is_merged:
                refuse(
                    f"--erase requires the full -merged.bin, but '{path.name}' "
                    "looks like an app-only bin. Pass the *-merged.bin, or drop "
                    "--erase for an NVS-preserving app-slot update."
                )
            return ("esp32", "esptool_merged_full")
        if is_merged:
            refuse(
                f"default (NVS-preserving) mode expects the app-only .bin, not "
                f"'{path.name}'. Pass the non-merged *.bin, or add --erase to "
                "factory-flash the -merged.bin (this WIPES NVS)."
            )
        return ("esp32", "esptool_app_slot")
    refuse(
        f"unrecognized artifact type '{suffix}'. Expected .bin (ESP32) or "
        ".zip (nRF52 DFU package)."
    )


def _preview_artifact(args, port: dict, entry: dict) -> int:
    """Tier A stage 1 for an artifact flash: validate + write token, exit 2.
    resolve_device (the identity gate) has ALREADY run before this is called."""
    artifact = Path(args.artifact).resolve()
    if not artifact.exists():
        refuse(f"artifact {artifact} not found")
    platform, method = _classify_artifact(artifact, args.erase)
    sha = sha256_of(artifact)
    size = artifact.stat().st_size
    ident = _artifact_identity(artifact)

    if method == "esptool_app_slot":
        mode_desc = (
            f"app-slot update: write app0 @ 0x{ESP32_APP0_OFFSET:x}, "
            f"erase otadata @ 0x{ESP32_OTADATA_OFFSET:x} -> PRESERVES NVS"
        )
    elif method == "esptool_merged_full":
        mode_desc = "FULL FACTORY: merged @ 0x0 -> ERASES NVS and all data"
    else:
        mode_desc = "nRF52 serial DFU (.zip) -> PRESERVES config filesystem"

    out("============================================================")
    out("PREVIEW (Tier A artifact-flash) - no device touch yet")
    out("============================================================")
    out(f"Target device : {args.device}")
    out(f"Registered MAC: {entry.get('mac')}")
    out(f"Resolved port : {port['com']}")
    out(f"Port VID:PID  : {port['vid_pid']}")
    out(f"Port DeviceID : {port['deviceid_full']}")
    out(f"Hash match    : {port['instance_hash']}")
    out(f"Artifact      : {artifact}")
    out(f"Artifact sha256: {sha}")
    out(f"Artifact size : {size} bytes")
    out(f"Platform      : {platform}")
    out(f"Flash method  : {method}")
    out(f"Mode          : {mode_desc}")
    out(f"Offband ver : {ident['offband_version']}")
    out(f"Offband SHA : {ident['offband_git_sha']}")
    out(f"Identity src  : {ident['firmware_identity_source']}")
    out("------------------------------------------------------------")
    out("To proceed, get explicit user GO in chat naming the device, then run:")
    out(f"  scripts/pio-flash confirm {args.device} --token {token_path(args.device)}")
    out("Token: single-use, NO expiry (one approval = one flash, #500).")
    out("Invalidates only if port/DeviceID/artifact sha changes before confirm.")
    out("============================================================")

    payload = {
        "device": args.device,
        "mode": "artifact",
        "platform": platform,
        "flash_method": method,
        "erase": bool(args.erase),
        "port": port["com"],
        "deviceid_full": port["deviceid_full"],
        "vid_pid": port["vid_pid"],
        "instance_hash": port["instance_hash"],
        "artifact_path": str(artifact),
        "firmware_sha256": sha,
        "firmware_size": size,
        "offband_version": ident["offband_version"],
        "offband_git_sha": ident["offband_git_sha"],
        "offband_branch": ident["offband_branch"],
        "offband_build_date": ident["offband_build_date"],
        "firmware_identity_source": ident["firmware_identity_source"],
    }
    p = write_token(args.device, payload)
    out(f"Token written: {p}")
    return 2


def env_with_auth() -> dict:
    """os.environ copy with the wrapper-authorization marker the future
    pass-through hook keys on."""
    e = os.environ.copy()
    e["PIO_FLASH_AUTHORIZED"] = "1"
    return e


# esptool / adafruit-nrfutil output markers for output-parsed verification
# (#34). Markers are matched case-insensitively.
_ESPTOOL_WRITE_OK = ["hash of data verified"]
_ESPTOOL_ERASE_OK = ["erased successfully", "erased in"]
_ESPTOOL_FAIL = ["a fatal error", "serial exception", "failed", "traceback (most recent call"]
_NRFUTIL_OK = ["device programmed"]
_NRFUTIL_FAIL = ["failed to upgrade", "traceback (most recent call", "could not open port", "exception"]


def _run_flasher(cmd: list, env_d: dict, success_markers: list,
                 failure_markers: list) -> tuple[int, bool]:
    """Run a flasher subprocess, capture + print its output, and decide success
    by PARSING that output - never by exit code alone.

    Rationale (#34): adafruit-nrfutil exits 0 even on a fatal
    "Failed to upgrade target", which reported false success (the OTA-incident
    class of bug). A flash is "ok" only when exit code 0 AND a positive success
    marker is present AND no failure marker is present. Conservative by design:
    anything ambiguous reads as FAILURE."""
    proc = subprocess.run(cmd, env=env_d, capture_output=True, text=True)
    output = (proc.stdout or "") + (proc.stderr or "")
    if output.strip():
        print(output)
    low = output.lower()
    failed = any(m in low for m in failure_markers)
    succeeded = any(m in low for m in success_markers)
    ok = (proc.returncode == 0) and succeeded and not failed
    if not ok:
        err(f"flasher result NOT verified (rc={proc.returncode}, "
            f"success_marker={'yes' if succeeded else 'NO'}, "
            f"failure_marker={'YES' if failed else 'no'})")
    return proc.returncode, ok


def _touch_1200(com: str) -> None:
    """Pulse a serial port at 1200 baud to trigger reset-into-bootloader (the
    Arduino / Adafruit auto-reset convention). The device re-enumerates as its
    bootloader identity shortly after; the port dropping mid-touch is normal."""
    try:
        import serial
    except ImportError:
        refuse("pyserial not available; pip install pyserial")
    try:
        s = serial.Serial(com, baudrate=1200)
        try:
            s.dtr = False
            time.sleep(0.15)
        finally:
            s.close()
    except Exception as e:
        out(f"  (1200-baud touch on {com} raised, normal on reset: {e})")


def _read_mac_on_port(com: str) -> str:
    """Run esptool read_mac on a port and return the normalised MAC (#468).
    Tier-A side effect: resets the chip into ROM bootloader and back."""
    try:
        result = subprocess.run(
            ["python", "-m", "esptool", "--port", com, "read_mac"],
            env=env_with_auth(), capture_output=True, text=True, timeout=60,
        )
    except subprocess.TimeoutExpired:
        refuse(f"esptool read_mac on {com} timed out (60s)")
    # Gemini review 2026-07-30: reuse parse_base_mac (#290) rather than a local
    # regex -- C6/H2 chips print an 8-byte EUI-64 first, which a naive "MAC:"
    # match would capture, making the identity gate refuse the CORRECT board.
    mac = parse_base_mac(result.stdout or "")
    if not mac:
        refuse(
            f"could not read MAC on {com} (esptool rc={result.returncode}). "
            "The board may not be an ESP32 or did not enter download mode. "
            f"Tail: {(result.stdout or result.stderr or '')[-300:]!r}"
        )
    return norm_serial(mac)


def _verify_bridge_mac(port: dict, entry: dict, device_name: str) -> None:
    """Tier-A identity gate for provisionally-matched bridge boards (#468).
    Reads the SoC MAC through the bridge and hard-refuses on mismatch with the
    entry's recorded mac:. No-op for ports that resolved by real identity.
    The chip resets -- acceptable only where a reset was imminent anyway."""
    if not port.get("bridge_provisional"):
        return
    recorded = norm_serial(entry.get("mac"))
    if not recorded:
        refuse(
            f"'{device_name}' is bridge-class but records no mac: -- cannot "
            "verify identity. Run 'pio-flash bootstrap' guidance in #468."
        )
    out(f"Bridge identity check: reading SoC MAC on {port['com']} "
        "(resets the chip)...")
    live = _read_mac_on_port(port["com"])
    if live != recorded:
        refuse(
            f"MAC MISMATCH on {port['com']}: live {live} != recorded {recorded} "
            f"for '{device_name}'. This is NOT the registered board. Refusing "
            "(#468)."
        )
    out(f"Bridge identity VERIFIED: MAC {entry.get('mac')} matches '{device_name}'.")


def _esp32_trigger_download(com: str) -> None:
    """Reset an ESP32-S3 into ROM download mode via esptool's default reset.
    The connect then fails because the running USB-CDC port vanishes on reset -
    that is expected; the reset is the point. The download port is discovered by
    re-enumeration afterward."""
    out(f"  (esptool default-reset {com} into download; connect failure is expected)")
    try:
        subprocess.run(
            ["python", "-m", "esptool", "--port", com,
             "--before", "default-reset", "--after", "no-reset",
             "--connect-attempts", "1", "chip-id"],
            env=env_with_auth(), capture_output=True, text=True, timeout=30,
        )
    except Exception:
        pass


def _discover_bootloader_port(before: list, vendor: str, running_pid: str,
                              timeout: int, running_serial: str = "") -> dict:
    """After a bootloader-entry trigger, poll enumeration for the device's NEW
    (bootloader) port.

    #503: SERIAL-FIRST. The chip serial is constant across USB-mode changes
    (nRF52 DEVICEID in app/bootloader/DFU; ESP32 MAC-derived serial in
    CDC/JTAG/ROM modes), so a new port carrying the SAME serial as the running
    port IS the device -- regardless of what VID:PID the new mode presents.
    This is what survives boards like the T1000-E whose app identity
    (2886:0057) and bootloader family (239A:xxxx) share no vendor. The
    vendor+changed-PID heuristic remains only as the fallback for modes that
    expose no serial. Refuses on ambiguity -- that is what keeps discovery
    from ever flashing the wrong device."""
    before_coms = {p["com"] for p in before}
    vendor = vendor.upper()
    running_pid = running_pid.upper()
    running_serial = norm_serial(running_serial)
    deadline = time.time() + timeout
    last_seen: list = []

    def _match_transitioned(now: list):
        """Match a device that DID change ports. Returns the port, or None.

        Refuses outright on ambiguity -- never returns a guess."""
        nonlocal last_seen
        new = [p for p in now if p["com"] not in before_coms]
        if running_serial:
            by_serial = [
                p for p in new
                if norm_serial(p.get("usb_serial")) == running_serial
            ]
            if len(by_serial) == 1:
                return by_serial[0]
            if len(by_serial) > 1:
                coms = ", ".join(f"{p['com']}({p['vid_pid']})" for p in by_serial)
                refuse(
                    f"multiple new ports carry the device serial ({coms}) -- "
                    "enumeration is inconsistent; refusing rather than guessing."
                )
        cands = [
            p for p in new
            if p["vid_pid"].split(":")[0].upper() == vendor
            and p["vid_pid"].split(":")[1].upper() != running_pid
            and not norm_serial(p.get("usb_serial"))  # #503: serial-bearing new
            # ports are claimed ONLY by serial equality above -- the class
            # heuristic may never grab a port that has identity.
        ]
        last_seen = cands
        if len(cands) == 1:
            return cands[0]
        if len(cands) > 1:
            coms = ", ".join(f"{p['com']}({p['vid_pid']})" for p in cands)
            refuse(
                f"multiple new {vendor} bootloader ports appeared ({coms}); "
                "refusing rather than guessing. Disconnect other devices and retry."
            )
        return None

    while time.time() < deadline:
        hit = _match_transitioned(enumerate_ports())
        if hit:
            return hit
        time.sleep(0.5)

    # Deadline expired. Take ONE more enumeration and check it for a transitioned
    # port BEFORE considering the same-port fallback below.
    #
    # Without this there is a race: a slow device can complete its transition
    # just as the loop expires, at which point the old app-mode port is still
    # present and the fallback would claim it by serial. esptool would then fail
    # to sync and the operation would abort -- safe, but a spurious failure for a
    # device that was about to be ready. Checking transitioned-first here means
    # the same-port fallback only ever runs when there is genuinely no new port.
    # (Raised by adversarial review of #807.)
    now = enumerate_ports()
    hit = _match_transitioned(now)
    if hit:
        return hit

    # ---------------------------------------------------------------------
    # #807: SAME-PORT FALLBACK for native USB-Serial-JTAG parts.
    #
    # Everything above requires a port TRANSITION -- `new` is built by
    # subtracting `before_coms`, so a device that keeps its COM port can never
    # produce a candidate, no matter how healthy it is. That assumption holds
    # for bridge-attached boards (the CP2102/CH340 keeps its own port while the
    # SoC behind it reboots) and for nRF52 (app CDC -> separate DFU port).
    #
    # It does NOT hold when the USB device IS the SoC. On ESP32-C3/C6/S3 in
    # USB-Serial/JTAG mode the download-mode peripheral lives in the same
    # silicon: the port does not drop, the PID stays 303A:1001, and the serial
    # is unchanged. Enumeration before and after the trigger is byte-identical,
    # so the loop above spins for the full timeout and refuses a device that is
    # sitting right there. Observed on rcc6-bench-1 (ESP32-C6) and reported on
    # rc32-bench-1 (ESP32-S3) -- both native-USB.
    #
    # IDENTITY IS NOT RELAXED. We fall back ONLY on serial equality, which is
    # the same guarantee the fast path uses: the SoC serial is constant across
    # USB-mode changes, so a port carrying this device's serial IS this device
    # (#503). We deliberately do NOT fall back on vendor+PID -- a class match
    # must never be able to claim the flash target -- and we still refuse on
    # ambiguity rather than pick.
    #
    # WHAT THIS DOES NOT PROVE. Because enumeration is identical either way, a
    # same-port match cannot confirm the device actually entered download mode.
    # It only says "this is the right device, on this port". esptool performs
    # its own sync on the next step and fails loudly if the ROM loader is not
    # answering, so a failed trigger surfaces there rather than being silently
    # flashed over. Say so out loud instead of implying a verified transition.
    if running_serial:
        same = [
            p for p in now
            if norm_serial(p.get("usb_serial")) == running_serial
        ]
        if len(same) > 1:
            coms = ", ".join(f"{p['com']}({p['vid_pid']})" for p in same)
            refuse(
                f"multiple present ports carry the device serial ({coms}) after "
                "the trigger -- enumeration is inconsistent; refusing rather "
                "than guessing."
            )
        if len(same) == 1:
            err(
                f"NOTE: no NEW port appeared within {timeout}s, but {same[0]['com']} "
                f"({same[0]['vid_pid']}) is still present carrying this device's "
                "serial. Native-USB part whose port survives download-mode entry "
                "-- proceeding on serial identity (#807). This does NOT confirm "
                "download mode was entered; esptool will sync next and will fail "
                "loudly if the ROM loader is not answering."
            )
            return same[0]

    refuse(
        f"no bootloader port appeared within {timeout}s after the trigger "
        f"(matched neither the device serial {running_serial or '(none)'} nor a "
        f"new serial-less {vendor} port with PID != {running_pid}). The device "
        "may not have entered bootloader mode. Last candidates: "
        + (", ".join(p["com"] for p in last_seen) or "none")
    )


def _enter_bootloader_and_discover(running_port: dict, platform: str) -> dict:
    """Trigger bootloader entry on the verified running port, then discover the
    device on its bootloader COM.

    #34 assumed every family changes identity + COM entering bootloader. That is
    true for bridge-attached boards and nRF52, but NOT for native USB-Serial/JTAG
    parts (ESP32-C3/C6/S3), where the USB device is the SoC itself and the port,
    PID and serial all survive the transition. `_discover_bootloader_port` now
    falls back to the still-present running port on serial equality for exactly
    that case -- see #807."""
    vendor = NRF52_VENDOR if platform == "nrf52" else ESP32S3_VENDOR
    running_pid = running_port["vid_pid"].split(":")[1]
    out(f"Triggering bootloader entry on {running_port['com']} "
        f"({running_port['vid_pid']}, {platform})...")
    before = enumerate_ports()
    if platform == "nrf52":
        _touch_1200(running_port["com"])
    else:
        _esp32_trigger_download(running_port["com"])
    bl = _discover_bootloader_port(before, vendor, running_pid,
                                   BOOTLOADER_DISCOVER_TIMEOUT,
                                   running_serial=running_port.get("usb_serial", ""))
    out(f"Discovered bootloader port: {bl['com']} "
        f"({bl['vid_pid']}, hash {bl['instance_hash']})")
    return bl


def _flash_esp32_app_slot(artifact: Path, bl_com: str, env_d: dict) -> bool:
    """NVS-preserving ESP32 update on the DISCOVERED download port: write the app
    to app0 (--after no-reset, stay in download), then erase otadata so the
    bootloader deterministically boots the written app. NVS (0x9000) untouched.
    Each step verified by output, not exit code."""
    out(f"[1/2] write-flash 0x{ESP32_APP0_OFFSET:x} {artifact.name} (app0; stay in download)")
    _, ok1 = _run_flasher(
        ["python", "-m", "esptool", "--port", bl_com, "--after", "no-reset",
         "write-flash", hex(ESP32_APP0_OFFSET), str(artifact)],
        env_d, _ESPTOOL_WRITE_OK, _ESPTOOL_FAIL,
    )
    if not ok1:
        err("app write-flash did not verify; aborting before otadata erase.")
        return False
    out(f"[2/2] erase-region 0x{ESP32_OTADATA_OFFSET:x} 0x{ESP32_OTADATA_SIZE:x} "
        "(otadata reset -> boot app0; chip resets after)")
    _, ok2 = _run_flasher(
        ["python", "-m", "esptool", "--port", bl_com,
         "erase-region", hex(ESP32_OTADATA_OFFSET), hex(ESP32_OTADATA_SIZE)],
        env_d, _ESPTOOL_ERASE_OK, _ESPTOOL_FAIL,
    )
    return ok2


def _flash_esp32_merged_full(artifact: Path, bl_com: str, env_d: dict) -> bool:
    """Factory ESP32 flash on the discovered download port: write the full merged
    image at 0x0 (spans NVS -> WIPES it; intentional, --erase). Verified by output."""
    out(f"[1/1] write-flash 0x0 {artifact.name} (FULL merged - WIPES NVS)")
    _, ok = _run_flasher(
        ["python", "-m", "esptool", "--port", bl_com,
         "write-flash", "0x0", str(artifact)],
        env_d, _ESPTOOL_WRITE_OK, _ESPTOOL_FAIL,
    )
    return ok


def _flash_nrf52_dfu(artifact: Path, bl_com: str, env_d: dict) -> bool:
    """nRF52 serial DFU of the .zip on the DISCOVERED DFU port (no --touch - the
    device is already in the bootloader). Success is decided by PARSING output:
    adafruit-nrfutil exits 0 even when it fails (#34). A normal
    app DFU preserves the internal config filesystem."""
    out(f"[1/1] adafruit-nrfutil dfu serial {artifact.name} -> {bl_com}")
    _, ok = _run_flasher(
        ["adafruit-nrfutil", "--verbose", "dfu", "serial",
         "--package", str(artifact), "-p", bl_com, "-b", "115200"],
        env_d, _NRFUTIL_OK, _NRFUTIL_FAIL,
    )
    return ok


def _confirm_artifact(args, token: dict, port: dict) -> int:
    """Tier A stage 2 for an artifact flash. The running identity has ALREADY
    been re-verified in cmd_confirm. Here: re-check sha, trigger bootloader entry
    + discover the bootloader port, flash it, verify by output, record."""
    artifact = Path(token["artifact_path"])
    if not artifact.exists():
        refuse(f"artifact {artifact} missing since preview")
    sha_now = sha256_of(artifact)
    if sha_now != token["firmware_sha256"]:
        refuse(
            f"artifact sha256 changed since preview "
            f"({token['firmware_sha256']} -> {sha_now}). Re-run preview."
        )

    method = token.get("flash_method")
    platform = token.get("platform")
    out("============================================================")
    out(f"FLASHING {args.device} (artifact: {method})")
    out(f"Verified running identity: {port['com']} ({port['vid_pid']})")
    out("============================================================")

    # Trigger bootloader entry on the verified running port, then discover the
    # device on its new bootloader COM (it changes identity + port).
    # Exception: boards whose ROM bootloader keeps the same USB identity (e.g.
    # the Heltec V4 TFT stays PID 1001 on the same port) have no transition to
    # discover. With --in-bootloader, flash directly on the already-verified
    # resolved port -- exactly as cmd_factory_reset does -- letting esptool's own
    # reset enter download mode. The port was identity-checked in cmd_confirm.
    if getattr(args, "in_bootloader", False):
        out(f"--in-bootloader: flashing on resolved port {port['com']} "
            f"({port['vid_pid']}) directly; no reset/rediscover dance.")
        bl = port
    elif bridge_chip(port["vid_pid"]):
        # #273: USB-UART bridges (Heltec V3 / CP2102) never re-enumerate -- the
        # bridge keeps its COM while DTR/RTS reset the SoC into download mode.
        # Waiting for a new 303A port here is what made confirm --artifact
        # refuse on the V3. Flash the SAME COM; esptool's default-reset does
        # the classic auto-reset entry itself.
        out(f"bridge-class ({bridge_chip(port['vid_pid'])}): flashing on the same "
            f"port {port['com']} -- bridges do not re-enumerate into a download "
            "port; esptool's DTR/RTS auto-reset enters download mode (#273).")
        bl = port
    else:
        bl = _enter_bootloader_and_discover(port, platform)

    env_d = env_with_auth()
    if method == "esptool_app_slot":
        ok = _flash_esp32_app_slot(artifact, bl["com"], env_d)
    elif method == "esptool_merged_full":
        ok = _flash_esp32_merged_full(artifact, bl["com"], env_d)
    elif method == "nrfutil_dfu":
        ok = _flash_nrf52_dfu(artifact, bl["com"], env_d)
    else:
        refuse(f"unknown flash_method in token: {method!r}")

    log_history({
        "ts_unix": int(time.time()),
        "mode": "artifact-flash",
        "flash_method": method,
        "platform": platform,
        "erase": token.get("erase", False),
        "device": args.device,
        "running_port": port["com"],
        "running_vid_pid": port["vid_pid"],
        "running_instance_hash": port["instance_hash"],
        "bootloader_port": bl["com"],
        "bootloader_vid_pid": bl["vid_pid"],
        "bootloader_instance_hash": bl["instance_hash"],
        "deviceid_full": bl["deviceid_full"],
        "artifact_path": token.get("artifact_path"),
        "firmware_sha256": token.get("firmware_sha256"),
        "firmware_size": token.get("firmware_size"),
        "offband_version": token.get("offband_version", "unknown"),
        "offband_git_sha": token.get("offband_git_sha", "unknown"),
        "firmware_identity_source": token.get("firmware_identity_source", "unknown"),
        "verified_ok": ok,
        "exit_code": 0 if ok else 1,
        "user_confirmation": args.device,
    })

    try:
        Path(args.token).unlink()
    except OSError:
        pass

    if ok:
        out("artifact-flash VERIFIED OK (output-parsed). Device should be "
            "booting the new firmware.")
        return 0
    err("artifact-flash FAILED or NOT VERIFIED. See output above. The device "
        "may still be in bootloader mode; reset it to recover.")
    return 1


def cmd_preview(args, registry):
    """Tier A stage 1: resolve target, validate firmware, write token, exit 2."""
    port, entry = resolve_device(args.device, registry,
                                 known_port=getattr(args, "known_port", None))
    if getattr(args, "artifact", None):
        return _preview_artifact(args, port, entry)
    if getattr(args, "erase", False):
        refuse("--erase only applies to --artifact flashes (the --env path "
               "uses pio upload, which does not erase).")
    env = args.env
    firmware_bin = FIRMWARE_DIR / ".pio" / "build" / env / "firmware.bin"
    if not firmware_bin.exists():
        refuse(
            f"firmware {firmware_bin} not found. "
            f"Build first: cd {FIRMWARE_DIR} && pio run -e {env}"
        )

    sha = sha256_of(firmware_bin)
    size = firmware_bin.stat().st_size

    out("============================================================")
    out("PREVIEW (Tier A flash) - no device touch yet")
    out("============================================================")
    out(f"Target device : {args.device}")
    out(f"Registered MAC: {entry.get('mac')}")
    out(f"Resolved port : {port['com']}")
    out(f"Port VID:PID  : {port['vid_pid']}")
    out(f"Port DeviceID : {port['deviceid_full']}")
    out(f"Hash match    : {port['instance_hash']}")
    out(f"Firmware bin  : {firmware_bin}")
    out(f"Firmware sha256: {sha}")
    out(f"Firmware size : {size} bytes")
    out(f"Pio env       : {env}")
    out("------------------------------------------------------------")
    out("To proceed, get explicit user GO in chat naming the device,")
    out("then run:")
    out(f"  scripts/pio-flash confirm {args.device} --token {token_path(args.device)}")
    out("Token: single-use, NO expiry (one approval = one flash, #500).")
    out("Invalidates only if port/DeviceID/firmware sha changes before confirm.")
    out("============================================================")

    # #200 (LoRa-wek): identity is read from firmware_bin's embedded XWIRE
    # marker blob, not re-derived from git. Embedded in the token so
    # cmd_confirm logs the same identity it previewed - no second source of
    # truth between preview and confirm.
    fw_identity = get_firmware_identity(firmware_bin, FIRMWARE_DIR)
    out(f"Offband version : {fw_identity['offband_version']}")
    out(f"Offband SHA     : {fw_identity['offband_git_sha']}")
    out(f"Offband branch  : {fw_identity['offband_branch']}")
    out(f"Identity source   : {fw_identity['firmware_identity_source']}")
    out("------------------------------------------------------------")

    payload = {
        "device": args.device,
        "port": port["com"],
        "deviceid_full": port["deviceid_full"],
        "vid_pid": port["vid_pid"],
        "instance_hash": port["instance_hash"],
        "firmware_bin": str(firmware_bin),
        "firmware_sha256": sha,
        "firmware_size": size,
        "pio_env": env,
        "firmware_dir": str(FIRMWARE_DIR),
        "offband_version": fw_identity["offband_version"],
        "offband_git_sha": fw_identity["offband_git_sha"],
        "offband_branch": fw_identity["offband_branch"],
        "offband_build_date": fw_identity["offband_build_date"],
        "firmware_identity_source": fw_identity["firmware_identity_source"],
    }
    p = write_token(args.device, payload)
    out(f"Token written: {p}")
    return 2


def cmd_confirm(args, registry):
    """Tier A stage 2: validate token, re-verify state, perform the flash."""
    token = read_token(Path(args.token))

    if token["device"] != args.device:
        refuse(
            f"token device '{token['device']}' does not match confirm device "
            f"'{args.device}'. Cannot proceed."
        )

    # Re-resolve and confirm nothing changed since preview. --known-port (if used)
    # must resolve to the SAME port recorded in the token, or the port-changed
    # refusal below fires -- so a confirm cannot assert a different port than preview.
    port, entry = resolve_device(args.device, registry,
                                 known_port=getattr(args, "known_port", None))
    if port["com"] != token["port"]:
        refuse(
            f"port changed since preview ({token['port']} -> {port['com']}). "
            "Re-run preview."
        )
    if port["deviceid_full"] != token["deviceid_full"]:
        refuse(
            "DeviceID changed since preview "
            f"({token['deviceid_full']} -> {port['deviceid_full']}). "
            "Re-run preview."
        )

    # #468: provisional bridge match -> verify the SoC MAC before ANY flash
    # path runs. The chip was about to be reset by the flash anyway.
    _verify_bridge_mac(port, entry, args.device)

    if token.get("mode") == "artifact":
        return _confirm_artifact(args, token, port)

    firmware_bin = Path(token["firmware_bin"])
    if not firmware_bin.exists():
        refuse(f"firmware {firmware_bin} missing since preview")
    sha_now = sha256_of(firmware_bin)
    if sha_now != token["firmware_sha256"]:
        refuse(
            f"firmware sha256 changed since preview "
            f"({token['firmware_sha256']} -> {sha_now}). Re-run preview."
        )

    out("============================================================")
    out(f"FLASHING {args.device} on {port['com']} (env={token['pio_env']})")
    out("============================================================")

    cmd = [
        "pio", "run",
        "-e", token["pio_env"],
        "-t", "upload",
        "--upload-port", port["com"],
    ]
    env = os.environ.copy()
    # Mark that this pio invocation came from the wrapper so a future hook
    # iteration can grant pass-through. v1 hook simply lets pio-flash through
    # as the outer script; pio is invoked as a subprocess of THIS python,
    # outside the agent's Bash tool, so the hook does not intercept it.
    env["PIO_FLASH_AUTHORIZED"] = "1"
    rc = subprocess.call(cmd, cwd=str(Path(token["firmware_dir"])), env=env)

    # FF5: identity fields propagated from token (captured at preview time).
    # Fields are .get() to gracefully tolerate older pre-FF5 tokens.
    log_history({
        "ts_unix": int(time.time()),
        "mode": "upload",
        "device": args.device,
        "port": port["com"],
        "deviceid_full": port["deviceid_full"],
        "vid_pid": port["vid_pid"],
        "instance_hash": port["instance_hash"],
        "pio_env": token["pio_env"],
        "firmware_sha256": token["firmware_sha256"],
        "firmware_size": token["firmware_size"],
        "offband_version": token.get("offband_version", "unknown"),
        "offband_git_sha": token.get("offband_git_sha", "unknown"),
        "offband_branch": token.get("offband_branch", "unknown"),
        "offband_build_date": token.get("offband_build_date", "unknown"),
        "firmware_identity_source": token.get("firmware_identity_source", "git-fallback"),
        "exit_code": rc,
        "user_confirmation": args.device,
    })

    # Invalidate the token by deleting it. Single-use.
    try:
        Path(args.token).unlink()
    except OSError:
        pass

    out(f"pio upload exit code: {rc}")
    return rc


# ---------------------------------------------------------------------------
# #849: secret-bearing CLI replies
#
# `get prv.key` returns the node's private key, and is serial-only by design
# (CommonCLI gates it on sender_timestamp == 0) -- which is exactly the path
# this tool uses. `get guest.password` and `get bridge.secret` are the same
# problem. Anything reading this tool's stdout (an agent, a log, a session
# transcript) receives the value, and scrubbing it afterwards is too late.
#
# A deny-list that refuses to SEND these was considered and rejected: it keeps
# them out of logs by never testing them, leaving three keys permanently
# unverified. That is precisely how #764's three keys went ten months returning
# empty replies. So we send everything and redact the reply instead.
# ---------------------------------------------------------------------------

_SECRET_CLI_KEYS = frozenset({
    "prv.key",         # node private key
    "guest.password",
    "bridge.secret",
    "password",        # `set password <v>`; CommonCLI echoes it back
})


def _is_secret_command(cmd: str) -> bool:
    """True when this command's reply may carry a secret.

    Matches the KEY exactly after the verb -- never by prefix. Prefix matching
    is the defect class this repo just removed from the firmware CLI (#764);
    reintroducing it here would mean `get prv.keyfoo` silently classified as
    secret, or worse, a real secret key missed by a near-match.
    """
    tokens = (cmd or "").split()
    if len(tokens) < 2:
        return False
    verb = tokens[0].lower()
    if verb not in ("get", "set"):
        return False
    return tokens[1].lower() in _SECRET_CLI_KEYS


class _ReplyRedactor:
    """Buffers serial bytes to line boundaries, then redacts before printing.

    Serial arrives in arbitrary reads, so a secret can straddle two of them.
    Redacting each chunk as it lands would miss `  > hun` + `ter2\r\n`
    entirely, which is the whole failure this class exists to prevent.

    `secret=False` still applies every other rule (SSID, password:, JWT, email,
    GPS) but skips the label-less `> value` net, so an ordinary reply such as
    `> 910.525,62.5,7,5` survives byte-for-byte. Without that, every existing
    use of this tool regresses and the CLI sweep (#852) can assert nothing.
    """

    def __init__(self, secret: bool):
        self._secret = bool(secret)
        self._buf = ""

    def _scrub(self, text: str) -> str:
        if not text:
            return text
        # Keep the line ending exactly as it arrived; the rules operate on the
        # content, and the caller's byte stream should not be reshaped.
        stripped = text.rstrip("\r\n")
        ending = text[len(stripped):]
        # `secret=` is what survives a log splice. `cli_reply_net` alone relies
        # on the reply starting its line, and the firmware's unsynchronized UART
        # writers break that -- which is how a node private key reached a capture
        # file in full. Both are passed: the anchored net for the clean case, the
        # unanchored sweep for the spliced one.
        red = redact_line(stripped, cli_reply_net=self._secret,
                          secret=self._secret)
        # `red == stripped` means NO rule fired, i.e. nothing was located. Do
        # NOT test for the literal "<redacted:" here: that string can arrive
        # FROM THE DEVICE, and a reply like `> hunter2 <redacted:x>` would then
        # suppress the fail-closed branch and leak. Whether we redacted is our
        # own fact -- read it from our own output, never from device text.
        if self._secret and stripped.strip() and red == stripped:
            # FAIL CLOSED. Every locating rule above needs SOMETHING to match
            # on -- a `>` marker, or a value long enough to look opaque. A log
            # splice can destroy the marker while leaving a SHORT secret behind:
            #
            #   [D][main.cpp:123] Loop hunter2
            #
            # No `>`, only 7 characters, no keyword. Nothing matches, and the
            # secret is written out verbatim. Found by adversarial review.
            #
            # On a command already classified secret we do not need to find the
            # value -- we can refuse to emit the line at all. `??:` is the one
            # exception: the unknown-key fallback echoes the KEY, never a value,
            # and the sweep needs it visible to report a broken key (#852).
            # STARTSWITH, not "contains". A genuine fallback IS the whole reply
            # (`??: some.key`). Accepting it anywhere on the line lets
            # `... ??: prv.key > <the actual key>` bypass the guard.
            if not stripped.strip().startswith("??:"):
                red = "<redacted:cli-reply:%d>" % len(stripped.strip())
        return red + ending

    def feed(self, data: bytes) -> str:
        """Absorb a raw chunk; return only whole redacted lines."""
        self._buf += data.decode("utf-8", errors="replace")
        out = []
        while True:
            nl = self._buf.find("\n")
            if nl < 0:
                break
            line, self._buf = self._buf[:nl + 1], self._buf[nl + 1:]
            out.append(self._scrub(line))
        return "".join(out)

    def flush(self) -> str:
        """Redact and return whatever is left, including a line with no newline.

        A reply that never terminates its line must not escape unredacted.
        """
        rest, self._buf = self._buf, ""
        return self._scrub(rest)


# ---------------------------------------------------------------------------
# #850: batch mode
#
# `send` is one command per run, and the flash discipline is one human approval
# per RUN of this tool. Sweeping the CLI surface is 47 `get` keys (#852), so at
# one approval each it costs 47 approvals and therefore never gets run. The
# tool's granularity is what makes the work impossible, not the work itself.
#
# Batch is READ-ONLY BY CONSTRUCTION. The approval model exists because a
# wrong-device flash happened (#500); a batch that could carry `set` would let
# forty state changes ride in on one approval. Only `get` is accepted, and the
# whole run is refused up front -- never halfway through, because a partially
# executed batch is the worst outcome: some state changed and the operator
# approved none of it.
# ---------------------------------------------------------------------------


_BATCH_ABORT_AFTER = 3  # consecutive transport failures before giving up


class BatchRefused(Exception):
    """A batch contained something that is not a read-only interrogation."""


def _is_read_only_command(cmd: str) -> bool:
    """Only `get <key>` interrogations. Deliberately narrow.

    Not an allowlist of 'probably safe' verbs -- `advert` transmits, `reboot`
    and `erase` change device state, `set` writes config. Any of those belongs
    in a single `send` under its own approval, where a human sees it.

    ASSUMPTION THIS GATE RESTS ON, stated because it is a property of the
    firmware and not of this tool: `get` is side-effect-free. Verified against
    CommonCLI::handleGetCmd -- its body contains no assignment to _prefs, no
    save, no reboot/advert/erase, and every _board / _callbacks call it makes
    is a getter. If a future `get` handler mutates state, this gate silently
    stops being a gate. A firmware-side check belongs with the CLI dispatch
    guard (#775), not here.
    """
    tokens = (cmd or "").split()
    return len(tokens) >= 2 and tokens[0].lower() == "get"


# Idle gap before a read is considered finished.
#
# Batch only issues `get` keys, which answer in one shot, so a tight gap is safe
# and keeps a 47-key sweep quick. Single `send` reaches commands that may print
# in STAGES with real pauses between them ("Formatting... done"), and an
# aggressive gap would truncate those mid-reply -- so its default is looser.
# Raise it with --idle-time when a command is known to pause.
BATCH_IDLE_DEFAULT = 0.25
SEND_IDLE_DEFAULT = 1.0

FIRST_BYTE_GRANULARITY_NOTE = (
    "first_byte_s granularity is bounded by the serial read timeout: the loop "
    "can only notice data when a blocking read returns, so the value carries an "
    "error of up to one timeout period. Treat it as a coarse signal for 'slow to "
    "start answering', not as a precise latency."
)


class TransportReply(NamedTuple):
    """What a batch transport returns when it can report timing.

    An explicit type rather than a bare tuple: `isinstance(result, tuple)` would
    silently unpack ANY 2-tuple as timing data, so a transport returning
    (data, status) for some unrelated reason would have its status recorded as a
    latency. A transport that cannot report timing still returns plain bytes.
    """
    data: bytes
    first_byte_s: float = None
    last_byte_s: float = None


# How long to let a freshly-opened port settle before the first command.
#
# Opening a serial port asserts DTR/RTS, which RESETS an ESP32. The old 0.2s
# settle was tuned on an nRF52 (T096), whose USB-CDC does not reboot on open --
# so it was never wrong until an ESP32 was on the wire. On ESP32 the first
# commands land mid-boot and come back empty or garbled, which is exactly the
# #764 signature the sweep exists to detect. False findings that look like the
# real defect are worse than no findings at all.
#
# Suppressing DTR instead was considered and REJECTED: Arduino's ESP32 USB-CDC
# gates transmission on DTR, so a device opened with DTR deasserted may never
# reply. Taking the reset and waiting it out works on every board.
SETTLE_QUIET_S = 0.6      # boot chatter must stop for this long
SETTLE_GRACE_S = 3.0      # silent board: assume already up after this
# 3.0s, not 1.0s. Silence is AMBIGUOUS: an already-booted board and a board
# in a silent boot stage look identical. At 1.0s an ESP32 whose banner had
# not started yet would be declared ready, and command 1 would collide with
# the banner -- returning empty, which is indistinguishable from the #764
# defect the sweep hunts. Found by adversarial review, not by a test.
# RESIDUAL RISK: a boot stage silent for >3.0s still defeats this. The
# complete fix is an ACTIVE probe (poke, require an answer) rather than a
# timeout; tracked separately rather than bolted on here.
SETTLE_MAX_S = 12.0       # hard bound on a slow or chattering boot


def _await_device_ready(read_fn, quiet_s: float = SETTLE_QUIET_S,
                        grace_s: float = SETTLE_GRACE_S,
                        max_s: float = SETTLE_MAX_S,
                        now_fn=time.time, sleep_fn=time.sleep) -> bytes:
    """Wait until a just-opened port is quiet, and return whatever it said.

    Deliberately NOT _read_until_idle: that one waits for a first byte for the
    whole window, so a board that never chatters would burn max_s every run.
    Two exits instead --

      * data arrived (a boot banner) -> wait for `quiet_s` of silence
      * nothing at all by `grace_s`  -> the board was already up, proceed

    The drained bytes are returned rather than dropped so a caller can log the
    boot banner; discarding it would throw away the evidence that a reset
    happened at all.
    """
    buf = bytearray()
    start = now_fn()
    last = start
    while True:
        now = now_fn()
        if now - start >= max_s:
            break
        chunk = read_fn()
        if chunk:
            buf.extend(chunk)
            last = now_fn()
        elif buf:
            if now - last >= quiet_s:
                break
            sleep_fn(0.01)
        else:
            if now - start >= grace_s:
                break
            sleep_fn(0.01)
    return bytes(buf)


def _read_until_idle(read_fn, idle_s: float, max_s: float,
                     now_fn=time.time, sleep_fn=time.sleep,
                     stats: dict = None, origin: float = None,
                     on_chunk=None) -> bytes:
    """Read until the device goes quiet, bounded by `max_s`.

    A fixed read window is wrong in both directions: it truncates a reply that
    arrives slowly (reporting it as absent, which is the exact signal #851 is
    trying to measure) and it burns the whole window on a reply that arrived in
    milliseconds -- 47 keys at 2s each is 94 seconds of deliberate waiting.

    Waits for the FIRST byte for up to `max_s`, then returns once `idle_s`
    passes with nothing new. `max_s` still bounds a device that chatters
    forever, and whatever arrived is returned rather than discarded.
    """
    buf = bytearray()
    start = now_fn()
    last = start
    first_byte_at = None
    last_byte_at = None
    while True:
        if now_fn() - start >= max_s:
            break
        chunk = read_fn()
        if chunk:
            # #896: hand each chunk to the caller AS IT ARRIVES. Buffering the
            # whole reply until idle means a slow multi-line response shows
            # nothing for seconds and then dumps -- the user loses any sign the
            # command is still working. `send` streamed before this refactor and
            # must keep doing so.
            if on_chunk is not None:
                on_chunk(chunk)
            last_byte_at = now_fn()
            if first_byte_at is None:
                # #851: time-to-first-byte separates "slow to START answering"
                # from "answered at length". They have different causes and the
                # total duration alone cannot tell them apart.
                first_byte_at = now_fn()
            buf.extend(chunk)
            last = now_fn()
        elif buf and (now_fn() - last) >= idle_s:
            break
    if stats is not None:
        # Anchor to `origin` -- the moment the command was WRITTEN -- not to when
        # this read loop happened to start. Measuring from here would exclude the
        # write and flush, leaving first_byte_s and the caller's elapsed_s with
        # different zero points and therefore uncorrelatable (#851 review).
        base = start if origin is None else origin
        stats["first_byte_s"] = (None if first_byte_at is None
                                 else round(first_byte_at - base, 4))
        # Origin to the last byte received.
        #
        # NOT the true round trip when the device chatters asynchronously:
        # last_byte_at advances on ANY input, so an unrelated log line
        # arriving after the reply is charged to the command. Measured on
        # ST-P at 29.3 log lines/sec (#899), this inflated readings across
        # a 0.17-17.2s spread that had nothing to do with command latency.
        # Trustworthy only on a QUIET device. Consumers must treat a noisy
        # capture's timings as void -- see cli_sweep's chatter guard. Wall time from
        # here also contains the idle wait -- which is this tool's own timeout,
        # not the device's latency. Charging the device for it inflated every
        # measurement by idle_s, and by a DIFFERENT amount whenever --idle-time
        # changed, making two runs incomparable. Found on hardware (T096):
        # elapsed 1.2188 vs first byte 0.2136, a gap of exactly the 1.0s idle.
        stats["last_byte_s"] = (None if last_byte_at is None
                                else round(last_byte_at - base, 4))
    return bytes(buf)


def _timed_send(cmd: str, send_fn, now_fn=time.time) -> dict:
    """Execute ONE command through `send_fn`, time it, redact it, classify it.

    Shared by `send` (#896) and `send-batch` (#850/#851) so there is exactly one
    timing implementation. Two copies drift, and the copy that drifts is the one
    that lies about the number you are trying to measure.

    `send_fn(cmd)` returns raw bytes, or a TransportReply when the transport can
    also report time-to-first-byte.

    Returns {command, reply, answered, empty_reply, elapsed_s, first_byte_s,
             reply_bytes, [error]}.

    `answered` is a TRANSPORT question -- did the device respond at all -- and
    `empty_reply` carries the answered-but-blank case separately. Collapsing
    them turns a valid quiet reply into a phantom failure and hides #764's
    shape, which is a handler matching a key and writing nothing.
    """
    row = {"command": cmd, "reply": "", "answered": False, "empty_reply": False,
           "elapsed_s": None, "round_trip_s": None, "first_byte_s": None,
           "reply_bytes": 0}

    started = now_fn()
    try:
        result = send_fn(cmd)
    except Exception as e:
        row["elapsed_s"] = round(now_fn() - started, 4)
        row["error"] = f"{type(e).__name__}: {e}"
        return row

    row["elapsed_s"] = round(now_fn() - started, 4)

    # Timing arrives ONLY via the explicit TransportReply type. Accepting any
    # 2-tuple would silently record an unrelated second element as a latency.
    if isinstance(result, TransportReply):
        raw = result.data
        row["first_byte_s"] = result.first_byte_s
        # round_trip_s is what a consumer should compare across runs;
        # elapsed_s is wall time and includes this tool's idle wait.
        row["round_trip_s"] = result.last_byte_s
    elif isinstance(result, (bytes, bytearray)):
        raw = result
    elif isinstance(result, tuple) and result and isinstance(result[0], (bytes, bytearray)):
        raw = result[0]
    else:
        # This path is shared by `send` and `send-batch`, so a bad transport
        # would crash both. A str used to reach the redactor and raise
        # TypeError from inside the timing code, which is the worst place to
        # discover it.
        row["error"] = (f"transport returned {type(result).__name__}, expected "
                        f"bytes or TransportReply")
        return row

    raw = raw or b""
    row["reply_bytes"] = len(raw)
    redactor = _ReplyRedactor(secret=_is_secret_command(cmd))
    text = redactor.feed(raw) + redactor.flush()
    row["reply"] = text
    row["answered"] = len(raw) > 0
    row["empty_reply"] = row["answered"] and not text.strip()
    return row


# A commands file is hand-written or emitted by cli_sweep; the real surface is
# ~79 commands. Anything past this is a mistake (wrong file, generated garbage)
# and reading it whole would exhaust memory before a single command is sent.
MAX_BATCH_COMMANDS = 5000


def _run_batch(commands, send_fn, read_time: float = 5.0, now_fn=time.time):
    """Send each command through `send_fn`, redact per command, collect results.

    `send_fn(cmd) -> bytes` is injected so the sequencing, classification and
    fail-soft behaviour are testable without a serial port.

    Returns one row per command, in order:
        {command, reply, answered, empty_reply, elapsed_s, first_byte_s,
         reply_bytes, [error], [skipped]}

    `send_fn` may return plain bytes, or `(bytes, first_byte_s)` when the
    transport can report time-to-first-byte. Both shapes are accepted so the
    injected test transports stay trivial.

    `answered` distinguishes the two failures that matter and must never be
    conflated: a reply that is EMPTY is the #764 shape (the handler matched and
    wrote nothing), while a command that never came back at all is the
    latency/loss symptom #851 measures. Recording both as "no reply" would
    destroy the diagnosis the sweep exists to make.
    """
    refused = [c for c in commands if not _is_read_only_command(c)]
    if refused:
        raise BatchRefused(
            "batch accepts read-only `get` interrogations only; refusing the "
            "whole run because of: " + ", ".join(repr(c) for c in refused) +
            ". Issue state-changing commands one at a time with `send`, so each "
            "gets its own approval."
        )

    rows = []
    consecutive_failures = 0
    aborted = False
    for cmd in commands:
        if aborted:
            row = {"command": cmd, "reply": "", "answered": False,
                   "empty_reply": False, "elapsed_s": None,
                   "first_byte_s": None, "reply_bytes": 0}
            # The port is gone. Retrying 40 more times produces 40 identical
            # exceptions after a long wait and tells nobody anything new.
            # elapsed_s stays None: this command was never attempted, and a
            # zero would read as "answered instantly" in any summary.
            row["skipped"] = True
            rows.append(row)
            continue

        row = _timed_send(cmd, send_fn, now_fn=now_fn)

        if "error" in row:
            consecutive_failures += 1
            if consecutive_failures >= _BATCH_ABORT_AFTER:
                aborted = True
                row["aborted_here"] = True
        else:
            consecutive_failures = 0

        rows.append(row)
    return rows


def cmd_send(args, registry):
    """
    Tier B: open serial, write command + CR, read response for N seconds.
    Does not reset the chip on ESP32-S3 native USB / USB-Serial-JTAG.

    Targets devices running CLIs that read from the same Serial endpoint
    used for output (e.g., MeshCore simple_repeater main.cpp's loop()).
    Sends `<command>\\r` and prints whatever the device emits during the
    read window.
    """
    port, _ = resolve_device(args.device, registry)
    if port.get("bridge_provisional"):
        # #468: send WRITES config-mutating CLI commands. A provisional bridge
        # match is a class guess, not identity, and send cannot MAC-verify
        # without resetting the chip (which would also kill the CLI session).
        refuse(
            f"'{args.device}' resolved only provisionally (bridge-class; identity "
            "unverifiable without a chip reset). Refusing to SEND commands to a "
            "possibly-wrong board. Use a flash-time-verified operation, or ensure "
            "this is the only bridge device attached and verify with "
            f"'pio-flash read-mac {args.device}' first (#468)."
        )
    out(f"Sending to {args.device} on {port['com']}: {args.command!r}")
    out(f"Reading response for {args.read_time}s...")

    try:
        import serial
    except ImportError:
        refuse("pyserial not available; pip install pyserial")

    try:
        with serial.Serial(port["com"], baudrate=args.baud, timeout=0.2) as s:
            # Brief settle and drain
            time.sleep(0.2)
            try:
                s.reset_input_buffer()
            except Exception:
                pass

            # #896: one timing path, shared with send-batch. Reads until the
            # device goes idle rather than burning a fixed window -- a fast
            # command must report milliseconds, not the read timeout.
            # Streams redacted output live, exactly as this subcommand did
            # before timing was added. The redactor here works from the raw
            # chunks; _timed_send redacts the same raw bytes independently for
            # the recorded row, so nothing is redacted twice.
            live = _ReplyRedactor(secret=_is_secret_command(args.command))

            def _emit(chunk: bytes) -> None:
                text = live.feed(chunk)
                if text:
                    sys.stdout.write(text)
                    sys.stdout.flush()

            def transport(cmd: str) -> TransportReply:
                origin = time.time()          # the command starts HERE
                s.write((cmd + "\r").encode("utf-8"))
                s.flush()
                st = {}
                data = _read_until_idle(lambda: s.read(1024),
                                        idle_s=args.idle_time,
                                        max_s=args.read_time,
                                        stats=st, origin=origin,
                                        on_chunk=_emit)
                return TransportReply(data=data,
                                      first_byte_s=st.get("first_byte_s"),
                                      last_byte_s=st.get("last_byte_s"))

            row = _timed_send(args.command, transport)

            tail = live.flush()
            if tail:
                sys.stdout.write(tail)
            if row["reply"] and not row["reply"].endswith("\n"):
                print()
            sys.stdout.flush()

            status = "no reply" if not row["answered"] else (
                "answered but EMPTY" if row["empty_reply"] else "ok")
            fb = "" if row["first_byte_s"] is None else \
                 f", first byte {row['first_byte_s']:.3f}s"
            rt = ("?" if row["round_trip_s"] is None
                  else f"{row['round_trip_s']:.3f}s")
            # Lead with the round trip. elapsed_s is shown for completeness but
            # carries this tool's idle wait and must not be compared across runs.
            out(f"[{status}] round-trip {rt}{fb}, {row['reply_bytes']} bytes "
                f"(wall {row['elapsed_s']:.3f}s incl. {args.idle_time}s idle)")
            if "error" in row:
                out(f"  error: {row['error']}")
            if args.json_out:
                Path(args.json_out).write_text(json.dumps(row, indent=2), encoding="utf-8")
                out(f"wrote {args.json_out}")
    except Exception as e:
        refuse(f"serial send failed on {port['com']}: {e}")

    log_history({
        "ts_unix": int(time.time()),
        "mode": "send",
        "device": args.device,
        "port": port["com"],
        "deviceid_full": port["deviceid_full"],
        "vid_pid": port["vid_pid"],
        "instance_hash": port["instance_hash"],
        "command": args.command,
        "exit_code": 0,
    })
    return 0


def cmd_send_batch(args, registry):
    """Tier B: one open port, N read-only commands, one approval."""
    port, _ = resolve_device(args.device, registry)
    if port.get("bridge_provisional"):
        refuse(
            f"'{args.device}' resolved only provisionally (bridge-class; identity "
            "unverifiable without a chip reset). Refusing to send to a possibly-"
            "wrong board (#468)."
        )

    try:
        # Size-checked BEFORE the read: read_text() on a wrong path (a firmware
        # image, a core dump) would exhaust memory before a single command runs.
        cf = Path(args.commands_file)
        # is_file() first: a FIFO or character device reports st_size == 0, so
        # the size cap below would pass it and read_text() would then read
        # unbounded. A command list is always a regular file.
        if not cf.is_file():
            refuse(f"--commands-file is not a regular file: {args.commands_file}")
        size = cf.stat().st_size
        if size > MAX_BATCH_COMMANDS * 256:
            refuse(f"--commands-file is {size} bytes; a command list for a "
                   f"~79-command surface is not this large. Wrong file?")
        commands = [
            l.strip() for l in cf.read_text(encoding="utf-8").splitlines()
            if l.strip() and not l.strip().startswith("#")
        ]
    except OSError as e:
        refuse(f"cannot read --commands-file: {e}")
    if not commands:
        refuse(f"no commands in {args.commands_file}")
    if len(commands) > MAX_BATCH_COMMANDS:
        refuse(f"{len(commands)} commands exceeds the {MAX_BATCH_COMMANDS} cap")

    try:
        import serial
    except ImportError:
        refuse("pyserial not available; pip install pyserial")

    out(f"Batch to {args.device} on {port['com']}: {len(commands)} command(s), "
        f"{args.read_time}s each")

    try:
        # timeout well under idle_time so an idle gap is noticed promptly, and
        # small because it bounds the first_byte_s error (see
        # FIRST_BYTE_GRANULARITY_NOTE) -- at 0.05 that error could exceed
        # the latency being measured
        with serial.Serial(port["com"], baudrate=args.baud, timeout=0.01) as sp:
            # Not a fixed sleep: an ESP32 reboots when this port opens, and a
            # repeater's boot is seconds, not milliseconds. Wait for quiet.
            banner = _await_device_ready(lambda: sp.read(1024))
            if banner:
                out(f"device chattered {len(banner)} byte(s) on open "
                    f"(reset on port open); waited for quiet before command 1")
            try:
                sp.reset_input_buffer()
            except Exception:
                pass

            def send_one(cmd: str) -> TransportReply:
                try:
                    sp.reset_input_buffer()
                except Exception:
                    pass
                origin = time.time()          # the command starts HERE
                sp.write((cmd + "\r").encode("utf-8"))
                sp.flush()
                st = {}
                data = _read_until_idle(lambda: sp.read(1024),
                                        idle_s=args.idle_time,
                                        max_s=args.read_time,
                                        stats=st, origin=origin)
                return TransportReply(data=data,
                                      first_byte_s=st.get("first_byte_s"),
                                      last_byte_s=st.get("last_byte_s"))

            rows = _run_batch(commands, send_one, read_time=args.read_time)
    except BatchRefused as e:
        refuse(str(e))
    except Exception as e:
        refuse(f"serial batch failed on {port['com']}: {e}")

    answered = sum(1 for r in rows if r["answered"])
    empty = sum(1 for r in rows if r.get("empty_reply"))
    skipped = sum(1 for r in rows if r.get("skipped"))
    for r in rows:
        status = "ok " if r["answered"] else "MISS"
        first = (r["reply"].strip().splitlines() or [""])[0]
        t = "" if r.get("round_trip_s") is None else f" {r['round_trip_s']:.2f}s"
        fb = "" if r.get("first_byte_s") is None else f" (first byte {r['first_byte_s']:.2f}s)"
        out(f"  [{status}]{t}{fb} {r['command']}: {first}")
    timed = [r["round_trip_s"] for r in rows if r.get("round_trip_s") is not None]
    if timed:
        slowest = max(rows, key=lambda r: r.get("round_trip_s") or -1)
        out(f"slowest: {slowest['command']} at {slowest['round_trip_s']:.2f}s; "
            f"median {sorted(timed)[len(timed)//2]:.2f}s")
    out(f"{answered}/{len(rows)} answered"
        + (f", {empty} answered-but-EMPTY" if empty else "")
        + (f", {skipped} skipped after transport failure" if skipped else ""))

    if args.json_out:
        Path(args.json_out).write_text(json.dumps(rows, indent=2), encoding="utf-8")
        out(f"wrote {args.json_out}")


def cmd_monitor(args, registry):
    """Tier B: open serial monitor.

    On ESP32-S3 native-USB boards (e.g. XIAO_S3 / RAK_4631 nRF native USB),
    opening the port does not reset the chip.

    On CP2102-bridged ESP32 boards (notably Heltec V3), DTR/RTS are physically
    wired to BOOT/RESET. Default PlatformIO monitor behavior toggles DTR/RTS
    on port open, which resets the chip and -- under tight heap budgets --
    can throw it into a crash-cycle. To prevent that, the affected envs in
    meshcore-firmware (see variants/heltec_v3/platformio.ini
    [env:heltec_v3_companion_observer_wifi]) set:

        monitor_rts = 0
        monitor_dtr = 0

    PlatformIO only picks up those env-scoped settings when monitor is
    invoked with `-e <env>`. Pass --env here to forward that through.
    Without --env on a CP2102 board, monitor open WILL reset the chip;
    a stderr warning is emitted so the operator sees this before the device
    cycles.

    Tracking: Strycher/LoRa#302 (this fix). Prior art comment lives in the
    observer env's platformio.ini.
    """
    port, _ = resolve_device(args.device, registry,
                             known_port=getattr(args, "known_port", None))
    if port.get("bridge_provisional"):
        # #503: a provisional match consumed by a command that never MAC-verifies
        # is a class-decided identification -- owner approval required. An explicit
        # --known-port (operator_asserted) IS that owner authorization, in a more
        # specific form, so it satisfies the gate without --approve-class-match.
        if port.get("operator_asserted"):
            err(
                f"UNVERIFIED: '{args.device}' matched by operator-asserted --known-port "
                f"{port['com']} (bridge-class; monitor cannot MAC-verify without "
                "resetting the chip). Human named the port; if the wrong board were on "
                f"{port['com']} the operator asserted it anyway -- treat output with the "
                "usual bridge caution (#468/#503)."
            )
        elif not CLASS_MATCH_APPROVED:
            refuse(
                f"'{args.device}' resolved only provisionally (bridge class). monitor "
                "cannot MAC-verify (it must not reset the chip), so this would be a "
                "VID:PID-decided match. Re-run with --approve-class-match after "
                "explicit owner approval in chat, or name the port with --known-port "
                "(#503)."
            )
        else:
            err(
                f"UNVERIFIED: '{args.device}' matched provisionally (bridge-class -- "
                "identity not MAC-verified; monitor cannot verify without resetting "
                "the chip). Owner-approved class match in effect (#503). If another "
                "bridge board could be attached, treat this console output with "
                "suspicion (#468)."
            )
    env_suffix = f" (env={args.env})" if args.env else ""
    out(f"Opening monitor on {port['com']} for {args.device} at {args.baud} baud" + env_suffix)
    if not args.env:
        # Loud warning to stderr per Strycher/LoRa#302 acceptance criteria.
        # CP2102-bridged V3 boards reset on port open without env-set
        # monitor_rts=0/monitor_dtr=0. nRF native-USB boards are unaffected;
        # the warning is intentionally always-on rather than VID:PID-gated
        # so operators get one consistent message regardless of target.
        sys.stderr.write(
            "WARNING: monitor invoked without --env. PlatformIO will use\n"
            "  default DTR/RTS handling. On CP2102-bridged ESP32 boards\n"
            "  (Heltec V3), this resets the chip on port open and can\n"
            "  crash-cycle the device under tight heap budgets. To inherit\n"
            "  env-scoped monitor_rts/monitor_dtr settings, pass\n"
            "    --env <env>\n"
            "  (e.g. --env heltec_v3_companion_observer_wifi). See #302.\n"
        )
        sys.stderr.flush()
    cmd = [
        "pio", "device", "monitor",
        "--port", port["com"],
        "--baud", str(args.baud),
    ]
    if args.env:
        cmd.extend(["-e", args.env])
    rc = subprocess.call(cmd, cwd=str(FIRMWARE_DIR))
    log_history({
        "ts_unix": int(time.time()),
        "mode": "monitor",
        "device": args.device,
        "port": port["com"],
        "deviceid_full": port["deviceid_full"],
        "vid_pid": port["vid_pid"],
        "instance_hash": port["instance_hash"],
        "baud": args.baud,
        "env": args.env,
        "exit_code": rc,
    })
    return rc


def cmd_info(args, registry):
    """Tier B: meshtastic --info. Reads device state, does not reset."""
    port, _ = resolve_device(args.device, registry,
                             known_port=getattr(args, "known_port", None))
    if port.get("bridge_provisional"):
        # #503: --known-port (operator_asserted) is the owner authorization the gate
        # forces, in a more specific form than --approve-class-match -- honor it.
        if port.get("operator_asserted"):
            err(
                f"UNVERIFIED: '{args.device}' matched by operator-asserted --known-port "
                f"{port['com']} (bridge-class, not MAC-verified). Read-only query; "
                "verify output plausibility (#468/#503)."
            )
        elif not CLASS_MATCH_APPROVED:
            refuse(
                f"'{args.device}' resolved only provisionally (bridge class) and info "
                "does not MAC-verify -- a VID:PID-decided match. Re-run with "
                "--approve-class-match after explicit owner approval in chat, or name "
                "the port with --known-port (#503)."
            )
        else:
            err(
                f"UNVERIFIED: '{args.device}' matched provisionally (bridge-class, "
                "not MAC-verified). Owner-approved class match in effect (#503). "
                "Read-only query; verify output plausibility (#468)."
            )
    out(f"Running meshtastic --info on {port['com']} for {args.device}")
    cmd = ["meshtastic", "--port", port["com"], "--info"]
    rc = subprocess.call(cmd)
    log_history({
        "ts_unix": int(time.time()),
        "mode": "info",
        "device": args.device,
        "port": port["com"],
        "exit_code": rc,
    })
    return rc


def cmd_read_mac(args, registry):
    """Tier A: esptool read_mac. Resets the chip on every invocation."""
    port, entry = resolve_device(args.device, registry)
    if port.get("bridge_provisional"):
        # #468: for a bridge board the read IS the verification -- one reset,
        # compare against the recorded mac:, report, done.
        live = _read_mac_on_port(port["com"])
        recorded = norm_serial(entry.get("mac"))
        verdict = "MATCHES registry" if live == recorded else "MISMATCH vs registry"
        out(f"MAC read from device: {live} ({verdict}: {entry.get('mac')})")
        log_history({
            "ts_unix": int(time.time()),
            "mode": "read-mac",
            "device": args.device,
            "port": port["com"],
            "bridge_provisional": True,
            "mac_live": live,
            "mac_recorded": entry.get("mac"),
            "exit_code": 0 if live == recorded else 1,
        })
        return 0 if live == recorded else 1
    out(f"Running esptool read_mac on {port['com']} for {args.device}")
    out(f"(this WILL reset the chip into ROM bootloader and back)")
    cmd = [
        "python", "-m", "esptool",
        "--port", port["com"],
        "read_mac",
    ]
    env = os.environ.copy()
    env["PIO_FLASH_AUTHORIZED"] = "1"
    rc = subprocess.call(cmd, env=env)
    log_history({
        "ts_unix": int(time.time()),
        "mode": "read-mac",
        "device": args.device,
        "port": port["com"],
        "deviceid_full": port["deviceid_full"],
        "vid_pid": port["vid_pid"],
        "instance_hash": port["instance_hash"],
        "exit_code": rc,
    })
    return rc


def cmd_backup(args, registry):
    """
    Tier A: read full flash to a local file. esptool read_flash uses the
    same DTR/RTS reset sequence as write_flash, so this resets the chip
    on every invocation. Same identity discipline as other Tier A ops,
    but single-stage (no token chaining): the user is the one who said
    'back up first.'

    Default output: <state dir>/flash-backups/<device>-<YYYYmmdd-HHMMSS>.bin
    Default size:   0x1000000 (16 MB, full ESP32-S3 flash)
    """
    port, entry = resolve_device(args.device, registry)
    _verify_bridge_mac(port, entry, args.device)  # #468: chip resets anyway

    backups_dir = BACKUPS_DIR  # #1012: canonical, not checkout-local
    backups_dir.mkdir(exist_ok=True)

    timestamp = time.strftime("%Y%m%d-%H%M%S")
    safe_name = re.sub(r"[^A-Za-z0-9_.-]", "_", args.device)
    if args.output:
        output = Path(args.output)
    else:
        output = backups_dir / f"{safe_name}-{timestamp}.bin"

    flash_size = args.size
    baud = args.baud
    # Throughput estimate: ~10% of baud rate in bytes/sec after protocol overhead.
    est_sec = max(1, flash_size // (baud // 10))

    out("============================================================")
    out(f"BACKUP (Tier A): read {flash_size} bytes from {args.device}")
    out("============================================================")
    out(f"Target device : {args.device}")
    out(f"Registered MAC: {entry.get('mac')}")
    out(f"Resolved port : {port['com']}")
    out(f"Port DeviceID : {port['deviceid_full']}")
    out(f"Read offset   : 0x{args.offset:x} ({args.offset} bytes from start of flash)")
    out(f"Read size     : 0x{flash_size:x} ({flash_size} bytes)")
    out(f"Output        : {output}")
    out(f"Estimated time: ~{est_sec}s at {baud} baud")
    out("------------------------------------------------------------")
    out("Note: esptool read_flash resets the chip on entry and exit.")
    out("After backup completes, the chip will reboot into normal mode.")
    out("------------------------------------------------------------")

    env_dict = os.environ.copy()
    env_dict["PIO_FLASH_AUTHORIZED"] = "1"
    cmd = [
        "python", "-m", "esptool",
        "--port", port["com"],
        "--baud", str(baud),
    ]
    if getattr(args, "no_stub", False):
        # ROM loader reads block-by-block (request->receive->request) instead of
        # streaming continuously, so it can't overflow the ESP32-S3 USB-Serial/JTAG
        # FIFO -- robust against 'serial stream stopped' on long reads. Slower.
        cmd.append("--no-stub")
    cmd += ["read_flash", str(args.offset), str(flash_size), str(output)]
    rc = subprocess.call(cmd, env=env_dict)

    if rc == 0 and output.exists():
        actual_size = output.stat().st_size
        sha = sha256_of(output)
        out("")
        out("Backup complete.")
        out(f"  File : {output}")
        out(f"  Size : {actual_size} bytes")
        out(f"  SHA256: {sha}")
        log_history({
            "ts_unix": int(time.time()),
            "mode": "backup",
            "device": args.device,
            "port": port["com"],
            "deviceid_full": port["deviceid_full"],
            "vid_pid": port["vid_pid"],
            "instance_hash": port["instance_hash"],
            "read_offset": args.offset,
            "read_size": flash_size,
            "output_path": str(output),
            "output_size": actual_size,
            "output_sha256": sha,
            "exit_code": 0,
        })
    else:
        err(f"esptool read_flash failed (rc={rc}). Backup may be incomplete.")
        log_history({
            "ts_unix": int(time.time()),
            "mode": "backup",
            "device": args.device,
            "port": port["com"],
            "deviceid_full": port["deviceid_full"],
            "read_offset": args.offset,
            "read_size": flash_size,
            "exit_code": rc,
        })

    return rc


def cmd_erase_region(args, registry):
    """
    Tier A: erase a specific flash region. Same identity discipline as
    backup / read-mac / etc. -- the wrapper-blessed alternative to raw
    esptool erase_region (which the block-raw-flash hook would refuse).

    Use case: recover from corrupted NVS state (e.g., a bad bond entry
    that crashes BLE init on every subsequent boot) by erasing just the
    NVS partition without disturbing app / bootloader / partition table.

    Common ESP32-S3 8MB layout regions (default partition table):
      --offset 0x9000  --size 0x6000    NVS partition (24 KB)
      --offset 0xf000  --size 0x2000    otadata partition (8 KB)
      --offset 0x10000 --size 0x1f0000  app0 partition (~2 MB)
      --offset 0x200000 --size 0x1f0000 app1 partition (~2 MB)

    For broader-blast options use the existing `factory-reset` command
    (which is currently V4-only and only erases SPIFFS -- see follow-up).

    esptool erase_region uses the same DTR/RTS reset sequence as
    write_flash, so this resets the chip on entry AND exit. The chip
    will reboot after the operation completes.
    """
    port, entry = resolve_device(args.device, registry)
    _verify_bridge_mac(port, entry, args.device)  # #468: chip resets anyway

    if args.offset < 0 or args.size <= 0:
        refuse(f"invalid offset/size: offset={args.offset}, size={args.size}")

    out("============================================================")
    out(f"ERASE REGION (Tier A): {args.size} bytes from {args.device}")
    out("============================================================")
    out(f"Target device : {args.device}")
    out(f"Registered MAC: {entry.get('mac')}")
    out(f"Resolved port : {port['com']}")
    out(f"Port DeviceID : {port['deviceid_full']}")
    out(f"Erase offset  : 0x{args.offset:x} ({args.offset} bytes from start of flash)")
    out(f"Erase size    : 0x{args.size:x} ({args.size} bytes)")
    out("------------------------------------------------------------")
    out("WARNING: this is DESTRUCTIVE for any data in the named region.")
    out("After erase completes, the chip will reboot. Any in-region")
    out("state (NVS keys, OTA select, app code, etc.) will be GONE.")
    out("------------------------------------------------------------")

    chip = esptool_chip(entry)
    if chip is None:
        refuse(f"{args.device}: the registry records no ESP32 `mcu` (got {entry.get('mcu')!r}). "
               "Record it (e.g. mcu: esp32c6) before erasing; the chip is never guessed (#2470).")
    env_dict = os.environ.copy()
    env_dict["PIO_FLASH_AUTHORIZED"] = "1"
    cmd = [
        "python", "-m", "esptool",
        "--chip", chip,
        "--port", port["com"],
        "erase-region", str(args.offset), str(args.size),
    ]
    rc = subprocess.call(cmd, env=env_dict)

    log_history({
        "ts_unix": int(time.time()),
        "mode": "erase_region",
        "device": args.device,
        "port": port["com"],
        "deviceid_full": port["deviceid_full"],
        "vid_pid": port["vid_pid"],
        "instance_hash": port["instance_hash"],
        "erase_offset": args.offset,
        "erase_size": args.size,
        "exit_code": rc,
    })

    if rc == 0:
        out("")
        out("Erase complete. Chip should be rebooting now.")
    else:
        err(f"esptool erase_region failed (rc={rc}).")

    return rc


# --- MAC parsing (#290) ------------------------------------------------------
# On IEEE 802.15.4 chips (ESP32-C6 / ESP32-H2) `esptool read_mac` prints an
# 8-byte EUI-64 as the FIRST "MAC:" line (e.g. 02:71:bc:ff:fe:12:34:56); its
# first 6 bytes carry the ff:fe EUI-64 fill and are NOT the device base MAC.
# The real 6-byte address is on the "BASE MAC:" line. S3/C3 print only a plain
# 6-byte "MAC:" line (some builds also add "BASE MAC:"). Prefer BASE MAC; fall
# back to a strict 6-byte MAC whose negative lookahead refuses to capture the
# head of an 8-byte EUI-64.
_MAC6 = r"([0-9a-fA-F]{2}(?::[0-9a-fA-F]{2}){5})"
# Anchored to line start (re.MULTILINE) so noisy log text like
# "Note: check BASE MAC: .. on sticker" can never be mistaken for the field.
_BASE_MAC_RE = re.compile(r"^BASE\s+MAC:\s*" + _MAC6, re.IGNORECASE | re.MULTILINE)
_PLAIN_MAC_RE = re.compile(
    r"^MAC:\s*" + _MAC6 + r"(?![0-9a-fA-F:])", re.IGNORECASE | re.MULTILINE
)


def parse_base_mac(stdout):
    """Extract the device base MAC (lowercased) from `esptool read_mac` output.

    Returns the 6-byte MAC as "aa:bb:cc:dd:ee:ff", or None if none is found.
    See #290 for the C6/H2 EUI-64 mis-parse this replaces.
    """
    m = _BASE_MAC_RE.search(stdout) or _PLAIN_MAC_RE.search(stdout)
    return m.group(1).lower() if m else None


def cmd_bootstrap(args, registry):
    """
    Register a new device. User-initiated only. Performs ONE authorized
    esptool read_mac, cross-checks for MAC collisions, then appends to
    hardware-devices.yaml.
    """
    name = args.name
    com = args.port

    if name in (registry.get("devices") or {}):
        refuse(
            f"'{name}' is already registered under devices:. Use a different name "
            "or remove the existing entry first."
        )
    if name in (registry.get("foreign_devices") or {}):
        refuse(
            f"'{name}' is already registered under foreign_devices:. Use a different name."
        )

    # Find the port in the enumeration so we have its VID:PID + DeviceID.
    ports = enumerate_ports()
    target = next((p for p in ports if p["com"] == com), None)
    if target is None:
        present = ", ".join(p["com"] for p in ports) or "(none)"
        refuse(f"port {com} not present. Currently enumerated: {present}")

    out("============================================================")
    out(f"BOOTSTRAP: registering new device '{name}' on {com}")
    out("============================================================")
    out(f"Port VID:PID  : {target['vid_pid']}")
    out(f"Port DeviceID : {target['deviceid_full']}")
    out(f"usb_serial    : {target.get('usb_serial') or '(UNAVAILABLE)'}   <- identity (#354)")
    out(f"Hash          : {target['instance_hash']}   (port-path, legacy)")
    out(f"Description   : {target['description']}")
    out("")
    # #501: platform-aware identity capture. esptool only speaks to Espressif
    # silicon — running it against an nRF52 (239A Adafruit, 2886 Seeed) can
    # never succeed, which made those boards unregistrable. For non-Espressif
    # ports the usb_serial (chip DEVICEID) already in hand IS the identity the
    # #323 matcher prefers; MAC stays null per the long-standing HARDWARE.md
    # convention (capture from the boot log if ever needed). Espressif-native
    # (303A) and bridge-class ports (10C4/1A86 — the MAC is the identity, #468)
    # keep the esptool read.
    vendor = target["vid_pid"].split(":")[0].upper()
    espressif_read = vendor == ESP32S3_VENDOR or bridge_chip(target["vid_pid"]) is not None
    mac = None
    if espressif_read:
        out("Reading MAC via esptool (this is the ONE authorized device touch)...")
        out("")

        env = os.environ.copy()
        env["PIO_FLASH_AUTHORIZED"] = "1"
        try:
            result = subprocess.run(
                ["python", "-m", "esptool", "--port", com, "read_mac"],
                capture_output=True, text=True, env=env, timeout=30,
            )
        except subprocess.TimeoutExpired:
            refuse(f"esptool read_mac timed out on {com}")
        if result.returncode != 0:
            refuse(
                f"esptool read_mac failed (rc={result.returncode}). "
                f"stderr: {result.stderr.strip()}"
            )

        # Parse MAC from esptool output. Prefer the BASE MAC line so 802.15.4 chips
        # (C6/H2) don't record the EUI-64 head instead of the base MAC (#290).
        mac = parse_base_mac(result.stdout)
        if mac is None:
            out(result.stdout)
            refuse("could not parse MAC from esptool output (see stdout above)")
        out(f"MAC read from device: {mac}")
    else:
        if not (target.get("usb_serial") or "").strip():
            refuse(
                f"non-Espressif device ({target['vid_pid']}) exposes no usb_serial — "
                "no identity available to register. Refusing rather than minting a "
                "port-path-only entry (#323/#501)."
            )
        out(f"Non-Espressif device ({target['vid_pid']}): skipping esptool MAC read "
            "(#501). usb_serial is the identity; no device touch performed.")

    # Cross-check: does this identity already belong to a different registered
    # name? MAC for Espressif/bridge paths; usb_serial for the #501 nRF52 path.
    serial_norm = norm_serial(target.get("usb_serial"))
    for kind_key in ("devices", "foreign_devices"):
        for existing_name, existing_entry in (registry.get(kind_key) or {}).items():
            if mac and (existing_entry.get("mac") or "").lower() == mac:
                refuse(
                    f"MAC {mac} is already registered as '{existing_name}' "
                    f"under {kind_key}:. Refusing to register the same MAC under "
                    f"a second name '{name}'. If this is a re-bootstrap, edit "
                    f"the YAML by hand or use a different name."
                )
            if serial_norm and serial_norm in entry_usb_serials(existing_entry):
                refuse(
                    f"usb_serial {target.get('usb_serial')} is already registered "
                    f"as '{existing_name}' under {kind_key}:. Refusing to register "
                    f"the same board under a second name '{name}' (#501)."
                )

    # Build new entry. v1: assumes ESP32-S3 dual-mode; user can edit later.
    #
    # #354: record usb_serial as the PRIMARY identity. It is device-unique and
    # port-independent, so the entry survives being moved between USB ports/hubs.
    # Writing only the port-path hash (as bootstrap did before #354) minted a
    # Tier 2 "legacy" entry on every registration -- exactly the class #323 set
    # out to eliminate -- so a freshly bootstrapped board still followed the
    # socket rather than the board. The value is already in hand from
    # enumerate_ports(); there is no reason to make the operator retype it.
    usb_serial = (target.get("usb_serial") or "").strip()
    new_entry = {
        "mac": mac,
        "role": f"new device registered via bootstrap on {time.strftime('%Y-%m-%d')}",
        # #503: vid_pid is OBSERVATIONAL metadata (device class), never a gate.
        "vid_pid": [target["vid_pid"]],
        # #503: the port-path hash follows the USB socket, not the board. It is
        # written ONLY when the device exposes no serial (bridge class) -- a
        # serial-bearing entry must never carry a socket discriminator it will
        # never need (matcher is serial-first, and a stale hash invites
        # class-decided confusion later).
        "discriminators": {
            "windows": (
                {} if usb_serial
                else {"runtime_deviceid_instance": target["instance_hash"]}
            ),
        },
        "notes": (
            f"Bootstrapped via pio-flash bootstrap on "
            f"{time.strftime('%Y-%m-%d %H:%M:%S %Z')}. "
            f"Port at bootstrap time: {com}. "
            f"Description: {target['description']}. "
            "Other discriminators (bootloader mode) TBD on next observation."
        ),
    }

    # #354: usb_serial is the identity column -- write it when the device exposes
    # one. Placed top-level; entry_usb_serials() accepts it there or under
    # discriminators.windows.
    if usb_serial:
        new_entry["usb_serial"] = usb_serial
        out(f"Recorded usb_serial: {usb_serial} (port-independent identity)")
    elif bridge_chip(target["vid_pid"]):
        # #468: bridge boards can NEVER expose a usable serial (CH340 has none;
        # CP2102 ships the shared factory default). Telling the operator to
        # "record usb_serial" is an impossible instruction. Identity for this
        # class is the SoC MAC just read above, verified actively at Tier-A time.
        out("")
        out(f"!! NOTE: {bridge_chip(target['vid_pid'])} USB-UART bridge -- this "
            "device class has no usable usb_serial.")
        out(f"!!   Identity is the SoC MAC recorded on this entry ({mac}); Tier-A")
        out("!!   operations verify it live before touching flash (#468).")
        out("!!   Passive resolution is provisional: keep only ONE bridge-class")
        out("!!   board attached when addressing this device by name.")
        out("")
    else:
        # No silent legacy write. An entry with only a port-path hash follows the
        # USB socket, not the board -- it will mis-resolve after any port swap.
        out("")
        out("!! WARNING: this device exposed NO usb_serial.")
        out("!!   The entry records only the port-path hash, which identifies the")
        out("!!   USB SOCKET and NOT the board. It will mis-resolve if the device")
        out("!!   is moved to a different port (#323/#354).")
        out("!!   Re-run 'pio-flash list' once the serial enumerates and record it")
        out("!!   on this entry as 'usb_serial: <VALUE>' before trusting it.")
        out("")

    registry["devices"][name] = new_entry

    # Atomic write: dump to temp file, then rename.
    tmp = REGISTRY_PATH.with_suffix(".yaml.tmp")
    with tmp.open("w", encoding="utf-8") as f:
        # Preserve the header comment by reading + rewriting. Simpler: just
        # dump the data structure and re-add a short header. The full header
        # lives in the original file; bootstrap-modified files lose the long
        # documentation header. Document the trade-off here.
        f.write(
            "# hardware-devices.yaml (regenerated via pio-flash bootstrap)\n"
            "# Original schema documentation: see git history or "
            "proposal-flash-discipline.md section 3.\n"
            "# Tracks: Strycher/LoRa#46 (A1) and Strycher/LoRa#47 (A2 bootstrap path)\n\n"
        )
        yaml.safe_dump(registry, f, sort_keys=False, allow_unicode=True)
    tmp.replace(REGISTRY_PATH)

    log_history({
        "ts_unix": int(time.time()),
        "mode": "bootstrap",
        "device": name,
        "port": com,
        "deviceid_full": target["deviceid_full"],
        "vid_pid": target["vid_pid"],
        "instance_hash": target["instance_hash"],
        "mac": mac,
        "exit_code": 0,
    })

    out("")
    ser = (target.get("usb_serial") or "").strip()
    if mac and ser:
        ident_desc = f"usb_serial {ser} (primary identity) + MAC {mac}"
    elif mac:
        ident_desc = f"MAC {mac}"
    else:
        ident_desc = f"usb_serial {ser} (primary identity)"
    out(f"Registered '{name}' with {ident_desc} in {REGISTRY_PATH}")
    out("Review the file and add bootloader discriminator on next bootloader-mode "
        "observation.")
    return 0


def cmd_factory_reset(args, registry):
    """Tier A: erase data partition + reflash app in one bootloader session.

    Use case: device's runtime prefs file (in LittleFS) overrides build-time
    LORA_FREQ / other defaults. To get the build-flag defaults to take effect,
    the data partition must be erased so loadPrefs() finds no file and falls
    back to defaults.

    Requires the chip to be in ROM bootloader BEFORE this command runs
    (manual BOOT-hold + RST-tap + BOOT-release). esptool's first call uses
    --after no_reset so the chip stays in bootloader; the second call (pio
    upload) re-uses that bootloader connection.

    Hardcoded for Heltec V4 ESP32-S3 16MB layout: SPIFFS at 0xc90000, size 0x370000.
    """
    port, entry = resolve_device(args.device, registry)
    # #2470: the erase range below is the 16 MB ESP32-S3 layout's. On any other
    # chip it would erase the wrong place, or run past the end of a 4 MB flash.
    if esptool_chip(entry) != "esp32s3":
        refuse(f"{args.device}: factory-reset's erase range is the 16 MB ESP32-S3 layout's, and this "
               f"device's mcu is {entry.get('mcu')!r}. Use erase-region with that board's offsets (#2470).")
    _verify_bridge_mac(port, entry, args.device)  # #468: chip resets anyway
    firmware_bin = FIRMWARE_DIR / ".pio" / "build" / args.env / "firmware.bin"
    if not firmware_bin.exists():
        refuse(f"firmware {firmware_bin} missing. Build first: pio run -e {args.env}")

    out("============================================================")
    out("FACTORY RESET FLASH (Tier A, single session)")
    out("============================================================")
    out(f"Target device : {args.device}")
    out(f"Resolved port : {port['com']}")
    out(f"Firmware bin  : {firmware_bin}")
    out(f"Pio env       : {args.env}")
    out(f"Will erase    : 0xc90000 + 0x370000 (data partition, 3.4 MB)")
    out("PREREQUISITE  : chip in ROM bootloader (BOOT+RST manually pressed)")
    out("Sequence: esptool erase_region --after no_reset, then pio upload.")
    out("------------------------------------------------------------")

    # Step 1: erase data partition, keep chip in bootloader for step 2
    erase_cmd = [
        "python", "-m", "esptool",
        "--chip", esptool_chip(entry),
        "--port", port["com"],
        "--after", "no_reset",
        "erase_region", "0xc90000", "0x370000",
    ]
    out(f"[1/2] {' '.join(erase_cmd)}")
    rc1 = subprocess.call(erase_cmd)
    if rc1 != 0:
        refuse(f"erase_region failed with exit {rc1}. Chip may not be in ROM bootloader.")
    out("[1/2] erase OK")

    # Step 2: upload app via pio (re-uses bootloader connection)
    upload_cmd = [
        "pio", "run",
        "-e", args.env,
        "-t", "upload",
        "--upload-port", port["com"],
    ]
    out(f"[2/2] {' '.join(upload_cmd)}")
    env_d = os.environ.copy()
    env_d["PIO_FLASH_AUTHORIZED"] = "1"
    rc2 = subprocess.call(upload_cmd, cwd=str(FIRMWARE_DIR), env=env_d)

    log_history({
        "ts_unix": int(time.time()),
        "mode": "factory_reset",
        "device": args.device,
        "port": port["com"],
        "deviceid_full": port["deviceid_full"],
        "vid_pid": port["vid_pid"],
        "instance_hash": port["instance_hash"],
        "pio_env": args.env,
        "erased_offset": "0xc90000",
        "erased_size": "0x370000",
        "erase_exit_code": rc1,
        "upload_exit_code": rc2,
        "exit_code": rc2,
    })

    out(f"factory_reset complete: erase rc={rc1}, upload rc={rc2}")
    if rc2 != 0:
        out("WARNING: upload failed. Chip may now have erased data partition but old app.")
    return rc2


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------
def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        prog="pio-flash",
        description="LoRa flash-discipline wrapper (Epic A #44 / A2 #47).",
    )
    p.add_argument(
        "--firmware-dir",
        default=None,
        help="override the firmware tree (platformio.ini location) for this "
             "invocation; must precede the subcommand. Precedence: "
             "--firmware-dir > PIO_FLASH_FIRMWARE_DIR env > default "
             "(Offband repo root). See #27.",
    )
    p.add_argument(
        "--approve-class-match",
        action="store_true",
        help="HUMAN-APPROVAL flag (#503): permit VID:PID/port-path to DECIDE a "
             "match for this one invocation (legacy serial-less entries; Tier-B "
             "use of a provisional bridge match). VID:PID is a device class, "
             "not an identity -- the owner must approve each use in chat. "
             "Must precede the subcommand.",
    )
    sub = p.add_subparsers(dest="cmd", required=True)

    sub.add_parser("list", help="enumerate present ports vs registry (Tier 0)")

    s = sub.add_parser("preview", help="stage a Tier A flash (writes token, no flash)")
    s.add_argument("device", help="registered device name (e.g. ST-P)")
    g = s.add_mutually_exclusive_group(required=True)
    g.add_argument("--env", help="pio env to build + upload (e.g. heltec_v4_companion_radio_ble)")
    g.add_argument("--artifact", help="path to a downloaded CI firmware artifact to flash "
                   "through the identity gate. ESP32: app '.bin' (default, NVS-preserving) "
                   "or '-merged.bin' with --erase (factory wipe). nRF52: '.zip' DFU package. "
                   "Mutually exclusive with --env.")
    s.add_argument("--erase", action="store_true",
                   help="ESP32 artifact-flash only: write the full -merged.bin at 0x0 "
                        "including NVS (factory wipe). Without it, an app .bin is written "
                        "to app0 and otadata is reset, preserving NVS.")
    s.add_argument("--known-port", default=None, metavar="COMx",
                   help="operator asserts WHICH present port is this BRIDGE-CLASS device "
                        "(CP2102/CH340) when passive ID cannot disambiguate it (shared/"
                        "default serial, registry class-overlap). Bypasses only the "
                        "passive-guess refusals; the named port must be present + of the "
                        "device's bridge class, and confirm STILL MAC-verifies before any "
                        "write. Human authority names the port; the SoC MAC decides (#468).")

    s = sub.add_parser("confirm", help="execute the staged Tier A flash")
    s.add_argument("device", help="must match the device in the token")
    s.add_argument("--token", required=True, help="path to token file from preview")
    s.add_argument("--known-port", default=None, metavar="COMx",
                   help="same operator port-assertion as preview --known-port; must match "
                        "the port recorded in the token. confirm always MAC-verifies a "
                        "provisional bridge match before flashing (#468).")
    s.add_argument("--in-bootloader", action="store_true",
                   help="device's ROM bootloader keeps the same USB identity "
                        "(e.g. Heltec V4 TFT bootloader stays PID 1001 on the same "
                        "port). Skip the reset-and-rediscover dance; flash directly "
                        "on the resolved (identity-verified) port -- esptool handles "
                        "the reset. Mirrors cmd_factory_reset.")

    s = sub.add_parser("monitor", help="open serial monitor (Tier B; no reset on properly-configured envs -- see --env)")
    s.add_argument("device")
    s.add_argument("--baud", type=int, default=115200)
    s.add_argument("--known-port", default=None, metavar="COMx",
                   help="operator asserts WHICH present port is this BRIDGE-CLASS device "
                        "when passive ID cannot disambiguate it (same as preview/confirm "
                        "--known-port). Read-only monitor: no MAC gate, so the named port "
                        "must still be present and of the device's bridge class (#468).")
    s.add_argument("--env", default=None,
                   help="pio env (e.g. heltec_v3_companion_observer_wifi). "
                        "REQUIRED on V3 CP2102 SKUs to pick up env-set "
                        "monitor_rts=0/monitor_dtr=0; without this, port "
                        "open toggles DTR/RTS and resets the chip. See "
                        "Strycher/LoRa#302.")

    s = sub.add_parser("send", help="send a CLI command to device, read response (Tier B)")
    s.add_argument("device")
    s.add_argument("command", help="text command to send (CR is auto-appended)")
    s.add_argument("--baud", type=int, default=115200)
    s.add_argument("--read-time", type=float, default=5.0,
                   help="hard cap on the read (default 5)")
    s.add_argument("--idle-time", type=float, default=SEND_IDLE_DEFAULT,
                   help=f"return once the device has been quiet this long "
                        f"(default {SEND_IDLE_DEFAULT}; raise it for a command "
                        f"that prints in stages)")
    s.add_argument("--json-out", help="write the timed result here")

    s = sub.add_parser("send-batch",
                       help="send N read-only `get` commands over one open port (Tier B)")
    s.add_argument("device")
    s.add_argument("--commands-file", required=True,
                   help="one command per line; blank lines and # comments ignored")
    s.add_argument("--baud", type=int, default=115200)
    s.add_argument("--read-time", type=float, default=3.0,
                   help="hard cap on the read for each command (default 3)")
    s.add_argument("--idle-time", type=float, default=BATCH_IDLE_DEFAULT,
                   help=f"return once the device has been quiet this long "
                        f"(default {BATCH_IDLE_DEFAULT})")
    s.add_argument("--json-out", help="write structured per-command results here")

    s = sub.add_parser("info", help="meshtastic --info (Tier B)")
    s.add_argument("device")
    s.add_argument("--known-port", default=None, metavar="COMx",
                   help="operator asserts WHICH present port is this BRIDGE-CLASS device "
                        "when passive ID cannot disambiguate it (same as monitor "
                        "--known-port). Read-only query; the named port must still be "
                        "present and of the device's bridge class (#468).")

    s = sub.add_parser("read-mac", help="esptool read_mac (Tier A, resets chip)")
    s.add_argument("device")

    s = sub.add_parser("backup", help="read flash region to file (Tier A, resets chip)")
    s.add_argument("device")
    s.add_argument("--output", help="output file path (default: flash-backups/<dev>-<timestamp>.bin)")
    s.add_argument("--offset", type=lambda x: int(x, 0), default=0,
                   help="start offset in bytes (default 0 = start of flash; use 0x9000 for default NVS partition on ESP32-S3 8MB layout)")
    s.add_argument("--size", type=lambda x: int(x, 0), default=0x1000000,
                   help="region size in bytes (default 0x1000000 = 16 MB full ESP32-S3 flash; use 0x6000 for default NVS partition)")
    s.add_argument("--baud", type=int, default=460800,
                   help="post-stub baud rate (default 460800; drop to 115200/230400 if "
                        "high baud produces 'serial stream stopped' on long reads -- "
                        "but note USB-Serial/JTAG ignores baud, where --no-stub is the fix)")
    s.add_argument("--no-stub", action="store_true",
                   help="use the ROM loader instead of the stub -- robust against "
                        "'serial stream stopped' on USB-Serial/JTAG sustained reads (slower)")

    s = sub.add_parser("erase-region", help="erase specific flash region (Tier A, resets chip)")
    s.add_argument("device")
    s.add_argument("--offset", type=lambda x: int(x, 0), required=True,
                   help="start offset in bytes (e.g. 0x9000 for NVS on ESP32-S3 8MB layout)")
    s.add_argument("--size", type=lambda x: int(x, 0), required=True,
                   help="region size in bytes (e.g. 0x6000 for NVS partition)")

    s = sub.add_parser("bootstrap", help="register a new device (user-initiated only)")
    s.add_argument("name", help="short name for the new device")
    s.add_argument("--port", required=True, help="COM port the new device is on (e.g. COM7)")

    s = sub.add_parser("factory-reset", help="erase data partition + reflash app (Tier A; requires BOOT+RST first)")
    s.add_argument("device", help="registered device name (e.g. ST-P)")
    s.add_argument("--env", required=True, help="pio env (e.g. heltec_v4_repeater_telemetry_stp)")

    return p


def drop_msys_marker(environ) -> bool:
    """#2275: remove MSYSTEM so PlatformIO can install ESP-IDF tools.

    pioarduino installs its tools by running ESP-IDF's idf_tools.py, which refuses
    to start while MSYSTEM is in its environment ("MSys/Mingw is not supported",
    idf_tools.py's __main__ guard). Git Bash sets MSYSTEM, and `unset MSYSTEM` in
    the shell does not help: the MSYS runtime puts it back for every Windows
    program it starts. Removing it here, in the Python parent, does reach every
    child: measured 2026-11-25, idf_tools.py refused when started from Git Bash
    and from Git Bash after `unset`, and ran from a parent that popped it.

    The refusal only bites when a store gets its tools installed, the first build
    into a fresh store. Every other variable is left as it is. Returns whether
    MSYSTEM was present."""
    return environ.pop("MSYSTEM", None) is not None


def main() -> int:
    global FIRMWARE_DIR, CLASS_MATCH_APPROVED
    # #2275: before anything can start PlatformIO; every child inherits this.
    drop_msys_marker(os.environ)
    args = build_parser().parse_args()
    if getattr(args, "approve_class_match", False):
        # #503: loud by design -- every class-decided match is a human-approved
        # exception, and the transcript must show it.
        err("NOTICE: --approve-class-match set. VID:PID/port-path may DECIDE a "
            "match this invocation. This flag requires the owner's per-invocation "
            "approval in chat (#503).")
        CLASS_MATCH_APPROVED = True
    if getattr(args, "firmware_dir", None):
        FIRMWARE_DIR = Path(args.firmware_dir).resolve()
    registry = load_registry()
    dispatch = {
        "list": cmd_list,
        "preview": cmd_preview,
        "confirm": cmd_confirm,
        "monitor": cmd_monitor,
        "send": cmd_send,
        "send-batch": cmd_send_batch,
        "info": cmd_info,
        "read-mac": cmd_read_mac,
        "backup": cmd_backup,
        "erase-region": cmd_erase_region,
        "bootstrap": cmd_bootstrap,
        "factory-reset": cmd_factory_reset,
    }
    fn = dispatch.get(args.cmd)
    if fn is None:
        err(f"unknown subcommand: {args.cmd}")
        return 1
    return fn(args, registry)


if __name__ == "__main__":
    sys.exit(main())
