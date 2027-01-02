#!/usr/bin/env python3
"""Offband #2973 (Epic A of #2737): one versioned status dataset for the public dashboard.

Why this exists
---------------
Build health and release downloads live in two places nobody can see at once: the
nightly survey, which is a 90-day CI artifact, and the releases API. This produces one
document carrying both, so a page -- or a person at a command line -- can answer "what
is the state of the fleet" from a single file. The JSON is useful on its own: it
answers the #2524 board-shipping question with no page in existence.

THE RULE THAT SHAPES THIS SCRIPT
--------------------------------
**Run conclusion is never consulted. Ingestion keys off artifact presence and schema
validity.**

Every scheduled nightly run since 2026-12-28 concludes `failure`, because individual
`build` chunk jobs fail when envs in them fail to compile and 84 currently do -- and
every one of those runs still produced a complete, valid `nightly-results` artifact. A
consumer filtering on `conclusion == "success"` would therefore ingest nothing, ever,
and render a blank page that reads as a healthy empty fleet.

`pick_survey_run()` is where that rule is executable, and it is tested in both
directions. The approach mirrors the "Fetch the previous run's survey" step already in
`.github/workflows/nightly-build.yml` (#2736), which filters on `status=completed` and
walks candidates until one has a readable artifact. That step is prior art that got
this right; this is the same rule in Python so it can be tested.

REFUSING TO EMIT IS A FEATURE
-----------------------------
A missing artifact, a truncated file, an unknown schema or a zero env total is a hard
failure that writes nothing. There is no zero-valued fallback document, because the
difference between a dashboard that is down and a dashboard that is lying is the whole
point of the exercise.

`nightly_diff.py` reads the same survey and does the OPPOSITE -- it degrades a bad
document to None. That is correct there: its failure mode is "no predecessor", and a
first run must not report every current failure as a regression. Its failure mode and
this script's are genuinely opposed, which is why the lenient `_read` there is not
reused here.

What it produces
----------------
See `SCHEMA`/`build_document`. Every figure traces to an entry under `sources`, which
is #2737's traceability criterion -- the page states where each panel's numbers came
from rather than asking the reader to trust them.

Run:
  python scripts/build_status_dataset.py --survey nightly-results.json \\
      --releases releases.json --out firmware_status.json
  python scripts/build_status_dataset.py --from-github --out firmware_status.json

Exit: 0 document written, 1 the generated output failed the leak scan (nothing
written), 2 bad input (nothing written).
"""

from __future__ import annotations

import argparse
import datetime as dt
import importlib.util
import io
import json
import re
import subprocess
import sys
import zipfile
from collections import Counter
from pathlib import Path

# ─── The schema this script emits ─────────────────────────────────────────────

# 2 (#2997): `build_health` figures are firmware-only. Host unit-test environments
# moved out of the headline counts into `build_health.host_tests`, and the survey's
# own figures are carried verbatim under `build_health.survey`. A schema-1 consumer
# reading schema 2 would show 67 failures where it used to show 84 and be right to,
# but `release_eligible_pass` changed meaning, so the version moves.
#
# Also in 2: `manufacturer` on every record that carries a board (#2998); history rows
# carry `run_id` and can be backfilled from retained nightly artifacts; and
# `build_health.baseline` gives the figures as of the most recent tag of ANY channel,
# or says why it has none (#2999). Additive, except for `release_eligible_pass`.
#
# And, still in 2 because schema 2 has not been published yet: every history row carries
# `basis` (see `COUNTING_BASIS`), and `build_health.backfill.corrected_days` names any
# day whose published figures this run restated, with the old figures and the new
# (#3020). `basis` is the only field here a consumer MUST NOT ignore when comparing two
# rows -- that is the whole point of it.
SCHEMA = 2

# Survey schemas this script knows how to read. An unknown version is refused rather
# than guessed at: a survey that grew a field is harmless, but one that CHANGED the
# meaning of `summary.total` would be read as a healthy fleet shrinking.
SURVEY_SCHEMAS_SUPPORTED = frozenset({1})

REPO = "OffbandMesh/meshcore-firmware"
NIGHTLY_WORKFLOW = "nightly-build.yml"
SURVEY_ARTIFACT = "nightly-results"
SURVEY_FILENAME = "nightly-results.json"

# Releases whose assets are REPLACED IN PLACE rather than published once. Their
# download counts are not comparable with a real release's and must never be folded
# into a per-board or per-role total (owner ruling, 2026-12-31: "List separately").
#
# Separated by TAG, not by the `prerelease` flag. A tagged beta such as
# `offband-v1.6.0-beta1` sets `prerelease: true` and is nonetheless a real release with
# stable assets that belong in the totals. Using the flag would silently drop it.
ROLLING_TAGS = frozenset({"diag-builds"})

# ─── Importing sibling scripts ────────────────────────────────────────────────
# Same pattern as nightly_collect.py: these are scripts beside this one, not an
# installed package, so there is nothing on sys.path to import them from.


_SIBLINGS: dict[str, object] = {}


def _sibling(name: str):
    if name not in _SIBLINGS:
        spec = importlib.util.spec_from_file_location(
            name, Path(__file__).with_name(f"{name}.py"))
        assert spec and spec.loader, f"cannot load sibling script {name}.py"
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        _SIBLINGS[name] = mod
    return _SIBLINGS[name]


class BadInput(Exception):
    """Input that must stop the run rather than produce a partial document."""


# ─── Deriving board and role from an env name ─────────────────────────────────

# Longest match wins, so `repeater_display` is never read as `repeater` and
# `companion_radio_ble` is never read as `companion_ble`. Sorted by length at import
# rather than trusted to the order written here, because a future editor adding a role
# in the wrong place would otherwise mislabel silently.
#
# #2997: `companion_radio_serial` and `companion_radio_ethernet` were simply absent,
# so ThinkNode_M5 and M7 published with no board and no role at all.
ROLE_SUFFIXES = tuple(sorted((
    "companion_observer_wifi",
    "companion_radio_ethernet",
    "companion_radio_serial",
    "companion_radio_ble",
    "companion_radio_usb",
    "companion_radio_wifi",
    "companion_ble",
    "companion_usb",
    "repeater_display",
    "repeater",
    "room_server",
    "sensor",
    "kiss_modem",
    "terminal_chat",
), key=len, reverse=True))

# Spellings of a role that are not the canonical one (#2997). These are real env
# names, not typos to be fixed at the source: renaming an env breaks every release
# asset already published under the old name. Mapping them here keeps the dashboard
# showing ONE role per role -- `Generic_ESPNOW_repeatr` belongs in the same pivot row
# as every other repeater, not in a row of its own called `repeatr`.
#
# Matched by the same longest-wins search as the canonical names, so an alias never
# shadows a longer real suffix.
ROLE_ALIASES = {
    "repeatr": "repeater",
    "room_svr": "room_server",
}

# Every spelling the search looks for, canonical and alias alike.
ROLE_LOOKUPS = tuple(sorted(
    set(ROLE_SUFFIXES) | set(ROLE_ALIASES), key=len, reverse=True
))

# Build-flavour suffixes that sit AFTER the role, in either order, and sometimes both.
# `heltec_rcc6_companion_observer_wifi_diag` and `..._companion_radio_ble_gui_diag`
# are both real env names.
#
# `testdiag` is retired but not gone: the 1.5.0-beta4/5/6 releases shipped 18
# `heltec_rc32_*_testdiag-*` assets, and those releases are still in the dataset. Found
# by running this against live sources, not by reading the env list -- the current
# `.github/release-envs.txt` has no trace of it.
#
# #2997: `bridge_espnow` and `bridge_rs232` are modifiers, not roles. A repeater with
# an ESP-NOW or RS-232 bridge is still a repeater, and reading the bridge as a role of
# its own would scatter 13 repeaters across three pivot rows -- which is exactly what
# the board x role pivot in #2995 exists to avoid. Recorded as a decision, not assumed:
# see #2997 for the reasoning.
ENV_MODIFIERS = ("testdiag", "diag", "gui", "bridge_espnow", "bridge_rs232")

# Host unit-test environments. `platform = native` in platformio.ini, built and run
# with `pio test`, no `main()` of their own.
#
# They are not boards and must never enter the board dimension of this dataset: owner
# ruling, 2027-01-01, after the live page showed 17 of them among its 84 "failures".
# They appear as failures at all only because nightly-build.yml surveys every env with
# `pio run`, which cannot link a test env -- the survey bug is #3007, filed under
# #2524, and is NOT fixed here. This dataset simply refuses to call them boards.
#
# Name-based rather than read from platformio.ini, so the generator stays usable
# against an archived survey whose env set no longer matches this checkout.
# `test_build_status_dataset.py` asserts this predicate matches exactly the
# `platform = native` envs in platformio.ini and nothing else, so the convention is
# enforced against the real config rather than trusted.
#
# ⚠ CHANGING WHAT IS COUNTED? BUMP `COUNTING_BASIS` BELOW. Excluding these envs is
# exactly the change that stranded one published history row on an older basis (#3020).
HOST_TEST_PREFIX = "native"

