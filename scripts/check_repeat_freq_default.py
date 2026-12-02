#!/usr/bin/env python3
"""Assert the relationship between the frequency a companion env SHIPS on and the
frequencies on which it is allowed to ENABLE repeat (Offband #1656).

The defect this guards against, which already happened:

  A companion may be told to forward other nodes' traffic ("Off-Grid Repeat"), and
  enabling it is refused unless the radio sits on one of a small allowed list.
  #1481 moved the shipped default to 910.525 MHz, which was not on that list. So
  every node left at the shipped default could not enable a shipped, user-visible
  feature, and nothing in the tree noticed -- the relationship between "the
  frequency we ship" and "the frequencies repeat permits" was asserted nowhere.
  It surfaced only when a community member hit it (#1519), and was resolved by
  adding the frequency (#1762). This check is what stops it recurring.

  That is a config-to-config relationship between two files nobody edits together.
  It needs no build and no device, which is exactly the kind of thing config-lint
  is for.

Checking the RESOLVED config, not grepping the .ini files, is deliberate: LORA_FREQ
is inherited through `extends` chains and overridden per variant, so only
PlatformIO's own interpolation knows what an env really ships on. The allowed list
is read from src/helpers/ClientRepeatPolicy.h, which has been its single source of
truth since #1653, so this check cannot drift from the firmware's real list.

KNOWN MISMATCHES -- READ THIS BEFORE "FIXING" A FAILURE
-------------------------------------------------------
The invariant HOLDS today, and `KNOWN_MISMATCHES` is empty. It did not always: when
this check was written, 910.525 was the shipped default and was not on the allowed
list, and which way to resolve that was an open owner decision (#1519). Demanding the
invariant then would have sat red and blocked every unrelated PR, so the mismatch was
recorded as an explicit exception instead. #1762 resolved it by adding the frequency,
this check went red saying the exception no longer applied, and the entry was deleted.

The exception mechanism stays because the situation recurs. An exception is recorded
with the issue that owns the decision, and the check fails on:

  * a mismatch at any OTHER frequency -- i.e. someone moves a default again, which
    is precisely the #1481 regression this exists to catch;
  * an exception that no longer applies -- the list gained the frequency, or no
    companion env ships on it any more. So the exception cannot quietly rot, and
    whoever resolves #1519 is told to delete it.

Exits non-zero and names every offender. Run from the repo root:
    python scripts/check_repeat_freq_default.py
"""

import json
import os
import re
import subprocess
import sys

POLICY_HEADER = os.path.join("src", "helpers", "ClientRepeatPolicy.h")

# A companion env is one that compiles the companion role; the client-repeat flag
# exists nowhere else, so repeater and room-server envs are legitimately free to ship
# on any frequency and are not checked.
#
# This is a PATH marker because there is nothing better: the tree defines no companion
# role flag (no -D ROLE_COMPANION or equivalent exists anywhere in platformio.ini or the
# variant files), so what an env compiles is the only signal available. Two consequences,
# recorded so the next reader does not go looking:
#   * if the directory is RENAMED, the marker goes stale and would silently match
#     nothing -- guarded below by asserting the directory exists;
#   * if a SECOND companion-like role were added at a different path, this check would
#     not see it. Nothing can detect that automatically without a role flag; adding one
#     is the fix, and this comment is the pointer to it. (Gemini review, #1656.)
COMPANION_MARKER = "examples/companion_radio"
COMPANION_DIR = os.path.join("examples", "companion_radio")

# Mismatches that are accepted TODAY, each with the issue that owns the decision.
# Keyed by frequency in kHz. Delete an entry the moment it stops being true -- the
# check will tell you to, and refuse to pass until you do.
#
# EMPTY, and that is the goal state. It held one entry: 910525, the shipped US default
# that #1481 introduced and #1519 could not resolve without an owner decision. That
# decision landed in #1762 -- the frequency joined the allowed list -- and this check
# immediately went red saying "that frequency IS now on the allowed list ... Delete the
# entry", which is how the entry came to be deleted. The mechanism worked; leaving the
# dict in place, empty, so the next exception has an obvious home and inherits the
# contract above.
KNOWN_MISMATCHES = {}


