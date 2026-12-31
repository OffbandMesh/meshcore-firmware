#!/usr/bin/env python
"""Offband #2855: tests for check_vibration_wiring.py.

Positive and negative: the shapes that let the X1 vibrate on every channel message fail, the
wiring the fix uses passes, and the real tree is clean.
"""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import check_vibration_wiring as chk  # noqa: E402

FAILURES = []

BEFORE = """
void UITask::newMsg(uint8_t path_len, const char* from_name, const char* text, int msgcount) {
  _msgcount = msgcount;
#ifdef HAS_DRV2605
  vibration.trigger();
#endif
}
"""

AFTER = """
void UITask::vibrateFor(UIEventType t, const offband::AlertDelivery& d) {
  if (d.vibrate) {
    vibration.trigger();
  }
}
void UITask::notify(UIEventType t) {
  const offband::AlertDelivery d = alertFor(t);
  vibrateFor(t, d);
}
void UITask::newMsg(uint8_t path_len, const char* from_name, const char* text, int msgcount) {
  // vibration.trigger(); is not called here
  const char* s = "vibration.trigger()";
  _msgcount = msgcount;
}
"""

STRAY = AFTER + """
void UITask::notifyChannel(uint8_t idx) {
  vibration.trigger();
}
"""

UNGATED = """
void UITask::vibrateFor(UIEventType t, const offband::AlertDelivery& d) {
  vibration.trigger();
}
"""


def expect(cond, label):
    print("  %s  %s" % ("pass" if cond else "FAIL", label))
    if not cond:
        FAILURES.append(label)


def main():
    print("catches the wiring that broke the X1")
    expect(len(chk.check_newmsg(BEFORE)) == 1, "a trigger in newMsg() fails (the #2855 shape)")
    expect(len(chk.check_orig(STRAY)) == 1, "a trigger outside vibrateFor() fails")
    expect(len(chk.check_orig(UNGATED)) == 1, "a vibrateFor() that never tests .vibrate fails")
    expect(len(chk.check_orig(BEFORE)) >= 1, "ui-orig with no vibrateFor() fails closed")

    print("stays quiet on the fix")
    expect(chk.check_newmsg(AFTER) == [], "comments and strings in newMsg() are not calls")
    expect(chk.check_orig(AFTER) == [], "a trigger inside a gated vibrateFor() passes")
    expect(chk.function_bodies("void UITask::newMsg(int a);", "newMsg") == [],
           "a declaration is not a body")

    print("the real tree")
    expect(chk.main([]) == 0, "the tree at this commit is clean")

    if FAILURES:
        print("\n%d failure(s)" % len(FAILURES))
        return 1
    print("\nall passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
