"""#2846: the Offband screen set on the Wio Tracker L1 and L1 Pro 1W companions.

The screen set (OFFBAND_SCREEN_UI) is what gives these boards an inbox, threads and the
joystick keyboard (#2838). It is set per env, so a new companion env, or an edit that
drops the line, would ship the stock pages without any build failing. The E-ink L1 builds
from the same variant folder and is out of scope (#2838 §2), and the non-companion roles
have no UI task at all, so those must NOT carry it.

The 5-way joystick input (UI_JOYSTICK_5WAY, #2845) is defined in each L1 target.h only
under the screen set, which is what keeps the E-ink L1's input as it was.

Run: python scripts/test_l1_screen_set.py
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
L1 = ROOT / "variants" / "wio-tracker-l1"
L1_1W = ROOT / "variants" / "wio-tracker-l1-1w"
EINK = ROOT / "variants" / "wio-tracker-l1-eink"

FLAG = re.compile(r"^\s*-D\s+OFFBAND_SCREEN_UI=1\b", re.MULTILINE)
# Any form that would turn it on: -DX, -D X, -D X=1, -D X = 1. Used where it must be absent.
FLAG_ANY = re.compile(r"^\s*-D\s*OFFBAND_SCREEN_UI\b", re.MULTILINE)

ON = {
    L1: ["WioTrackerL1_companion_radio_usb", "WioTrackerL1_companion_radio_ble"],
    L1_1W: ["WioTrackerL1_1W_companion_radio_usb", "WioTrackerL1_1W_companion_radio_ble"],
}
# The 1W diag twins extend the companion envs and inherit their build_flags.
INHERITS = {
    "WioTrackerL1_1W_companion_radio_usb_diag": "WioTrackerL1_1W_companion_radio_usb",
    "WioTrackerL1_1W_companion_radio_ble_diag": "WioTrackerL1_1W_companion_radio_ble",
}


def all_sections(text):
    """{header: body} for EVERY section of an ini's text, base sections included. A header
    is a whole line that starts with '['; a bracket anywhere else is part of a body."""
    out = {}
    parts = re.split(r"^\[([^\]\n]+)\][ \t]*$", text, flags=re.MULTILINE)
    for i in range(1, len(parts), 2):
        out[parts[i].strip()] = parts[i + 1]
    return out


def sections(text):
    """{name: body} for every [env:name] section."""
    return {h[4:]: b for h, b in all_sections(text).items() if h.startswith("env:")}


def flag_on(text, env):
    body = sections(text).get(env)
    assert body is not None, f"[env:{env}] is missing"
    return bool(FLAG.search(body))


def _ini(folder):
    return (folder / "platformio.ini").read_text()


# ---- positive ------------------------------------------------------------------------

def test_the_four_companion_envs_set_the_screen_set():
    for folder, envs in ON.items():
        text = _ini(folder)
        for env in envs:
            assert flag_on(text, env), f"[env:{env}] must set -D OFFBAND_SCREEN_UI=1"


def test_the_1w_diag_twins_inherit_it():
    text = _ini(L1_1W)
    for twin, parent in INHERITS.items():
        body = sections(text).get(twin)
        assert body is not None, f"[env:{twin}] is missing"
        assert f"extends = env:{parent}" in body, f"[env:{twin}] must extend {parent}"
        assert f"${{env:{parent}.build_flags}}" in body, f"[env:{twin}] must keep {parent}'s flags"


def test_each_l1_target_gates_the_5way_input_on_the_screen_set():
    for folder in (L1, L1_1W):
        h = (folder / "target.h").read_text()
        m = re.search(r"#if\s+OFFBAND_SCREEN_UI\s*\n\s*#define\s+UI_JOYSTICK_5WAY\s+1\s*\n\s*#endif", h)
        assert m, f"{folder.name}/target.h must define UI_JOYSTICK_5WAY only under OFFBAND_SCREEN_UI"


# ---- negative ------------------------------------------------------------------------

def _only_the_four(folder):
    """Every section of `folder`'s ini other than its named companion envs, in any form.
    Base sections count: a flag there reaches every env that extends them."""
    allowed = {f"env:{e}" for e in ON.get(folder, [])}
    return [h for h, b in all_sections(_ini(folder)).items() if h not in allowed and FLAG_ANY.search(b)]


def test_the_eink_l1_does_not_get_it():
    bad = _only_the_four(EINK)
    assert not bad, f"out of scope for #2838, must not set it: {bad}"


def test_no_other_section_sets_it():
    # Non-companion roles have no UI task, and a base section would hand it to all of them.
    for folder in (L1, L1_1W):
        bad = _only_the_four(folder)
        assert not bad, f"{folder.name}: only the companion envs may set it: {bad}"


def test_negative_a_base_section_flag_is_caught():
    text = _ini(L1)
    mutated = text.replace("[WioTrackerL1]\n", "[WioTrackerL1]\n; x\nbuild_flags =\n  -DOFFBAND_SCREEN_UI\n", 1)
    assert mutated != text, "the mutation must change the file"
    hits = [h for h, b in all_sections(mutated).items()
            if not h.startswith("env:WioTrackerL1_companion") and FLAG_ANY.search(b)]
    assert "WioTrackerL1" in hits, "a flag in the base section must be caught, in any form"


def test_negative_a_bracket_inside_a_body_does_not_cut_it():
    text = "[env:a]\nbuild_src_filter =\n  +<[x]>\n  -D OFFBAND_SCREEN_UI=1\n[env:b]\n"
    assert FLAG.search(sections(text)["a"]), "a '[' inside a body must not end the section"


def test_negative_a_dropped_flag_is_caught():
    text = _ini(L1)
    env = ON[L1][1]
    mutated = re.sub(r"^\s*-D\s+OFFBAND_SCREEN_UI=1\b.*\n", "", text, count=2, flags=re.MULTILINE)
    assert not flag_on(mutated, env), "the check must fail when the line is removed"


def test_negative_a_commented_out_flag_is_caught():
    text = _ini(L1_1W)
    env = ON[L1_1W][0]
    mutated = text.replace("  -D OFFBAND_SCREEN_UI=1", "  ; -D OFFBAND_SCREEN_UI=1", 1)
    assert not flag_on(mutated, env), "a commented-out flag must not count"


def test_negative_an_unconditional_5way_define_is_caught():
    h = (L1 / "target.h").read_text()
    mutated = re.sub(r"#if\s+OFFBAND_SCREEN_UI\s*\n(\s*#define\s+UI_JOYSTICK_5WAY\s+1\s*\n)\s*#endif\n",
                     r"\1", h, count=1)
    assert mutated != h, "the mutation must change the file"
    assert not re.search(r"#if\s+OFFBAND_SCREEN_UI\s*\n\s*#define\s+UI_JOYSTICK_5WAY", mutated)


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
