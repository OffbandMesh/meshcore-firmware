#!/usr/bin/env python
"""Self-test for check_root_radio_preset.py (#2388). Positive and negative cases.

Every assertion in the checker gets a mutation here that must make it fail. A
guard nobody has watched go red is indistinguishable from one that is not
connected, and the specific trap this avoids is a check that passes because it
never read the tree -- so the negatives mutate the TEXT and the TREE, never the
checker's own constants.

The formatting cases are not hypothetical padding. A first Gemini review found
that `-DNAME=` without a space, a flag written inline after `build_flags =`, and
a comment sitting between `#ifndef LORA_CR` and its `#define` all slipped past
it. A second review, run against the code that fixes those, found four more:
`build_unflags`/`-U` removal (the sharpest -- the role fallback is 915.0, so
removal is a silent frequency change), a comment stripper that cut every line at
its first `#` and so destroyed the git-SHA pins in this repo's own `lib_deps`
URLs, a symbolic `#define LORA_CR ROLE_CR` that the digits-only pattern skipped
entirely, and `include/`, `lib/` and `variants/` never being scanned for CR
definitions. Each has a case below.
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
                      "-D LORA_SF=8, expected 7"),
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
    indented = ROOT_OK.replace("  -D LORA_FREQ=910.525", "   ; -D LORA_FREQ=910.525")
    expect(fails_with(chk.check_root_flags(indented), "has no -D LORA_FREQ= flag"),
           "an INDENTED comment marker still reads as a comment")

    print("\nformatting the tree does not use today, so a rogue change cannot hide in it")
    nospace = ROOT_OK.replace("-D LORA_FREQ=910.525", "-DLORA_FREQ=869.618")
    expect(fails_with(chk.check_root_flags(nospace), "expected 910.525"),
           "-DNAME= with no space is still read, so a wrong value there fails")
    inline = "[arduino_base]\nbuild_flags = -w -D LORA_FREQ=869.618 -D LORA_BW=62.5 -D LORA_SF=7\n"
    expect(fails_with(chk.check_root_flags(inline), "expected 910.525"),
           "a flag inline after `build_flags =` is still read")

    print("\n  the hole review 2 found: `#` mid-line is CONTENT, not a comment")
    print("  (five lines of this repo's own ini files are git-SHA pins)")
    sha_pin = ROOT_OK.replace(
        "build_flags = -w -DNDEBUG",
        "lib_deps = https://github.com/jgromes/RadioLib.git#6d89348\nbuild_flags = -w -DNDEBUG")
    expect(chk.check_root_flags(sha_pin) == [],
           "a lib_deps URL with a #sha does not break the clean case")
    shared_line = ROOT_OK.replace(
        "  -D LORA_FREQ=910.525",
        '  -D BUILD_TAG="rev#123" -D LORA_FREQ=869.618')
    expect(fails_with(chk.check_root_flags(shared_line), "expected 910.525"),
           "a flag sharing a line with a `#` is STILL SEEN, so a rogue value there fails")
    expect("LORA_FREQ" not in chk.strip_ini_comments('  -D TAG="a" ; -D LORA_FREQ=1\n'),
           "an inline `;` comment is still stripped")
    expect("LORA_FREQ" in chk.strip_ini_comments('  -D TAG="a;b" -D LORA_FREQ=910.525\n'),
           "a `;` inside a quoted value does not truncate the line")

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

    print("\n  the hole review 1 found: a comment between the guard and the define")
    hidden = {
        "role_a.h": "#ifndef LORA_CR\n#define LORA_CR 5\n#endif\n",
        "role_b.h": "#ifndef LORA_CR\n// shipped fallback\n#define LORA_CR 8\n#endif\n",
    }
    expect(fails_with(chk.check_cr_fallbacks(hidden), "role_b.h defines LORA_CR as 8"),
           "a wrong value is caught even with a comment above it and a correct sibling")

    print("\n  the hole review 2 found: a SYMBOLIC value was skipped, not checked")
    expect(fails_with(chk.check_cr_fallbacks(
        {"a.h": "#define LORA_CR ROLE_CR\n"}), "not an integer literal"),
        "`#define LORA_CR ROLE_CR` fails closed instead of passing unseen")
    expect(fails_with(chk.check_cr_fallbacks(
        {"a.h": "#define LORA_CR (3 + 5)\n"}), "not an integer literal"),
        "an expression value fails closed too")
    expect(fails_with(chk.check_cr_fallbacks(
        {"a.h": "#define LORA_CR_ACTUAL 8\n"}), "no #define LORA_CR"),
        "a LONGER name is not mistaken for LORA_CR (no false positive)")
    expect(fails_with(chk.check_cr_fallbacks(
        {"a.h": "#ifndef LORA_CR\n#define LORA_CR 5\n#endif\n#undef LORA_CR\n"
                "#define LORA_CR 8\n"}), "defines LORA_CR as 8"),
        "an #undef then a wrong redefine is caught")

    print("\n  a define inside a comment must not count, either way")
    expect(fails_with(chk.check_cr_fallbacks(
        {"a.h": "/*\n#ifndef LORA_CR\n#define LORA_CR 4\n*/\nint x;\n"}), "no #define LORA_CR"),
        "a commented-out define does not satisfy the check (and raises no false failure)")
    expect(fails_with(chk.check_cr_fallbacks({"a.h": "int unrelated;\n"}), "no #define LORA_CR"),
           "removing every CR define fails rather than passing vacuously")

    print("\nnothing may REMOVE a radio flag (review 2's sharpest finding)")
    print("  the role fallback is 915.0, so removal is a SILENT frequency change")
    expect(chk.check_no_unflagging(ROOT_OK, "root") == [],
           "a tree that unflags nothing passes")
    expect(chk.check_no_unflagging(
        "[esp32_base]\nbuild_unflags = -fexceptions\n", "root") == [],
        "the real root build_unflags (-fexceptions) is not a radio flag")
    expect(chk.check_no_unflagging(
        "[env:x]\nbuild_unflags =\n  ${esp32_base.build_unflags}\n", "variant x") == [],
        "inheriting build_unflags by interpolation passes")
    expect(fails_with(chk.check_no_unflagging(
        "[env:x]\nbuild_unflags = -D LORA_FREQ=910.525\n", "variant x"),
        "removes LORA_FREQ"),
        "build_unflags removing the frequency fails")
    expect(fails_with(chk.check_no_unflagging(
        "[env:x]\nbuild_unflags =\n  ${esp32_base.build_unflags}\n  -D LORA_SF=7\n",
        "variant x"), "removes LORA_SF"),
        "a MULTI-LINE build_unflags is read, not just the option's own line")
    expect(fails_with(chk.check_no_unflagging(
        "[env:x]\nbuild_flags = -U LORA_FREQ\n  -D LORA_FREQ=869.618\n", "variant x"),
        "removes LORA_FREQ"),
        "a -U undefine fails")
    expect(chk.check_no_unflagging(
        "[env:x]\nbuild_unflags = -D LORA_FREQ_EU_868\n", "variant x") == [],
        "a LONGER flag name is not mistaken for a radio flag (no false positive)")
    expect(chk.check_no_unflagging(
        "[env:x]\n; build_unflags = -D LORA_FREQ=910.525\n", "variant x") == [],
        "a commented-out unflag is not an unflag")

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

    print("\nthe option_block helpers")
    expect(chk.option_block("a = 1\nb = 2\n", "a").strip() == "1", "a single-line value")
    expect("x" in chk.option_block("a =\n  x\n  y\nb = 2\n", "a"),
           "continuation lines are included")
    expect("2" not in chk.option_block("a =\n  x\nb = 2\n", "a"),
           "the next option is NOT swallowed")
    expect("x" not in chk.without_option_block("a =\n  x\nb = 2\n", "a"),
           "without_option_block removes the value")
    expect("2" in chk.without_option_block("a =\n  x\nb = 2\n", "a"),
           "without_option_block keeps everything else")

    print("\n  a REMOVAL must not be reported as an OVERRIDE")
    unflag_only = tree(
        ROOT_OK,
        {"heltec_v3": "[env:heltec_v3]\nbuild_unflags = -D LORA_FREQ=910.525\n"},
        CR_OK)
    expect(fails_with(unflag_only, "removes LORA_FREQ"),
           "the unflag is reported as a removal")
    expect(not fails_with(unflag_only, "overrides LORA_FREQ"),
           "and NOT also as an override, which would be the wrong diagnosis")
    expect(len(unflag_only) == 1,
           "exactly one failure, not two (got %d)" % len(unflag_only))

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
    expect(fails_with(
        tree(ROOT_OK, {"heltec_v3": "[env:heltec_v3]\nbuild_unflags = -D LORA_FREQ=910.525\n"},
             CR_OK), "removes LORA_FREQ"),
        "check_tree catches a variant unflagging the frequency")
    expect(fails_with(
        tree(ROOT_OK + "build_unflags = -U LORA_BW\n", {"qcc_badge": BADGE_OK}, CR_OK),
        "removes LORA_BW"),
        "check_tree catches an unflag at ROOT as well as in a variant")

    print("\n  the hole review 2 found: include/, lib/ and variants/ were never scanned")
    for rel in ("include/radio_defaults.h", "lib/radio/radio.h", "variants/hv3/variant.h"):
        files = dict(CR_OK)
        files[rel] = "#define LORA_CR 8\n"
        expect(fails_with(tree(ROOT_OK, {"qcc_badge": BADGE_OK}, files),
                          "defines LORA_CR as 8"),
               "a wrong CR define in %s/ is now caught" % rel.split("/")[0])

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
