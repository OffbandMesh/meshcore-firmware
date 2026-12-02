#!/usr/bin/env python
"""Self-test for check_root_radio_preset.py (#2388). Positive and negative cases.

Every assertion in the checker gets a mutation here that must make it fail. A
guard nobody has watched go red is indistinguishable from one that is not
connected, and the specific trap this avoids is a check that passes because it
never read the tree -- so the negatives mutate the TEXT and the TREE, never the
checker's own constants.

The formatting cases are not hypothetical padding. A Gemini review of the first
version found that `-DNAME=` without a space, a flag written inline after
`build_flags =`, and a comment sitting between `#ifndef LORA_CR` and its
`#define` all slipped past it. None of those forms is in the tree today, which
is exactly why a rogue change could use one, so each has a case below.
"""

import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_root_radio_preset as chk  # noqa: E402

FAILURES = []

ROOT_OK = """[arduino_base]
build_flags = -w -DNDEBUG
  -D LORA_FREQ=910.525
  -D LORA_BW=62.5
  -D LORA_SF=7
  -D ENABLE_ADVERT_ON_BOOT=1
"""

CR_OK = {"examples/companion_radio/MyMesh.h": "#ifndef LORA_CR\n#define LORA_CR 5\n#endif\n"}
BADGE_OK = "  -D LORA_FREQ=919.5\n  -D LORA_BW=500\n  -D LORA_SF=7\n  -D LORA_CR=5\n"


def expect(condition, label):
    print("  %s  %s" % ("pass" if condition else "FAIL", label))
    if not condition:
        FAILURES.append(label)


def fails_with(failures, needle):
    return any(needle in f for f in failures)


def tree(root_ini, variants, cr_files):
    """Build a synthetic tree and run the full check_tree over it."""
    root = tempfile.mkdtemp(prefix="rootpreset_")
    try:
        with open(os.path.join(root, "platformio.ini"), "w", encoding="utf-8") as fh:
            fh.write(root_ini)
        for name, text in variants.items():
            d = os.path.join(root, "variants", name)
            os.makedirs(d, exist_ok=True)
            with open(os.path.join(d, "platformio.ini"), "w", encoding="utf-8") as fh:
                fh.write(text)
        for rel, text in cr_files.items():
            path = os.path.join(root, rel)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w", encoding="utf-8") as fh:
                fh.write(text)
        return chk.check_tree(root)
    finally:
        shutil.rmtree(root, ignore_errors=True)


