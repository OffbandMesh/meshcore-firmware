"""#2882: the Offband screen set and the full joystick on the GAT562 30S companions.

The screen set (OFFBAND_SCREEN_UI) gives the kit an inbox, conversations and the joystick
keyboard. It is set per env, so an edit that drops the line would ship the stock pages
without any build failing. The other 30S roles have no messaging UI and must not carry it.

All six controls are wired to ground, so each needs a pull-up. The board code sets one, and
MomentaryButton::begin() sets the pin again when the UI starts: a button built with its
pull-up flag off takes the pull-up away.

Run: python scripts/test_gat562_30s_screens.py
"""

import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_l1_screen_set import FLAG, FLAG_ANY, all_sections  # noqa: E402

VARIANT = Path(__file__).resolve().parent.parent / "variants" / "gat562_30s_mesh_kit"
COMPANIONS = ["env:GAT562_30S_Mesh_Kit_companion_radio_usb",
              "env:GAT562_30S_Mesh_Kit_companion_radio_ble"]
BUTTONS = {
    "user_btn": "PIN_USER_BTN",
    "back_btn": "PIN_BACK_BTN",
    "joystick_up": "JOYSTICK_UP",
    "joystick_down": "JOYSTICK_DOWN",
    "joystick_left": "JOYSTICK_LEFT",
    "joystick_right": "JOYSTICK_RIGHT",
}
FIVE_WAY = re.compile(r"#if\s+OFFBAND_SCREEN_UI\s*\n\s*#define\s+UI_JOYSTICK_5WAY\s+1\s*\n\s*#endif")


def _read(name):
    return (VARIANT / name).read_text(encoding="utf-8")


def missing_screens(ini):
    """The companion sections that do not turn the screen set on."""
    s = all_sections(ini)
    return [c for c in COMPANIONS if c not in s or not FLAG.search(s[c])]


def stray_screens(ini):
    """Any other section that turns it on, in any form. A base section reaches every role."""
    return [h for h, b in all_sections(ini).items() if h not in COMPANIONS and FLAG_ANY.search(b)]


def button_problems(cpp):
    """Buttons that are missing, on the wrong pin, not active-low, or without a pull-up."""
    code = re.sub(r"//.*", "", cpp)
    bad = []
    for name, pin in BUTTONS.items():
        m = re.search(rf"\bMomentaryButton\s+{name}\s*\(([^)]*)\)\s*;", code)
        args = [a.strip() for a in m.group(1).split(",")] if m else []
        # (pin, long_press_ms, active_low, pull, multiclick)
        if len(args) != 5 or args[0] != pin or args[2] != "true" or args[3] != "true":
            bad.append(name)
    return bad


# ---- positive ------------------------------------------------------------------------

def test_both_companions_set_the_screen_set():
    assert not missing_screens(_read("platformio.ini")), missing_screens(_read("platformio.ini"))


def test_no_other_section_sets_it():
    assert not stray_screens(_read("platformio.ini")), stray_screens(_read("platformio.ini"))


def test_all_six_controls_have_a_button_with_a_pull_up():
    assert not button_problems(_read("target.cpp")), button_problems(_read("target.cpp"))


def test_the_header_turns_on_the_5way_input_with_the_screen_set():
    h = _read("target.h")
    assert FIVE_WAY.search(h), "target.h must define UI_JOYSTICK_5WAY only under OFFBAND_SCREEN_UI"
    for name in BUTTONS:
        assert re.search(rf"^\s*extern\s+MomentaryButton\s+{name}\s*;", h, re.MULTILINE), name


# ---- negative ------------------------------------------------------------------------

def test_negative_a_dropped_or_commented_flag_is_caught():
    ini = _read("platformio.ini")
    for repl in ("", "  ; -D OFFBAND_SCREEN_UI=1"):
        mutated = re.sub(r"^\s*-D\s+OFFBAND_SCREEN_UI=1\b", repl, ini, flags=re.MULTILINE)
        assert missing_screens(mutated) == COMPANIONS, repr(repl)


def test_negative_a_flag_in_the_base_section_is_caught():
    ini = _read("platformio.ini")
    mutated = ini.replace("[GAT562_30S_Mesh_Kit]\n", "[GAT562_30S_Mesh_Kit]\nx =\n  -DOFFBAND_SCREEN_UI\n", 1)
    assert mutated != ini
    assert "GAT562_30S_Mesh_Kit" in stray_screens(mutated)


def test_negative_a_button_without_its_pull_up_is_caught():
    cpp = "\n".join(f"MomentaryButton {n}({p}, 1000, true, true, false);" for n, p in BUTTONS.items())
    assert button_problems(cpp) == []
    off = cpp.replace("user_btn(PIN_USER_BTN, 1000, true, true", "user_btn(PIN_USER_BTN, 1000, true, false")
    assert button_problems(off) == ["user_btn"]


def test_negative_a_missing_commented_or_swapped_button_is_caught():
    cpp = "\n".join(f"MomentaryButton {n}({p}, 1000, true, true, false);" for n, p in BUTTONS.items())
    assert button_problems(cpp.replace("MomentaryButton joystick_up", "// MomentaryButton joystick_up")) == ["joystick_up"]
    assert button_problems(cpp.replace("joystick_down(JOYSTICK_DOWN", "joystick_down(JOYSTICK_UP")) == ["joystick_down"]


if __name__ == "__main__":
    failures = 0
    for name, fn in sorted(globals().items()):
        if name.startswith("test_") and callable(fn):
            try:
                fn()
                print(f"PASS {name}")
            except AssertionError as e:
                failures += 1
                print(f"FAIL {name}: {e}")
    print(f"\n{failures} failure(s)")
    sys.exit(1 if failures else 0)