# ══════════════════════════════════════════════════════════════════════════════
# WHICH ENVS THE HEADLINE FIGURES COUNT. BUMP THIS WHEN THAT SET CHANGES.
# ══════════════════════════════════════════════════════════════════════════════
#
# Stamped into every history row, and the ONLY thing that makes a row comparable with
# its neighbours. A trend is a series of measurements of the same thing; change what is
# measured without saying so and the series silently becomes a chart of two things.
#
# That is not hypothetical. #2997 stopped counting the 17 `native*` host unit-test envs,
# and the already-published `2026-12-31` row kept reporting 687/603/84 where the same
# artifact recomputes to 670/603/67. The series then read 84 -> 84 -> 67 and credited
# the FOLLOWING day with a 17-failure improvement that had happened the day before
# (#3020). Nothing in the document said so, and nothing could have.
#
# `merge_backfilled` recomputes any row whose basis is not this one, from the retained
# nightly artifact, so a bump repairs the series instead of splicing two different
# measurements together. Bumping therefore costs one recompute pass over the retention
# window and nothing else.
#
# Bump it for anything that changes WHICH ENVS ARE COUNTED in total/pass/fail:
#   - excluding or re-including a class of env (this is what #2997 did)
#   - moving envs between the headline counts and `host_tests`
#   - changing how `skipped` envs are reconciled into the totals
# Do NOT bump it for anything that only adds fields, changes the board/role/manufacturer
# dimensions, or changes presentation: those do not make two days incomparable.
#
# 1: every surveyed env, host tests included. Published through 2026-12-31.
# 2: host unit-test envs excluded from the headline figures (#2997).
COUNTING_BASIS = 2

# ─── Who makes the board (#2998) ──────────────────────────────────────────────
#
# The owner asked for release downloads broken down by manufacturer: "for Heltec how
# many companion boards, how many repeater boards". Nothing in this repository records
# who makes a board -- not HARDWARE.md, not the variant headers -- so the mapping is
# curated here, and it is curated rather than derived for one reason: a brand guessed
# from a string is a false claim about a real company, published.
#
# Two tables. `..._EXACT` is for boards whose names do not carry their maker and is
# checked first; `..._PREFIXES` covers the families whose env names begin with the
# vendor. Longest prefix wins, matching is case-insensitive (`Heltec_v3` and
# `heltec_v4` are one manufacturer), and anything unmatched becomes
# MANUFACTURER_UNCLASSIFIED rather than a guess. A board in the dataset with no entry
# FAILS A TEST, so a newly supported board cannot quietly shrink a vendor's count.
MANUFACTURER_UNCLASSIFIED = "unclassified"
# "Generic" is the owner's word for these (2027-01-01) and says the true thing: the
# board is an off-the-shelf module nobody brands. It is NOT the same as
# `unclassified`, which means the maker is unknown -- and the page must keep them
# apart, because "we know this has no maker" and "we do not know its maker" are
# different facts about the fleet.
MANUFACTURER_UNBRANDED = "Generic"

BOARD_MANUFACTURER_EXACT = {
    # Seeed's own brands: the board names say XIAO, SenseCAP, Wio or T1000 and never
    # say Seeed.
    "t1000e": "Seeed Studio",
    "wio-e5-mini": "Seeed Studio",
    "PicoW": "Raspberry Pi",
    # T-Beam is LilyGo's, and these two env names are the only LilyGo boards that do
    # not start with `LilyGo`.
    "Tbeam_SX1262": "LilyGo",
    "Tbeam_SX1276": "LilyGo",
    # A customized build is not a manufactured board. Owner ruling, 2027-01-01:
    # "Neither Offband, nor QCC, nor OKI manufacture a board." Both of these are
    # off-the-shelf ProMicro modules carrying a heavily customized firmware build --
    # the badge even uses a stock CardKB. Crediting ourselves, or OKI-Mesh, as their
    # manufacturer would put us in a vendor list beside Heltec and Seeed on the
    # strength of work that is not manufacturing.
    "QCC_Badge": MANUFACTURER_UNBRANDED,
    "OKIMesh_Solar": MANUFACTURER_UNBRANDED,
    "ProMicro": MANUFACTURER_UNBRANDED,
    # Our own variant settles this one: variants/mesh_pocket/platformio.ini sets
    # `board = heltec_mesh_pocket` and `-D HELTEC_MESH_POCKET`. There is also a RAK
    # WisMesh Pocket on the market, so the name alone does not decide it.
    "Mesh_pocket": "Heltec",
    # Owner attribution, 2027-01-01. No independent source found for the maker; his
    # word is the best evidence there is, and he said "I think", so treat a
    # contradicting first-hand source as reason to revisit rather than to argue.
    "KeepteenLT1": "Keepteen",
    # variants/muziworks_r1_neo/ -- the directory name is the only record of the maker
    # anywhere in this repository.
    "R1Neo": "MuziWorks",
    # Seeed's SenseCAP MeshTracker X1; the env name says neither.
    "MeshTracker_X1": "Seeed Studio",
    "wio_wm1110": "Seeed Studio",
    "T_Beam_S3_Supreme_SX1262": "LilyGo",
}

# Boards whose maker was LOOKED FOR and not established, as distinct from a board
# nobody has got to yet. Both render as unclassified on the page; the difference is
# that a board in neither table fails `test_every_dataset_board_is_mapped`, so a newly
# supported board cannot quietly land in the unclassified bucket.
#
# Do not fill these in from a retailer listing alone. These names would be published
# as claims about real companies, and "sold on AliExpress by mtoolstec" does not
# establish who designed or makes a board. If you know the answer first-hand, move the
# entry into BOARD_MANUFACTURER_EXACT with a comment saying how you know.
BOARD_MANUFACTURER_UNKNOWN = frozenset({
    # Nobody here has heard of it and no source was found. Owner, 2027-01-01:
    # "Meshtiny never heard of."
    "Meshtiny",
})

BOARD_MANUFACTURER_PREFIXES = {
    "heltec": "Heltec",
    "lilygo": "LilyGo",
    "rak": "RAKwireless",
    "xiao": "Seeed Studio",
    "sensecap": "Seeed Studio",
    "wiotracker": "Seeed Studio",
    "ebyte": "Ebyte",
    "m5stack": "M5Stack",
    "waveshare": "Waveshare",
    "tenstar": "Tenstar",
    "minewsemi": "MinewSemi",
    "meshsmith": "Meshsmith",
    "meshadventurer": "Meshadventurer",
    "thinknode": "Elecrow",
    "nibble": "Retia",
    "ikoka": "Ikoka",
    "meshnology": "Meshnology",
    # Owner attribution, 2027-01-01: "GAT562 is MTools." Sold through
    # shop.mtoolstec.com, which spells the brand MTools Tec; one hobbyist wiki names
    # Shenzhen GAT IoT Technology as the factory behind the boards, which is a
    # different question from whose product they are.
    "gat562": "MTools Tec",
    # Neil Hao's Nano and Station series, credited in Meshtastic's own hardware docs.
    "station_g": "B&Q Consulting",
    "nano_g": "B&Q Consulting",
    # Seeed again: everything Wio is theirs.
    "wio": "Seeed Studio",
    # Not a brand. A carrier board around somebody else's radio module, sold by nobody
    # in particular -- `Generic_E22` is an Ebyte MODULE on an unbranded board, and
    # crediting Ebyte with the board would overstate what is known.
    "generic": MANUFACTURER_UNBRANDED,
}

_MANUFACTURER_PREFIXES_LONGEST_FIRST = tuple(sorted(
    BOARD_MANUFACTURER_PREFIXES, key=len, reverse=True
))


def manufacturer_for(board: str | None) -> str | None:
    """Who makes `board`, or MANUFACTURER_UNCLASSIFIED when this repo cannot say.

    Returns None for no board at all -- a host test env, or an asset with no env --
    which is not the same as a board whose maker is unknown, and the page shows them
    differently.
    """
    if not isinstance(board, str) or not board:
        return None
    if board in BOARD_MANUFACTURER_EXACT:
        return BOARD_MANUFACTURER_EXACT[board]
    low = board.lower()
    for prefix in _MANUFACTURER_PREFIXES_LONGEST_FIRST:
        if low.startswith(prefix):
            return BOARD_MANUFACTURER_PREFIXES[prefix]
    return MANUFACTURER_UNCLASSIFIED


def is_host_test_env(env: str | None) -> bool:
    """True for a host unit-test environment, which has no board and never ships."""
    if not isinstance(env, str) or not env:
        return False
    return env == HOST_TEST_PREFIX or env.startswith(HOST_TEST_PREFIX + "_")


