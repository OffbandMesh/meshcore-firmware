#!/usr/bin/env python3
"""Self-test for scripts/check_repeat_freq_default.py (Offband #1656).

A check nobody tests is a check that silently stops checking. The specific way this
one could rot is the dangerous one: it is GREEN today only because the live mismatch
is recorded as an accepted exception, so "it passes" proves nothing on its own. What
has to be proved is that it goes RED when the relationship actually breaks.

So these cases drive `evaluate()` directly with synthetic envs, rather than the real
PlatformIO config. No `pio` and no network needed.

Run from the repo root:
    python scripts/test_repeat_freq_default.py
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import check_repeat_freq_default as chk  # noqa: E402

COMPANION = "+<../examples/companion_radio/*.cpp>"
REPEATER = "+<../examples/simple_repeater/*.cpp>"

# What the REAL policy header currently ships. Only the parser test uses this, and it
# has to track the header -- that is the point of that test. 910525 joined in #1762.
REAL_DEFAULTS = [(433000, 433000), (869495, 869495), (910525, 910525), (918000, 918000)]

# A SYNTHETIC list for the evaluate() cases below, deliberately NOT the real one. Those
# cases are about the decision logic -- accepted exception, new mismatch, stale
# exception -- and wiring them to the shipped list would mean every change to the list
# silently rewrote what they test. 910525 is absent here on purpose, so the mismatch
# paths still have a frequency to exercise.
DEFAULTS = [(433000, 433000), (869495, 869495), (918000, 918000)]

failures = []


def check(label, condition, detail=""):
    if condition:
        print("  PASS %s" % label)
    else:
        print("  FAIL %s %s" % (label, detail))
        failures.append(label)


def env(name, flags, src=COMPANION, platform="espressif32"):
    return (name, src, flags, platform)


# --- the parsers -----------------------------------------------------------------

print("parsers:")

ranges, err = chk.parse_default_ranges(
    os.path.join(os.path.dirname(os.path.abspath(__file__)), "..",
                 "src", "helpers", "ClientRepeatPolicy.h")
)
check("reads the real policy header", err is None and ranges == REAL_DEFAULTS,
      "err=%r ranges=%r" % (err, ranges))

# The header's shape changing must be a loud error, not a silently empty list -- an
# empty allowed list would make every frequency a mismatch and bury the real cause.
_, missing_err = chk.parse_default_ranges(os.devnull)
check("a header it cannot parse is an error, not an empty list", missing_err is not None)

check("parses a build-time override",
      chk.parse_ranges_from_macro("{902000,928000},{433000,433000}")
      == [(902000, 928000), (433000, 433000)])

# --- MHz -> kHz, the case with teeth ---------------------------------------------

print("mhz_to_khz:")

check("869.495 rounds to 869495, not 869494", chk.mhz_to_khz("869.495") == 869495,
      "got %r" % chk.mhz_to_khz("869.495"))
check("910.525 -> 910525", chk.mhz_to_khz("910.525") == 910525)
check("433 -> 433000", chk.mhz_to_khz("433") == 433000)
check("869.618 -> 869618", chk.mhz_to_khz("869.618") == 869618)

print("in_ranges:")
check("lower bound inclusive", chk.in_ranges(433000, DEFAULTS))
check("one below is out", not chk.in_ranges(432999, DEFAULTS))
check("one above is out", not chk.in_ranges(433001, DEFAULTS))
check("a band range contains its middle", chk.in_ranges(915000, [(902000, 928000)]))

# --- the decision: the green case -------------------------------------------------

print("evaluate -- accepted state:")

known = {910525: "the open #1519 decision"}
checked, fatal, known_by_freq = chk.evaluate(
    [env("a_companion_radio_ble", "-D LORA_FREQ=910.525")], DEFAULTS, known
)
check("the recorded mismatch is accepted, not fatal", not fatal, "fatal=%r" % fatal)
check("and it is reported as known", list(known_by_freq) == [910525])
check("and the env was counted", checked == 1)

# With no exceptions recorded, an allowed frequency produces nothing at all. (Passing
# `known` here instead would correctly ALSO raise a stale-exception failure, since no
# env in this one-env list ships on 910525 -- that case is asserted separately below.)
checked, fatal, _ = chk.evaluate(
    [env("a_companion_radio_ble", "-D LORA_FREQ=918.0")], DEFAULTS, {}
)
check("an allowed frequency is silent", not fatal and checked == 1,
      "fatal=%r checked=%d" % (fatal, checked))

# --- the decision: the cases that MUST go red -------------------------------------

print("evaluate -- must fail:")

# This is the #1481 regression class: someone moves a default to a different
# non-whitelisted frequency. If this ever stops failing, the check is worthless.
checked, fatal, _ = chk.evaluate(
    [env("a_companion_radio_ble", "-D LORA_FREQ=915.0")], DEFAULTS, {}
)
check("a NEW unlisted mismatch is fatal", len(fatal) == 1, "fatal=%r" % fatal)
check("and the message names the frequency", fatal and "915000" in fatal[0])

# Both failures must be reported together, not one hiding the other: a tree that has
# BOTH a new mismatch and a now-dead exception should say so about each.
checked, fatal, _ = chk.evaluate(
    [env("a_companion_radio_ble", "-D LORA_FREQ=915.0")], DEFAULTS, known
)
check("a new mismatch and a dead exception are both reported", len(fatal) == 2,
      "fatal=%r" % fatal)

# The exception must not be allowed to rot. Both ways it can go stale:
checked, fatal, _ = chk.evaluate(
    [env("a_companion_radio_ble", "-D LORA_FREQ=918.0")], DEFAULTS, known
)
check("a stale exception (no env uses it) is fatal", len(fatal) == 1, "fatal=%r" % fatal)
check("and it says to delete the entry", fatal and "Delete the entry" in fatal[0])

resolved = DEFAULTS + [(910525, 910525)]
checked, fatal, _ = chk.evaluate(
    [env("a_companion_radio_ble", "-D LORA_FREQ=910.525")], resolved, known
)
check("an exception resolved by widening the list is fatal", len(fatal) == 1,
      "fatal=%r" % fatal)
check("and it says the mismatch is resolved", fatal and "IS now on the allowed list" in fatal[0])

# A companion env with no frequency at all cannot be reasoned about -- fail, do not skip.
checked, fatal, _ = chk.evaluate(
    [env("a_companion_radio_ble", "-D MAX_CONTACTS=350")], DEFAULTS, {}
)
check("a companion env with no LORA_FREQ is fatal", len(fatal) == 1, "fatal=%r" % fatal)

# A HOST env is the one exception to the line above, and a real one: the native GUI
# shells (platform = native) compile the companion sources to run on a development
# machine. They have no radio and resolve no LORA_FREQ, and before they were skipped
# they turned this check red on a tree where nothing was actually wrong.
checked, fatal, _ = chk.evaluate(
    [env("native_gui_shell", "-std=c++17", platform="native")], DEFAULTS, {}
)
check("a host env with no LORA_FREQ is skipped, not fatal", not fatal, "fatal=%r" % fatal)
check("and it is not counted as checked", checked == 0, "checked=%d" % checked)

# The skip takes BOTH halves. `platform = native` is also how a LoRa node on an embedded
# Linux board gets built, and that node transmits -- so a native env that ships a
# frequency is judged like any other. Without this, the skip would be a way for a real
# radio to dodge the one check that catches a silently lost feature.
checked, fatal, _ = chk.evaluate(
    [env("native_sbc_companion", "-D LORA_FREQ=915.0", platform="native")], DEFAULTS, {}
)
check("a native env that SHIPS a frequency is still judged", len(fatal) == 1,
      "fatal=%r" % fatal)
check("and it is counted as checked", checked == 1, "checked=%d" % checked)

# A device env on an unlisted frequency stays fatal, with the platform stated outright
# rather than left to the fixture default.
checked, fatal, _ = chk.evaluate(
    [env("a_companion_radio_ble", "-D LORA_FREQ=915.0", platform="espressif32")],
    DEFAULTS, {},
)
check("a device env is still judged", len(fatal) == 1, "fatal=%r" % fatal)

# ...and so does a device env with no frequency at all. Asserted here with an explicit
# device platform, so the case cannot be read as resting on the fixture default.
checked, fatal, _ = chk.evaluate(
    [env("a_companion_radio_ble", "-D MAX_CONTACTS=350", platform="espressif32")],
    DEFAULTS, {},
)
check("a device env with no LORA_FREQ is fatal, platform stated", len(fatal) == 1,
      "fatal=%r" % fatal)

# The platform text is a package reference, so it can carry a version the way any
# PlatformIO package can. Matching the bare string would turn CI red on a host env that
# merely pins its toolchain.
print("evaluate -- platform spellings:")

check("bare native", chk.is_native_platform("native"))
check("version-pinned native", chk.is_native_platform("native@^1.2.3"))
check("spaced version spec", chk.is_native_platform("native @ ~1.1.3"))
check("surrounding whitespace", chk.is_native_platform("  native  "))
check("a device platform is not native", not chk.is_native_platform("espressif32"))
check("a pinned device platform is not native",
      not chk.is_native_platform("espressif32@6.4.0"))
check("no platform option at all is not native", not chk.is_native_platform(""))
# Substring matches must not count: these are different platforms.
check("nativesim is not native", not chk.is_native_platform("nativesim"))
check("linux_native is not native", not chk.is_native_platform("linux_native"))

checked, fatal, _ = chk.evaluate(
    [env("native_gui_lock", "-std=c++17", platform="native@^1.2.3")], DEFAULTS, {}
)
check("a version-pinned host env is skipped, not fatal",
      not fatal and checked == 0, "fatal=%r checked=%d" % (fatal, checked))

checked, fatal, _ = chk.evaluate(
    [env("a_companion_radio_ble", "-D LORA_FREQ=nonsense")], DEFAULTS, {}
)
check("an unparseable LORA_FREQ is fatal", len(fatal) == 1, "fatal=%r" % fatal)

checked, fatal, _ = chk.evaluate(
    [env("a_companion_radio_ble",
         "-D LORA_FREQ=910.525 -D ALLOWED_REPEAT_FREQ_RANGE=garbage")], DEFAULTS, {}
)
check("an unparseable override is fatal, not silently ignored", len(fatal) == 1,
      "fatal=%r" % fatal)

# --- scope: only companion envs ---------------------------------------------------

print("evaluate -- scope:")

checked, fatal, _ = chk.evaluate(
    [env("a_repeater", "-D LORA_FREQ=915.0", src=REPEATER)], DEFAULTS, {}
)
check("a repeater env is not checked at all", checked == 0 and not fatal,
      "checked=%d fatal=%r" % (checked, fatal))

# A per-env override is honoured, so a variant can legitimately ship on its own band.
checked, fatal, _ = chk.evaluate(
    [env("a_companion_radio_ble",
         "-D LORA_FREQ=915.0 -D ALLOWED_REPEAT_FREQ_RANGE={902000,928000}")],
    DEFAULTS, {},
)
check("a build-time override makes its own frequency allowed", not fatal and checked == 1,
      "fatal=%r" % fatal)

print("")
if failures:
    print("FAILED: %d case(s): %s" % (len(failures), ", ".join(failures)))
    sys.exit(1)
print("OK: all cases passed.")