def parse_default_ranges(header_path):
    """The default allowed list, read out of the policy header's #else branch.

    The header is the single source of truth (#1653). Only the #else branch is the
    DEFAULT list; the #ifdef branch is a build-time override, handled per env below.
    """
    try:
        with open(header_path, "r", encoding="utf-8") as fh:
            text = fh.read()
    except OSError as exc:
        return None, "could not read %s: %s" % (header_path, exc)

    block = re.search(
        r"#ifdef\s+ALLOWED_REPEAT_FREQ_RANGE.*?#else(.*?)#endif", text, re.S
    )
    if not block:
        return None, (
            "could not find the ALLOWED_REPEAT_FREQ_RANGE #ifdef/#else/#endif block "
            "in %s -- the header's shape changed and this check needs updating" % header_path
        )

    ranges = [
        (int(lo), int(hi))
        for lo, hi in re.findall(r"\{\s*(\d+)\s*,\s*(\d+)\s*\}", block.group(1))
    ]
    if not ranges:
        return None, "found the default block in %s but no { lower, upper } pairs" % header_path
    return ranges, None


def parse_ranges_from_macro(value):
    """Parse an `-D ALLOWED_REPEAT_FREQ_RANGE={a,b},{c,d}` override's value."""
    return [
        (int(lo), int(hi))
        for lo, hi in re.findall(r"\{\s*(\d+)\s*,\s*(\d+)\s*\}", value)
    ]


def flatten(value):
    """Resolved options come back as either a string or a list of strings."""
    if value is None:
        return ""
    if isinstance(value, (list, tuple)):
        return "\n".join(str(v) for v in value)
    return str(value)


def mhz_to_khz(text):
    """'910.525' -> 910525, rounding rather than truncating.

    Same reasoning as freqMhzToKhz in the policy header: 869.495 is an allowed
    frequency whose float lands just BELOW the integer, so truncation reads 869494
    and would report a false mismatch. Python floats are doubles so the error is far
    smaller, but rounding costs nothing and removes the question.
    """
    return int(round(float(text) * 1000.0))


def is_native_platform(platform):
    """True for PlatformIO's host platform, version spec and whitespace tolerated.

    `platform` arrives as the raw option text, so it may carry a version the way any
    PlatformIO package reference can -- `native`, `native@^1.2.3`, `native @ ~1.1.3`.
    Compare the package NAME, which is the part before the '@'.

    A platform given as a URL or a local path is deliberately NOT recognized here. It
    then falls through and the env is judged like any other, which for a host shell
    means a loud failure asking for a frequency rather than a silent skip. That is the
    safe direction for a guard whose job is to catch a silently lost feature: a false
    alarm gets looked at, a false pass does not.
    """
    return platform.split("@")[0].strip() == "native"


def in_ranges(khz, ranges):
    return any(lo <= khz <= hi for lo, hi in ranges)


def evaluate(envs, default_ranges, known_mismatches):
    """The whole decision, as a pure function so it can be tested without PlatformIO.

    `envs` is a sequence of (name, build_src_filter, build_flags, platform)
    strings. Returns
    (checked, fatal, known_by_freq) -- the same shape main() reports.
    """
    checked = 0
    fatal = []
    # Accepted mismatches are aggregated by frequency rather than listed per env: every
    # companion env inherits the same root default, so listing them produces hundreds of
    # identical lines and buries the one line that matters.
    known_by_freq = {}
    seen_known_freqs = set()

    for name, src_filter, flags, platform in envs:
        if COMPANION_MARKER not in src_filter:
            continue

        freq_match = re.search(r"-D\s*LORA_FREQ\s*=\s*([0-9.]+)", flags)

        # A host env compiles the companion sources to run them on the development
        # machine -- the native GUI shells, for one. It has no radio, so it ships on no
        # frequency and can enable no repeat flag; demanding a -D LORA_FREQ of it would
        # be demanding a frequency for a program that never transmits.
        #
        # The skip is on PLATFORM rather than on a name pattern, so a host env added
        # under a new name needs no change here. It is also the NARROWEST skip that
        # does the job: a native env that DOES resolve a frequency is still judged,
        # because `platform = native` is how a LoRa node on an embedded Linux board
        # would be built too, and such a node transmits. Only the combination
        # "host platform AND ships no frequency" is a host shell.
        if is_native_platform(platform) and not freq_match:
            continue

        if not freq_match:
            fatal.append(
                "%s: compiles the companion role but resolves no LORA_FREQ. An env "
                "with no frequency comes up on whatever the role header defaults to, "
                "which is not something this check can reason about -- give it an "
                "explicit -D LORA_FREQ." % name
            )
            continue

        try:
            freq_khz = mhz_to_khz(freq_match.group(1))
        except ValueError:
            fatal.append("%s: LORA_FREQ=%r is not a number" % (name, freq_match.group(1)))
            continue

        override = re.search(r"-D\s*ALLOWED_REPEAT_FREQ_RANGE\s*=\s*(\S+)", flags)
        if override:
            ranges = parse_ranges_from_macro(override.group(1))
            if not ranges:
                fatal.append(
                    "%s: defines ALLOWED_REPEAT_FREQ_RANGE but no { lower, upper } "
                    "pair could be parsed from %r" % (name, override.group(1))
                )
                continue
            source = "its own ALLOWED_REPEAT_FREQ_RANGE"
        else:
            ranges = default_ranges
            source = "the default list in %s" % POLICY_HEADER

        checked += 1

        if in_ranges(freq_khz, ranges):
            continue

        allowed = ", ".join("%d" % lo if lo == hi else "%d-%d" % (lo, hi) for lo, hi in ranges)
        if freq_khz in known_mismatches:
            seen_known_freqs.add(freq_khz)
            entry = known_by_freq.setdefault(freq_khz, {"allowed": allowed, "envs": []})
            entry["envs"].append(name)
        else:
            fatal.append(
                "%s: ships on %d kHz, which is NOT in [%s] per %s. A companion on this "
                "frequency cannot enable repeat at all. Either put the frequency on the "
                "allowed list, change what the env ships on, or -- if this is a "
                "deliberate accepted state -- add it to KNOWN_MISMATCHES in this script "
                "with the issue that owns the decision."
                % (name, freq_khz, allowed, source)
            )

    # An exception that no longer applies is itself a failure: it would otherwise hide
    # a real mismatch forever, and it is how whoever resolves #1519 learns to remove it.
    for freq_khz, reason in known_mismatches.items():
        if freq_khz in seen_known_freqs:
            continue
        if in_ranges(freq_khz, default_ranges):
            fatal.append(
                "KNOWN_MISMATCHES still lists %d kHz, but that frequency IS now on the "
                "allowed list -- the mismatch is resolved. Delete the entry from "
                "scripts/check_repeat_freq_default.py. Its recorded reason was: %s"
                % (freq_khz, reason)
            )
        else:
            fatal.append(
                "KNOWN_MISMATCHES lists %d kHz, but no companion env ships on it any "
                "more, so the exception is dead. Delete the entry from "
                "scripts/check_repeat_freq_default.py. Its recorded reason was: %s"
                % (freq_khz, reason)
            )

    return checked, fatal, known_by_freq