def split_env(env: str) -> tuple[str | None, str | None, list[str]]:
    """`(board, role, modifiers)` for an env name, or `(None, None, mods)` if unknown.

    Returning None rather than guessing is deliberate: a mislabeled role on a
    dashboard is worse than an unlabeled one, and `unclassified` counts are visible.
    `test_build_status_dataset.py` asserts every env in `.github/release-envs.txt`
    resolves, so a naming change breaks a test instead of quietly mislabeling a board.
    """
    if not isinstance(env, str) or not env:
        return None, None, []
    # A host unit-test env has no board, and saying so is the whole point: before
    # #2997, `native_kiss_modem` resolved to a board literally called `native`.
    if is_host_test_env(env):
        return None, None, []
    # Some envs carry a trailing underscore (`Xiao_C6_repeater_`). It is not a role.
    stem = env.rstrip("_")
    mods: list[str] = []
    stripping = True
    while stripping:
        stripping = False
        for mod in ENV_MODIFIERS:
            if stem.lower().endswith("_" + mod):
                mods.append(mod)
                stem = stem[: -len(mod) - 1].rstrip("_")
                stripping = True
    # Case-insensitive, because `Ebyte_EoRa-S3_Repeater` and `ThinkNode_M5_Repeater`
    # capitalize the role (#2997). Only the MATCH is case-blind -- the role value
    # returned is always the canonical lower-case one, so the dashboard never shows
    # `Repeater` and `repeater` as two roles, and the board keeps its own casing.
    low = stem.lower()
    # The matches below slice `stem` by the length of a lowercase spelling, which only
    # lines up while lowering preserves length. It does for ASCII, and PlatformIO env
    # names are ASCII -- but `"İ".lower()` is two characters, so a non-ASCII name would
    # slice the board name off by one silently. Compare the unlowered stem instead:
    # the match then simply fails and the env reports an unresolved board, which is the
    # honest outcome and is already surfaced.
    if len(low) != len(stem):
        low = stem
    for spelling in ROLE_LOOKUPS:
        role = ROLE_ALIASES.get(spelling, spelling)
        if low == spelling:
            return "", role, sorted(set(mods))
        if low.endswith("_" + spelling):
            return stem[: -len(spelling) - 1].rstrip("_"), role, sorted(set(mods))
    return None, None, sorted(set(mods))


# ─── Reading the survey ───────────────────────────────────────────────────────


def _describe_json_error(text: str, err: json.JSONDecodeError) -> str:
    """Say whether the document ran out or is malformed. They have different causes.

    A truncated artifact is an upload or download that was cut short and will usually
    fix itself next run; malformed JSON at a position with bytes after it is a
    generator bug. Reporting both as "invalid JSON" sends the reader looking in the
    wrong place.
    """
    tail = text[err.pos:].strip()
    # `Invalid \escape` is raised when a document is cut inside an escape sequence --
    # a truncation whose message says nothing about termination. Position at the end
    # of the content is the reliable signal; the message is a secondary one.
    at_end = err.pos >= len(text.rstrip())
    if not tail or at_end or "Unterminated" in err.msg:
        return f"truncated: JSON ends unexpectedly at line {err.lineno} column {err.colno}"
    return f"malformed JSON at line {err.lineno} column {err.colno}: {err.msg}"


def load_survey(path: str | Path) -> dict:
    """A validated schema-1 survey document, or raise BadInput.

    Validation is strict on purpose -- see the module docstring.
    """
    p = Path(path)
    if not p.is_file():
        raise BadInput(f"survey artifact not found: {p}")
    try:
        raw = p.read_text(encoding="utf-8")
    except (OSError, UnicodeDecodeError) as exc:
        raise BadInput(f"survey artifact unreadable: {p}: {exc}") from exc
    if not raw.strip():
        raise BadInput(f"survey artifact is empty: {p}")
    try:
        doc = json.loads(raw)
    except json.JSONDecodeError as exc:
        raise BadInput(f"survey artifact {p}: {_describe_json_error(raw, exc)}") from exc
    if not isinstance(doc, dict):
        raise BadInput(f"survey artifact {p}: top level is {type(doc).__name__}, not an object")

    schema = doc.get("schema")
    if schema not in SURVEY_SCHEMAS_SUPPORTED:
        raise BadInput(
            f"survey schema {schema!r} is not one this script can read "
            f"({sorted(SURVEY_SCHEMAS_SUPPORTED)}). Refusing to guess at its meaning."
        )

    summary = doc.get("summary")
    if not isinstance(summary, dict):
        raise BadInput("survey has no `summary` object")
    results = doc.get("results")
    if not isinstance(results, list):
        raise BadInput("survey has no `results` list")
    total = summary.get("total")
    if not isinstance(total, int) or total <= 0:
        raise BadInput(
            f"survey reports total={total!r}. A fleet of zero envs is a broken survey, "
            "not a healthy one."
        )
    _check_survey_consistency(doc, summary, results, total)
    return doc


def _check_survey_consistency(doc: dict, summary: dict, results: list, total: int) -> None:
    """The summary and the rows must agree, or the document is refused.

    Without this, a survey whose `summary` says 84 failures while `results` carries
    none -- a half-written or partially-downloaded artifact -- publishes a page reading
    "84 failing" above an empty list. Every number is individually plausible and the
    whole is a lie, which is the exact failure class this script exists to prevent.
    `nightly_collect.py` reconciles and de-duplicates upstream; trusting that it always
    did, with no check here, is how the lie would get through.
    """
    for key in ("pass", "fail", "skipped"):
        value = summary.get(key)
        if not isinstance(value, int) or isinstance(value, bool) or value < 0:
            raise BadInput(f"survey summary `{key}` is {value!r}, not a count")
    counted = summary["pass"] + summary["fail"] + summary["skipped"]
    if counted != total:
        raise BadInput(
            f"survey summary does not add up: pass+fail+skipped = {counted}, "
            f"total = {total}"
        )
    eligible = summary.get("release_eligible_pass")
    if not isinstance(eligible, int) or isinstance(eligible, bool) or eligible < 0:
        raise BadInput(f"survey `release_eligible_pass` is {eligible!r}, not a count")
    if eligible > summary["pass"]:
        raise BadInput(
            f"survey reports {eligible} release-eligible passes out of "
            f"{summary['pass']} passes"
        )

    envs = [r.get("env") for r in results if isinstance(r, dict)]
    if len(envs) != len(results):
        raise BadInput("survey `results` contains a non-object row")
    if len(results) != total:
        raise BadInput(
            f"survey has {len(results)} result row(s) but reports total={total}. A "
            "partially written artifact must not be published as a complete survey."
        )
    duplicates = sorted(e for e, n in Counter(envs).items() if n > 1)
    if duplicates:
        raise BadInput(
            f"survey reports {len(duplicates)} env(s) more than once "
            f"(e.g. {duplicates[:3]}); counts derived from it would double-count"
        )
    failing_rows = sum(1 for r in results if r.get("status") == "fail")
    if failing_rows != summary["fail"]:
        raise BadInput(
            f"survey summary says {summary['fail']} failing env(s) but `results` "
            f"carries {failing_rows}. Refusing to publish a failure count the rows "
            "do not support."
        )


# ─── Panels ───────────────────────────────────────────────────────────────────


