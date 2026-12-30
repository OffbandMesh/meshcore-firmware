#!/usr/bin/env python
"""Offband #2839: tests for check_ini_flags.py.

Run:  python scripts/test_check_ini_flags.py
Exit: 0 on pass, nonzero with a clear failure message otherwise.
Stdlib only, no built artifact needed, so it runs in config-lint alongside the other
scripts/test_*.py.

The cases that matter are the NEGATIVE ones -- a guard exercised only against a clean
tree proves nothing about what it catches. Both real regressions are reproduced here
verbatim, so if someone "simplifies" the matcher into uselessness these fail:

  * SafeBoot defines under `upload_protocol` (ikoka, the missing-.zip cause)
  * SafeBoot defines under `lib_ignore` (me25ls01)

And the false-positive cases are just as load-bearing. A guard that fires on legitimate
`build_flags`, on an `upload_flags = -e`, or on a `lib_deps` version specifier would be
turned off within a week, and then the real bug class comes back.
"""

from __future__ import annotations

import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_ini_flags import misplaced_flags  # noqa: E402

FAILURES: list[str] = []


def check(name: str, ini_text: str, *, expect_flagged: bool, expect_key: str = "") -> None:
    with tempfile.TemporaryDirectory() as td:
        p = Path(td) / "platformio.ini"
        p.write_text(ini_text, encoding="utf-8")
        findings = misplaced_flags(p)

    flagged = bool(findings)
    if flagged != expect_flagged:
        FAILURES.append(
            f"{name}: expected {'a finding' if expect_flagged else 'no finding'}, "
            f"got {findings!r}"
        )
        return
    if expect_flagged and expect_key:
        keys = {k for _, k, _ in findings}
        if expect_key not in keys:
            FAILURES.append(f"{name}: expected key {expect_key!r}, got {sorted(keys)}")
            return
    print(f"  ok  {name}")


# --- the two real regressions ------------------------------------------------------

check(
    "ikoka: SafeBoot defines swallowed by upload_protocol (the missing .zip)",
    """
[ikoka_nano_nrf]
board = seeed-xiao-afruitnrf52-nrf52840
build_flags = -D NRF52_PLATFORM
  -UENV_INCLUDE_GPS
debug_tool = jlink
upload_protocol = nrfutil
  ; --- SafeBoot pre-init power guard ---
  -D SAFEBOOT_PIN_VBAT_READ=PIN_VBAT
  -D DEFAULT_SAFE_BOOT_WAKE_MV=3700
""",
    expect_flagged=True,
    expect_key="upload_protocol",
)

check(
    "me25ls01: SafeBoot defines swallowed by lib_ignore",
    """
[nrf52840_me25ls01]
build_flags = -I src/helpers/nrf52
lib_ignore =
  BluetoothOTA
  lib5b4
  -D SAFEBOOT_ADC_MULTIPLIER=1.815
  -D DEFAULT_SAFE_BOOT_WAKE_MV=3700
""",
    expect_flagged=True,
    expect_key="lib_ignore",
)

# `-U` is the other half of the Offband define style and must be caught too; the ikoka
# section legitimately carries `-UENV_INCLUDE_GPS`, so a matcher that only knows `-D`
# would miss an unset that drifted into the wrong key.
check(
    "a -U unset in the wrong key is caught as well",
    """
[some_variant]
build_flags = -D FOO
lib_deps = adafruit/Adafruit LIS3DH @ ^1.2.4
  -UENV_INCLUDE_GPS
""",
    expect_flagged=True,
    expect_key="lib_deps",
)

# --- shapes the guard must NOT flag -------------------------------------------------

check(
    "the same defines in build_flags are correct",
    """
[ikoka_nano_nrf]
build_flags = -D NRF52_PLATFORM
  -UENV_INCLUDE_GPS
  -D SAFEBOOT_PIN_VBAT_READ=PIN_VBAT
  -D DEFAULT_SAFE_BOOT_WAKE_MV=3700
debug_tool = jlink
upload_protocol = nrfutil
""",
    expect_flagged=False,
)

