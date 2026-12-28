#!/usr/bin/env python
"""Offband #2769: nRF52 SafeBoot reads the battery against the reference its math assumes.

Why this exists
---------------
On nRF52, SafeBoot selects the SAADC reference with `analogReference(VBAT_AR_INTERNAL)`,
or the core's `AR_INTERNAL` (3.6 V full scale) when the variant doesn't define it. It then
converts counts to millivolts with `SAFEBOOT_AREF_VOLTAGE`, which falls back to the
variant's `AREF_VOLTAGE`, then to 3.6. Nothing ties those two together. A variant whose
board reads at `AR_INTERNAL_3_0` (AREF_VOLTAGE 3.0) and which turns SafeBoot on without
`VBAT_AR_INTERNAL` reads every cell 17% low (3.0 / 3.6): a charged 4.0 V cell reads
3.33 V, below the 3400 mV sleep line, and the board goes back to sleep at every boot.
The MeshTracker X1 was one define away from shipping exactly that (#2739 finding 4).

The rule
--------
For every nRF52 variant with SafeBoot enabled, the full scale of the reference SafeBoot
selects must equal the full scale its math uses. Both are resolved the way SafeBoot.cpp
resolves them. A value this script can't resolve is a failure, not a pass.

Limits, stated rather than hidden
---------------------------------
Same unit and parsing as check_safeboot_wake_source.py: the variant DIRECTORY, so a macro
set in any env counts for all of them, and text rules over the ini and headers. Fuel-gauge
SafeBoot (SAFEBOOT_GAUGE_BQ27220) reads no ADC and is out of scope.

Run:  python scripts/check_safeboot_vbat_reference.py [--verbose]
Exit: 0 clean, 1 on any violation. Paired negative tests in
      scripts/test_check_safeboot_vbat_reference.py
"""

import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from check_safeboot_wake_source import (  # noqa: E402
    VARIANTS_DIR, define_value, is_nrf52, read_variant, strip_c_comments,
    strip_ini_comments)

# Full scale of each nRF52 SAADC reference the Adafruit core offers for analogReference(),
# in volts: the internal 0.6 V reference divided by the gain the core pairs with it.
REFERENCE_FULL_SCALE = {
    "AR_INTERNAL": 3.6,
    "AR_INTERNAL_3_0": 3.0,
    "AR_INTERNAL_2_4": 2.4,
    "AR_INTERNAL_1_8": 1.8,
    "AR_INTERNAL_1_2": 1.2,
}
SAFEBOOT_DEFAULT_REFERENCE = "AR_INTERNAL"
SAFEBOOT_DEFAULT_AREF = 3.6

# Variants that mismatch on today's tree. The first run of this check found them (#2783).
# Not yet proven on hardware, and not fixed here: the X1 plan (#2739) only keeps the X1
# from joining them. Listed so a NEW variant can't add the defect while #2783 settles
# these. An entry that stops mismatching is a failure, so the list only shrinks.
KNOWN_MISMATCH = {
    "gat562_30s_mesh_kit", "gat562_mesh_evb_pro", "gat562_mesh_tracker_pro",
    "heltec_rc52", "heltec_t096", "heltec_t114",
    "ikoka_handheld_nrf", "ikoka_nano_nrf", "ikoka_stick_nrf",
    "lilygo_techo", "lilygo_techo_card", "lilygo_techo_lite",
    "mesh_pocket", "muziworks_r1_neo", "rak4631", "rak_wismesh_tag", "sensecap_solar",
    "thinknode_m1", "thinknode_m3", "thinknode_m6", "wio_wm1110", "xiao_nrf52",
}

# Below this many checked variants the check is not looking at the tree it thinks it is.
COVERAGE_FLOOR = 25


def number(text):
    """3.0 from '(3.0)', '3.0f', '(3.0F)'; None when it isn't a plain number."""
    bare = re.sub(r"[()\s]", "", text or "")
    bare = re.sub(r"[fF]$", "", bare)
    try:
        return float(bare)
    except ValueError:
        return None


