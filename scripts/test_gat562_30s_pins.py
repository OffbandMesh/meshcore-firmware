"""Pin guard for variants/gat562_30s_mesh_kit (#2850).

The variant shipped with PIN_GPS_EN on 33, which is the buzzer. GPS off left the
receiver powered, and GPS on held the buzzer pin high. Nothing caught it: the image
builds, and the GPS gets a fix because the RAK slot search had already powered it.
The pins below were measured on a unit (#2836).
Run: python scripts/test_gat562_30s_pins.py
  or python -m pytest scripts/test_gat562_30s_pins.py -q
"""
import re
import sys
from pathlib import Path

VARIANT = Path(__file__).resolve().parent.parent / "variants" / "gat562_30s_mesh_kit"
HEADER = (VARIANT / "variant.h").read_text(encoding="utf-8")
INI = (VARIANT / "platformio.ini").read_text(encoding="utf-8")

GPS_POWER = 34
BUZZER = 33
BUTTONS = {"PIN_BUTTON1": 9, "PIN_BUTTON2": 28, "PIN_BUTTON3": 4,
           "PIN_BUTTON4": 30, "PIN_BUTTON5": 31, "PIN_BUTTON6": 26}


def define(header, name):
    found = re.findall(r"^\s*#define\s+%s\s+\(?(\d+)\)?" % name, header, re.M)
    assert len(found) == 1, f"{name} must be defined once, as a number, in variant.h"
    return int(found[0])


def flags(ini):
    """Every -D flag that isn't commented out, as (name, value or None)."""
    code = "\n".join(line.split(";", 1)[0] for line in ini.splitlines()
                     if not line.lstrip().startswith("#"))
    return re.findall(r"-D\s*([A-Za-z_]\w*)(?:=(\S+))?", code)


def problems(header, ini):
    out = []
    gps = define(header, "PIN_GPS_EN")
    buzzers = {int(v) for n, v in flags(ini) if n == "PIN_BUZZER"}
    if gps != GPS_POWER:
        out.append(f"PIN_GPS_EN is {gps}, but GPS power is on {GPS_POWER}")
    if buzzers != {BUZZER}:
        out.append(f"PIN_BUZZER is {sorted(buzzers)}, but the buzzer is on {BUZZER}")
    if gps in buzzers:
        out.append(f"PIN_GPS_EN and PIN_BUZZER are both {gps}")
    names = {n for n, _ in flags(ini)}
    if "RAK_BOARD" in names:
        out.append("RAK_BOARD is set: it turns on the GPS slot search, which drives button pins")
    for name in ("PIN_GPS_EN", "GPS_EN"):
        if name in names:
            out.append(f"{name} is set in platformio.ini, which overrides variant.h")
    for name, pin in BUTTONS.items():
        if define(header, name) != pin:
            out.append(f"{name} is {define(header, name)}, measured on {pin}")
    return out


def test_the_variant_matches_the_measured_pins():
    assert problems(HEADER, INI) == []


def swap(text, old, new):
    changed = text.replace(old, new, 1)
    assert changed != text, f"test is stale: {old!r} not found"
    return changed


def test_gps_enable_back_on_the_buzzer_is_caught():
    bad = re.sub(r"(#define\s+PIN_GPS_EN\s+)\(34\)", r"\g<1>(33)", HEADER)
    assert bad != HEADER
    assert any("both 33" in p for p in problems(bad, INI))


def test_rak_board_coming_back_is_caught():
    bad = swap(INI, "  -D RAK_4631\n", "  -D RAK_4631\n  -D RAK_BOARD\n")
    assert any("RAK_BOARD" in p for p in problems(HEADER, bad))


def test_a_flag_overriding_the_header_is_caught():
    bad = swap(INI, "  -D RAK_4631\n", "  -D RAK_4631\n  -D PIN_GPS_EN=33\n")
    assert any("overrides variant.h" in p for p in problems(HEADER, bad))


def test_a_buzzer_moved_onto_the_gps_pin_is_caught():
    bad = swap(INI, "-D PIN_BUZZER=33", "-D PIN_BUZZER=34")
    assert any("both 34" in p for p in problems(HEADER, bad))


def test_a_commented_out_flag_is_not_a_flag():
    assert flags("  ; -D RAK_BOARD\n") == []
    assert flags("  # -D RAK_BOARD\n") == []
    assert flags("  -D RAK_BOARD\n") == [("RAK_BOARD", "")]


if __name__ == "__main__":
    failed = 0
    for name, fn in sorted(globals().items()):
        if name.startswith("test_") and callable(fn):
            try:
                fn()
                print("  ok  ", name)
            except AssertionError as e:
                failed += 1
                print("  FAIL", name, e)
    sys.exit(1 if failed else 0)