def main():
    # The marker is a path, so a rename would make it match nothing and the check would
    # pass having examined zero envs. Catch that at the source rather than relying on the
    # zero-checked guard below, so the message names the actual cause.
    if not os.path.isdir(COMPANION_DIR):
        print(
            "ERROR: %s does not exist, so COMPANION_MARKER %r cannot identify companion "
            "envs any more. The role directory was renamed or moved -- update both "
            "constants in this script." % (COMPANION_DIR, COMPANION_MARKER)
        )
        return 2

    default_ranges, err = parse_default_ranges(POLICY_HEADER)
    if err:
        print("ERROR: %s" % err)
        return 2

    try:
        raw = subprocess.check_output(
            ["pio", "project", "config", "--json-output"],
            stderr=subprocess.STDOUT,
        )
    except (subprocess.CalledProcessError, OSError) as exc:
        out = getattr(exc, "output", b"")
        if isinstance(out, bytes):
            out = out.decode("utf-8", "replace")
        print("ERROR: could not read PlatformIO config:\n%s" % (out or exc))
        return 2

    config = json.loads(raw.decode("utf-8", "replace"))

    envs = []
    for section, options in config:
        if not section.startswith("env:"):
            continue
        opts = dict(options)
        envs.append(
            (
                section[4:],
                flatten(opts.get("build_src_filter")),
                flatten(opts.get("build_flags")),
                flatten(opts.get("platform")),
            )
        )

    checked, fatal, known_by_freq = evaluate(envs, default_ranges, KNOWN_MISMATCHES)

    if checked == 0 and not fatal:
        print(
            "ERROR: no companion env was checked. Either the companion marker %r no "
            "longer appears in any env's build_src_filter, or the config could not be "
            "resolved. A check that silently examines nothing is worse than no check."
            % COMPANION_MARKER
        )
        return 2

    known_env_count = 0
    for freq_khz in sorted(known_by_freq):
        entry = known_by_freq[freq_khz]
        envs = entry["envs"]
        known_env_count += len(envs)
        sample = ", ".join(envs[:3])
        if len(envs) > 3:
            sample += ", +%d more" % (len(envs) - 3)
        print(
            "KNOWN: %d companion env(s) ship on %d kHz, which is not in [%s]."
            % (len(envs), freq_khz, entry["allowed"])
        )
        print("       e.g. %s" % sample)
        print("       accepted because: %s" % KNOWN_MISMATCHES[freq_khz])

    if fatal:
        print("")
        print("FAIL: the shipped frequency and the repeat whitelist disagree.")
        for line in fatal:
            print("  - %s" % line)
        return 1

    print(
        "OK: %d companion env(s) checked; %d on an accepted mismatch; no new ones."
        % (checked, known_env_count)
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
