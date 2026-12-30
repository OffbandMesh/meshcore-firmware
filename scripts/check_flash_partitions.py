#!/usr/bin/env python3
"""Offband #2900: an ESP32 board with more than 4 MB of flash builds on a table sized for it.

Why this exists
---------------
A board JSON that declares 16 MB of flash but names no partition table builds on the
ESP32 core's 4 MB default: two 1.25 MB app slots, with the rest of the chip unused.
Nothing fails until an image outgrows 1.25 MB, and then it fails as a link overflow
that reads like code bloat. The Station G2, the Station G3 and the LilyGo T-Beam 1W
were all on the 4 MB default, and none of their repeaters could be built (#2900).

The opposite mistake is worse: a table larger than the flash writes partitions past
the end of the chip.

What it checks
--------------
Every env named in .github/release-envs.txt or in ci.yml, on an ESP32 platform, whose
flash is larger than 4 MB, must resolve a partition table that spans exactly its flash:
board_build.partitions on the env, else build.partitions or build.arduino.partitions
in the repo's boards/<board>.json, the order the Arduino builder reads them, else
PLATFORM_BOARD_PARTITIONS for a board the platform package supplies. No table at all means the 4 MB default, and FAILS. A table not in
TABLE_FLASH FAILS, naming it, so a new table can't slip past by being unknown. An env
in HELD is printed with its issue instead of failing, and a hold that is no longer
needed FAILS.

The boards in MOVED_16MB_BOARDS changed table in #2900, so a unit OTA-updated from an
older image is still on the 4 MB default. Every env on those boards, shipped or not, must
be on default_16MB.csv and define OFFBAND_16MB_TABLE, which tells the firmware what it
should find at boot and warns when it doesn't (ExpectedTable.h). And any env that defines
the macro must be on default_16MB.csv, or the firmware would report a wrong table as old.
ExpectedTable.h's copy of the layout must match DEFAULT_16MB_LAYOUT below.

4 MB boards are check_4mb_partitions.py's job (#2298), and this script skips them.

Run from the repo root:  python scripts/check_flash_partitions.py
Exit: 0 clean, 1 on any finding, 2 if the config could not be read.
"""

import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_4mb_partitions as base  # noqa: E402  (shared config readers, #2298)

# How much flash each partition table spans: the end of its last partition. Measured
# from framework-arduinoespressif32/tools/partitions/*.csv and the repo's own tables,
# not taken from the file names.
TABLE_FLASH = {
    "default.csv": 4 << 20,
    "min_spiffs.csv": 4 << 20,
    "huge_app.csv": 4 << 20,
    "no_ota.csv": 4 << 20,
    "offband_4MB.csv": 4 << 20,
    "max_app_4MB.csv": 4 << 20,
    "default_8MB.csv": 8 << 20,
    "max_app_8MB.csv": 8 << 20,
    "default_16MB.csv": 16 << 20,
    "large_spiffs_16MB.csv": 16 << 20,
    "app3M_fat9M_16MB.csv": 16 << 20,
}

DEFAULT = "(board default: the core's 4 MB default.csv)"

# Envs known to be on a table smaller than their flash, each with the open issue that
# decides it. A held env is reported, not failed. A hold whose env is now clean, or no
# longer exists, FAILS, so a fixed board can't keep a stale exemption.
HELD = {
    # 8 MB board on the 4 MB default.csv since upstream's port; built in CI, not shipped.
    "SenseCapIndicator-ESPNow_comp_radio_usb": "#2309",
}

# #2900: the boards that moved from the 4 MB default to default_16MB.csv, by board id.
MOVED_16MB_BOARDS = {"station-g2", "station-g3-esp32", "t_beam_1w"}
MACRO_16MB = "OFFBAND_16MB_TABLE"
TABLE_16MB = "default_16MB.csv"

# default_16MB.csv as framework-arduinoespressif32/tools/partitions ships it:
# app0 size, spiffs offset, spiffs size. Read from the file, not assumed. The platform
# package isn't installed in config-lint, so the layout is recorded here.
DEFAULT_16MB_LAYOUT = (0x640000, 0xC90000, 0x360000)