def build_health(survey: dict) -> dict:
    """The build-health panel: firmware figures, with host test envs counted apart.

    The headline figures used to be the survey's own summary, untouched, on the
    principle that `nightly_collect.py` already reconciles reported rows against
    expected envs and a second count here would be a divergent opinion on the same
    question. That principle still holds for the survey's numbers -- which is why they
    are carried through verbatim under `survey` rather than discarded.

    What changed (#2997, owner ruling 2027-01-01) is that the survey answers a
    different question than this panel does. It reports every environment it built,
    and 18 of those are `platform = native` host unit-test environments that are not
    firmware, have no board, and ship to nobody. On the live page they were 17 of the
    84 "failures" and 17 of the 29 `link`-class failures -- not because anything is
    broken, but because nightly-build.yml builds every env with `pio run`, which
    cannot link a test env (#3007, filed under #2524, not fixed here).

    So the headline figures are firmware-only, counted from `results`, and the host
    test figures sit beside them under `host_tests`. They are published rather than
    dropped: a reader must be able to see that 17 environments were set aside, not
    find a number that silently shrank.

    Recounting is safe here only because it is checked. `reconcile_survey()` has
    already asserted `summary.total == len(results)`, and this function asserts that
    its own two partitions add back up to the survey's figures. A divergence raises
    rather than publishing two numbers that disagree.
    """
    summary = survey["summary"]
    rows = [r for r in survey["results"] if isinstance(r, dict)]
    firmware = [r for r in rows if not is_host_test_env(r.get("env"))]
    host = [r for r in rows if is_host_test_env(r.get("env"))]

    def _count(subset: list[dict], status: str) -> int:
        return sum(1 for r in subset if r.get("status") == status)

    def _classes(subset: list[dict]) -> dict:
        tally: dict[str, int] = {}
        for r in subset:
            if r.get("status") != "fail":
                continue
            key = r.get("error_class") or "unclassified"
            tally[key] = tally.get(key, 0) + 1
        return dict(sorted(tally.items()))

    # Every partition must add back up to what the survey reported. A mismatch means
    # the survey's summary and its rows disagree, and publishing either one would be
    # publishing a number nothing supports.
    for field, status in (("total", None), ("pass", "pass"), ("fail", "fail"),
                          ("skipped", "skipped")):
        reported = summary.get(field)
        if reported is None:
            continue
        counted = (len(rows) if status is None
                   else _count(firmware, status) + _count(host, status))
        if reported != counted:
            raise BadInput(
                f"survey summary reports {field}={reported} but its rows carry "
                f"{counted} (firmware + host test). Refusing to publish figures the "
                "rows do not support."
            )

    # `release_eligible_pass` belongs in that reconciliation too, and was left out of
    # it at first -- the loop above covers the status fields only, while the docstring
    # claimed the partitions add back up to the survey's figures, full stop. It is the
    # one figure whose MEANING changed in schema 2 (firmware-only), so an unchecked
    # disagreement between the rows' flags and the survey's count is exactly the kind
    # of unsupported number the rest of this function refuses to publish.
    reported_eligible = summary.get("release_eligible_pass")
    if reported_eligible is not None:
        counted_eligible = sum(
            1 for r in rows
            if r.get("status") == "pass" and bool(r.get("release_eligible"))
        )
        if reported_eligible != counted_eligible:
            raise BadInput(
                f"survey summary reports release_eligible_pass={reported_eligible} but "
                f"its rows carry {counted_eligible}. Refusing to publish figures the "
                "rows do not support."
            )

    failing = []
    for row in firmware:
        if row.get("status") != "fail":
            continue
        env = row.get("env")
        board, role, mods = split_env(env)
        failing.append({
            "env": env,
            "error_class": row.get("error_class") or "unclassified",
            "release_eligible": bool(row.get("release_eligible")),
            "board": board,
            "manufacturer": manufacturer_for(board),
            "role": role,
            "modifiers": mods,
        })
    failing.sort(key=lambda r: (r["error_class"], r["env"] or ""))
    return {
        "total": len(firmware),
        "pass": _count(firmware, "pass"),
        "fail": _count(firmware, "fail"),
        "skipped": _count(firmware, "skipped"),
        # Recomputed firmware-only, because the survey's own figure counts a host test
        # env as release-eligible: that flag is `not env.endswith("_diag")` and a test
        # env passes it.
        #
        # As of 2027-01-01 this changes nothing -- all 17 surveyed host test envs
        # FAIL, so none of them reached a pass count, and the firmware figure and the
        # survey's are both 562. It is recomputed anyway because the equality is a
        # coincidence of #3007: the moment that survey bug is fixed and those envs
        # build, the survey's figure would start counting unit tests as shippable
        # firmware images. Do not simplify this back to `summary.get(...)`.
        "release_eligible_pass": sum(
            1 for r in firmware
            if r.get("status") == "pass" and bool(r.get("release_eligible"))
        ),
        "by_error_class": _classes(firmware),
        "failing": failing,
        # Set aside, not hidden. `fail` here is an artefact of #3007, not a defect in
        # the tests themselves: the native suite passes under `pio test`.
        "host_tests": {
            "total": len(host),
            "pass": _count(host, "pass"),
            "fail": _count(host, "fail"),
            "skipped": _count(host, "skipped"),
            "by_error_class": _classes(host),
            "excluded_because": (
                "platform = native host unit-test environments: not firmware, no "
                "board, never shipped. Reported as failing by the nightly only "
                "because it builds every env with `pio run`, which cannot link a "
                "test env -- see #3007."
            ),
        },
        # The survey's own figures, verbatim, so the firmware figures above can always
        # be reconciled against their source without refetching the artifact.
        "survey": {
            "total": summary.get("total"),
            "pass": summary.get("pass"),
            "fail": summary.get("fail"),
            "skipped": summary.get("skipped"),
            "release_eligible_pass": summary.get("release_eligible_pass"),
            "by_error_class": dict(summary.get("by_error_class") or {}),
        },
    }


def _asset_view(asset: dict, asset_env, catalog) -> dict:
    name = asset.get("name") or ""
    env = asset_env(name)
    board, role, mods = split_env(env) if env else (None, None, [])
    # The nRF52 erase images and their license notice are not built from an env, so
    # `asset_env` returns None for them by design. The flasher catalog already calls
    # them role `erase`, matched by exact name; say the same thing here rather than
    # leaving five assets a release genuinely ships looking unclassified. Board stays
    # None: they are per-softdevice, not per-board.
    if role is None and (name.startswith(catalog.ERASE_ASSET_STEM)
                         or name == catalog.ERASE_LICENSE_ASSET):
        role = "erase"
    # A download count is the headline figure on the page. `int(x or 0)` would turn a
    # string, a float or a null into a number and publish it, so the type is checked
    # instead: a count that is not a non-negative integer means the payload is not
    # what we think it is, and guessing produces a plausible wrong total.
    count = asset.get("download_count")
    if not isinstance(count, int) or isinstance(count, bool) or count < 0:
        raise BadInput(
            f"asset {name!r} has download_count={count!r}, which is not a count"
        )
    return {
        "name": name,
        "env": env,
        "board": board,
        "manufacturer": manufacturer_for(board),
        "role": role,
        "modifiers": mods,
        "downloads": count,
    }


def releases_view(releases: list, asset_env, catalog) -> tuple[list[dict], list[dict]]:
    """`(releases, rolling)`. Rolling pre-releases are split out, never summed in.

    `asset_env` is `gen_flasher_catalog.asset_env` -- the parsing the flasher catalog
    already does. Reusing it means the page sorts by board and role without knowing
    anything about our naming, and there is one place where asset naming is understood.
    """
    if not isinstance(releases, list):
        raise BadInput(f"releases payload is {type(releases).__name__}, not a list")
    if not releases:
        raise BadInput(
            "releases API returned an empty list. This repo has published releases, so "
            "zero means a broken or unauthenticated call, not a repo with no releases."
        )
    out: list[dict] = []
    rolling: list[dict] = []
    for rel in releases:
        if not isinstance(rel, dict):
            raise BadInput("releases payload contains a non-object entry")
        tag = rel.get("tag_name")
        if not isinstance(tag, str) or not tag:
            raise BadInput("a release has no tag_name")
        # A DRAFT release is not published. The API returns drafts to a caller with
        # push access -- which Epic B's job has -- so without this the dashboard would
        # announce an unreleased version during a release cut. There are no drafts
        # today; that is not a reason to let one through later.
        if rel.get("draft"):
            continue
        assets = [a for a in (rel.get("assets") or []) if isinstance(a, dict)]
        views = [_asset_view(a, asset_env, catalog) for a in assets]
        downloads = sum(a["downloads"] for a in views)
        if tag in ROLLING_TAGS:
            # No per-asset breakdown: the assets behind these counts are not the same
            # files they were last week, so an asset-level figure would invite exactly
            # the comparison the separation exists to prevent.
            rolling.append({
                "tag": tag,
                "published": rel.get("published_at"),
                "downloads": downloads,
                "asset_count": len(views),
                "note": "rolling pre-release; assets are replaced in place, so these "
                        "counts are not comparable with a release's",
            })
            continue
        out.append({
            "tag": tag,
            "published": rel.get("published_at"),
            "prerelease": bool(rel.get("prerelease")),
            "downloads": downloads,
            "asset_count": len(views),
            "assets": sorted(views, key=lambda a: a["name"]),
        })
    # The emptiness check above runs on the raw payload; this one runs on what
    # survived filtering. A payload of nothing but drafts would otherwise slip through
    # as a published dataset with no releases in it -- a zero-valued document by
    # another route.
    if not out and not rolling:
        raise BadInput(
            f"every one of the {len(releases)} release(s) in the payload was filtered "
            "out (all drafts?). Refusing to emit a dataset with no releases."
        )
    return out, rolling


# ─── History ──────────────────────────────────────────────────────────────────


def history_date(survey: dict, generated: str) -> str:
    """The date a history row belongs under: the SURVEY's date, not this run's.

    Deriving it from the wall clock loses a day at a midnight boundary. A run that
    starts at 23:59 UTC against a survey produced at 23:55 stamps tomorrow's date, so
    tomorrow's real run then reads as a same-day rerun and replaces it, and the night
    that was measured disappears into a day that had not happened yet.

    The survey's own `timestamp` is when the fleet was actually measured, which is what
    a history row means. `generated` is only the fallback for a survey that somehow has
    no timestamp, and that path is the degraded one.
    """
    ts = survey.get("timestamp")
    if isinstance(ts, str):
        try:
            # Parsed, not pattern-matched. A hyphen-position check accepts
            # "abcd-ef-ghi" as a date and would file a history row under it.
            return dt.date.fromisoformat(ts[:10]).isoformat()
        except ValueError:
            pass
    return generated[:10]


