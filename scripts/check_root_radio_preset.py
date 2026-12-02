#!/usr/bin/env python
"""Guard the ROOT radio preset in platformio.ini (#1649).

The root `build_flags` block is inherited by almost every environment, so those
three `-D` flags are the shipped frequency and modulation for the whole fleet.
#1481 changed them to the US standard and shipped with no test at all:
reverting them left CI green, and a merge resolution that took the other side
would have done it silently.

Why the expected values are written down here, and why that is not the trap it
looks like: the numbers below are the SPECIFICATION. Every value they are
compared against is READ OUT of the tree at check time. A guard that holds its
own copy of the shipped numbers and never opens the file passes whether or not
the flag still exists -- that is the vacuous shape to avoid, and it is the
opposite of what this does. Do not "simplify" this by dropping the file reads.

Four things are checked, because there are four distinct ways the preset
regresses and three of them are invisible in a diff of the root file:

1. the root flags still say the US preset
2. `LORA_CR` is still absent from root, so the per-role fallback is what applies
3. every `#define LORA_CR` in the tree still says 5, and at least one exists
4. only allowlisted variants override a radio flag, and only the ones listed

Formatting tolerance is deliberate. `-DNAME=` without a space and a flag written
inline after `build_flags =` are both valid and neither appears in the tree
today, so a rogue override could use either and slip past a stricter pattern.
Comments are stripped before scanning so a commented-out flag does not count as
set, and so a `#define` inside a comment block cannot raise a false failure.

Run by `config-lint` in CI; the self-test is test_check_root_radio_preset.py.
"""

import glob
import os
import re

# The shipped US MeshCore community standard preset (#1481).
EXPECTED_ROOT_FLAGS = {
    "LORA_FREQ": 910.525,
    "LORA_BW": 62.5,
    "LORA_SF": 7.0,
}

# CR is deliberately NOT a root flag. Each role falls back to 4:5, and that
# fallback is the only thing putting CR 5 on the device.
EXPECTED_CR_FALLBACK = 5

# Variants allowed to override a radio flag, and exactly which. qcc_badge ships
# a conference preset that is deliberately not the fleet default. heltec_v4 was
# removed in #1506: a redundant copy of the root value does not follow a later
# change to it, which is the hazard this allowlist makes visible.
RADIO_FLAGS = ("LORA_FREQ", "LORA_BW", "LORA_SF", "LORA_CR")
OVERRIDE_ALLOWLIST = {
    "qcc_badge": {"LORA_FREQ", "LORA_BW", "LORA_SF", "LORA_CR"},
}

# `-D` then optional space; no line anchor, so an inline `build_flags = -D X=1`
# is seen too. Comments are stripped by the caller.
_FLAG_RE = r"-D\s*%s\s*=\s*([0-9.]+)"

# Any LORA_CR definition, however it is guarded and whatever sits between the
# guard and the define. Matching the #ifndef/#define pair as adjacent lines let
# a comment in between hide a wrong value completely.
_CR_DEFINE_RE = re.compile(r"^[ \t]*#[ \t]*define[ \t]+LORA_CR[ \t]+\(?([0-9]+)\)?", re.MULTILINE)

_BLOCK_COMMENT_RE = re.compile(r"/\*.*?\*/", re.DOTALL)
_LINE_COMMENT_RE = re.compile(r"//[^\n]*")


def _read(path):
    with open(path, "r", encoding="utf-8", errors="replace") as fh:
        return fh.read()


def strip_ini_comments(text):
    """Drop `;` and `#` comments so a commented-out flag does not read as set."""
    out = []
    for line in text.splitlines():
        for marker in (";", "#"):
            idx = line.find(marker)
            if idx != -1:
                line = line[:idx]
        out.append(line)
    return "\n".join(out)


def strip_c_comments(text):
    """Drop C comments so a `#define` inside one cannot raise a false failure."""
    return _LINE_COMMENT_RE.sub("", _BLOCK_COMMENT_RE.sub("", text))


def flag_values(ini_text, name):
    """Every value a `-D <name>=` sets, comments already stripped."""
    return re.findall(_FLAG_RE % name, ini_text)


