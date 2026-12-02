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

Five things are checked, because there are five distinct ways the preset
regresses and four of them are invisible in a diff of the root file:

1. the root flags still say the US preset
2. `LORA_CR` is still absent from root, so the per-role fallback is what applies
3. every `#define LORA_CR` in the tree still says 5, and at least one exists
4. only allowlisted variants override a radio flag, and only the ones listed
5. nothing REMOVES a radio flag with `build_unflags` or `-U`

Check 5 is the one a second adversarial review found, and it is the sharpest of
them. The role sources all carry `#ifndef LORA_FREQ / #define LORA_FREQ 915.0`,
so an env that unsets the root flag does not fail to build -- it silently
compiles on 915.0 instead of 910.525, with no `-D` value anywhere in the diff
for a reader to notice. `build_unflags` is already a live mechanism in this
repo (root platformio.ini and five variants use it), so this is reachable, not
theoretical.

Formatting tolerance is deliberate. `-DNAME=` without a space and a flag written
inline after `build_flags =` are both valid and neither appears in the tree
today, so a rogue override could use either and slip past a stricter pattern.

Comment handling is deliberate too, and narrower than it first was. `;` starts
a comment in a PlatformIO ini; `#` does so only at the start of a line. Cutting
every line at its first `#` destroyed real content on five lines of this repo's
own ini files, all of them git-SHA pins such as
`RadioLib.git#6d8934836678d889`, and a radio flag sharing a line with one would
have vanished with it.

KNOWN LIMITATION, stated rather than papered over: root `platformio.ini` pulls
in `${sysenv.PIO_SECRETS_FILE}` and `<SystemDrive>/Dev/.offband/platformio.local.ini`
through `extra_configs`. Those are per-host and untracked, so a radio flag set
in one applies to every build on that host and no CI check can see it. This
guard covers the tree; it cannot cover a host file that is not in the tree.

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

# The removal forms: `-U NAME` as a compiler flag, and the flag named inside a
# `build_unflags` value.
_UNDEF_RE = r"-U\s*%s(?![0-9A-Za-z_])"
_UNFLAG_NAMED_RE = r"-D\s*%s(?![0-9A-Za-z_])"

# Any LORA_CR definition, however it is guarded and whatever sits between the
# guard and the define. Matching the #ifndef/#define pair as adjacent lines let
# a comment in between hide a wrong value completely. The value is captured as
# free text, not as digits, so a symbolic `#define LORA_CR ROLE_CR` is seen and
# fails closed rather than being skipped as "not a match".
_CR_DEFINE_RE = re.compile(
    r"^[ \t]*#[ \t]*define[ \t]+LORA_CR(?![0-9A-Za-z_])([^\n]*)", re.MULTILINE)

_BLOCK_COMMENT_RE = re.compile(r"/\*.*?\*/", re.DOTALL)
_LINE_COMMENT_RE = re.compile(r"//[^\n]*")

# An inline `;` comment, only when the marker is preceded by whitespace, so a
# `;` inside a quoted value does not truncate the line.
_INLINE_SEMI_RE = re.compile(r"[ \t];.*$")

# Directories whose sources can define LORA_CR. `include/` and `lib/` are real
# directories in this repo and were not scanned before.
CR_GLOBS = (
    "examples/**/*.h", "examples/**/*.cpp",
    "src/**/*.h", "src/**/*.cpp",
    "include/**/*.h", "include/**/*.cpp",
    "lib/**/*.h", "lib/**/*.cpp",
    "variants/**/*.h",
)


def _read(path):
    with open(path, "r", encoding="utf-8", errors="replace") as fh:
        return fh.read()


