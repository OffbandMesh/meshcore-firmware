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


HW_OK = ("  -D ENV_INCLUDE_GPS=1\n  -D PIN_GPS_TX=44\n  -D GPS_BAUD_RATE=38400\n"
         "  -D PERSISTANT_GPS=1\n  -D DEFAULT_GPS_ENABLED=1\n  -D OFFBAND_GPS_POWER_SAVE=1\n"
         "  -D OFFBAND_GPS_PROBE_ATTEMPT_MS=180000\n  -D OFFBAND_GPS_PROGRESS_CAP_MS=300000\n")


def hw_without(flag):
    """HW_OK with one flag's line removed."""
    return "".join(l + "\n" for l in HW_OK.splitlines() if not l.strip().startswith("-D %s" % flag))


def ini(hw_name="LilyGo_TDeck_Pro_hw", hw_flags=HW_OK,
        env_extends="LilyGo_TDeck_Pro_hw",
        env_flags="  ${LilyGo_TDeck_Pro_hw.build_flags}\n  -D EXTRA=1\n", extra=""):
    """A platformio.ini shaped like the T-Deck Pro's, one piece swappable per test."""
    return ("; header comment\n[%s]\nextends = esp32_base\nbuild_flags =\n"
            "  ${esp32_base.build_flags}\n%s\n"
            "[env:LilyGo_TDeck_Pro_companion_radio_ble_gui_diag]\nextends = %s\n"
            "build_flags =\n%s%s" % (hw_name, hw_flags, env_extends, env_flags, extra))