def check_root_flags(root_ini_text):
    """The three root flags, read from the file, against the specification."""
    text = strip_ini_comments(root_ini_text)
    failures = []
    for name, expected in sorted(EXPECTED_ROOT_FLAGS.items()):
        found = flag_values(text, name)
        if not found:
            failures.append(
                "root platformio.ini has no -D %s= flag; the shipped default is "
                "gone, so every inheriting env falls back to whatever its role "
                "header says" % name
            )
            continue
        if len(found) > 1:
            failures.append(
                "root platformio.ini sets -D %s= %d times (%s); the last one wins "
                "and which that is depends on flag order, so the shipped value is "
                "ambiguous" % (name, len(found), ", ".join(found))
            )
            continue
        try:
            actual = float(found[0])
        except ValueError:
            failures.append(
                "root platformio.ini has -D %s=%s, which is not a number; the "
                "build would take it literally" % (name, found[0])
            )
            continue
        if actual != expected:
            failures.append(
                "root platformio.ini has -D %s=%s, expected %s (#1481 shipped the "
                "US preset; changing it changes the shipped frequency or "
                "modulation for nearly every env)" % (name, found[0], expected)
            )
    return failures


def check_cr_absent_from_root(root_ini_text):
    """CR must stay out of root so the per-role fallbacks are what apply."""
    found = flag_values(strip_ini_comments(root_ini_text), "LORA_CR")
    if found:
        return [
            "root platformio.ini sets -D LORA_CR=%s. CR is supposed to come from "
            "each role's #ifndef fallback; setting it at root overrides all of "
            "them at once and silently changes the coding rate fleet-wide"
            % found[0]
        ]
    return []


def check_cr_fallbacks(files):
    """EVERY LORA_CR definition must be 5, and at least one must exist.

    Checking each define on its own rather than one guarded pair per file: a
    file whose define is separated from its #ifndef by a comment used to match
    nothing, and a correct value in some other file kept the count non-zero, so
    a wrong value passed in silence.
    """
    failures = []
    seen = 0
    for path, text in sorted(files.items()):
        for value in _CR_DEFINE_RE.findall(strip_c_comments(text)):
            seen += 1
            if int(value) != EXPECTED_CR_FALLBACK:
                failures.append(
                    "%s defines LORA_CR as %s, expected %d; this fallback is the "
                    "only thing putting a coding rate on the device for that role"
                    % (path, value, EXPECTED_CR_FALLBACK)
                )
    if seen == 0:
        failures.append(
            "no #define LORA_CR found in any role source. CR is not set at root "
            "either, so nothing would define it"
        )
    return failures


def check_variant_overrides(overrides):
    """`overrides` maps variant name -> set of radio flags it sets."""
    failures = []
    for variant, flags in sorted(overrides.items()):
        allowed = OVERRIDE_ALLOWLIST.get(variant, set())
        unexpected = sorted(set(flags) - allowed)
        if unexpected:
            failures.append(
                "variant %s overrides %s and is not allowed to. An override does "
                "not follow a later change to the root preset, so it pins that "
                "env to today's value without showing up in a diff of the root "
                "file. Add it to OVERRIDE_ALLOWLIST with a reason, or drop the "
                "override." % (variant, ", ".join(unexpected))
            )
    return failures


def collect(root):
    """Everything the checks need, read off a tree."""
    root_ini = _read(os.path.join(root, "platformio.ini"))

    cr_files = {}
    for pattern in ("examples/**/*.h", "examples/**/*.cpp", "src/**/*.h", "src/**/*.cpp"):
        for path in glob.glob(os.path.join(root, pattern), recursive=True):
            text = _read(path)
            if "LORA_CR" in text:
                cr_files[os.path.relpath(path, root).replace(os.sep, "/")] = text

    overrides = {}
    for path in glob.glob(os.path.join(root, "variants", "*", "platformio.ini")):
        text = strip_ini_comments(_read(path))
        flags = {name for name in RADIO_FLAGS if flag_values(text, name)}
        if flags:
            overrides[os.path.basename(os.path.dirname(path))] = flags

    return root_ini, cr_files, overrides


def check_tree(root):
    """All four checks against a tree. Returns a list of failure strings."""
    root_ini, cr_files, overrides = collect(root)
    return (
        check_root_flags(root_ini)
        + check_cr_absent_from_root(root_ini)
        + check_cr_fallbacks(cr_files)
        + check_variant_overrides(overrides)
    )


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    failures = check_tree(root)
    for line in failures:
        print("FAIL: %s" % line)
    if failures:
        print("\n%d root-radio-preset failure(s)." % len(failures))
        return 1
    print("root radio preset OK: %s; LORA_CR absent at root with every in-tree "
          "#define LORA_CR at %d; radio overrides limited to %s."
          % (", ".join("%s=%s" % (k, v) for k, v in sorted(EXPECTED_ROOT_FLAGS.items())),
             EXPECTED_CR_FALLBACK,
             ", ".join(sorted(OVERRIDE_ALLOWLIST))))
    return 0


if __name__ == "__main__":
    import sys
    sys.exit(main())
