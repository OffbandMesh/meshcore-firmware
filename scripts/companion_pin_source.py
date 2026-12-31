"""Shared helpers for the companion drive scripts (#2938): the PIN source and BLE addresses.

The bench BLE PIN is never on a command line, in output or in a committed file. It is
read from the uniform-PIN heading in the primary clone's gitignored HARDWARE.local.md:

    ## Uniform bench BLE PIN: `NNNNNN`

or from a one-line file named on the command line (a headless board's fixed build PIN).
Set OFFBAND_HARDWARE_LOCAL to read the heading from another file.

Guide: docs/diagnostics/companion-drive.md
"""
import os
import re
import subprocess

HEADING = re.compile(r"^## Uniform bench BLE PIN: `(\d{6})`", re.M)
_ADDRESS = re.compile(r"^[0-9A-Fa-f]{2}(:[0-9A-Fa-f]{2}){5}$")


class PinError(Exception):
    """The PIN source is missing, or holds no valid six-digit PIN. Never carries the PIN."""


def valid_pin(text):
    """A settable BLE PIN: six ASCII digits, 100000-999999, as src/helpers/BlePin.h blePinValid()
    accepts. A leading zero would make it a five-digit number the firmware refuses."""
    return len(text) == 6 and text.isascii() and text.isdigit() and text[0] != "0"


def pin_from_heading(text):
    """The PIN in a HARDWARE.local.md-style document's uniform-PIN heading."""
    m = HEADING.search(text)
    if not m:
        raise PinError("no '## Uniform bench BLE PIN: `NNNNNN`' heading found")
    if not valid_pin(m.group(1)):
        raise PinError("the uniform-PIN heading's PIN starts with 0, which the firmware refuses")
    return m.group(1)


def pin_from_file_text(text):
    """The PIN in a one-line PIN file, surrounding whitespace ignored."""
    pin = text.strip()
    if not valid_pin(pin):
        raise PinError("PIN file does not hold a six-digit PIN from 100000 to 999999")
    return pin


def hardware_local_path():
    """HARDWARE.local.md in the primary clone: it is gitignored, so worktrees have none."""
    override = os.environ.get("OFFBAND_HARDWARE_LOCAL")
    if override:
        return override
    here = os.path.dirname(os.path.abspath(__file__))
    # No --path-format=absolute (git 2.31+): a relative answer is resolved against `here`.
    common = subprocess.run(["git", "-C", here, "rev-parse", "--git-common-dir"],
                            capture_output=True, text=True, check=True).stdout.strip()
    if not os.path.isabs(common):
        common = os.path.join(here, common)
    return os.path.join(os.path.dirname(os.path.realpath(common)), "HARDWARE.local.md")


def load_pin(pin_file=None):
    """The PIN from pin_file, else from HARDWARE.local.md's uniform-PIN heading."""
    if pin_file:
        with open(pin_file, encoding="utf-8") as fh:
            return pin_from_file_text(fh.read())
    path = hardware_local_path()
    if not os.path.exists(path):
        raise PinError("HARDWARE.local.md not found at %s" % path)
    with open(path, encoding="utf-8") as fh:
        return pin_from_heading(fh.read())


def parse_address(text):
    """A BLE address as WinRT wants it (an int), from AA:BB:CC:DD:EE:FF. ValueError if malformed."""
    if not _ADDRESS.match(text or ""):
        raise ValueError("not a BLE address (AA:BB:CC:DD:EE:FF): %r" % (text,))
    return int(text.replace(":", ""), 16)
