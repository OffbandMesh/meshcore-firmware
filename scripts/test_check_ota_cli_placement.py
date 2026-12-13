#!/usr/bin/env python
"""Self-test for check_ota_cli_placement.py (#2435). Positive and negative cases."""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_ota_cli_placement as chk  # noqa: E402

FAILURES = []


def expect(condition, label):
    print("  %s  %s" % ("pass" if condition else "FAIL", label))
    if not condition:
        FAILURES.append(label)


FIXED = """\
    } else if (memcmp(command, "display", 7) == 0) {
#ifdef DISPLAY_CLASS
      x();
#else
      y();
#endif
    } else if (memcmp(command, "ota end", 7) == 0) {
      stop();
    } else if (memcmp(command, "ota status", 10) == 0) {
      status();
#ifdef ENABLE_WIFI_TELEMETRY
    } else if (memcmp(command, "wifi", 4) == 0) {
    } else if (memcmp(command, "ota", 3) == 0) {
#endif
"""

# The pre-#2435 placement, as on firmware-base.
OLD = """\
#ifdef ENABLE_WIFI_TELEMETRY
    } else if (memcmp(command, "wifi", 4) == 0) {
#ifdef CMD_TRANSPORT_HTTP
    } else if (memcmp(command, "cmd_poll now", 12) == 0) {
#endif
    } else if (memcmp(command, "ota end", 7) == 0) {
      stop();
    } else if (memcmp(command, "ota status", 10) == 0) {
      status();
    } else if (memcmp(command, "ota", 3) == 0) {
#endif
"""


def main():
    print("placements that must pass")
    f = chk.check_source(FIXED)
    expect(f == [], "both handlers outside the telemetry block (got %r)" % f)
    f = chk.check_source("#ifdef ESP_PLATFORM\n" + FIXED + "#endif\n")
    expect(f == [], "an unrelated enclosing #if is fine (got %r)" % f)
    f = chk.check_source(FIXED.replace("#endif\n", "#endif  // ENABLE_WIFI_TELEMETRY\n"))
    expect(f == [], "a comment naming the gate on an #endif is not a condition (got %r)" % f)

    print("placements that must fail")
    f = chk.check_source(OLD)
    expect(len(f) == 2 and all("ENABLE_WIFI_TELEMETRY" in x for x in f),
           "the firmware-base placement: both handlers gated (got %r)" % f)
    f = chk.check_source("#if defined(ENABLE_WIFI_TELEMETRY) && defined(X)\n" + FIXED + "#endif\n")
    expect(len(f) == 2, "a compound #if naming the gate (got %r)" % f)
    f = chk.check_source("#ifndef ENABLE_WIFI_TELEMETRY\n#else\n" + FIXED + "#endif\n")
    expect(len(f) == 2, "the #else of a condition on the gate (got %r)" % f)
    f = chk.check_source("#ifdef OTHER\n#elif ENABLE_WIFI_TELEMETRY\n" + FIXED + "#endif\n")
    expect(len(f) == 2, "an #elif on the gate (got %r)" % f)
    f = chk.check_source(FIXED.replace('"ota status"', '"ota stat"'))
    expect(len(f) == 1 and "no handler" in f[0] and "ota status" in f[0],
           "a handler that is missing entirely (got %r)" % f)

    print("the real file")
    with open(chk.CLI, encoding="utf-8") as fh:
        f = chk.check_source(fh.read())
    expect(f == [], "src/helpers/CommonCLI.cpp passes (got %r)" % f)

    if FAILURES:
        print("\n%d FAILED" % len(FAILURES))
        return 1
    print("\nall passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