def main():
    print("the root flags: clean case")
    expect(chk.check_root_flags(ROOT_OK) == [], "the shipped preset passes")

    print("\nthe root flags: each value mutated must FAIL")
    expect(fails_with(chk.check_root_flags(ROOT_OK.replace("910.525", "869.618")),
                      "-D LORA_FREQ=869.618, expected 910.525"),
           "reverting the frequency to the EU default fails")
    expect(fails_with(chk.check_root_flags(ROOT_OK.replace("-D LORA_SF=7", "-D LORA_SF=8")),
                      "-D LORA_SF=8, expected 7.0"),
           "moving the spreading factor back to 8 fails")
    expect(fails_with(chk.check_root_flags(ROOT_OK.replace("-D LORA_BW=62.5", "-D LORA_BW=250")),
                      "-D LORA_BW=250, expected 62.5"),
           "changing the bandwidth fails")

    print("\nthe root flags: each flag DELETED must FAIL")
    for name in ("LORA_FREQ", "LORA_BW", "LORA_SF"):
        gone = "\n".join(l for l in ROOT_OK.splitlines() if "-D %s=" % name not in l) + "\n"
        expect(fails_with(chk.check_root_flags(gone), "has no -D %s= flag" % name),
               "deleting -D %s= fails" % name)

    print("\nthe root flags: shape mutations must FAIL")
    twice = ROOT_OK.replace("  -D LORA_SF=7\n", "  -D LORA_SF=7\n  -D LORA_SF=9\n")
    expect(fails_with(chk.check_root_flags(twice), "sets -D LORA_SF= 2 times"),
           "setting one flag twice fails as ambiguous")
    expect(fails_with(chk.check_root_flags(ROOT_OK.replace("910.525", "910.525.3")),
                      "which is not a number"),
           "a malformed value fails closed rather than raising")

    print("\nthe root flags: a commented-out flag is not a set flag")
    commented = ROOT_OK.replace("  -D LORA_FREQ=910.525", "; -D LORA_FREQ=910.525")
    expect(fails_with(chk.check_root_flags(commented), "has no -D LORA_FREQ= flag"),
           "a `;` commented flag reads as absent, not as set")
    hashed = ROOT_OK.replace("  -D LORA_FREQ=910.525", "# -D LORA_FREQ=910.525")
    expect(fails_with(chk.check_root_flags(hashed), "has no -D LORA_FREQ= flag"),
           "a `#` commented flag reads as absent too")

    print("\nformatting the tree does not use today, so a rogue change cannot hide in it")
    nospace = ROOT_OK.replace("-D LORA_FREQ=910.525", "-DLORA_FREQ=869.618")
    expect(fails_with(chk.check_root_flags(nospace), "expected 910.525"),
           "-DNAME= with no space is still read, so a wrong value there fails")
    inline = "[arduino_base]\nbuild_flags = -w -D LORA_FREQ=869.618 -D LORA_BW=62.5 -D LORA_SF=7\n"
    expect(fails_with(chk.check_root_flags(inline), "expected 910.525"),
           "a flag inline after `build_flags =` is still read")

    print("\nLORA_CR must stay out of root")
    expect(chk.check_cr_absent_from_root(ROOT_OK) == [], "no CR at root passes")
    with_cr = ROOT_OK.replace("  -D LORA_SF=7\n", "  -D LORA_SF=7\n  -D LORA_CR=6\n")
    expect(fails_with(chk.check_cr_absent_from_root(with_cr), "sets -D LORA_CR=6"),
           "adding CR at root fails, because it overrides every role fallback")

    print("\nthe per-role CR defines")
    expect(chk.check_cr_fallbacks(CR_OK) == [], "a role defining 5 passes")
    expect(chk.check_cr_fallbacks(
        {"a.cpp": "#ifndef LORA_CR\n  #define LORA_CR      5\n"}) == [],
        "the indented, wide-spaced form passes")
    expect(chk.check_cr_fallbacks({"a.h": "#ifndef LORA_CR\n#define LORA_CR (5)\n"}) == [],
           "a parenthesised value passes")
    expect(fails_with(chk.check_cr_fallbacks(
        {"a.cpp": "#ifndef LORA_CR\n  #define LORA_CR 8\n"}), "defines LORA_CR as 8"),
        "a role defining the wrong CR fails")

    print("\n  the hole the review found: a comment between the guard and the define")
    hidden = {
        "role_a.h": "#ifndef LORA_CR\n#define LORA_CR 5\n#endif\n",
        "role_b.h": "#ifndef LORA_CR\n// shipped fallback\n#define LORA_CR 8\n#endif\n",
    }
    expect(fails_with(chk.check_cr_fallbacks(hidden), "role_b.h defines LORA_CR as 8"),
           "a wrong value is caught even with a comment above it and a correct sibling")

    print("\n  a define inside a comment must not count, either way")
    expect(fails_with(chk.check_cr_fallbacks(
        {"a.h": "/*\n#ifndef LORA_CR\n#define LORA_CR 4\n*/\nint x;\n"}), "no #define LORA_CR"),
        "a commented-out define does not satisfy the check (and raises no false failure)")
    expect(fails_with(chk.check_cr_fallbacks({"a.h": "int unrelated;\n"}), "no #define LORA_CR"),
           "removing every CR define fails rather than passing vacuously")

    print("\nthe variant override allowlist")
    expect(chk.check_variant_overrides({"qcc_badge": {"LORA_FREQ", "LORA_BW", "LORA_SF", "LORA_CR"}}) == [],
           "the allowlisted variant may override all four")
    expect(chk.check_variant_overrides({}) == [], "no overrides at all passes")
    expect(fails_with(chk.check_variant_overrides({"heltec_v4": {"LORA_FREQ"}}), "heltec_v4"),
           "a frequency override in a non-allowlisted variant fails")
    expect(fails_with(chk.check_variant_overrides({"heltec_v3": {"LORA_SF"}}), "LORA_SF"),
           "an SF-only override is caught too, not just frequency")
    expect(fails_with(chk.check_variant_overrides({"heltec_v3": {"LORA_CR"}}), "LORA_CR"),
           "a CR override in a variant is caught")

    print("\nend to end over a synthetic tree")
    expect(tree(ROOT_OK, {"qcc_badge": BADGE_OK}, CR_OK) == [],
           "a correct tree passes through collect() and check_tree()")
    expect(fails_with(tree(ROOT_OK.replace("910.525", "869.618"), {}, CR_OK), "expected 910.525"),
           "check_tree catches the reverted frequency")
    expect(fails_with(tree(ROOT_OK, {"heltec_v4": "  -D LORA_FREQ=910.525\n"}, CR_OK), "heltec_v4"),
           "check_tree discovers an unexpected variant override")
    expect(fails_with(tree(ROOT_OK, {"heltec_v3": "  -DLORA_SF=12\n"}, CR_OK), "LORA_SF"),
           "check_tree catches a no-space SF override in a variant")
    expect(fails_with(tree(ROOT_OK, {"qcc_badge": BADGE_OK}, {}), "no #define LORA_CR"),
           "check_tree catches the CR defines going missing")

    print("\nthe real tree")
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    f = chk.check_tree(root)
    expect(f == [], "this tree is clean (got %r)" % f)

    if FAILURES:
        print("\n%d failure(s)." % len(FAILURES))
        return 1
    print("\nall cases passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