check(
    "build_unflags and debug_build_flags are flag lists too",
    """
[env:x]
build_unflags = -DUSE_OLD_RADIO
debug_build_flags = -D DEBUG_LEVEL=3
""",
    expect_flagged=False,
)

# `upload_flags = -e` is real in nRF52 and esptool envs. Flagging it would make the
# guard wrong on correct configuration, which is how guards get deleted.
check(
    "upload_flags legitimately carries flags",
    """
[env:x]
upload_flags = -e
  -D NOT_REALLY_A_DEFINE
""",
    expect_flagged=False,
)

check(
    "lib_deps version specifiers and URLs are not flags",
    """
[env:x]
lib_deps = rweather/Crypto @ ^0.4.0
  https://github.com/example/lib.git#v1.2.3-rc1
  adafruit/Adafruit SHT4x Library @ ^1.0.4
board_build.ldscript = boards/nrf52840_s140_v7.ld
""",
    expect_flagged=False,
)

check(
    "an interpolated build_flags reference is fine",
    """
[env:x]
build_flags = ${nrf52_base.build_flags}
  -D FOO=1
build_src_filter = ${nrf52_base.build_src_filter}
  +<helpers/ui/NullDisplayDriver.cpp>
""",
    expect_flagged=False,
)

# configparser omits [DEFAULT] from sections(), so a guard that iterated only
# sections() would never look at it. PlatformIO uses [env], not [DEFAULT], and the
# tree has none -- this pins the shape so it cannot silently become a gap.
check(
    "a flag misplaced under [DEFAULT] is still caught",
    """
[DEFAULT]
upload_protocol = nrfutil
  -D SAFEBOOT_PIN_VBAT_READ=PIN_VBAT

[env:x]
build_flags = -D FOO=1
""",
    expect_flagged=True,
    expect_key="upload_protocol",
)

# A misplaced include path or linker flag is the same silent failure as a misplaced
# define: the compiler never sees it and nothing says so.
check(
    "a misplaced include path or linker flag is caught too",
    """
[env:x]
lib_ignore = BluetoothOTA
  -I lib/nrf52/s140_nrf52_7.3.0_API/include
  -Wl,--gc-sections
build_flags = -D FOO=1
""",
    expect_flagged=True,
    expect_key="lib_ignore",
)

# The line-start test alone cannot see a flag pasted onto the assignment line itself,
# because that line begins with the key's real value.
check(
    "a flag on the same line as the value is caught",
    """
[env:x]
upload_protocol = nrfutil -D SAFEBOOT_PIN_VBAT_READ=PIN_VBAT
build_flags = -D FOO=1
""",
    expect_flagged=True,
    expect_key="upload_protocol",
)

# The inline test must not fire on a dash-D that is part of a longer token.
check(
    "a hyphen-D inside a name or path is not a flag",
    """
[env:x]
lib_deps = someone/Lib-Driver @ ^1.0.0
  https://github.com/example/my-Device-lib.git
board_build.ldscript = boards/nrf52840-D-variant.ld
build_src_filter = +<helpers/x-D.cpp>
""",
    expect_flagged=False,
)

# PlatformIO parses with inline_comment_prefixes=("#", ";"); this guard now matches it.
# Without that, the trailing comment text would be carried inside the value, and a
# commented-out flag on its own line would read as part of the key above it.
check(
    "inline and full-line comments are not flags",
    """
[env:x]
upload_protocol = nrfutil  ; the builder compares this literally
lib_ignore = BluetoothOTA  # not a flag
build_flags = -D FOO=1
  ; -D DISABLED_FLAG=1
""",
    expect_flagged=False,
)

# --- report -------------------------------------------------------------------------

print()
if FAILURES:
    print(f"test_check_ini_flags: FAIL -- {len(FAILURES)} case(s)", file=sys.stderr)
    for f in FAILURES:
        print(f"  {f}", file=sys.stderr)
    sys.exit(1)

print("test_check_ini_flags: PASS -- all cases")