def strip_ini_comments(text):
    """Drop ini comments without destroying `#` inside a value.

    A whole-line comment starts with `;` or `#`. An INLINE comment starts with
    `;` only -- `#` mid-line is ordinary content in a PlatformIO ini, most often
    a git SHA pin in a `lib_deps` URL.
    """
    out = []
    for line in text.splitlines():
        lead = line.lstrip()
        if lead.startswith(";") or lead.startswith("#"):
            out.append("")
            continue
        out.append(_INLINE_SEMI_RE.sub("", line))
    return "\n".join(out)


def strip_c_comments(text):
    """Drop C comments so a `#define` inside one cannot raise a false failure."""
    return _LINE_COMMENT_RE.sub("", _BLOCK_COMMENT_RE.sub("", text))


def flag_values(ini_text, name):
    """Every value a `-D <name>=` sets, comments already stripped."""
    return re.findall(_FLAG_RE % name, ini_text)


def _split_option_block(ini_text, option):
    """(the option's value incl. continuations, the text with it removed).

    `build_unflags` is normally a multi-line value, so the flag being removed is
    not on the same line as the option name -- hence the continuation handling.
    The remainder matters too: `build_unflags = -D LORA_FREQ=910.525` contains
    the exact text of a `-D` assignment, so a naive scan reports it as an
    override when it is the opposite, a removal. Separating the two keeps each
    diagnosis true.
    """
    lines = ini_text.splitlines()
    inside, rest = [], []
    i = 0
    pattern = re.compile(r"^[ \t]*%s[ \t]*=(.*)$" % re.escape(option))
    while i < len(lines):
        m = pattern.match(lines[i])
        if not m:
            rest.append(lines[i])
            i += 1
            continue
        inside.append(m.group(1))
        rest.append("")
        i += 1
        while i < len(lines) and lines[i][:1] in (" ", "\t") and lines[i].strip():
            inside.append(lines[i])
            rest.append("")
            i += 1
    return "\n".join(inside), "\n".join(rest)


def option_block(ini_text, option):
    """The value of `option =`, including its indented continuation lines."""
    return _split_option_block(ini_text, option)[0]


def without_option_block(ini_text, option):
    """`ini_text` with the option's value blanked out, line numbering intact."""
    return _split_option_block(ini_text, option)[1]


def check_root_flags(root_ini_text):
    """The three root flags, read from the file, against the specification."""
    text = without_option_block(strip_ini_comments(root_ini_text), "build_unflags")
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
                "modulation for nearly every env)"
                % (name, found[0], _fmt(expected))
            )
    return failures


def _fmt(value):
    """7.0 reads as 7 in a message; 62.5 and 910.525 keep their decimals."""
    return ("%g" % value)


def check_cr_absent_from_root(root_ini_text):
    """CR must stay out of root so the per-role fallbacks are what apply."""
    found = flag_values(
        without_option_block(strip_ini_comments(root_ini_text), "build_unflags"),
        "LORA_CR")
    if found:
        return [
            "root platformio.ini sets -D LORA_CR=%s. CR is supposed to come from "
            "each role's #ifndef fallback; setting it at root overrides all of "
            "them at once and silently changes the coding rate fleet-wide"
            % found[0]
        ]
    return []


def check_no_unflagging(ini_text, where):
    """Nothing may REMOVE a radio flag.

    Unsetting one does not break the build: the role sources carry
    `#ifndef LORA_FREQ / #define LORA_FREQ 915.0` and a CR 5 fallback, so the
    env quietly compiles on the fallback. No `-D` value changes, so a diff of
    the root preset shows nothing.
    """
    text = strip_ini_comments(ini_text)
    unflags = option_block(text, "build_unflags")
    failures = []
    for name in RADIO_FLAGS:
        in_unflags = re.search(_UNFLAG_NAMED_RE % name, unflags)
        undefined = re.search(_UNDEF_RE % name, text)
        if in_unflags or undefined:
            failures.append(
                "%s removes %s (%s). Unsetting a radio flag does not fail the "
                "build -- the role headers fall back to 915.0 and CR 5 -- so that "
                "env ships on the fallback instead of the preset, with no changed "
                "-D value for a reviewer to catch. Drop the removal."
                % (where, name, "build_unflags" if in_unflags else "-U")
            )
    return failures


