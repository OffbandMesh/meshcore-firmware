#!/usr/bin/env python3
"""Tests for offband_version -- the build-time version composition (#2383).

Pure, no hardware, no compiler. Run: python scripts/test_offband_version.py
  or python -m pytest scripts/test_offband_version.py

The second half runs over this repository, so the self-test also proves the
tree still points each surface at the right macro. That half is the part that
matters long-term: the bug #2383 fixed was never in the composition, it was
four call sites that reported the MeshCore base because nothing checked them.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import offband_version as v

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

ROLE_HEADERS = [
    "examples/companion_radio/MyMesh.h",
    "examples/simple_repeater/MyMesh.h",
    "examples/simple_room_server/MyMesh.h",
    "examples/simple_sensor/SensorMesh.h",
]


def read(rel):
    with open(os.path.join(REPO, *rel.split("/")), "r", encoding="utf-8") as f:
        return f.read()


def check(cond, msg):
    if not cond:
        raise AssertionError(msg)


# ---------------------------------------------------------------------------
# compose(): the happy path and the shape the owner asked for
# ---------------------------------------------------------------------------

def test_release_build_is_offband_first():
    """The whole point: Offband first, MeshCore second (#1391)."""
    check(
        v.compose("v1.17.0", "offband-v1.7.1", "ca8bbf4") == "1.7.1-1.17.0",
        "a release build must compose exactly 1.7.1-1.17.0",
    )


def test_prerelease_tag_reports_its_base():
    """A beta/rc tag reports its base version -- the behavior #1391 shipped."""
    check(
        v.compose("v1.17.0", "offband-v1.5.0-beta7-6-g1ec09a1-dirty", "1ec09a1")
        == "1.5.0-1.17.0",
        "a describe with commits-since and -dirty must still give 1.5.0-1.17.0",
    )


def test_meshcore_suffix_is_trimmed():
    check(
        v.compose("v1.17.0-rc1", "offband-v1.5.0", "1ec09a1") == "1.5.0-1.17.0",
        "a MeshCore -rc suffix must not reach the composed string",
    )


def test_build_tag_survives():
    """#222: a flag-only variant self-identifies."""
    check(
        v.compose("v1.17.0", "offband-v1.5.0", "1ec09a1", "diag")
        == "1.5.0-1.17.0-diag",
        "the #222 build tag must reach the reported version",
    )


# ---------------------------------------------------------------------------
# The negative half. Each of these is a way the old design went wrong quietly.
# ---------------------------------------------------------------------------

def test_tagless_build_is_sha_first_never_bare_meshcore():
    """#1391 / #52: a missing Offband stamp must be LOUD.

    `git describe --always` yields a bare SHA when no offband-v* tag is
    reachable. Reporting "1.17.0" there would read as a real stock MeshCore
    release, which is strictly worse than an obviously odd version.
    """
    out = v.compose("v1.17.0", "1ec09a1", "1ec09a1")
    check(out == "1ec09a1-1.17.0", "a tagless build must compose SHA-first, got " + out)
    check(out != "1.17.0", "a tagless build must never report the bare MeshCore base")


def test_untagged_sentinel_is_sha_first():
    out = v.compose("v1.17.0", "offband-untagged", "1ec09a1")
    check(out == "1ec09a1-1.17.0", "the untagged sentinel must fall through to the SHA, got " + out)


def test_no_identity_at_all_still_says_so():
    """git itself unavailable. Still not a bare MeshCore number."""
    out = v.compose("v1.17.0", None, None)
    check(out == "unknown-1.17.0", "no identity must compose unknown-1.17.0, got " + out)


def test_too_long_fails_the_build():
    """A version that would truncate must stop the build, not ship.

    A truncated version reads exactly like a real one, so this cannot be a
    warning. 20 bytes is the companion device-info field.
    """
    try:
        v.compose("v1.17.0", "offband-v1.7.1", "ca8bbf4", "a-very-long-build-tag")
    except v.VersionError:
        return
    raise AssertionError("an over-long composed version must raise VersionError")


def test_exactly_fits_is_allowed():
    """19 characters plus the NUL is the boundary, and it is inclusive."""
    out = v.compose("v1.17.0", "offband-v1.7.1", "ca8bbf4", "abcdef")
    check(len(out) == 19, "expected a 19-char boundary case, got %d (%r)" % (len(out), out))
    # And one character more is refused, so the boundary is tested from both sides.
    try:
        v.compose("v1.17.0", "offband-v1.7.1", "ca8bbf4", "abcdefg")
    except v.VersionError:
        return
    raise AssertionError("20 characters must be refused: 19 plus the NUL is the field")


def test_missing_meshcore_base_raises():
    try:
        v.meshcore_version("#define SOMETHING_ELSE \"v1.17.0\"\n")
    except v.VersionError:
        pass
    else:
        raise AssertionError("a header with no MESHCORE_VERSION must raise")
    try:
        v.compose("", "offband-v1.7.1", "ca8bbf4")
    except v.VersionError:
        return
    raise AssertionError("an empty MeshCore base must raise")


# ---------------------------------------------------------------------------
# Over the real tree
# ---------------------------------------------------------------------------

def test_role_headers_agree_on_the_base():
    """All four roles, one base version. A split here is the #752 failure."""
    bases = {h: v.meshcore_version(read(h)) for h in ROLE_HEADERS}
    check(
        len(set(bases.values())) == 1,
        "role headers disagree on MESHCORE_VERSION: " + repr(bases),
    )


def test_no_role_header_falls_back_to_a_bare_meshcore_version():
    """The host-build fallback must not look like a stock release.

    If a role header ever reads `#define FIRMWARE_VERSION "v1.17.0"` again,
    a host build -- and any device build whose extra_script did not run --
    silently reports stock MeshCore. That is the whole bug.
    """
    bad = re.compile(r'#\s*define\s+FIRMWARE_VERSION\s+"v[0-9]')
    for h in ROLE_HEADERS:
        check(not bad.search(read(h)), h + " defines FIRMWARE_VERSION as a bare MeshCore version")
        check(
            re.search(r'#\s*define\s+FIRMWARE_VERSION\s+"host-"\s+MESHCORE_VERSION', read(h)),
            h + " is missing the loud host-build FIRMWARE_VERSION fallback",
        )


def test_build_sh_does_not_define_firmware_version():
    """Two owners of one macro is how it drifts. The injection script owns it."""
    check(
        "-DFIRMWARE_VERSION" not in read("build.sh"),
        "build.sh must not define FIRMWARE_VERSION; "
        "scripts/inject_offband_version.py owns it (#2383)",
    )


def test_the_retired_runtime_helper_is_gone():
    check(
        not os.path.exists(os.path.join(REPO, "src", "helpers", "OffbandVersion.h")),
        "src/helpers/OffbandVersion.h is back -- the version is composed at build time now",
    )


# Surfaces that must report the COMPOSED Offband-first version. Each (file,
# anchor) pair names a line that has to mention FIRMWARE_VERSION. The four
# marked (#2383) are the ones that silently reported the MeshCore base.
OFFBAND_FIRST_SURFACES = [
    # companion device-info field the client shows in its "Firmware" row.
    # Anchored on the #154 marker: the file has several strzcpy calls into
    # out_frame, and matching the first one checked the contact name instead.
    ("examples/companion_radio/MyMesh.cpp", "20);  // #154"),
    # repeater, over the air
    ("examples/simple_repeater/MyMesh.cpp", 'sprintf((char *) &reply_data[4], "%s\\n%s\\n%s",'),
]

# Calls whose version ARGUMENTS must all be the composed string. Checked as a
# block rather than a line, because these span several lines and because the
# surrounding comments legitimately mention both macro names.
OFFBAND_FIRST_CALLS = [
    # observer MQTT -> CoreScope: the #1311 surface, two arguments
    ("examples/companion_radio/main.cpp", "offband::wifiObserverSetMeshContext(", 2),
    # repeater HA telemetry
    ("examples/simple_repeater/main.cpp", "g_telemetry.begin(", 1),
    # repeater MQTT pool -> CoreScope
    ("examples/simple_repeater/main.cpp", "offband::repeaterMqttPool().begin(", 1),
]

# Surfaces that must report the MeshCore BASE alone: the splash's MIT
# attribution line and the GUI field literally named `meshcore`.
MESHCORE_ONLY_SURFACES = [
    ("examples/companion_radio/ui-new/UITask.cpp", "offband::SplashInfo si("),
    ("examples/companion_radio/ui-orig/UITask.cpp", "offband::SplashInfo si("),
    ("examples/companion_radio/ui-orig/UITask.cpp", "char *version = strdup("),
    ("examples/companion_radio/ui-tiny/UITask.cpp", "const char *ver ="),
    ("examples/companion_radio/ui-gui/UITask.cpp", "bootVersionLine("),
    ("examples/companion_radio/ui-gui/UITask.cpp", "snprintf(d->meshcore,"),
    ("examples/simple_repeater/main.cpp", "ui_task.begin("),
    ("examples/simple_room_server/main.cpp", "ui_task.begin("),
    ("examples/simple_sensor/main.cpp", "ui_task.begin("),
]


def _line_with(rel, anchor):
    for line in read(rel).splitlines():
        if anchor in line:
            return line
    raise AssertionError("anchor %r not found in %s -- update this guard" % (anchor, rel))


def test_offband_first_surfaces_use_firmware_version():
    for rel, anchor in OFFBAND_FIRST_SURFACES:
        line = _line_with(rel, anchor)
        check(
            "FIRMWARE_VERSION" in line,
            "%s (%r) must report FIRMWARE_VERSION, the composed Offband-first "
            "string. This is a surface that reported the bare MeshCore base "
            "before #2383: %s" % (rel, anchor, line.strip()),
        )


def _strip_comments(text):
    """Remove // and /* */ comments. Crude but enough for a call's arguments.

    Needed because this guard COUNTS macro names, and a comment inside a call
    mentioning `FIRMWARE_VERSION` would otherwise count as an argument -- so a
    call site that had been switched to the wrong macro could still pass
    (Gemini review, 2026-12-01).
    """
    out = []
    i, n = 0, len(text)
    while i < n:
        if text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j < 0 else j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            i = n if j < 0 else j + 2
        else:
            out.append(text[i])
            i += 1
    return "".join(out)


def _call_block(rel, anchor):
    """A call's argument text, from `anchor` to its BALANCED closing paren.

    Balanced rather than `find(");")`: a nested call, or a string literal
    containing `);`, ends the naive scan early and the count then comes from a
    fragment. Comments are stripped first, so the open-paren depth is not
    thrown off by one inside a comment either.
    """
    text = _strip_comments(read(rel))
    i = text.find(anchor)
    check(i >= 0, "call %r not found in %s -- update this guard" % (anchor, rel))
    # From the END of the anchor, not its start: `offband::repeaterMqttPool().begin(`
    # has a `()` inside the anchor itself, and scanning from the start balanced
    # on THAT pair and returned an empty block. Every anchor here ends with the
    # call's own `(`, so begin the scan on that character.
    start = text.find("(", i + len(anchor) - 1)
    check(start >= 0, "no open paren after %r in %s" % (anchor, rel))
    depth, j, in_str = 0, start, None
    while j < len(text):
        c = text[j]
        if in_str:
            if c == "\\":
                j += 2
                continue
            if c == in_str:
                in_str = None
        elif c in ('"', "'"):
            in_str = c
        elif c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth == 0:
                return text[start:j]
        j += 1
    raise AssertionError("unbalanced call %r in %s" % (anchor, rel))


def test_the_call_block_parser_handles_nesting_and_comments():
    """The guard's own parser, tested -- it is the thing everything else rests on."""
    import tempfile

    sample = (
        'void f() {\n'
        '  // FIRMWARE_VERSION in a comment must not count\n'
        '  thing.begin(\n'
        '      helper(a, b),            /* FIRMWARE_VERSION here either */\n'
        '      "a string with );",\n'
        '      FIRMWARE_VERSION);\n'
        '}\n'
    )
    d = tempfile.mkdtemp()
    p = os.path.join(d, "sample.cpp")
    with open(p, "w", encoding="utf-8") as f:
        f.write(sample)

    global REPO
    saved = REPO
    try:
        REPO = d
        block = _call_block("sample.cpp", "thing.begin(")
        check(
            block.count("FIRMWARE_VERSION") == 1,
            "parser counted %d FIRMWARE_VERSION in a block with one real "
            "argument, two comment mentions and a `);` inside a string: %r"
            % (block.count("FIRMWARE_VERSION"), block),
        )
    finally:
        REPO = saved


def test_offband_first_calls_pass_the_composed_version():
    """Every version argument on a reporting surface, counted.

    Counted and not merely present: the observer takes TWO, and it published
    the MeshCore base on both for months because nothing here looked (#1311).
    """
    for rel, anchor, expected in OFFBAND_FIRST_CALLS:
        block = _call_block(rel, anchor)
        got = block.count("FIRMWARE_VERSION")
        check(
            got == expected,
            "%s: %s should pass FIRMWARE_VERSION %d time(s), found %d. This "
            "surface reports the firmware version to CoreScope or Home "
            "Assistant, so it takes the composed Offband-first string (#2383)."
            % (rel, anchor, expected, got),
        )
        check(
            "MESHCORE_VERSION" not in block,
            "%s: %s must not report the bare MeshCore base -- that is the "
            "#1311 bug" % (rel, anchor),
        )


def test_meshcore_only_surfaces_use_meshcore_version():
    for rel, anchor in MESHCORE_ONLY_SURFACES:
        line = _line_with(rel, anchor)
        check(
            "MESHCORE_VERSION" in line,
            "%s (%r) renders the MeshCore base alone, so it must use "
            "MESHCORE_VERSION, not the composed string: %s"
            % (rel, anchor, line.strip()),
        )
        check(
            "FIRMWARE_VERSION" not in line,
            "%s (%r) would render the whole composed version on a line that "
            "says 'MeshCore': %s" % (rel, anchor, line.strip()),
        )


def test_nothing_stringifies_the_version_macro():
    """`#FIRMWARE_VERSION` would not survive the concatenated host fallback.

    `#define FIRMWARE_VERSION "host-" MESHCORE_VERSION` is two literal tokens.
    Stringifying it yields `"\\"host-\\" MESHCORE_VERSION"`, not `"host-v1.17.0"`.
    Nothing does this today; this fails if someone starts (Gemini review).
    """
    bad = re.compile(r'#\s*FIRMWARE_VERSION|\b(?:X?STR|STRINGIFY|TOSTRING)\s*\(\s*FIRMWARE_VERSION')
    hits = []
    for root, _dirs, files in os.walk(REPO):
        if any(skip in root for skip in (".git", ".pio", "worktrees", "node_modules")):
            continue
        for fn in files:
            if not fn.endswith((".c", ".cpp", ".h", ".hpp", ".ino")):
                continue
            p = os.path.join(root, fn)
            try:
                with open(p, "r", encoding="utf-8", errors="replace") as f:
                    if bad.search(f.read()):
                        hits.append(os.path.relpath(p, REPO))
            except OSError:
                continue
    check(not hits, "FIRMWARE_VERSION is stringified in: " + ", ".join(hits))


def test_build_tag_is_read_in_every_cppdefines_shape():
    """#222 must not die quietly because SCons handed us a string, not a tuple."""
    cases = [
        ([("OFFBAND_BUILD_TAG", "diag")], "diag"),
        (["OFFBAND_BUILD_TAG=diag"], "diag"),
        (["-DSOMETHING", ("OTHER", "1"), ["OFFBAND_BUILD_TAG", "diag"]], "diag"),
        ([{"OFFBAND_BUILD_TAG": "diag"}], "diag"),
        (['OFFBAND_BUILD_TAG="diag"'], "diag"),
        (["OFFBAND_BUILD_TAG"], None),          # bare define: not a tag
        (["OFFBAND_BUILD_TAG="], None),         # empty value: not a tag
        ([("OTHER", "diag")], None),
        ([], None),
        (None, None),
    ]
    for defines, expected in cases:
        got = v.build_tag_from_defines(defines)
        check(
            got == expected,
            "build_tag_from_defines(%r) gave %r, expected %r" % (defines, got, expected),
        )


def test_a_malformed_offband_tag_fails_the_build():
    """`offband-1.7.1` (no `v`) must not quietly ship as an untagged build."""
    try:
        v.compose("v1.17.0", "offband-1.7.1", "ca8bbf4")
    except v.VersionError:
        pass
    else:
        raise AssertionError("a tag missing the `v` must raise, not fall back to the SHA")
    # ...but the untagged sentinel is not a malformed tag.
    check(
        v.compose("v1.17.0", v.UNTAGGED_SENTINEL, "ca8bbf4") == "ca8bbf4-1.17.0",
        "the untagged sentinel must still compose SHA-first",
    )


def test_the_live_tree_composes_and_fits():
    """What a real release build of THIS tree would report."""
    base = v.meshcore_version(read(v.MESHCORE_VERSION_SOURCE))
    out = v.compose(base, "offband-v1.7.1", "ca8bbf4")
    check(out.endswith("-" + base.lstrip("v")), "composed %r does not end in the base %r" % (out, base))
    check(not out.startswith(base.lstrip("v")), "composed %r is MeshCore-first" % out)
    print("  live tree would report: " + out)


if __name__ == "__main__":
    failures = []
    tests = [(n, f) for n, f in sorted(globals().items())
             if n.startswith("test_") and callable(f)]
    for name, fn in tests:
        # Catch BaseException-but-for-exits, not just AssertionError: a test that
        # raises something unexpected has still failed, and letting it escape here
        # would abort the run with a non-zero exit and NO failure list -- a red run
        # that does not read as red. That trap has cost this project real time.
        try:
            fn()
            print("ok   " + name)
        except Exception as e:  # noqa: BLE001 -- deliberate, see above
            failures.append((name, e))
            print("FAIL " + name + ": " + type(e).__name__ + ": " + str(e))
    print("\n%d/%d passed" % (len(tests) - len(failures), len(tests)))
    sys.exit(1 if failures else 0)
