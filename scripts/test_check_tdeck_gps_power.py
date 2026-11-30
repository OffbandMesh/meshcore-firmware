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

    print("the real tree")
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    with open(os.path.join(root, chk.TARGET), encoding="utf-8") as fh:
        expect(chk.check_source(fh.read()) == [], "the T-Deck Pro target is clean")

    print()
    if FAILURES:
        print("FAIL: %d case(s) failed" % len(FAILURES), file=sys.stderr)
        return 1
    print("OK: all check_tdeck_gps_power cases pass (negative cases included).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