# build.partitions from each platform-supplied board's JSON, for the boards in
# check_4mb_partitions.PLATFORM_BOARD_FLASH that have more than 4 MB. config-lint
# doesn't install platforms, so their JSON isn't there to read. Read from
# espressif32@6.11.0's boards/*.json, not assumed; every installed version agrees.
PLATFORM_BOARD_PARTITIONS = {
    "esp32-s3-devkitc-1": "default_8MB.csv",
    "heltec_wifi_lora_32_V2": "default_8MB.csv",
    "seeed_xiao_esp32s3": "default_8MB.csv",
}


def repo_board_partitions(board, boards_dir):
    path = os.path.join(boards_dir, board + ".json")
    if not os.path.isfile(path):
        return None
    with open(path, encoding="utf-8") as fh:
        build = json.load(fh).get("build", {})
    # The Arduino builder's own order (tools/platformio-build.py): build.partitions,
    # then build.arduino.partitions. The Heltec V4's JSON uses the second.
    return build.get("partitions") or build.get("arduino", {}).get("partitions")


def table_of(opts, boards_dir, platform_tables):
    own = base.option(opts.get("board_build.partitions"))
    if own:
        return os.path.basename(own)
    board = base.option(opts.get("board"))
    from_json = repo_board_partitions(board, boards_dir) or platform_tables.get(board)
    return os.path.basename(from_json) if from_json else None


def evaluate(config, wanted, boards_dir, platform_map=None, platform_tables=None,
             held=None, notes=None):
    """Return (checked, findings) for a `pio project config --json-output` list.

    held: env -> issue, the envs reported instead of failed (default HELD).
    notes: a list to receive one line per held env that still has its problem.
    """
    platform_map = base.PLATFORM_BOARD_FLASH if platform_map is None else platform_map
    platform_tables = PLATFORM_BOARD_PARTITIONS if platform_tables is None else platform_tables
    held = HELD if held is None else held
    seen_held = set()
    envs = {s[4:]: dict(o) for s, o in config if s.startswith("env:")}
    findings, checked = [], 0
    for name in sorted(envs):
        opts = envs[name]
        board = base.option(opts.get("board"))
        defines = base.build_flag_tokens(
            [base.flatten(opts.get("build_flags")), base.flatten(opts.get("build_src_flags"))])
        moved = board in MOVED_16MB_BOARDS
        if not moved and MACRO_16MB not in defines:
            continue
        table = table_of(opts, boards_dir, platform_tables)
        if moved and MACRO_16MB not in defines:
            findings.append(
                "%s: board %s moved to %s in #2900, so build_flags needs -D %s, or a unit "
                "still on the old table after an OTA goes unreported." % (
                    name, board, TABLE_16MB, MACRO_16MB))
        if table != TABLE_16MB:
            findings.append(
                "%s: %s on %s. %s (#2900)." % (
                    name, ("board " + board) if moved else ("-D " + MACRO_16MB),
                    table or DEFAULT,
                    ("It moved to " + TABLE_16MB) if moved else
                    ("The macro means the build expects " + TABLE_16MB)))
    for name in sorted(wanted):
        opts = envs.get(name)
        if opts is None or not base.is_esp32(opts.get("platform")):
            continue
        size = base.flash_size(opts, boards_dir, platform_map)
        if size is None:
            findings.append(
                "%s: flash size of board '%s' is unknown. Add it to PLATFORM_BOARD_FLASH "
                "in check_4mb_partitions.py, from the platform's boards/%s.json." % (
                    name, base.option(opts.get("board")), base.option(opts.get("board"))))
            continue
        try:
            nbytes = base.size_bytes(size)
        except ValueError:
            findings.append("%s: flash size '%s' could not be read." % (name, size))
            continue
        if nbytes <= base.FOUR_MB_BYTES:
            continue
        checked += 1
        table = table_of(opts, boards_dir, platform_tables)
        if table is None:
            problem = ("%s: %d MB of flash on %s, so its app slot is 1.25 MB. Set "
                       "board_build.partitions to a %d MB table (#2900)." % (
                           name, nbytes >> 20, DEFAULT, nbytes >> 20))
        elif TABLE_FLASH.get(table) is None:
            problem = ("%s: partition table %s is not in TABLE_FLASH in this script. Add "
                       "it, with the end of its last partition." % (name, table))
        elif TABLE_FLASH[table] != nbytes:
            problem = ("%s: %d MB of flash on %s, which spans %d MB. The table must span "
                       "the flash exactly (#2900)." % (
                           name, nbytes >> 20, table, TABLE_FLASH[table] >> 20))
        else:
            problem = None
        if name in held:
            seen_held.add(name)
            if problem is None:
                findings.append(
                    "%s: held for %s, but its table now spans its flash. Remove the hold "
                    "from HELD." % (name, held[name]))
            elif notes is not None:
                notes.append("HELD  %s (%s)" % (problem, held[name]))
        elif problem:
            findings.append(problem)
    for name in sorted(set(held) - seen_held):
        if name not in envs:
            findings.append("%s: held for %s, but no such env exists. Remove the hold from "
                            "HELD." % (name, held[name]))
    return checked, findings


