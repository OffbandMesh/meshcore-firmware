#!/usr/bin/env python
"""Offband #2769: tests for check_safeboot_vbat_reference.py.

Run:  python scripts/test_check_safeboot_vbat_reference.py
Exit: 0 on pass, nonzero with a clear failure message otherwise.
Stdlib only, matching the other scripts/test_*.py.

Negative cases are the point: every rule is shown tripping, and the legitimate patterns
it must NOT flag are shown passing.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_safeboot_vbat_reference as chk  # noqa: E402

FAILURES = []


def expect(condition, label):
    if condition:
        print("  pass  %s" % label)
    else:
        print("  FAIL  %s" % label)
        FAILURES.append(label)


NRF = "[env:x]\nextends = nrf52_base\nbuild_flags =\n  -D SAFEBOOT_PIN_VBAT_READ=BATTERY_PIN\n"
AREF_3V0 = "#define AREF_VOLTAGE (3.0)\n"
REF_3V0 = "#define VBAT_AR_INTERNAL AR_INTERNAL_3_0\n"


def run(ini, headers, name="testboard", known=frozenset()):
    return chk.check_variant(name, ini, headers, known)


def test_mismatch():
    print("the reference must match the math")

    applies, probs = run(NRF, AREF_3V0)
    expect(applies and len(probs) == 1 and "17% low" in probs[0],
           "AREF_VOLTAGE 3.0 with no VBAT_AR_INTERNAL FAILS, named as 17% low (the X1 hazard)")

    _, probs = run(NRF, AREF_3V0 + REF_3V0)
    expect(probs == [], "AREF_VOLTAGE 3.0 at AR_INTERNAL_3_0 passes (the X1 fix, the T1000-E)")

    _, probs = run(NRF, "")
    expect(probs == [], "no AREF anywhere: SafeBoot's 3.6 default at AR_INTERNAL passes")

    _, probs = run(NRF + "  -D SAFEBOOT_AREF_VOLTAGE=3.0\n", "")
    expect(len(probs) == 1, "a SAFEBOOT_AREF_VOLTAGE override with no matching reference FAILS")

    _, probs = run(NRF + "  -D SAFEBOOT_AREF_VOLTAGE=3.6\n", AREF_3V0)
    expect(probs == [], "SAFEBOOT_AREF_VOLTAGE wins over the variant's AREF_VOLTAGE, as in SafeBoot.cpp")

    _, probs = run(NRF, "#define AREF_VOLTAGE (3.6)\n#define VBAT_AR_INTERNAL AR_INTERNAL_3_0\n")
    expect(len(probs) == 1 and "20% high" in probs[0],
           "math above the reference's full scale reads 20% HIGH and FAILS")

    _, probs = run(NRF, "#define AREF_VOLTAGE (2.4)\n#define VBAT_AR_INTERNAL AR_INTERNAL_3_0\n")
    expect(len(probs) == 1 and "20% low" in probs[0],
           "math below the reference's full scale reads 20% LOW and FAILS")

    _, probs = run(NRF, "#define AREF_VOLTAGE 3.0f\n" + REF_3V0)
    expect(probs == [], "a 3.0f literal parses")


def test_unresolvable():
    print("what it can't resolve is a failure")

    _, probs = run(NRF, AREF_3V0 + "#define VBAT_AR_INTERNAL AR_VDD4\n")
    expect(len(probs) == 1 and "can't resolve" in probs[0], "an unknown reference FAILS")

    _, probs = run(NRF, "#define AREF_VOLTAGE (VREF * 2)\n")
    expect(len(probs) == 1 and "plain number" in probs[0], "a non-numeric AREF FAILS")


def test_scope():
    print("scope")

    esp = "[env:x]\nplatform = espressif32\nbuild_flags =\n  -D PIN_VBAT_READ=5\n"
    applies, probs = run(esp, AREF_3V0)
    expect(not applies and probs == [], "an ESP32 variant is out of scope")

    applies, probs = run("[env:x]\nextends = nrf52_base\n", AREF_3V0)
    expect(not applies and probs == [], "nRF52 without SafeBoot is out of scope")

    applies, probs = run(NRF + "  -D SAFE_BOOT_DISABLED\n", AREF_3V0)
    expect(not applies, "SAFE_BOOT_DISABLED is out of scope")

    _, probs = run(NRF + "  ; -D SAFEBOOT_AREF_VOLTAGE=3.6\n", AREF_3V0)
    expect(len(probs) == 1, "an ini comment does not count")

    _, probs = run(NRF, AREF_3V0 + "// #define VBAT_AR_INTERNAL AR_INTERNAL_3_0\n")
    expect(len(probs) == 1, "a commented-out reference does not count")


def test_known_list():
    print("the known list only shrinks")

    _, probs = run(NRF, AREF_3V0, name="old", known={"old"})
    expect(probs == [], "a listed variant that still mismatches passes")

    _, probs = run(NRF, AREF_3V0 + REF_3V0, name="old", known={"old"})
    expect(len(probs) == 1 and "remove the entry" in probs[0],
           "a listed variant that now matches FAILS until it is removed")

    _, probs = run(NRF, AREF_3V0, name="new", known={"old"})
    expect(len(probs) == 1, "an unlisted variant can't add the mismatch")

    expect("meshtracker_x1" not in chk.KNOWN_MISMATCH, "the X1 is not on the known list")


def test_real_tree():
    print("the real tree")
    expect(chk.main([]) == 0, "today's tree passes")


if __name__ == "__main__":
    test_mismatch()
    test_unresolvable()
    test_scope()
    test_known_list()
    test_real_tree()
    if FAILURES:
        print("\n%d FAILED" % len(FAILURES))
        sys.exit(1)
    print("\nall passed")
