#!/usr/bin/env python
"""Offband #2515: tests for check_lvgl_buffers.py.

Run:  python scripts/test_check_lvgl_buffers.py
Exit: 0 on pass, nonzero with a clear failure message otherwise.
Stdlib only, no build, matching the other scripts/test_*.py.

Every case runs the REAL check_source() over the real LvglPort.cpp with one
defect put in, or over a pattern it must accept. A check only ever run against
a clean tree proves nothing about what it catches.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_lvgl_buffers as chk  # noqa: E402

FAILURES = []
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
with open(os.path.join(ROOT, chk.LVGL_PORT), encoding="utf-8") as f:
    REAL = f.read()

EINK_B1 = ("void* b1 = heap_caps_malloc_prefer(bytes, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,\n"
           "                                     MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);")
COLOUR_B2 = "void* b2 = heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);"


def expect(condition, label):
    if condition:
        print("  pass  %s" % label)
    else:
        print("  FAIL  %s" % label)
        FAILURES.append(label)


def sub(old, new, count=1):
    assert old in REAL, "fixture text not in LvglPort.cpp: %r" % old
    return REAL.replace(old, new, count)


def fails(text, fragment, label):
    found = chk.check_source(text)
    expect(any(fragment in f for f in found), "%s (got %r)" % (label, found))


def main():
    print("positives")
    expect(chk.check_source(REAL) == [], "the real LvglPort.cpp is clean")
    expect(chk.check_tree(ROOT) == [], "check_tree() on this repo is clean")
    # The fix explains the old internal-DMA allocation in a comment; that must not count.
    commented = sub("#ifdef GUI_PANEL_EINK\n  // The e-paper",
                    "#ifdef GUI_PANEL_EINK\n  // was: void* b9 = heap_caps_malloc(bytes, MALLOC_CAP_DMA);\n"
                    "  // The e-paper")
    expect(chk.check_source(commented) == [], "a DMA allocation in a comment is ignored")

    print("negatives")
    fails(sub(EINK_B1, "void* b1 = heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);"),
          "e-paper (GUI_PANEL_EINK): b1", "e-paper b1 back on internal DMA is caught")
    fails(sub(EINK_B1, "void* b1 = heap_caps_malloc_prefer(bytes, 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT,\n"
                       "                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);"),
          "must try MALLOC_CAP_SPIRAM first", "PSRAM as only the fallback is caught")
    fails(sub(EINK_B1, "void* b1 = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);"),
          "lacks heap_caps_malloc_prefer", "PSRAM with no internal fallback is caught")
    fails(sub(EINK_B1, ""), "b1 is not allocated", "a missing e-paper allocation is caught")
    fails(sub(COLOUR_B2, "void* b2 = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_INTERNAL);"),
          "colour panel: b2", "a colour buffer without DMA is caught")
    fails(sub(COLOUR_B2, "void* b2 = heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_SPIRAM);"),
          "must not use MALLOC_CAP_SPIRAM", "a colour buffer in PSRAM is caught")
    fails(sub("#ifdef GUI_PANEL_EINK\n  // The e-paper", "  // The e-paper"),
          "no #ifdef GUI_PANEL_EINK", "losing the e-paper branch is caught")
    fails(REAL.replace("bool lvglBegin(GuiPanel& panel) {", "bool lvglStart(GuiPanel& panel) {"),
          "lvglBegin(GuiPanel&) not found", "a renamed function fails closed")

    # #2651: the GUI starts on one buffer; refusing it is the defect.
    ONE_B1 = "  if (!b1) {\n    return false;\n  }"
    fails(sub(ONE_B1, "  if (!b1 || !b2) {\n    heap_caps_free(b1);\n    heap_caps_free(b2);\n"
                      "    return false;\n  }"),
          "under a test of b2", "the old both-or-nothing test is caught")
    fails(sub(ONE_B1, "  if (!b2 || !b1) {\n    return false;\n  }"),
          "under a test of b2", "the same test written b2-first is caught")
    fails(sub(ONE_B1, "  if (b2 == nullptr) {\n    return false;\n  }"),
          "under a test of b2", "b2 == nullptr failing the GUI is caught")
    # From the review: inner parentheses, a negated conjunction, no braces, a nested block.
    fails(sub(ONE_B1, "  if ((!b1) || (!b2)) {\n    return false;\n  }"),
          "under a test of b2", "a parenthesised (!b1) || (!b2) is caught")
    fails(sub(ONE_B1, "  if (!(b1 && b2)) {\n    return false;\n  }"),
          "under a test of b2", "!(b1 && b2) is caught")
    fails(sub(ONE_B1, "  if (!b1 || !b2) return false;"),
          "under a test of b2", "the unbraced form is caught")
    fails(sub(ONE_B1, "  if (!b2) {\n    if (bytes) {\n      heap_caps_free(b1);\n    }\n"
                      "    return false;\n  }"),
          "under a test of b2", "return false after a nested block is caught")

    print("positives (#2651)")
    expect("if (!b2) {" in REAL and not chk.one_buffer_findings(chk.function_body(chk.strip_comments(REAL))),
           "a missing b2 that only logs is accepted")
    expect(chk.check_source(sub(ONE_B1, "  if (b1 == nullptr) {\n    return false;\n  }")) == [],
           "failing on a missing b1 alone is accepted")

    if FAILURES:
        print("\n%d failure(s)." % len(FAILURES))
        return 1
    print("\nall cases passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