def check_variant(name, ini, headers, known=frozenset()):
    """(applies, problems): applies = nRF52 with ADC SafeBoot enabled. `known` is the
    set of variants allowed to mismatch (KNOWN_MISMATCH in the real run)."""
    ini = strip_ini_comments(ini)
    headers = strip_c_comments(headers)
    if not is_nrf52(ini):
        return False, []
    enabled = define_value("SAFE_BOOT_DISABLED", ini, headers) is None and (
        define_value("SAFEBOOT_PIN_VBAT_READ", ini, headers) is not None
        or define_value("PIN_VBAT_READ", ini, headers) is not None)
    if not enabled:
        return False, []

    ref_name = define_value("VBAT_AR_INTERNAL", ini, headers) or SAFEBOOT_DEFAULT_REFERENCE
    ref_name = re.sub(r"[()\s]", "", ref_name)
    selected = REFERENCE_FULL_SCALE.get(ref_name)

    aref_src = define_value("SAFEBOOT_AREF_VOLTAGE", ini, headers)
    aref_from = "SAFEBOOT_AREF_VOLTAGE"
    if aref_src is None:
        aref_src = define_value("AREF_VOLTAGE", ini, headers)
        aref_from = "AREF_VOLTAGE"
    assumed = SAFEBOOT_DEFAULT_AREF if aref_src is None else number(aref_src)
    if aref_src is None:
        aref_from = "SafeBoot's default"

    problems = []
    if selected is None:
        problems.append("%s: VBAT_AR_INTERNAL is %r, which this check can't resolve to a "
                        "full scale -- add it to REFERENCE_FULL_SCALE" % (name, ref_name))
    elif assumed is None:
        problems.append("%s: %s is %r, which isn't a plain number" % (name, aref_from, aref_src))
    else:
        mismatch = abs(selected - assumed) > 1e-6
        if mismatch and name not in known:
            problems.append("%s: SafeBoot reads the battery at %s (%.1f V full scale) but its "
                            "math assumes %.1f V (%s), so every reading is %.0f%% %s. Define "
                            "VBAT_AR_INTERNAL to match, or SAFEBOOT_AREF_VOLTAGE"
                            % (name, ref_name, selected, assumed, aref_from,
                               abs(assumed / selected - 1.0) * 100.0,
                               "low" if assumed < selected else "high"))
        elif not mismatch and name in known:
            problems.append("%s: listed in KNOWN_MISMATCH but now matches -- remove the "
                            "entry (#2783)" % name)
    return True, problems


def main(argv):
    verbose = "--verbose" in argv
    problems, checked, seen = [], [], set()
    for name in sorted(os.listdir(VARIANTS_DIR)):
        path = os.path.join(VARIANTS_DIR, name)
        if not os.path.isfile(os.path.join(path, "platformio.ini")):
            continue
        ini, headers = read_variant(path)
        applies, probs = check_variant(name, ini, headers, KNOWN_MISMATCH)
        problems += probs
        if applies:
            checked.append(name)
            seen.add(name)
    for name in sorted(KNOWN_MISMATCH - seen):
        problems.append("%s: listed in KNOWN_MISMATCH but is not an nRF52 SafeBoot variant "
                        "-- remove the entry" % name)
    if len(checked) < COVERAGE_FLOOR:
        problems.append("only %d nRF52 SafeBoot variants found (floor %d) -- the variant "
                        "scan is broken" % (len(checked), COVERAGE_FLOOR))
    if verbose:
        for name in checked:
            print("  checked %s" % name)
    for p in problems:
        print("FAIL " + p)
    print("%d nRF52 SafeBoot variants checked, %d known mismatches (#2783), %d problem(s)"
          % (len(checked), len(KNOWN_MISMATCH), len(problems)))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
