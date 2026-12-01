"""Every scrolling GUI list can be dragged (#1764; the rule from #1786).

Two ways a list was built that LVGL will not scroll, both found on a bench:

1. Scrollable but not clickable. LVGL starts a drag only on an object its hit test
   finds, and the hit test skips anything not clickable, so a drag that begins on a
   read-only part of a list moves nothing (#1671, Settings pages; #1764, T-Deck).
   A list is made scrollable with makeScrollable() or scrollBody()
   (src/helpers/gui/ScrollBody.h), which set both flags, never with a bare
   lv_obj_add_flag(..., LV_OBJ_FLAG_SCROLLABLE).

2. Content placed with lv_obj_set_flex_align(..., LV_FLEX_ALIGN_END or CENTER) on a
   scrolling list. Once it overflows, LVGL places it above the top edge, where its
   scroll range never reaches (#1786). A list that rests on its bottom edge uses
   bottomStack() (src/helpers/gui/BottomStack.h).

Run: python scripts/test_gui_scroll_lists.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GUI = ROOT / "examples" / "companion_radio" / "ui-gui"

BARE_FLAG = re.compile(r"lv_obj_add_flag\(\s*([^,()]+?)\s*,([^;]*)\)\s*;")
MADE_SCROLLABLE = re.compile(r"\b(?:makeScrollable|scrollBody)\(\s*([^,()]+?)\s*\)")
ASSIGNED_BODY = re.compile(r"([\w>.-]+)\s*=\s*(?:scrollBody|pageBody)\(")
FLEX_ALIGN = re.compile(r"lv_obj_set_flex_align\(\s*([^,()]+?)\s*,\s*(LV_FLEX_ALIGN_\w+)")
# bottomStack() re-places an overflowing list from the top, so an END set before it is sound.
BOTTOM_STACKED = re.compile(r"\bbottomStack\(\s*([^,()]+?)\s*\)")
OVERFLOWS_UPWARD = {"LV_FLEX_ALIGN_END", "LV_FLEX_ALIGN_CENTER"}


def failures(files):
    out = []
    for name, text in files.items():
        code = re.sub(r"//[^\n]*", "", text)
        scrolling = set()
        for m in BARE_FLAG.finditer(code):
            if "LV_OBJ_FLAG_SCROLLABLE" in m.group(2):
                line = code.count("\n", 0, m.start()) + 1
                if "LV_OBJ_FLAG_CLICKABLE" not in m.group(2):
                    out.append("%s:%d makes %s scrollable but not clickable: a drag that starts on a "
                               "read-only part won't scroll it; use makeScrollable()" % (name, line, m.group(1)))
                scrolling.add(m.group(1))
        scrolling |= {m.group(1) for m in MADE_SCROLLABLE.finditer(code)}
        scrolling |= {m.group(1) for m in ASSIGNED_BODY.finditer(code)}
        stacked = {m.group(1) for m in BOTTOM_STACKED.finditer(code)}
        for m in FLEX_ALIGN.finditer(code):
            if m.group(1) in scrolling and m.group(1) not in stacked and m.group(2) in OVERFLOWS_UPWARD:
                line = code.count("\n", 0, m.start()) + 1
                out.append("%s:%d places the scrolling list %s with %s: its overflow goes above the top "
                           "edge, out of reach; use bottomStack()" % (name, line, m.group(1), m.group(2)))
    return out


def _real():
    return {p.name: p.read_text(encoding="utf-8") for p in sorted(GUI.glob("*.cpp"))}


def test_the_real_tree_passes():
    got = failures(_real())
    assert not got, "\n".join(got)


def test_the_real_tree_has_lists_to_check():
    # The check means nothing if it no longer recognizes how lists are built.
    code = "".join(_real().values())
    assert len(MADE_SCROLLABLE.findall(code)) >= 6, "the GUI no longer builds lists with makeScrollable()"


def test_negative_scrollable_without_clickable_is_caught():
    files = {"a.cpp": "void x() { lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE); }"}
    assert any("not clickable" in f for f in failures(files))


def test_negative_bottom_placement_of_a_scrolling_list_is_caught():
    files = {"a.cpp": "void x() { makeScrollable(_msg_list);"
                      " lv_obj_set_flex_align(_msg_list, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START); }"}
    assert any("LV_FLEX_ALIGN_END" in f for f in failures(files))


def test_negative_centred_overflow_is_caught():
    files = {"a.cpp": "void x() { lv_obj_t* body = pageBody(content);"
                      " lv_obj_set_flex_align(body, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START); }"}
    assert any("LV_FLEX_ALIGN_CENTER" in f for f in failures(files))


def test_end_placement_on_a_row_that_does_not_scroll_is_allowed():
    # A fixed row resting its items on the right is fine: nothing overflows into a scroll.
    files = {"a.cpp": "void x() { lv_obj_t* row = box(p, 100, 20);"
                      " lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);"
                      " lv_obj_add_flag(b, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE); }"}
    assert not failures(files)


def test_end_then_bottom_stack_is_allowed_and_end_alone_is_not():
    ok = {"a.cpp": "void x() { makeScrollable(_msg_list);"
                   " lv_obj_set_flex_align(_msg_list, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);"
                   " bottomStack(_msg_list); }"}
    assert not failures(ok)
    other = {"a.cpp": "void x() { makeScrollable(list);"
                      " lv_obj_set_flex_align(list, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);"
                      " bottomStack(_msg_list); }"}
    assert any("LV_FLEX_ALIGN_END" in f for f in failures(other)), "another list's bottomStack doesn't excuse this one"


def test_a_commented_out_bare_flag_is_ignored():
    files = {"a.cpp": "void x() { // lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);\n}"}
    assert not failures(files)


if __name__ == "__main__":
    n_fail = 0
    for name, fn in sorted(globals().items()):
        if name.startswith("test_") and callable(fn):
            try:
                fn()
                print("PASS %s" % name)
            except AssertionError as e:
                n_fail += 1
                print("FAIL %s: %s" % (name, e))
    print("\n%d failure(s)" % n_fail)
    sys.exit(1 if n_fail else 0)