def append_history(previous: dict | None, date: str, health: dict,
                   run_id: str | None = None, timestamp: str | None = None) -> list[dict]:
    """Yesterday's rows plus today's, with every earlier row left byte-identical.

    History is append-only BY CONSTRUCTION rather than by policy: rows are copied
    through untouched and only the current date's row is written. Nightly artifacts
    expire at 90 days, so anything that recomputed history from artifacts would lose
    it -- the published dataset carries its own history instead (owner, 2026-12-31:
    "Okay on history").

    A same-day rerun REPLACES today's row rather than adding a second one, so running
    this twice in a day is idempotent. Rows for any other date are never rewritten,
    which is what the test asserts.
    """
    rows: list[dict] = []
    if isinstance(previous, dict) and isinstance(previous.get("history"), list):
        rows = [r for r in previous["history"]
                if isinstance(r, dict) and r.get("date") != date]
    rows.append({
        "date": date,
        "total": health.get("total"),
        "pass": health.get("pass"),
        "fail": health.get("fail"),
        # Same shape as a backfilled row, so a reader cannot tell -- and does not need
        # to tell -- whether a given day was written on the day or recovered later.
        "run_id": run_id,
        # When the survey measured the tree, not when this ran. The baseline needs the
        # instant, not the day: a tag cut late on a day the nightly ran early is a real
        # case, and a date-only comparison picks the survey from before the tag.
        "timestamp": timestamp,
        # What these figures count, so a later generator can tell whether this row is
        # comparable with its own rather than assuming it is (#3020).
        "basis": COUNTING_BASIS,
    })
    rows.sort(key=lambda r: str(r.get("date")))
    return rows


def _row_is_comparable(row) -> bool:
    """Does this history row count what today's figures count? See `COUNTING_BASIS`.

    Keyed on the row's own stamped basis, NOT on whether it happens to carry a `run_id`.
    An earlier draft of this fix used `run_id` presence, on the reasoning that only a
    pre-schema-2 generator omits one. That is true and it does identify the one stranded
    row -- but it answers the wrong question. It asks "is this row old?" when the
    question is "does this row count the same things?", so it would lock in every row
    written between #2997 and the NEXT change to the counted set, and the next such
    change would strand its own rows exactly as #2997 stranded `2026-12-31`, with no
    mechanism to notice. Found by the adversarial review of #3020, which called the
    run_id proxy "an ad-hoc hack coupling an identifier's existence to schema
    semantics" and was right.

    A row with no basis is pre-#3020 and therefore basis 1 at best; it is not assumed
    to be 1, because an unstamped row is exactly the case that cannot be shown to be
    anything. It is recomputed if it can be.
    """
    return isinstance(row, dict) and row.get("basis") == COUNTING_BASIS


def dates_not_needing_recompute(previous: dict | None, today: str) -> set:
    """Which surveyed days the backfill can skip: today's, plus every comparable row.

    A row on an older basis is deliberately NOT here, so the backfill fetches that day
    again and `merge_backfilled` can put the recomputed figures in its place (#3020).

    Its own function, rather than a set comprehension inline in `main`, purely so a test
    can reach it. The #3020 review pointed out that the equivalent inline expression was
    untestable and untested -- it could have filtered on the wrong predicate, or on
    nothing, and every test in the suite would still have passed.
    """
    rows = (previous or {}).get("history") or []
    known = {r.get("date") for r in rows if _row_is_comparable(r)}
    # Today's row is written by `append_history` from the survey in hand, so it is on
    # the current basis by definition and must never be fetched.
    known.add(today)
    return known


def merge_backfilled(rows: list[dict], extra: list[dict]) -> tuple[list, list]:
    """`rows`, plus any `extra` row for a date they do not have -- and, for a published
    row that cannot be shown to be on the current basis, the recomputed row in place of
    it.

    Append-only remains the default and remains the safety property: once a row carries
    a `run_id` it is NEVER recomputed, so it survives its artifact expiring at 90 days
    and the backfill can run on every publish without eroding what it seeded. If this
    freely replaced existing rows, a later run whose artifact had expired would blank a
    day that used to have figures, and the trend would quietly rewrite itself.

    The single exception is a row whose basis is not the current one -- see
    `_row_is_comparable`. Such a row reports a different thing from its neighbours, and
    no reader of the page could tell. It is replaced when, and only when, a recomputed
    row for that day is in hand; with no replacement available the old row is KEPT,
    because losing a real surveyed day outright is worse than carrying one that is
    merely on an older basis.

    Returns `(merged, corrected)`, where `corrected` names every day whose figures this
    changed and what they were before. A publish that quietly restates yesterday's
    numbers is not acceptable even when the new ones are right, so the caller records
    them in the document.
    """
    replacement: dict = {}
    for row in extra:
        if isinstance(row, dict):
            replacement.setdefault(row.get("date"), row)

    merged: list = []
    corrected: list = []
    used = set()
    have = set()
    for row in rows:
        date = row.get("date")
        recomputed = replacement.get(date)
        # `date not in used` keeps the substitution to the FIRST row of a duplicated
        # date. `append_history` dedupes only today's date, so a duplicate inherited
        # from a corrupted earlier publish can reach here; replacing both would put the
        # same object in the series twice and turn one bad row into two.
        if recomputed is not None and date not in used and not _row_is_comparable(row):
            merged.append(recomputed)
            corrected.append({
                "date": date,
                "was": {k: row.get(k) for k in ("total", "pass", "fail")},
                "now": {k: recomputed.get(k) for k in ("total", "pass", "fail")},
                "basis_was": row.get("basis"),
                "basis_now": recomputed.get("basis"),
            })
            used.add(date)
        else:
            merged.append(row)
        have.add(date)

    for date, row in replacement.items():
        if date not in have:
            merged.append(row)
            have.add(date)

    merged.sort(key=lambda r: str(r.get("date")))
    return merged, corrected


def backfill_history(known_dates: set, runs: list[dict], fetch) -> tuple[list, list]:
    """`(rows, skipped)` for surveyed days the published history does not have.

    `fetch(run)` puts that run's survey on disk and returns the path, or raises
    `BadInput`. Validation is then the module's own `load_survey`, so a backfilled day
    is held to exactly the same standard as the current one -- schema, summary shape, a
    non-zero env total and the row/summary reconciliation. A looser check here would
    let a day into the trend that would have been refused as today's figures.

    > **The rule this whole feature exists to hold applies here too: run conclusion is
    > NEVER consulted.** Every scheduled nightly since 2026-12-28 concludes `failure`,
    > because a build chunk job fails when any env in it fails to compile and 84 of 687
    > do -- which is the survey's whole point. Every one of those runs produced a
    > complete, valid artifact. A conclusion filter here would not gather "only good
    > days"; it would gather nothing and leave the page with no trend at all.

    A run whose artifact has expired, is missing, or fails validation is RECORDED as
    skipped rather than dropped in silence, and is never substituted with a
    neighbouring day's figures. A trend built by quietly borrowing yesterday's numbers
    for a day that was not surveyed is a fabricated measurement.

    One row per date. Where several runs share a date the newest wins, because `runs`
    is newest-first and a date already emitted is skipped -- a same-day re-run is the
    more current answer for that day.
    """
    rows: list[dict] = []
    skipped: list[dict] = []
    seen = set(known_dates)
    for run in runs:
        if not isinstance(run, dict):
            continue
        date = run.get("date")
        if not date or date in seen:
            continue
        try:
            doc = load_survey(fetch(run))
            health = build_health(doc)
        # Deliberately broad. The backfill is an ENHANCEMENT to a publish that has
        # already succeeded: today's figures are in hand by the time this runs. A disk
        # error, a truncated zip, a network fault or a bug in here must cost at most
        # the one day it was reaching for -- never the publish. `BadInput` alone is not
        # enough, because `fetch` does file IO and unzips attacker-irrelevant but
        # fallible bytes, and those raise OSError and BadZipFile, not BadInput.
        except Exception as exc:  # noqa: BLE001 -- see above
            skipped.append({"date": date, "run_id": run.get("id"),
                            "reason": f"{type(exc).__name__}: {exc}"[:300]})
            continue
        seen.add(date)
        rows.append({
            "date": date,
            # The survey's own stamp when it has one, else the run's start. Both say
            # when the tree was measured, which is what the baseline compares against.
            "timestamp": doc.get("timestamp") or run.get("started"),
            "total": health["total"],
            "pass": health["pass"],
            "fail": health["fail"],
            "run_id": run.get("id"),
            # Recomputed here and now, so it counts what today counts by definition --
            # which is the whole point of recomputing rather than carrying forward.
            "basis": COUNTING_BASIS,
        })
    return rows, skipped


# ─── The trend baseline (#2999) ───────────────────────────────────────────────


def latest_tag(releases: list[dict]) -> dict | None:
    """The most recent release of ANY channel -- stable, `-rc` or `-beta`.

    Owner ruling, asked and confirmed 2027-01-01: "Last tag of any channel is right."
    Not last stable. A beta cut after the last stable IS the thing the fleet moved to,
    so comparing against the older stable would understate what has changed since.

    Sorted by `published` rather than trusting the API's order: the releases payload is
    newest-first today, but a re-published or back-dated release would reorder it, and
    a baseline silently anchored to the wrong tag is a trend that lies quietly.

    `releases` here is already the dataset's own view, which excludes drafts and splits
    the rolling `diag-builds` pre-release out into `rolling` -- so a rolling container
    can never become the baseline tag.
    """
    dated = [r for r in releases
             if isinstance(r, dict) and isinstance(r.get("published"), str)
             and r.get("published") and isinstance(r.get("tag"), str)]
    if not dated:
        return None
    return max(dated, key=lambda r: r["published"])