def check_cr_fallbacks(files):
    """EVERY LORA_CR definition must be the integer 5, and at least one exists.

    Checking each define on its own rather than one guarded pair per file: a
    file whose define is separated from its #ifndef by a comment used to match
    nothing, and a correct value in some other file kept the count non-zero, so
    a wrong value passed in silence.

    The value is read as free text and must parse as an integer. A symbolic
    `#define LORA_CR ROLE_CR` is not verifiable here, so it fails closed rather
    than slipping through as "no numeric match".
    """
    failures = []
    seen = 0
    for path, text in sorted(files.items()):
        for raw in _CR_DEFINE_RE.findall(strip_c_comments(text)):
            seen += 1
            value = raw.strip().rstrip("\\").strip()
            inner = value[1:-1].strip() if value.startswith("(") and value.endswith(")") else value
            try:
                actual = int(inner)
            except ValueError:
                failures.append(
                    "%s defines LORA_CR as %r, which is not an integer literal; "
                    "this guard cannot verify the coding rate it compiles to. "
                    "Write the number."
                    % (path, value if value else "")
                )
                continue
            if actual != EXPECTED_CR_FALLBACK:
                failures.append(
                    "%s defines LORA_CR as %s, expected %d; this fallback is the "
                    "only thing putting a coding rate on the device for that role"
                    % (path, inner, EXPECTED_CR_FALLBACK)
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
    for pattern in CR_GLOBS:
        for path in glob.glob(os.path.join(root, pattern), recursive=True):
            text = _read(path)
            if "LORA_CR" in text:
                cr_files[os.path.relpath(path, root).replace(os.sep, "/")] = text

    # Recursive, so a variant reorganized into a subdirectory is still seen.
    overrides = {}
    variant_inis = {}
    for path in glob.glob(os.path.join(root, "variants", "**", "platformio.ini"),
                          recursive=True):
        rel = os.path.relpath(path, os.path.join(root, "variants"))
        name = rel.replace(os.sep, "/").split("/")[0]
        text = strip_ini_comments(_read(path))
        variant_inis[name] = text
        # A removal is not an override: `build_unflags = -D LORA_FREQ=910.525`
        # holds the text of an assignment, and check_no_unflagging reports it.
        settable = without_option_block(text, "build_unflags")
        flags = {n for n in RADIO_FLAGS if flag_values(settable, n)}
        if flags:
            overrides[name] = overrides.get(name, set()) | flags

    return root_ini, cr_files, overrides, variant_inis


def check_tree(root):
    """Every check against a tree. Returns a list of failure strings."""
    root_ini, cr_files, overrides, variant_inis = collect(root)
    failures = (
        check_root_flags(root_ini)
        + check_cr_absent_from_root(root_ini)
        + check_cr_fallbacks(cr_files)
        + check_variant_overrides(overrides)
        + check_no_unflagging(root_ini, "root platformio.ini")
    )
    for name in sorted(variant_inis):
        failures += check_no_unflagging(variant_inis[name], "variant %s" % name)
    return failures


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    failures = check_tree(root)
    for line in failures:
        print("FAIL: %s" % line)
    if failures:
        print("\n%d root-radio-preset failure(s)." % len(failures))
        return 1
    print("root radio preset OK: %s; LORA_CR absent at root with every in-tree "
          "#define LORA_CR at %d; radio overrides limited to %s; nothing unflags "
          "a radio flag."
          % (", ".join("%s=%s" % (k, _fmt(v))
                       for k, v in sorted(EXPECTED_ROOT_FLAGS.items())),
             EXPECTED_CR_FALLBACK,
             ", ".join(sorted(OVERRIDE_ALLOWLIST))))
    return 0


if __name__ == "__main__":
    import sys
    sys.exit(main())
