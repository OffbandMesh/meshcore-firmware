#!/usr/bin/env python3
"""Offband #2900: tests for check_flash_partitions.py.

Run:  python scripts/test_check_flash_partitions.py
Exit: 0 on pass, nonzero with a clear failure message otherwise.
Stdlib only, no PlatformIO: each case feeds the REAL evaluate() a resolved config
in the shape `pio project config --json-output` returns.
"""

import json
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_flash_partitions as chk  # noqa: E402

FAILURES = []
ESP = "platformio/espressif32@6.11.0"
NRF = "nordicnrf52"
PMAP = {"seeed_xiao_esp32s3": "8MB", "seeed_xiao_esp32c3": "4MB", "bare_platform_s3": "8MB"}
PTABLES = {"seeed_xiao_esp32s3": "default_8MB.csv"}


def expect(condition, label):
    if condition:
        print("  pass  %s" % label)
    else:
        print("  FAIL  %s" % label)
        FAILURES.append(label)


def env(name, board="g3_board", table=None, platform=ESP, flash=None, flags=()):
    opts = [["platform", platform], ["board", board], ["build_flags", list(flags)]]
    if table is not None:
        opts.append(["board_build.partitions", table])
    if flash is not None:
        opts.append(["board_upload.flash_size", flash])
    return ["env:" + name, opts]


def run(config, wanted, boards_dir, held=None, notes=None):
    return chk.evaluate(config, set(wanted), boards_dir, PMAP, PTABLES,
                        held={} if held is None else held, notes=notes)


def has(findings, *words):
    return any(all(w in f for w in words) for f in findings)


