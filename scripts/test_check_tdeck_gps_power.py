#!/usr/bin/env python
"""Offband #2359: tests for check_tdeck_gps_power.py.

Run:  python scripts/test_check_tdeck_gps_power.py
Exit: 0 on pass, nonzero with a clear failure message otherwise.

Negative cases first: a guard that is only ever run against a clean tree proves it
stays quiet, not that it catches anything.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_tdeck_gps_power as chk  # noqa: E402

FAILURES = []


def expect(condition, label):
    print("  %s  %s" % ("pass" if condition else "FAIL", label))
    if not condition:
        FAILURES.append(label)


GOOD = "MicroNMEALocationProvider nmea(Serial1, &rtc_clock, GPS_RESET, -1, &board.gps_power);\n"


HW_OK = "  -D PERSISTANT_GPS=1\n  -D DEFAULT_GPS_ENABLED=1\n"


def ini(hw_name="LilyGo_TDeck_Pro_hw", hw_flags=HW_OK,
        env_extends="LilyGo_TDeck_Pro_hw",
        env_flags="  ${LilyGo_TDeck_Pro_hw.build_flags}\n  -D EXTRA=1\n", extra=""):
    """A platformio.ini shaped like the T-Deck Pro's, one piece swappable per test."""
    return ("; header comment\n[%s]\nextends = esp32_base\nbuild_flags =\n"
            "  ${esp32_base.build_flags}\n%s\n"
            "[env:LilyGo_TDeck_Pro_companion_radio_ble_gui_diag]\nextends = %s\n"
            "build_flags =\n%s%s" % (hw_name, hw_flags, env_extends, env_flags, extra))