def _row_is_after(row: dict, tag_date: str, tag_published: str) -> bool:
    """Did this survey measure the tree AFTER the tag was cut?

    Comparing dates alone is not enough, and getting this wrong is silent. A tag
    published 2026-12-31T23:30Z and a nightly that ran 2026-12-31T01:00Z share a date,
    so a date-only `>=` picks a survey that measured the tree 22 hours BEFORE the
    tagged code existed -- and then labels it "as of" that release. Found by review,
    not by a test: every fixture happened to have the tag on an earlier day.

    So: when the row carries the timestamp the survey was taken at, compare instants.
    When it does not -- rows published before this field existed -- fall back to
    STRICTLY LATER BY DATE. That can pass over a same-day survey that genuinely ran
    after the tag, costing one day of precision on old rows; it can never pick one
    that ran before it. Losing a day is recoverable, publishing the wrong day's
    figures under a release's name is not.
    """
    date = str(row.get("date") or "")
    measured = _instant(row.get("timestamp"))
    cut = _instant(tag_published)
    if measured is not None and cut is not None:
        return measured >= cut
    return date > tag_date


def _instant(value) -> dt.datetime | None:
    """An ISO-8601 timestamp as an aware datetime, or None if it is not one.

    Parsed rather than string-compared: the survey writes `...Z` and GitHub writes
    `...Z` today, but `2026-12-31T23:30:00Z` and `2026-12-31T23:30:00+00:00` are the
    same instant and do NOT compare equal as strings. A naive timestamp is read as UTC,
    which is what both producers mean.
    """
    if not isinstance(value, str) or len(value) < 19:
        return None
    try:
        parsed = dt.datetime.fromisoformat(value.replace("Z", "+00:00"))
    except ValueError:
        return None
    return parsed if parsed.tzinfo else parsed.replace(tzinfo=dt.timezone.utc)


def baseline_from_history(history: list[dict], tag: dict | None) -> dict:
    """The health figures as of the last tag, or an explicit statement of why not.

    The row chosen is the FIRST nightly on or after the tag's publish date: the first
    survey that includes the tagged code. The nightly before a tag describes the tree
    without it, which is a different question than "what changed since we shipped".

    When no retained nightly covers the tag this returns `available: false` WITH A
    REASON, and never figures equal to the current ones. That distinction is the point
    of the whole task: the page renders equal figures as "no change", which would be a
    false statement about the fleet rather than an absent one. A missing baseline must
    look missing.
    """
    if not tag:
        return {"available": False,
                "reason": "no published release carries a date to anchor a baseline to"}
    tag_date = str(tag.get("published", ""))[:10]
    if len(tag_date) != 10:
        return {"available": False,
                "reason": f"release {tag.get('tag')!r} has no usable publish date"}
    rows = sorted((r for r in history if isinstance(r, dict) and r.get("date")),
                  key=lambda r: str(r["date"]))
    # The tag must fall INSIDE the surveyed range, not merely before its end. With a
    # freshly seeded history of one row, every tag ever cut is "before" that row, and
    # returning it would label a day months after the release as the figures "as of"
    # it. History has to reach back past the tag for us to know what the fleet looked
    # like when it shipped.
    if not rows or str(rows[0]["date"]) > tag_date:
        return {
            "available": False,
            "tag": tag.get("tag"),
            "tag_published": tag.get("published"),
            # Deliberately states WHAT is missing without asserting WHY. Two different
            # causes look identical from here -- the artifact expired at 90 days, or
            # the nightly survey did not exist yet -- and on 2027-01-01 it is the
            # second: the first nightly run is 2026-12-14, while offband-v1.7.1 was
            # published 2026-11-10. Naming expiry as the cause would have been wrong.
            "reason": (
                f"history does not reach back to {tag_date}, when {tag.get('tag')} was "
                f"published"
                + (f"; the earliest surveyed day is {rows[0]['date']}" if rows
                   else "; history is empty")
                + ". A baseline will be available once a release is tagged within the "
                  "surveyed range."
            ),
        }
    published = str(tag.get("published") or "")
    for row in rows:
        if not _row_is_after(row, tag_date, published):
            continue
        return {
            "available": True,
            "tag": tag.get("tag"),
            "tag_published": tag.get("published"),
            "date": row.get("date"),
            "measured": row.get("timestamp"),
            "total": row.get("total"),
            "pass": row.get("pass"),
            "fail": row.get("fail"),
            "source_run": row.get("run_id"),
        }
    # History reaches back past the tag but has no day on or after it: the tag was
    # published after the last survey. Normal for the hours between a release and the
    # next nightly.
    return {
        "available": False,
        "tag": tag.get("tag"),
        "tag_published": tag.get("published"),
        "reason": (
            f"{tag.get('tag')} was published {tag_date}, after the most recent "
            f"surveyed day ({rows[-1]['date']}). The next nightly will establish the "
            "baseline."
        ),
    }


# ─── The leak scan ────────────────────────────────────────────────────────────
# Criterion 9 asks that nothing sensitive reaches the PUBLISHED OUTPUT, so this runs
# over the generated document, not over this script's inputs or its own source.

# `(label, pattern, flags)`. Case sensitivity is per pattern and is load-bearing:
# `AKIA...` and `BEGIN ... PRIVATE KEY` are literally upper case and matching them
# case-insensitively invites false positives, while a key NAME like `apiKey` has to
# match in any case.
LEAK_PATTERNS: tuple[tuple[str, str, int], ...] = (
    # `gh[pousr]_` already covers the Actions/App installation token `ghs_`; the set is
    # p/o/u/s/r by design, not an oversight.
    ("GitHub personal access token", r"gh[pousr]_[A-Za-z0-9]{16,}", 0),
    ("GitHub fine-grained token", r"github_pat_[A-Za-z0-9_]{20,}", 0),
    ("GitLab personal access token", r"glpat-[A-Za-z0-9_\-]{16,}", 0),
    ("bearer credential", r"Bearer\s+[A-Za-z0-9._\-]{20,}", 0),
    ("AWS access key id", r"AKIA[0-9A-Z]{16}", 0),
    ("private key block", r"BEGIN [A-Z ]*PRIVATE KEY", 0),
    # Anchored to a JSON KEY (a quoted string followed by a colon). Asset names, tags
    # and env names are values, so a board legitimately called something unfortunate
    # cannot trip this.
    #
    # `token` is deliberately NOT in this list. A field merely NAMED token is not a
    # credential -- an actual token VALUE is caught by the four patterns above -- while
    # a false positive here fails the publish job every night until someone edits this
    # file. The asymmetry is the whole argument: near-zero detection value against a
    # permanently wedged pipeline.
    ("credential-looking field name",
     r"\"[^\"]*(?:api[_-]?key|secret|passw|psk)[^\"]*\"\s*:", re.IGNORECASE),
    ("RFC1918 address", r"\b(?:192\.168\.\d{1,3}\.\d{1,3}"
                        r"|10\.\d{1,3}\.\d{1,3}\.\d{1,3}"
                        r"|172\.(?:1[6-9]|2\d|3[01])\.\d{1,3}\.\d{1,3})\b", 0),
    ("MAC address", r"\b[0-9A-Fa-f]{2}(?::[0-9A-Fa-f]{2}){5}\b", 0),
)


def scan_output(text: str) -> list[str]:
    """Every leak-pattern hit in the rendered document. Empty means clean."""
    hits: list[str] = []
    for label, pattern, flags in LEAK_PATTERNS:
        for m in re.finditer(pattern, text, flags):
            hits.append(f"{label}: {m.group(0)[:48]!r}")
    return hits


# ─── Run selection: the rule from the module docstring, in code ───────────────


def pick_survey_run(runs: list[dict]) -> dict | None:
    """The newest completed run that has a survey artifact. Conclusion is ignored.

    `runs` is newest-first, each `{"id", "status", "conclusion", "has_survey"}`.

    This function is the whole of §1.1. If it ever grows a `conclusion` test, the
    dashboard goes blank and reads as a healthy empty fleet, which is why there is a
    test asserting a run of four consecutive `failure` conclusions is still ingested.
    """
    for run in runs:
        if not isinstance(run, dict):
            continue
        if run.get("status") != "completed":
            continue
        if not run.get("has_survey"):
            continue
        return run
    return None


# ─── Talking to GitHub (not exercised by the hermetic test suite) ─────────────


# No `gh` call may block forever. Without a timeout a stalled download holds the
# runner until the job's own ceiling, hours later, burning CI minutes and blocking the
# publish behind a process that is never going to finish.
GH_TIMEOUT_S = 180


