#!/usr/bin/env python3
"""Offband #2665: tests for check_psram_tables.py.

Run:  python scripts/test_check_psram_tables.py
Exit: 0 on pass, nonzero with a clear failure message otherwise.
Stdlib only, no PlatformIO: each case feeds the REAL evaluate() a resolved config
in the shape `pio project config --json-output` returns.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_psram_tables as chk  # noqa: E402

FAILURES = []
ESP = "platformio/espressif32@6.11.0"
ALLOWED = {"tdeck": "test evidence"}


def expect(condition, label):
    if condition:
        print("  pass  %s" % label)
    else:
        print("  FAIL  %s" % label)
        FAILURES.append(label)


def env(name, flags, platform=ESP):
    return ["env:" + name, [["platform", platform], ["build_flags", flags]]]


def run(*envs):
    return chk.evaluate(list(envs), allowed=ALLOWED)


def main():
    print("positive: the patterns that must pass")
    n, f = run(env("a", ["-I variants/tdeck", "-D OFFBAND_TABLES_IN_PSRAM=1"]))
    expect(n == 1 and f == [], "a listed variant that opts in is clean")
    n, f = run(env("a", ["-I variants/tdeck -DOFFBAND_TABLES_IN_PSRAM=1"]),
               env("b", ["-I variants/heltec_v3", "-D OTHER=1"]))
    expect(n == 2 and f == [], "joined -D/-I spelling; an unlisted variant without the flag")
    n, f = run(env("a", ["-I variants/tdeck", "-D OFFBAND_TABLES_IN_PSRAM"]))
    expect(f == [], "a bare -D counts as on, as it does for the compiler")
    n, f = run(env("a", ["-I variants/tdeck", "-D OFFBAND_TABLES_IN_PSRAM=1"]),
               env("native_tdeck", ["-I variants/tdeck"], platform="native"))
    expect(n == 1 and f == [], "native host-test envs borrowing a variant path are skipped")
    n, f = run(env("a", ["-I variants/tdeck", "-D X=1 ; -D OFFBAND_TABLES_IN_PSRAM=0",
                         "-D OFFBAND_TABLES_IN_PSRAM=1"]))
    expect(f == [], "an ini ; comment is not read as a flag")

    print("negative: the patterns that must fail")
    n, f = run(env("a", ["-I variants/tdeck"]))
    expect(len(f) == 1 and "doesn't set" in f[0], "a listed variant's env that lost the flag")
    n, f = run(env("a", ["-I variants/tdeck", "-D OFFBAND_TABLES_IN_PSRAM=0"]))
    expect(len(f) == 1 and "doesn't set" in f[0], "a listed variant's env that sets it to 0")
    n, f = run(env("a", ["-I variants/tdeck", "-D OFFBAND_TABLES_IN_PSRAM=1",
                         "-U OFFBAND_TABLES_IN_PSRAM"]))
    expect(len(f) == 1, "a later -U undoes it, as it does for the compiler")
    n, f = run(env("a", ["-I variants/tdeck", "-D OFFBAND_TABLES_IN_PSRAM=1"]),
               env("b", ["-I variants/station_g2", "-D OFFBAND_TABLES_IN_PSRAM=1"]))
    expect(len(f) == 1 and "station_g2" in f[0] and "not on the" in f[0],
           "an unlisted variant that turns it on")
    n, f = run(env("b", ["-D OFFBAND_TABLES_IN_PSRAM=1"]))
    expect(any("(none)" in x for x in f), "an env with no variant path that turns it on")
    n, f = run(env("b", ["-I variants/heltec_v3"]))
    expect(len(f) == 1 and "stale" in f[0], "a listed variant no env builds is a stale list")
    for word in ("false", "off", "true"):
        n, f = run(env("a", ["-I variants/tdeck", "-D OFFBAND_TABLES_IN_PSRAM=%s" % word]))
        expect(any("not a number" in x for x in f),
               "=%s is refused: the preprocessor reads an identifier as 0" % word)
    n, f = run(env("a", ["-I ./variants/tdeck", "-D OFFBAND_TABLES_IN_PSRAM=1"]))
    expect(f == [], "a ./variants/ include path names the same variant")

    print("when the tables are allocated (#2862)")
    header = "class M {\n  offband::TableStorage<Info, MAX+ANON> contacts;\n  M() { n = 0; }\n  void begin();\n};\n"
    good = 'void M::begin() {\n  if (x) { y(); }\n  contacts.begin("contacts");\n}\n'
    n, f = chk.check_timing({"m.h": header, "m.cpp": good})
    expect(n == 1 and f == [], "a table allocated in its owner's begin() is clean")
    n, f = chk.check_timing({"m.h": header, "m.cpp": good + "void M::loop() { gui.contacts.begin(3); }\n"})
    expect(f == [], "another object's member of the same name is not this table")
    n, f = chk.check_timing({"m.h": header, "m.cpp": "void M::begin(bool a) { s(\"}\"); /* } */ // }\n"
                                                     '  contacts.begin("c"); }\n'})
    expect(f == [], "braces in strings and comments don't end the function")
    n, f = chk.check_timing({"m.h": header, "m.cpp": 'M::M() {\n  contacts.begin("contacts");\n}\n'})
    expect(len(f) == 1 and "outside" in f[0], "a table allocated in a constructor fails")
    n, f = chk.check_timing({"m.h": header, "m.cpp": good + 'M::M(int) { contacts.begin("contacts"); }\n'})
    expect(len(f) == 1 and "m.cpp" in f[0], "one good call doesn't excuse a constructor's")
    n, f = chk.check_timing({"m.h": header, "m.cpp": "void M::begin() { }\n"})
    expect(len(f) == 1 and "never" in f[0], "a table nothing allocates fails")
    n, f = chk.check_timing({"m.h": header, "m.cpp": 'void M::begin() { // contacts.begin("contacts");\n}\n'})
    expect(len(f) == 1 and "never" in f[0], "a commented-out call doesn't count")
    n, f = chk.check_timing({"m.h": header, "m.cpp": "void M::begin() { gui.contacts.begin(3); }\n"})
    expect(len(f) == 1 and "never" in f[0], "another object's call doesn't count for this table")
    n, f = chk.check_timing({"m.h": header, "m.cpp": good, "z.cpp": "void z() { sort(contacts.begin(), e); }\n"})
    expect(f == [], "the same name in an unrelated file is not this table")
    n, f = chk.check_timing({"m.h": header, "m.cpp": "", "z.cpp": good})
    expect(len(f) == 1 and "never" in f[0], "and doesn't stand in for its call")
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    n, f = chk.check_timing(chk.load_sources([os.path.join(root, r) for r in chk.SOURCE_ROOTS]))
    expect(n == 3 and f == [], "the real tree: three tables, each allocated in a begin()")

    print("the real list")
    expect(len(chk.ALLOWED) == 7 and all(chk.ALLOWED.values()),
           "seven variants, each with its evidence written down")
    for risky in ("station_g2", "station_g3_esp32", "thinknode_m7", "thinknode_m9",
                  "meshnology_w12", "lilygo_tbeam_1w", "lilygo_teth_elite", "ebyte_eora_s3",
                  "lilygo_tbeam_SX1262", "lilygo_tbeam_SX1276"):
        expect(risky not in chk.ALLOWED, "%s stays off until a unit is tested" % risky)

    if FAILURES:
        print("\n%d failure(s)" % len(FAILURES))
        return 1
    print("\nall passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