def main():
    print("catches")
    f = chk.check_source(
        "MicroNMEALocationProvider nmea(Serial1, &rtc_clock, GPS_RESET, GPS_EN, &board.gps_power);\n")
    expect(any("pin_en is 'GPS_EN'" in x for x in f), "GPS_EN as pin_en is reported")

    f = chk.check_source(
        "MicroNMEALocationProvider nmea(Serial1, &rtc_clock, GPS_RESET, PIN_GPS_EN, &board.gps_power);\n")
    expect(any("pin_en" in x for x in f), "PIN_GPS_EN as pin_en is reported")

    f = chk.check_source("MicroNMEALocationProvider nmea(Serial1, &rtc_clock);\n")
    expect(any("default pin_en" in x for x in f), "the default pin_en (omitted) is reported")

    f = chk.check_source("MicroNMEALocationProvider nmea(Serial1, &rtc_clock, GPS_RESET, -1);\n")
    expect(any("power object" in x for x in f), "a missing power object is reported")

    f = chk.check_source(
        "MicroNMEALocationProvider nmea = MicroNMEALocationProvider(Serial1, &rtc_clock, GPS_RESET, 39, &board.periph_power);\n")
    expect(len(f) == 2, "the assignment form is parsed, both faults reported (got %r)" % (f,))

    f = chk.check_source(
        "auto& nmea = *new MicroNMEALocationProvider(Serial1, &rtc_clock, GPS_RESET, PIN_GPS_EN, nullptr);\n")
    expect(len(f) == 2, "a heap construction (new) is checked (got %r)" % (f,))

    f = chk.check_source(
        "MicroNMEALocationProvider nmea{Serial1, &rtc_clock, GPS_RESET, GPS_EN, &board.gps_power};\n")
    expect(any("pin_en is 'GPS_EN'" in x for x in f), "a brace construction is checked")

    f = chk.check_source(
        "EnvironmentSensorManager sensors(MicroNMEALocationProvider(Serial1, &rtc_clock));\n")
    expect(any("default pin_en" in x for x in f), "a construction passed as an argument is checked")

    f = chk.check_source("EnvironmentSensorManager sensors;\n")
    expect(any("no MicroNMEALocationProvider" in x for x in f),
           "a target with no provider fails closed")

    print("allows")
    expect(chk.check_source(GOOD) == [], "the shipped form is clean")
    expect(chk.check_source(
        "// was: MicroNMEALocationProvider nmea(Serial1, &rtc_clock, GPS_RESET, GPS_EN);\n" + GOOD) == [],
        "a commented-out old form is not read")
    expect(chk.check_source(
        "MicroNMEALocationProvider nmea(Serial1, &rtc_clock, GPS_RESET, (-1), &board.gps_power);\n") == [],
        "(-1) counts as -1")

    expect(chk.check_source("extern MicroNMEALocationProvider nmea;\n" + GOOD) == [],
           "an extern declaration is not a construction")

    print("ini: catches")
    on = "  -D DEFAULT_GPS_ENABLED=1\n"
    f = chk.check_ini(ini(hw_flags="  -D GPS_BAUD_RATE=38400\n" + on))
    expect(any("does not define PERSISTANT_GPS" in x for x in f), "a base without the flag is reported")

    f = chk.check_ini(ini(hw_flags="  ; -D PERSISTANT_GPS=1\n" + on))
    expect(any("does not define PERSISTANT_GPS" in x for x in f), "a commented-out flag does not count")

    f = chk.check_ini(ini(hw_flags="  -D GPS_BAUD_RATE=38400 ; -D PERSISTANT_GPS=1\n" + on))
    expect(any("does not define PERSISTANT_GPS" in x for x in f), "an inline-commented flag does not count")

    persist = "  -D PERSISTANT_GPS=1\n"
    f = chk.check_ini(ini(hw_flags=persist))
    expect(any("does not define DEFAULT_GPS_ENABLED=1" in x for x in f),
           "a base without DEFAULT_GPS_ENABLED is reported")

    f = chk.check_ini(ini(hw_flags=persist + "  -D DEFAULT_GPS_ENABLED=0\n"))
    expect(any("DEFAULT_GPS_ENABLED=0" in x for x in f) and
           any("does not define DEFAULT_GPS_ENABLED=1" in x for x in f),
           "DEFAULT_GPS_ENABLED=0 on the base is reported twice over (got %r)" % (f,))

    f = chk.check_ini(ini(env_flags="  ${LilyGo_TDeck_Pro_hw.build_flags}\n  -D DEFAULT_GPS_ENABLED=0\n"))
    expect(any("sets DEFAULT_GPS_ENABLED=0" in x for x in f), "an env overriding it to 0 is reported")

    f = chk.check_ini(ini(hw_flags=persist + "  ; -D DEFAULT_GPS_ENABLED=1\n"))
    expect(any("does not define DEFAULT_GPS_ENABLED=1" in x for x in f),
           "a commented-out DEFAULT_GPS_ENABLED does not count")

    f = chk.check_ini(ini(extra="build_src_flags =\n  -D DEFAULT_GPS_ENABLED=0\n"))
    expect(any("in build_src_flags" in x for x in f), "an override in build_src_flags is reported")

    f = chk.check_ini(ini(env_flags="  ${LilyGo_TDeck_Pro_hw.build_flags}\n"
                                    "  -D NOTE=\"a;b\" -D DEFAULT_GPS_ENABLED=0\n"))
    expect(any("sets DEFAULT_GPS_ENABLED=0" in x for x in f),
           "a `;` inside a value doesn't hide a later flag on the line")

    f = chk.check_ini(ini(extra="board_build.partitions = x.csv\nbuild_src_flags =\n  -D DEFAULT_GPS_ENABLED=0\n"))
    expect(any("in build_src_flags" in x for x in f),
           "a dotted key is its own key, and the next key is still read")

    f = chk.check_ini(ini(extra="build_unflags =\n  -D DEFAULT_GPS_ENABLED\n"))
    expect(any("unflags DEFAULT_GPS_ENABLED" in x for x in f), "an env that unflags DEFAULT_GPS_ENABLED is reported")

    f = chk.check_ini(ini(env_extends="esp32_base"))
    expect(any("does not extend" in x for x in f), "an env that skips the base is reported")

    f = chk.check_ini(ini(env_flags="  ${esp32_base.build_flags}\n"))
    expect(any("does not pull in" in x for x in f), "an env that drops the base flags is reported")

    f = chk.check_ini(ini(extra="build_unflags =\n  -D PERSISTANT_GPS\n"))
    expect(any("unflags PERSISTANT_GPS" in x for x in f), "an env that unflags it is reported")

    f = chk.check_ini(ini(hw_name="Other_hw"))
    expect(any("no [LilyGo_TDeck_Pro_hw] section" in x for x in f), "a missing base section fails closed")

    f = chk.check_ini("[LilyGo_TDeck_Pro_hw]\nbuild_flags =\n" + HW_OK)
    expect(any("no [env:...]" in x for x in f), "a file with no env fails closed")

    print("ini: allows")
    expect(chk.check_ini(ini()) == [], "the shipped shape is clean")
    expect(chk.check_ini(ini(hw_flags="  -DPERSISTANT_GPS=1\n  -DDEFAULT_GPS_ENABLED=1\n")) == [],
           "-DNAME with no space counts, for both flags")

    print("the real tree")
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    with open(os.path.join(root, chk.TARGET), encoding="utf-8") as fh:
        expect(chk.check_source(fh.read()) == [], "the T-Deck Pro target is clean")
    with open(os.path.join(root, chk.INI), encoding="utf-8") as fh:
        expect(chk.check_ini(fh.read()) == [], "the T-Deck Pro platformio.ini is clean")

    print()
    if FAILURES:
        print("FAIL: %d case(s) failed" % len(FAILURES), file=sys.stderr)
        return 1
    print("OK: all check_tdeck_gps_power cases pass (negative cases included).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