def header_16mb_layout(header_text):
    """kDefault16MB{AppSize,SpiffsOffset,SpiffsSize} from ExpectedTable.h."""
    def grab(name):
        m = re.search(r"\b%s\s*=\s*(0x[0-9A-Fa-f]+|\d+)" % name, header_text)
        if not m:
            raise ValueError("%s not found in ExpectedTable.h" % name)
        return int(m.group(1), 0)
    return (grab("kDefault16MBAppSize"), grab("kDefault16MBSpiffsOffset"),
            grab("kDefault16MBSpiffsSize"))


def compare_16mb_header(header_text):
    """Findings when ExpectedTable.h's 16 MB layout differs from default_16MB.csv's."""
    try:
        h = header_16mb_layout(header_text)
    except ValueError as exc:
        return ["could not read the 16 MB layout: %s" % exc]
    names = ("app0 size", "spiffs offset", "spiffs size")
    return ["%s: %s has %#x, ExpectedTable.h says %#x. They must match (#2900)." % (
        n, TABLE_16MB, a, b) for n, a, b in zip(names, DEFAULT_16MB_LAYOUT, h) if a != b]


def main():
    try:
        config = base.load_config()
    except (base.subprocess.CalledProcessError, OSError, ValueError) as exc:
        out = getattr(exc, "output", b"")
        if isinstance(out, bytes):
            out = out.decode("utf-8", "replace")
        print("ERROR: could not read PlatformIO config:\n%s" % (out or exc))
        return 2
    try:
        release_text = base.read_text(".github", "release-envs.txt")
        ci_text = base.read_text(".github", "workflows", "ci.yml")
        header_text = base.read_text("src", "helpers", "esp32", "ExpectedTable.h")
    except OSError as exc:
        print("ERROR: %s" % exc)
        return 2
    names = {s[4:] for s, _ in config if s.startswith("env:")}
    wanted = base.shipped_envs(release_text) | base.ci_envs(ci_text, names)
    notes = []
    checked, findings = evaluate(config, wanted, os.path.join(base.ROOT, "boards"), notes=notes)
    findings += compare_16mb_header(header_text)
    for n in notes:
        print(n)
    if findings:
        for f in findings:
            print("FAIL  " + f)
        print("%d finding(s)." % len(findings))
        return 1
    if checked == 0:
        print("FAIL: no shipped or CI ESP32 env with more than 4 MB of flash found, "
              "so nothing was checked.")
        return 1
    print("OK: %d shipped or CI ESP32 env(s) over 4 MB checked; %d use a table that spans "
          "their flash, %d held." % (checked, checked - len(notes), len(notes)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