def _run_text(args: list[str], runner=subprocess.run, timeout: int = GH_TIMEOUT_S):
    """`gh ...` capturing text output.

    `encoding="utf-8"` is NOT decoration. With a bare `text=True`, Python decodes the
    child's output using the locale codepage, which on a Windows host is cp1252.
    Release notes carry characters cp1252 has no mapping for, so the decode raises
    INSIDE subprocess and leaves `returncode == 0` with `stdout is None` -- a success
    that produced nothing. The GitHub API is UTF-8; say so.

    `runner` is injectable so the failure paths have tests. They are the paths that
    matter here and shelling out to a real `gh` could not cover them.
    """
    try:
        return runner(["gh", *args], capture_output=True,
                      encoding="utf-8", errors="replace", timeout=timeout)
    except subprocess.TimeoutExpired as exc:
        raise BadInput(f"gh {' '.join(args)} timed out after {timeout}s") from exc
    except FileNotFoundError as exc:
        raise BadInput("the `gh` CLI is not on PATH") from exc


def _gh_text(args: list[str], runner=subprocess.run, allow_empty: bool = False) -> str:
    proc = _run_text(args, runner)
    if proc.returncode != 0:
        raise BadInput(f"gh {' '.join(args)} failed: {(proc.stderr or '').strip()[:400]}")
    if not proc.stdout and not allow_empty:
        raise BadInput(f"gh {' '.join(args)} succeeded but returned no output")
    return proc.stdout or ""


def _gh_json(args: list[str], runner=subprocess.run) -> object:
    """`gh api ...` as one parsed JSON document."""
    out = _gh_text(args, runner)
    try:
        return json.loads(out)
    except json.JSONDecodeError as exc:
        raise BadInput(f"gh {' '.join(args)} returned unparseable JSON: {exc}") from exc


def releases_args(repo: str) -> list[str]:
    """The `gh` arguments that fetch EVERY release, not the first page of them.

    `--paginate` is load-bearing: without it the API returns at most one page and the
    oldest releases vanish silently once the repo passes 100, taking their download
    totals with them and still exiting 0. There are 31 today.

    `--jq '.[]'` makes the paginated result parseable. With `--paginate` and no jq,
    `gh` emits one JSON array PER PAGE, concatenated -- which `json.loads` cannot read
    at all. Per-element jq output is one compact object per line instead, so it is
    parsed as JSONL. (`--slurp` would also work but is newer than some installed `gh`.)
    """
    return ["api", "--paginate", "-X", "GET", f"repos/{repo}/releases",
            "-F", "per_page=100", "--jq", ".[]"]


def _gh_json_lines(args: list[str], runner=subprocess.run) -> list:
    """Newline-delimited JSON from `gh --jq`, as a list.

    Empty output is ALLOWED here and returns `[]`. `--jq '.[]'` over an empty array
    prints nothing, which is a legitimate "no items", not a failed call. Refusing it at
    this layer would report "gh succeeded but returned no output" for a repo with no
    releases and hide the real, domain-level message `releases_view` gives -- the one
    that says what an empty release list actually means here.
    """
    out = _gh_text(args, runner, allow_empty=True)
    items = []
    for n, line in enumerate(out.splitlines(), 1):
        line = line.strip()
        if not line:
            continue
        try:
            items.append(json.loads(line))
        except json.JSONDecodeError as exc:
            raise BadInput(
                f"gh {' '.join(args)} line {n} is not parseable JSON: {exc}"
            ) from exc
    return items


def _candidate_runs(repo: str, branch: str, limit: int, runner=subprocess.run) -> list[dict]:
    """Completed nightly runs, newest first, each tagged with whether it has a survey.

    Bounded by `limit`: an expired or artifact-less run is skipped, but we do not walk
    the whole 90-day history looking for one. Same bound, and the same reason, as the
    predecessor-fetch step in nightly-build.yml.
    """
    doc = _gh_json(runner=runner, args=[
        "api", "-X", "GET", f"repos/{repo}/actions/workflows/{NIGHTLY_WORKFLOW}/runs",
        "-f", f"branch={branch}", "-f", "status=completed", "-F", f"per_page={limit}",
    ])
    runs = (doc or {}).get("workflow_runs") if isinstance(doc, dict) else None
    out: list[dict] = []
    for run in runs or []:
        if run.get("event") not in ("schedule", "workflow_dispatch"):
            continue
        arts = _gh_json(["api", f"repos/{repo}/actions/runs/{run['id']}/artifacts"],
                        runner=runner)
        names = {a.get("name"): a for a in (arts or {}).get("artifacts", [])
                 if isinstance(a, dict) and not a.get("expired")}
        out.append({
            "id": run["id"],
            "status": run.get("status"),
            "conclusion": run.get("conclusion"),   # recorded, never filtered on
            "head_sha": run.get("head_sha"),
            "html_url": run.get("html_url"),
            "has_survey": SURVEY_ARTIFACT in names,
            "artifact_id": (names.get(SURVEY_ARTIFACT) or {}).get("id"),
        })
        if out[-1]["has_survey"]:
            break
    return out


def _runs_in_window(repo: str, branch: str, days: int, today: str,
                    runner=subprocess.run) -> list[dict]:
    """Completed nightly runs from the last `days`, newest first, each with its date.

    Deliberately does NOT look up artifacts. That costs one API call per run, and the
    backfill only needs an artifact for the handful of dates it is actually missing --
    in the steady state, none. Listing is one paginated call, so a publish whose
    history is already complete pays almost nothing.

    `today` is passed in rather than read from the clock so the window is reproducible
    and the test does not depend on what day it is run.

    Conclusion is recorded and never filtered on; see `backfill_history`.
    """
    if days <= 0:
        return []
    try:
        # One day wider than asked for. GitHub's `created` filter reads `created_at`,
        # while the date comes from `run_started_at`: a run queued at 23:58 and started
        # after midnight is created outside the window and started inside it, and would
        # be dropped at the API before we ever saw it. The extra day is filtered out
        # below by date, so asking wide costs nothing and losing a day is silent.
        cutoff = (dt.date.fromisoformat(today) - dt.timedelta(days=days + 1)).isoformat()
        earliest = (dt.date.fromisoformat(today) - dt.timedelta(days=days)).isoformat()
    except ValueError as exc:
        raise BadInput(f"backfill needs a YYYY-MM-DD date, got {today!r}") from exc
    doc = _gh_json(runner=runner, args=[
        "api", "--paginate", "-X", "GET",
        f"repos/{repo}/actions/workflows/{NIGHTLY_WORKFLOW}/runs",
        "-f", f"branch={branch}", "-f", "status=completed",
        "-f", f"created=>={cutoff}", "-F", "per_page=100",
    ])
    runs = (doc or {}).get("workflow_runs") if isinstance(doc, dict) else None
    out: list[dict] = []
    for run in runs or []:
        if not isinstance(run, dict):
            continue
        if run.get("event") not in ("schedule", "workflow_dispatch"):
            continue
        # `run_started_at` is when the survey actually measured the tree;
        # `created_at` can precede it when a run sits queued across midnight.
        stamp = run.get("run_started_at") or run.get("created_at") or ""
        date = str(stamp)[:10]
        if len(date) != 10 or date < earliest:
            continue
        out.append({
            "id": run.get("id"),
            "date": date,
            "started": str(stamp) or None,
            "conclusion": run.get("conclusion"),   # recorded, never filtered on
            "html_url": run.get("html_url"),
        })
    out.sort(key=lambda r: (r["date"], r.get("id") or 0), reverse=True)
    return out


def _survey_fetcher(repo: str, workdir: Path, runner=subprocess.run):
    """A `fetch(run)` for `backfill_history`: resolve the artifact, download, return it.

    Raises `BadInput` when a run has no unexpired survey artifact, which the caller
    records as a skipped day rather than treating as fatal. An expired artifact is the
    expected outcome near the 90-day edge, not an error in the pipeline.
    """
    def fetch(run: dict) -> Path:
        run_id = run.get("id")
        arts = _gh_json([
            "api", f"repos/{repo}/actions/runs/{run_id}/artifacts",
        ], runner=runner)
        names = {a.get("name"): a for a in (arts or {}).get("artifacts", [])
                 if isinstance(a, dict) and not a.get("expired")}
        art = names.get(SURVEY_ARTIFACT)
        if not art or not art.get("id"):
            raise BadInput(
                f"run {run_id} has no unexpired {SURVEY_ARTIFACT} artifact"
            )
        dest = workdir / f"survey-{run_id}.json"
        return _download_survey(repo, art["id"], dest, runner=runner)
    return fetch