def env_for_flag_tests(drop):
    """A resolved T-Deck env with every required flag but `drop`."""
    flags = [l.strip() for l in HW_OK.splitlines() if not l.strip().startswith("-D %s" % drop)]
    return ["env:LilyGo_TDeck_Pro_companion_radio_ble_gui_diag", [["build_flags", flags]]]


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

    print("ini: catches (#2362)")
    for flag, want, _ in chk.REQUIRED:
        f = chk.check_ini(ini(hw_flags=hw_without(flag)))
        expect(any("does not define %s" % flag in x for x in f), "a base without %s is reported" % flag)

    f = chk.check_ini(ini(hw_flags=hw_without("GPS_BAUD_RATE") + "  -D GPS_BAUD_RATE=9600\n"))
    expect(any("does not define GPS_BAUD_RATE=38400" in x for x in f) and
           any("sets GPS_BAUD_RATE=9600" in x for x in f), "the wrong baud on the base is reported")

    f = chk.check_ini(ini(env_flags="  ${LilyGo_TDeck_Pro_hw.build_flags}\n  -D GPS_BAUD_RATE=115200\n"))
    expect(any("sets GPS_BAUD_RATE=115200" in x for x in f), "an env overriding the baud is reported")

    f = chk.check_ini(ini(env_flags="  ${LilyGo_TDeck_Pro_hw.build_flags}\n  -D PIN_GPS_TX=43\n"))
    expect(any("sets PIN_GPS_TX=43" in x for x in f), "an env moving the GPS line to GPIO43 is reported")

    f = chk.check_ini(ini(env_flags="  ${LilyGo_TDeck_Pro_hw.build_flags}\n  -D ENV_INCLUDE_GPS=0\n"))
    expect(any("sets ENV_INCLUDE_GPS=0" in x for x in f), "an env turning GPS off at build is reported")

    f = chk.check_ini(ini(env_flags="  ${LilyGo_TDeck_Pro_hw.build_flags}\n  -D PIN_GPS_RX=43\n"))
    expect(any("defines PIN_GPS_RX" in x for x in f), "an env that defines PIN_GPS_RX is reported")

    f = chk.check_ini(ini(hw_flags=HW_OK + "  -DPIN_GPS_RX=43\n"))
    expect(any("[LilyGo_TDeck_Pro_hw]" in x and "defines PIN_GPS_RX" in x for x in f),
           "PIN_GPS_RX on the base, written -DNAME, is reported")

    f = chk.check_ini(ini(extra="build_src_flags =\n  -D PIN_GPS_RX=43\n"))
    expect(any("defines PIN_GPS_RX in build_src_flags" in x for x in f),
           "PIN_GPS_RX in build_src_flags is reported")

    for flag in ("OFFBAND_GPS_POWER_SAVE", "ENV_INCLUDE_GPS", "GPS_BAUD_RATE", "PIN_GPS_TX"):
        f = chk.check_ini(ini(extra="build_unflags =\n  -D %s\n" % flag))
        expect(any("unflags %s" % flag in x for x in f), "an env that unflags %s is reported" % flag)

    # #2627: the Power save cold-start window. Missing, the board falls back to the 90 s
    # retry and never recovers from a miss; a different value is the same failure.
    for flag, bad in (("OFFBAND_GPS_PROBE_ATTEMPT_MS", "90000"),
                      ("OFFBAND_GPS_PROGRESS_CAP_MS", "0")):
        f = chk.check_ini(ini(hw_flags=hw_without(flag)))
        expect(any("does not define %s=" % flag in x for x in f),
               "a base without %s is reported (got %r)" % (flag, f))
        f = chk.check_ini(ini(env_flags="  ${LilyGo_TDeck_Pro_hw.build_flags}\n  -D %s=%s\n" % (flag, bad)))
        expect(any("sets %s=%s" % (flag, bad) in x for x in f), "an env setting %s=%s is reported" % (flag, bad))
        f = chk.check_ini(ini(extra="build_unflags =\n  -D %s\n" % flag))
        expect(any("unflags %s" % flag in x for x in f), "an env that unflags %s is reported" % flag)
        f = chk.check_resolved([env_for_flag_tests(flag)])
        expect(any("does not get %s" % flag in x for x in f),
               "a resolved env without %s is reported (got %r)" % (flag, f))
        root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        with open(os.path.join(root, chk.TARGET), encoding="utf-8") as fh:
            tgt = fh.read()
        f = chk.check_guards(tgt.replace("defined(%s)" % flag, "defined(NOT_%s)" % flag))
        expect(any(flag in x for x in f), "a removed %s guard in target.cpp is reported (got %r)" % (flag, f))

    print("variant sources: catches")
    f = chk.check_variant_defines({"v/target.h": "#pragma once\n#define PIN_GPS_RX 43\n"})
    expect(any("v/target.h:2: #define PIN_GPS_RX" in x for x in f), "#define PIN_GPS_RX in a header is reported")
    f = chk.check_variant_defines({"v/b.cpp": "  #  define PIN_GPS_RX (43)\n"})
    expect(len(f) == 1, "an indented, spaced #define is reported (got %r)" % (f,))

    print("variant sources: allows")
    expect(chk.check_variant_defines({"v/t.h": "// #define PIN_GPS_RX 43\n/* #define PIN_GPS_RX 43 */\n"}) == [],
           "a commented-out define is not read")
    expect(chk.check_variant_defines({"v/t.h": "#ifndef PIN_GPS_RX\n#define PIN_GPS_RXD 1\n#endif\n"}) == [],
           "a test for it, or a longer name, is not a definition")

    f = chk.check_ini(ini(extra="build_unflags =\n  -D LEGACY_PERSISTANT_GPS_SUPPORT\n"))
    expect(f == [], "unflagging a longer name that contains a required one is not reported (got %r)" % (f,))

    print("compile-time guards")
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    with open(os.path.join(root, chk.TARGET), encoding="utf-8") as fh:
        real_target = fh.read()
    expect(chk.check_guards(real_target) == [], "the real target.cpp guards every flag")
    f = chk.check_guards(real_target.replace("#if defined(PIN_GPS_RX)\n#error", "#if 0\n#error"))
    expect(len(f) == 1 and "PIN_GPS_RX" in f[0], "a removed PIN_GPS_RX guard is reported (got %r)" % (f,))
    f = chk.check_guards("// #if defined(PIN_GPS_RX)\n// #error x\n")
    expect(len(f) == len(chk.REQUIRED) + len(chk.FORBIDDEN), "commented-out guards don't count")
    f = chk.check_guards("#if defined(PIN_GPS_RX)\n#warning only\n#endif\n")
    expect(any("PIN_GPS_RX" in x for x in f), "a #warning is not a guard")
    expect(chk.check_guards("".join("#if !defined(%s)\n#error x\n#endif\n" % n for n in
                                    [f for f, _, _ in chk.REQUIRED] + [f for f, _ in chk.FORBIDDEN])) == [],
           "one guard per flag is clean")

    print("resolved config: catches")
    ok_flags = [l.strip() for l in HW_OK.splitlines()]

    def env(flags=None, src=None, unflags=None, name="env:LilyGo_TDeck_Pro_companion_radio_ble_gui_diag"):
        opts = [["build_flags", ok_flags if flags is None else flags]]
        if src is not None:
            opts.append(["build_src_flags", src])
        if unflags is not None:
            opts.append(["build_unflags", unflags])
        return [name, opts]

    f = chk.check_resolved([env(flags=ok_flags + ["-D PIN_GPS_RX=43"])])
    expect(any("defines PIN_GPS_RX" in x for x in f), "PIN_GPS_RX merged in from another file is reported")
    f = chk.check_resolved([env(src=["-DPIN_GPS_RX=43"])])
    expect(any("defines PIN_GPS_RX" in x for x in f), "PIN_GPS_RX in resolved build_src_flags is reported")
    f = chk.check_resolved([env(flags=ok_flags + ["-D GPS_BAUD_RATE=115200"])])
    expect(any("builds with GPS_BAUD_RATE=115200" in x for x in f),
           "a later baud that wins is reported, though the right one is there too")
    f = chk.check_resolved([env(flags=[x for x in ok_flags if "POWER_SAVE" not in x])])
    expect(any("does not get OFFBAND_GPS_POWER_SAVE" in x for x in f), "Power save missing is reported")
    f = chk.check_resolved([env(unflags=["-D DEFAULT_GPS_ENABLED"])])
    expect(any("unflags DEFAULT_GPS_ENABLED" in x for x in f), "a resolved unflag is reported")
    f = chk.check_resolved([env(src=["-D ENV_INCLUDE_GPS=0"])])
    expect(any("sets ENV_INCLUDE_GPS=0 in build_src_flags" in x for x in f), "a src override is reported")
    f = chk.check_resolved([env(flags="-D PIN_GPS_TX=44 -D PIN_GPS_RX=43")])
    expect(any("defines PIN_GPS_RX" in x for x in f), "a resolved value given as one string is read")
    f = chk.check_resolved([env(name="env:heltec_v4_tft_companion_radio_ble_gui", flags=[])])
    expect(any("no [env:LilyGo_TDeck_Pro_...] env found" in x for x in f),
           "no T-Deck Pro env in the resolved config fails closed")

    print("resolved config: allows")
    expect(chk.check_resolved([env()]) == [], "the full set resolves clean")
    expect(chk.check_resolved([env(), env(name="env:heltec_v4_tft_companion_radio_ble_gui",
                                          flags=["-D PIN_GPS_RX=43"])]) == [],
           "another board's PIN_GPS_RX is not this check's business")

    print("ini: allows")
    expect(chk.check_ini(ini()) == [], "the shipped shape is clean")
    expect(chk.check_ini(ini(hw_flags=HW_OK.replace("-D ", "-D"))) == [],
           "-DNAME with no space counts, for every flag")
    expect(chk.check_ini(ini(hw_flags=HW_OK + "  ; -D PIN_GPS_RX=43, deliberately not defined\n")) == [],
           "a commented-out PIN_GPS_RX is not read")

    print("the real tree")
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    with open(os.path.join(root, chk.TARGET), encoding="utf-8") as fh:
        expect(chk.check_source(fh.read()) == [], "the T-Deck Pro target is clean")
    with open(os.path.join(root, chk.INI), encoding="utf-8") as fh:
        expect(chk.check_ini(fh.read()) == [], "the T-Deck Pro platformio.ini is clean")
    vdir = os.path.join(root, chk.VARIANT_DIR)
    sources = {}
    for name in os.listdir(vdir):
        if name.endswith((".h", ".cpp")):
            with open(os.path.join(vdir, name), encoding="utf-8") as fh:
                sources[name] = fh.read()
    expect(len(sources) >= 2 and chk.check_variant_defines(sources) == [],
           "the T-Deck Pro variant sources define no PIN_GPS_RX (%d read)" % len(sources))
    try:
        f = chk.check_resolved(chk.resolved_config(root))
        expect(f == [], "the T-Deck Pro envs as PlatformIO resolves them are clean (got %r)" % (f,))
    except RuntimeError as e:
        expect(False, "PlatformIO could not resolve the project: %s" % e)

    print()
    if FAILURES:
        print("FAIL: %d case(s) failed" % len(FAILURES), file=sys.stderr)
        return 1
    print("OK: all check_tdeck_gps_power cases pass (negative cases included).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
