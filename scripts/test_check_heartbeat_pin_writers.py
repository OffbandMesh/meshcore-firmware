#!/usr/bin/env python
"""Offband #2874: tests for check_heartbeat_pin_writers.py.

Run:  python scripts/test_check_heartbeat_pin_writers.py
Exit: 0 on pass, nonzero with a clear failure message otherwise.

Negative cases first: a guard that is only ever run against a clean tree proves it stays
quiet, not that it catches anything. The fixtures are in scripts/fixtures/heartbeat_pin/.
"""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import check_heartbeat_pin_writers as chk  # noqa: E402

FIXTURES = os.path.join(HERE, "fixtures", "heartbeat_pin")
UI_PATH = "examples/companion_radio/ui-orig/UITask.cpp"
FAILURES = []


def expect(condition, label):
    print("  %s  %s" % ("pass" if condition else "FAIL", label))
    if not condition:
        FAILURES.append(label)


def fixture(name):
    with open(os.path.join(FIXTURES, name), encoding="utf-8") as fh:
        return fh.read()


def findings(name, path=UI_PATH):
    return chk.check_source(path, fixture(name))


def lines(name, path=UI_PATH):
    return sorted({no for no, _rule, _line in findings(name, path)})


def main():
    print("catches the writes that break the heartbeat")
    expect(lines("unguarded_write.cpp") == [4, 5, 6],
           "an analogWrite in #ifdef STATUS_LED_RGB fails (the #2819 shape), on every channel")
    expect(lines("else_of_excluding.cpp") == [5],
           "a write in the #else of an NRF52-excluding #if fails, and its #if branch passes")
    expect(lines("elif_chain.cpp") == [7],
           "an #elif reachable on NRF52 fails; the one that excludes NRF52 passes")
    expect(lines("continued_directive.cpp") == [8],
           "a backslash-continued #if is judged whole: the excluding one passes, the other fails")
    expect(lines("analogwrite_elsewhere.cpp", "src/helpers/Other.cpp") == [3],
           "an analogWrite on a status LED pin outside ui-* and outside the driver fails")
    expect(lines("analogwrite_elsewhere.cpp", "examples/simple_repeater/main.cpp") == [3],
           "the same in another example fails")

    print("stays quiet on what is allowed")
    expect(lines("guarded_write.cpp") == [], "a write guarded with !defined(NRF52_PLATFORM) passes")
    expect(lines("nested_in_guarded.cpp") == [],
           "a write in a nested #if inside a guarded region passes, #else included")
    expect(lines("analogwrite_elsewhere.cpp", "src/helpers/nrf52/RgbStatusLed.h") == [],
           "the driver's own file may PWM the pins")
    expect(lines("comment_and_string.cpp") == [], "comments and string literals are never writes")
    expect(lines("guarded_write.cpp", "src/helpers/NRF52Board.cpp") == [],
           "a digitalWrite outside ui-* is not rule 1's business")

    print("rule 3: Bluefruit's connection LED is switched off in code (#2889)")
    expect(chk.check_ble_conn_led(fixture("ble_conn_led_off.cpp")) == [],
           "an autoConnLed(false) call in code passes")
    expect(len(chk.check_ble_conn_led(fixture("ble_conn_led_commented.cpp"))) == 1,
           "a commented-out call, one in a string, or autoConnLed(true) fails")

    print("condition evaluation")
    expect(chk.evaluate("!defined(NRF52_PLATFORM)") == chk.F, "!defined(NRF52_PLATFORM) is false")
    expect(chk.evaluate("defined(X) && !defined(NRF52_PLATFORM)") == chk.F, "X && !NRF52 is false")
    expect(chk.evaluate("defined(X) || !defined(NRF52_PLATFORM)") == chk.U, "X || !NRF52 is unknown")
    expect(chk.evaluate("defined NRF52_PLATFORM") == chk.T, "defined without parens")
    expect(chk.evaluate("0") == chk.F, "#if 0 is false")
    expect(chk.evaluate("FOO == 1 && !defined(NRF52_PLATFORM)") == chk.F,
           "a comparison doesn't derail the parse")

    print("the real tree")
    expect(chk.main([]) == 0, "the tree at this commit is clean")

    if FAILURES:
        print("\n%d failure(s)" % len(FAILURES))
        return 1
    print("\nall passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