def main():
    boards = tempfile.mkdtemp()

    def board(name, flash, partitions=None, arduino_partitions=None):
        build = {"partitions": partitions} if partitions else {}
        if arduino_partitions:
            build["arduino"] = {"partitions": arduino_partitions}
        with open(os.path.join(boards, name + ".json"), "w", encoding="utf-8") as fh:
            json.dump({"build": build, "upload": {"flash_size": flash}}, fh)

    board("g3_board", "16MB")                                  # Station G3: no table
    board("v4_board", "16MB", arduino_partitions="default_16MB.csv")  # Heltec V4's JSON
    board("top_board", "16MB", partitions="default_16MB.csv")
    board("both_board", "16MB", partitions="default.csv", arduino_partitions="default_16MB.csv")
    board("eight_board", "8MB")
    board("small_board", "4MB")

    print("positive: the patterns that must pass")
    n, f = run([env("g3", table="default_16MB.csv")], ["g3"], boards)
    expect(n == 1 and f == [], "a 16 MB board on default_16MB.csv is clean")
    n, f = run([env("v4", board="v4_board")], ["v4"], boards)
    expect(n == 1 and f == [], "build.arduino.partitions in the board JSON counts (Heltec V4)")
    n, f = run([env("top", board="top_board")], ["top"], boards)
    expect(n == 1 and f == [], "build.partitions in the board JSON counts")
    n, f = run([env("g3", table="default_16MB.csv ; 6.25 MB app slots")], ["g3"], boards)
    expect(n == 1 and f == [], "a trailing ; comment on the table is ignored")
    n, f = run([env("g3", table="variants/x/default_16MB.csv")], ["g3"], boards)
    expect(n == 1 and f == [], "a path to the table is read by its file name")
    n, f = run([env("m7", board="eight_board", table="default_8MB.csv")], ["m7"], boards)
    expect(n == 1 and f == [], "an 8 MB board on default_8MB.csv is clean")
    n, f = run([env("s3", board="seeed_xiao_esp32s3", table="default_8MB.csv")], ["s3"], boards)
    expect(n == 1 and f == [], "a platform-supplied 8 MB board resolves through PLATFORM_BOARD_FLASH")
    n, f = run([env("v3", board="seeed_xiao_esp32s3")], ["v3"], boards)
    expect(n == 1 and f == [], "a platform board with no env table takes PLATFORM_BOARD_PARTITIONS")
    n, f = run([env("c3", board="small_board")], ["c3"], boards)
    expect(n == 0 and f == [], "a 4 MB board is check_4mb_partitions.py's job, skipped here")
    n, f = run([env("g3"), env("nrf", board="g3_board", platform=NRF)], ["nrf"], boards)
    expect(n == 0 and f == [], "a non-ESP32 env is skipped, and an env nobody ships is not checked")
    n, f = run([env("g3", table="default.csv", flash="4MB")], ["g3"], boards)
    expect(n == 0 and f == [], "the env's own board_upload.flash_size wins over the board JSON")

    print("negative: the defects it must catch")
    n, f = run([env("g3")], ["g3"], boards)
    expect(n == 1 and has(f, "g3", "16 MB", "board default", "1.25 MB"),
           "a 16 MB board with no table FAILS: the Station G2/G3 and T-Beam 1W defect (#2900)")
    n, f = run([env("g3", table="default.csv")], ["g3"], boards)
    expect(has(f, "g3", "default.csv", "spans 4 MB"), "a 16 MB board on the 4 MB default.csv by name FAILS")
    n, f = run([env("g3", table="default_8MB.csv")], ["g3"], boards)
    expect(has(f, "g3", "default_8MB.csv", "spans 8 MB"), "a 16 MB board on an 8 MB table FAILS")
    n, f = run([env("m7", board="eight_board", table="default_16MB.csv")], ["m7"], boards)
    expect(has(f, "m7", "default_16MB.csv", "spans 16 MB"),
           "an 8 MB board on a 16 MB table FAILS: partitions past the end of the chip")
    n, f = run([env("g3", table="mystery_16MB.csv")], ["g3"], boards)
    expect(has(f, "g3", "mystery_16MB.csv", "not in TABLE_FLASH"), "an unknown table FAILS, naming it")
    n, f = run([env("bare", board="bare_platform_s3")], ["bare"], boards)
    expect(has(f, "bare", "8 MB", "board default"),
           "a platform board missing from PLATFORM_BOARD_PARTITIONS is read as the 4 MB default")
    n, f = run([env("ind", board="seeed_xiao_esp32s3", table="default.csv")], ["ind"], boards)
    expect(has(f, "ind", "default.csv", "spans 4 MB"),
           "an env's own 4 MB table on an 8 MB platform board FAILS")
    n, f = run([env("both", board="both_board")], ["both"], boards)
    expect(has(f, "both", "default.csv", "spans 4 MB"),
           "build.partitions wins over build.arduino.partitions, as in the builder")
    n, f = run([env("x", board="nowhere_board")], ["x"], boards)
    expect(has(f, "x", "nowhere_board", "unknown"), "a board of unknown flash size FAILS, naming it")

    print("#2900: the three boards that moved to default_16MB.csv")
    for b in sorted(chk.MOVED_16MB_BOARDS):
        board(b, "16MB")
    good = ("-w", "-D OFFBAND_16MB_TABLE")
    n, f = run([env("g3r", board="station-g3-esp32", table="default_16MB.csv", flags=good)], [], boards)
    expect(f == [], "a moved board on default_16MB.csv with the macro is clean, shipped or not")
    n, f = run([env("g3r", board="station-g3-esp32", table="default_16MB.csv", flags=("-DOFFBAND_16MB_TABLE",))],
               [], boards)
    expect(f == [], "-DNAME without a space counts")
    n, f = run([env("g3r", board="station-g3-esp32", table="default_16MB.csv")], [], boards)
    expect(has(f, "g3r", "OFFBAND_16MB_TABLE", "goes unreported"),
           "a moved board without the macro FAILS, even when nothing ships it")
    n, f = run([env("tb", board="t_beam_1w", flags=good)], [], boards)
    expect(has(f, "tb", "board t_beam_1w", "board default", "It moved to default_16MB.csv"),
           "a moved board back on the 4 MB default FAILS")
    n, f = run([env("rc32", board="top_board", flags=good)], [], boards)
    expect(f == [], "the macro on another board already on default_16MB.csv is clean")
    n, f = run([env("odd", board="eight_board", table="default_8MB.csv", flags=good)], [], boards)
    expect(has(f, "odd", "-D OFFBAND_16MB_TABLE", "default_8MB.csv", "expects default_16MB.csv"),
           "the macro on a board that isn't on default_16MB.csv FAILS")

    print("HELD: reported, not failed, and never stale")
    notes = []
    n, f = run([env("ind", board="eight_board", table="default.csv")], ["ind"], boards,
               held={"ind": "#2309"}, notes=notes)
    expect(f == [] and len(notes) == 1 and "#2309" in notes[0] and "spans 4 MB" in notes[0],
           "a held env with its problem is reported with its issue, not failed")
    n, f = run([env("ind", board="eight_board", table="default_8MB.csv")], ["ind"], boards,
               held={"ind": "#2309"})
    expect(has(f, "ind", "#2309", "Remove the hold"), "a held env that is now clean FAILS")
    n, f = run([env("g3", table="default_16MB.csv")], ["g3"], boards, held={"gone": "#1"})
    expect(has(f, "gone", "no such env"), "a hold for an env that no longer exists FAILS")
    n, f = run([env("ind", board="eight_board", table="default.csv")], ["ind"], boards,
               held={"other": "#1", "ind": "#2309"})
    expect(has(f, "other", "no such env") and not has(f, "ind:"),
           "one hold's problem doesn't hide another's")
    expect(all(v.startswith("#") for v in chk.HELD.values()), "every HELD entry names an issue")

    print("ExpectedTable.h's 16 MB layout")
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    with open(os.path.join(root, "src", "helpers", "esp32", "ExpectedTable.h"), encoding="utf-8") as fh:
        hdr = fh.read()
    expect(chk.compare_16mb_header(hdr) == [], "the repo's header matches default_16MB.csv")
    f = chk.compare_16mb_header(hdr.replace("0x640000", "0x600000"))
    expect(len(f) == 1 and "app0 size" in f[0], "a changed app size in the header alone FAILS")
    f = chk.compare_16mb_header(hdr.replace("kDefault16MBSpiffsSize", "kOther"))
    expect(len(f) == 1 and "could not read" in f[0], "a missing constant FAILS, not passes")

    print("TABLE_FLASH: every entry is a whole number of MB, at least 4")
    expect(all(v % (1 << 20) == 0 and v >= (4 << 20) for v in chk.TABLE_FLASH.values()),
           "TABLE_FLASH values are sane")
    expect(all(t in chk.TABLE_FLASH for t in chk.PLATFORM_BOARD_PARTITIONS.values()),
           "every PLATFORM_BOARD_PARTITIONS table is in TABLE_FLASH")

    if FAILURES:
        print("\n%d failure(s)." % len(FAILURES))
        return 1
    print("\nall passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
