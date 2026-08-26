#!/usr/bin/env python3
"""Held serial CLI session to a MeshCore/Offband radio (#1011).

WHY THIS EXISTS
---------------
`pio-flash send` opens a port per command. On a native-USB ESP32 that asserts
DTR/RTS and REBOOTS the board -- measured on rc32-bench-1, uptime 119440 ms ->
13187 ms across two calls 8 s apart. Per-command driving is therefore useless
for a measurement sweep, which issues hundreds of commands, and it silently
destroys `tempradio` (RAM-only, reverts on boot).

So: ONE connection, held for the whole run, reset lines driven deliberately --
the same approach `rf_bench.TinySASession` takes with the instrument.

`scripts/_cap_serial.py` is a byte-dumper for handing captures to testers; it
has no request/response API and is not a substitute.

DTR POLARITY IS BOARD-CLASS DEPENDENT AND OPPOSITE
--------------------------------------------------
This is the trap. Getting it wrong does not raise -- it either reboots the
board mid-measurement or returns silence that looks exactly like dead hardware.

    espressif-native-usb   DTR False. Asserting DTR reboots the board.
    nrf52-tinyusb          DTR True.  The CDC gates output on DTR; with DTR
                           deasserted the board is completely silent.
    uart-bridge            DTR False, RTS False. An external CP2102/CH343
                           drives the vendor auto-reset circuit and fires
                           eagerly (this is why V3 monitoring needs
                           monitor_rts=0).

The class comes from `serial_class` in hardware-devices.yaml. It is never
inferred: `for_serial_class()` raises on an unknown or missing value rather
than pick a default, because both wrong answers are silent.

See docs/rf-bench-measurement.md section 8.
"""
from __future__ import annotations

import os
import re
import sys
import time

import serial

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from log_redact import redact_text  # noqa: E402

# Firmware prints a millisecond uptime marker as a bracketed integer at the
# start of most log lines. Monotonicity across a session proves no reset.
UPTIME_RE = re.compile(rb"\[(\d+)\]")

# DTR/RTS per serial class. Values are (dtr, rts).
SERIAL_CLASS_LINES = {
    "espressif-native-usb": (False, False),
    "nrf52-tinyusb": (True, False),
    "uart-bridge": (False, False),
}


class UnknownSerialClass(RuntimeError):
    """Raised rather than guessing DTR polarity."""


def for_serial_class(serial_class: str | None) -> tuple[bool, bool]:
    """Map a registry serial_class to (dtr, rts). Never defaults."""
    if not serial_class:
        raise UnknownSerialClass(
            "no serial_class recorded for this device in hardware-devices.yaml. "
            "Refusing to guess DTR polarity: the wrong choice either reboots the "
            "board mid-measurement (Espressif native USB) or reads silence and "
            "looks like dead hardware (nRF52 TinyUSB). Add serial_class to the "
            f"device entry -- one of: {', '.join(sorted(SERIAL_CLASS_LINES))}."
        )
    try:
        return SERIAL_CLASS_LINES[serial_class]
    except KeyError:
        raise UnknownSerialClass(
            f"serial_class '{serial_class}' is not one of "
            f"{', '.join(sorted(SERIAL_CLASS_LINES))}."
        ) from None


class RadioSession:
    """A held serial connection with a request/response API.

    Replies are redacted on the way out. This captures raw device output and a
    `get wifi.ssid` landing in a measurement artifact is a credential on disk.
    """

    def __init__(self, port: str, baud: int = 115200,
                 dtr: bool = False, rts: bool = False,
                 serial_class: str | None = None):
        if serial_class is not None:
            dtr, rts = for_serial_class(serial_class)
        self.port = port
        self.baud = baud
        self.serial_class = serial_class
        self._dtr = dtr
        self._rts = rts
        self._ser: serial.Serial | None = None
        self._first_uptime: int | None = None
        self._last_uptime: int | None = None

    # -- lifecycle ---------------------------------------------------------
    def open(self) -> "RadioSession":
        s = serial.Serial()
        s.port, s.baudrate, s.timeout = self.port, self.baud, 0.2
        # Disable hardware flow control BEFORE open() so the driver does not
        # toggle the lines as part of opening the port.
        s.dsrdtr = False
        s.rtscts = False
        s.open()
        s.dtr = self._dtr
        s.rts = self._rts
        self._ser = s
        return self

    def close(self):
        if self._ser is not None:
            self._ser.close()
            self._ser = None

    def __enter__(self):
        return self.open()

    def __exit__(self, *exc):
        self.close()
        return False

    # -- io ----------------------------------------------------------------
    def read_for(self, seconds: float) -> bytes:
        buf, deadline = bytearray(), time.time() + seconds
        while time.time() < deadline:
            chunk = self._ser.read(4096)
            if chunk:
                buf.extend(chunk)
        raw = bytes(buf)
        self._track_uptime(raw)
        return raw

    def send_raw(self, cmd: str, read_time: float = 3.0) -> bytes:
        self._ser.reset_input_buffer()
        self._ser.write((cmd + "\r\n").encode())
        self._ser.flush()
        return self.read_for(read_time)

    def send(self, cmd: str, read_time: float = 3.0) -> str:
        """Send a command, return the decoded and REDACTED response text."""
        raw = self.send_raw(cmd, read_time)
        return redact_text(raw.decode("ascii", errors="backslashreplace"))

    def reply(self, cmd: str, read_time: float = 3.0) -> str:
        """Send and return just the CLI reply payload.

        Builds interleave async chatter (DEBUG, GPS, WTEL) with replies, so the
        reply cannot be taken as "the last line" -- it is the line the CLI
        marks with '->'. Some builds additionally prefix the value with '> '.
        """
        return extract_reply(self.send(cmd, read_time))

    # -- reset detection ---------------------------------------------------
    def _track_uptime(self, raw: bytes):
        vals = [int(m) for m in UPTIME_RE.findall(raw)]
        if not vals:
            return
        if self._first_uptime is None:
            self._first_uptime = vals[0]
        self._last_uptime = vals[-1]

    def reset_detected(self) -> bool:
        """True when the uptime marker went BACKWARDS -- the board rebooted.

        A reboot mid-sweep invalidates everything after it: it reverts
        `tempradio`, and on a repeater it restores boot-default TX power.
        """
        if self._first_uptime is None or self._last_uptime is None:
            return False
        return self._last_uptime < self._first_uptime


def extract_reply(text: str) -> str:
    """Pull the CLI reply out of a response that may contain async chatter."""
    for line in text.splitlines():
        stripped = line.strip()
        if stripped.startswith("->"):
            return stripped[2:].strip().lstrip("> ").strip()
    return ""