def _download_survey(repo: str, artifact_id: int, dest: Path, runner=subprocess.run) -> Path:
    """The artifact zip, extracted to `dest`.

    This one cannot go through `_run_text`: the body is a zip, so it must stay bytes.
    The error mapping is therefore repeated here rather than shared -- including
    `FileNotFoundError`, so a missing `gh` says so instead of raising a bare OS error
    halfway through a publish.
    """
    try:
        proc = runner(
            ["gh", "api", f"repos/{repo}/actions/artifacts/{artifact_id}/zip"],
            capture_output=True, timeout=GH_TIMEOUT_S,
        )
    except subprocess.TimeoutExpired as exc:
        raise BadInput(
            f"downloading artifact {artifact_id} timed out after {GH_TIMEOUT_S}s"
        ) from exc
    except FileNotFoundError as exc:
        raise BadInput("the `gh` CLI is not on PATH") from exc
    if proc.returncode != 0:
        raise BadInput(f"downloading artifact {artifact_id} failed: "
                       f"{proc.stderr.decode('utf-8', 'replace').strip()[:400]}")
    try:
        with zipfile.ZipFile(io.BytesIO(proc.stdout)) as zf:
            data = zf.read(SURVEY_FILENAME)
    except (zipfile.BadZipFile, KeyError) as exc:
        raise BadInput(f"artifact {artifact_id} does not contain a readable "
                       f"{SURVEY_FILENAME}: {exc}") from exc
    dest.write_bytes(data)
    return dest


def fetch_from_github(repo: str, branch: str, workdir: Path, limit: int = 10,
                      runner=subprocess.run) -> tuple[Path, list, dict]:
    """`(survey path, releases payload, source run)` pulled with `gh`."""
    runs = _candidate_runs(repo, branch, limit, runner=runner)
    run = pick_survey_run(runs)
    if run is None:
        raise BadInput(
            f"no completed nightly run in the last {limit} carries an unexpired "
            f"`{SURVEY_ARTIFACT}` artifact. Refusing to emit a document with no "
            "build health in it."
        )
    survey_path = _download_survey(repo, run["artifact_id"],
                                   workdir / SURVEY_FILENAME, runner=runner)
    releases = _gh_json_lines(releases_args(repo), runner=runner)
    return survey_path, releases, run


# ─── The document ─────────────────────────────────────────────────────────────


def build_document(survey: dict, releases: list, previous: dict | None,
                   generated: str, run_url: str | None = None,
                   releases_api: str | None = None,
                   backfilled: list[dict] | None = None,
                   backfill_skipped: list[dict] | None = None) -> dict:
    catalog = _sibling("gen_flasher_catalog")
    rels, rolling = releases_view(releases, catalog.asset_env, catalog)
    health = build_health(survey)
    history, corrected = merge_backfilled(
        append_history(previous, history_date(survey, generated), health,
                       run_id=str(survey.get("run_id")) if survey.get("run_id") else None,
                       timestamp=survey.get("timestamp")),
        backfilled or [],
    )
    # The baseline is resolved AFTER the backfill, because the backfill is what makes a
    # day older than the published history available to anchor to in the first place.
    health["baseline"] = baseline_from_history(history, latest_tag(rels))
    if backfill_skipped or corrected:
        # Published, not swallowed.
        #
        # A gap in the trend is a fact about the data, and a reader comparing two days
        # that are not adjacent deserves to know why. Kept beside the baseline rather
        # than inside it: a skipped day is a property of the history, and the baseline
        # is one row chosen out of that history.
        #
        # `corrected_days` is here because restating a published figure with no notice
        # is not acceptable even when the new figure is the right one -- someone who
        # read the page yesterday sees a different number today and has nothing to tell
        # them a correction happened rather than a regression. Raised by the #3020
        # review, which called the silent rewrite out directly.
        health["backfill"] = {}
        if backfill_skipped:
            health["backfill"]["skipped_days"] = backfill_skipped
        if corrected:
            health["backfill"]["corrected_days"] = corrected
    return {
        "schema": SCHEMA,
        "generated": generated,
        "sources": {
            "nightly": {
                "run_id": str(survey.get("run_id")),
                "run_url": run_url or f"https://github.com/{REPO}/actions/runs/{survey.get('run_id')}",
                "commit": survey.get("commit"),
                "timestamp": survey.get("timestamp"),
                "survey_schema": survey.get("schema"),
            },
            "releases": {
                "fetched": generated,
                "api": releases_api or f"repos/{REPO}/releases",
            },
        },
        "build_health": health,
        "releases": rels,
        "rolling": rolling,
        "history": history,
    }


def render(doc: dict) -> str:
    """The document as it will be written. Stable key order so a diff is readable."""
    return json.dumps(doc, indent=2, sort_keys=False, ensure_ascii=False) + "\n"


def _read_optional(path: str | None) -> dict | None:
    """The previously published dataset, if one was given and is readable.

    Absent is the documented first-run path. Unreadable is NOT: losing the history of
    a dataset that exists must be loud, so it raises.
    """
    if not path:
        return None
    p = Path(path)
    if not p.is_file():
        return None
    try:
        doc = json.loads(p.read_text(encoding="utf-8"))
    except (json.JSONDecodeError, UnicodeDecodeError, OSError) as exc:
        raise BadInput(
            f"previous dataset {p} exists but cannot be read ({exc}). Refusing to "
            "continue: emitting now would silently drop its history."
        ) from exc
    if not isinstance(doc, dict):
        raise BadInput(f"previous dataset {p} is not an object")
    return doc


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--survey", help=f"a {SURVEY_FILENAME} from the nightly artifact")
    ap.add_argument("--releases", help="a saved `gh api repos/OWNER/REPO/releases` payload")
    ap.add_argument("--from-github", action="store_true",
                    help="resolve and download both with `gh` instead")
    ap.add_argument("--branch", default="firmware-base",
                    help="branch whose nightly runs to read (--from-github)")
    ap.add_argument("--previous", help="the dataset already published, for history")
    # 90 matches the nightly artifact retention, so the default reaches as far back as
    # there is anything to reach. Only dates MISSING from the published history are
    # fetched, so once history is seeded this costs one API call and no downloads --
    # and a date already in history is never recomputed, so rows outlive their
    # artifacts. Set 0 to skip the backfill entirely.
    ap.add_argument("--backfill-days", type=int, default=90,
                    help="how far back to fill gaps in history from nightly artifacts "
                         "(--from-github only; 0 disables)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--generated", help="ISO timestamp to stamp (defaults to now, UTC)")
    args = ap.parse_args(argv)

    generated = args.generated or dt.datetime.now(dt.timezone.utc).isoformat(timespec="seconds")

    try:
        if args.from_github:
            if args.survey or args.releases:
                raise BadInput("--from-github takes neither --survey nor --releases")
            out_parent = Path(args.out).resolve().parent
            out_parent.mkdir(parents=True, exist_ok=True)
            survey_path, releases, run = fetch_from_github(REPO, args.branch, out_parent)
            run_url = run.get("html_url")
        else:
            if not args.survey or not args.releases:
                raise BadInput("--survey and --releases are both required without --from-github")
            survey_path, run_url = Path(args.survey), None
            rp = Path(args.releases)
            if not rp.is_file():
                raise BadInput(f"releases payload not found: {rp}")
            try:
                releases = json.loads(rp.read_text(encoding="utf-8"))
            except json.JSONDecodeError as exc:
                raise BadInput(f"releases payload {rp}: {exc}") from exc

        survey = load_survey(survey_path)
        previous = _read_optional(args.previous)

        backfilled: list[dict] = []
        skipped: list[dict] = []
        if args.from_github and args.backfill_days > 0:
            # The retry is not free and is not one-shot. A run still inside the window
            # whose artifact has been deleted early fails to fetch, leaves the row on
            # its old basis, and is therefore tried again tomorrow -- one `gh` artifact
            # call per such day per publish, with a `skipped_days` entry naming it,
            # until the run falls out of the window. The review flagged this as
            # unbounded; it is bounded by the window, and the cost is accepted because
            # the alternative -- remembering a failure and never retrying -- lets one
            # transient network fault freeze a wrong figure on the page permanently.
            # A skip entry that says a day could not be verified is the honest output.
            known = dates_not_needing_recompute(
                previous, history_date(survey, generated))
            runs = _runs_in_window(REPO, args.branch, args.backfill_days,
                                   generated[:10])
            backfilled, skipped = backfill_history(
                known, runs, _survey_fetcher(REPO, out_parent))
            if backfilled or skipped:
                print(f"backfill: {len(backfilled)} day(s) recovered, "
                      f"{len(skipped)} skipped", file=sys.stderr)

        doc = build_document(survey, releases, previous, generated, run_url=run_url,
                             backfilled=backfilled, backfill_skipped=skipped)
        text = render(doc)
    except BadInput as exc:
        print(f"REFUSING TO EMIT: {exc}", file=sys.stderr)
        return 2

    hits = scan_output(text)
    if hits:
        # Deliberately does NOT print the document: it is the thing that failed the
        # scan, and this runs in CI logs that are public.
        print(f"REFUSING TO EMIT: generated output matched {len(hits)} leak pattern(s):",
              file=sys.stderr)
        for h in hits[:20]:
            print(f"  {h}", file=sys.stderr)
        return 1

    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(text, encoding="utf-8")
    h = doc["build_health"]
    print(f"{out}: {h['total']} envs, {h['pass']} pass, {h['fail']} fail, "
          f"{len(doc['releases'])} release(s), {len(doc['rolling'])} rolling, "
          f"{len(doc['history'])} history row(s)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
