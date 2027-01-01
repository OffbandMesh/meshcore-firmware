#!/usr/bin/env python3
"""No log line gives a tap or key position while a password is typed (#2937).

Diag builds log where a finger lands and which key is pressed. On the bench of 2026-12-31
that included the taps on a Wi-Fi password's keyboard, so the log could have been read back
into the password. Every such line must check inputLogQuiet() (InputLog.h), and UITask must
set it before each place input is read.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DIRS = ["examples/companion_radio/ui-gui", "src/helpers/gui"]
UITASK = "examples/companion_radio/ui-gui/UITask.cpp"
TOUCH = "src/helpers/gui/hw/Gt911Touch.cpp"

# What a position looks like in a log format: an x,y pair, or a key's row and column.
POSITION = re.compile(r'mesh_log_line\(\s*\w+,\s*"\[gui\][^"]*(?:raw=%u,%u|%u,%u ->|last=%u,%u|row=%u col=%u|net=%d,%d)')
SETS = "inputLogQuiet() = _shell.typingSecret();"


def _uncommented(text):
    return re.sub(r"//[^\n]*", "", text)


def failures(files):
    out = []
    for name, text in files.items():
        code = _uncommented(text)
        for m in POSITION.finditer(code):
            # The check is in the few lines before it, or in the statement itself.
            end = code.index(";", m.end())
            around = "\n".join(code[: m.start()].split("\n")[-8:]) + code[m.start():end]
            if "inputLogQuiet()" not in around:
                line = code.count("\n", 0, m.start()) + 1
                out.append("%s:%d logs a tap or key position without checking inputLogQuiet(): a password "
                           "typed then can be read back from the log" % (name, line))
    # The last position is logged every 30 s, which can be after the password's sheet closed.
    touch = _uncommented(files.get(TOUCH, ""))
    for m in re.finditer(r"_stats\.last_x\s*=\s*p->x;", touch):
        if "if (!offband::gui::inputLogQuiet())" not in "\n".join(touch[: m.start()].split("\n")[-2:]):
            out.append("%s keeps a tap's position without checking inputLogQuiet(), so it is logged later" % TOUCH)
    task = _uncommented(files.get(UITASK, ""))
    loop = task[task.find("void UITask::loop()"):]
    for reads in ("pollKeys(now);", "lvglLoop();"):
        at = loop.find(reads)
        if at < 0 or SETS not in "\n".join(loop[:at].split("\n")[-3:]):
            out.append("%s: inputLogQuiet() isn't set from typingSecret() just before %s" % (UITASK, reads))
    return out


def _real():
    return {p.relative_to(ROOT).as_posix(): p.read_text(encoding="utf-8")
            for d in DIRS for p in sorted((ROOT / d).rglob("*.cpp"))}


def _with(name, old, new):
    files = _real()
    assert old in files[name], "%s no longer has: %s" % (name, old)
    files[name] = files[name].replace(old, new)
    return failures(files)


PORT = "src/helpers/gui/hw/LvglPort.cpp"
KEYS = "src/helpers/gui/hw/Tca8418Keyboard.cpp"


def test_the_real_tree_passes():
    got = failures(_real())
    assert not got, "\n".join(got)


def test_the_real_tree_has_the_lines_this_looks_for():
    found = sum(len(POSITION.findall(_uncommented(t))) for t in _real().values())
    assert found >= 5, "only %d position lines found: a format changed, so this check sees less" % found


def test_negative_a_tap_logged_unchecked_is_caught():
    assert _with(PORT, "s_logged < 30 && !inputLogQuiet()", "s_logged < 30")


def test_negative_a_drag_logged_unchecked_is_caught():
    assert _with(PORT, "s_drag_lines >= kDragMaxLines || inputLogQuiet()", "s_drag_lines >= kDragMaxLines")


def test_negative_a_tap_during_a_refresh_logged_unchecked_is_caught():
    assert _with(PORT, "(!s_queue.empty() || dropped) && !inputLogQuiet()", "!s_queue.empty() || dropped")


def test_negative_a_key_logged_unchecked_is_caught():
    assert _with(KEYS, "s_logged >= 100 || inputLogQuiet()", "s_logged >= 100")


def test_negative_a_tap_kept_for_a_later_line_is_caught():
    got = _with(TOUCH, "if (!offband::gui::inputLogQuiet()) {", "{")
    assert any("it is logged later" in f for f in got), got


def test_negative_a_loop_that_never_sets_it_is_caught():
    assert len(_with(UITASK, SETS, "")) == 2


if __name__ == "__main__":
    n_fail = 0
    for name, fn in sorted(globals().items()):
        if name.startswith("test_") and callable(fn):
            try:
                fn()
                print("PASS " + name)
            except AssertionError as e:
                n_fail += 1
                print("FAIL %s: %s" % (name, e))
    print("\n%d failure(s)" % n_fail)
    sys.exit(1 if n_fail else 0)
