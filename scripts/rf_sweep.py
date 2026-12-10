#!/usr/bin/env python3
"""Conducted TX-power sweep across `set tx` levels, for one board (#1011).

    python scripts/rf_sweep.py --board ST-P --sa-port COM5 --topology "..."

Do not pass --levels. The canonical set is -9..22, every level the SX1262
accepts, and it is the default. Every board in the comparison is measured at
the same levels by the same method or the table cannot be read Tx-for-Tx.

WHY THIS EXISTS
---------------
Every sweep in epic #898 was previously driven by a throwaway script copied from
the previous board's, with the serial, level list, cycle count and DTR polarity
hardcoded. Three copies accumulated and drifted. The drift cost real data:

  * raw per-cycle captures survived for only two of six boards, so a later
    question about the median estimator was unanswerable for the other four;
  * persistence was per-RUN, so an interrupted sweep discarded every completed
    level -- one was killed after 5 clean levels and produced nothing;
  * one copy's docstring claimed incremental writes it did not perform.

This is the one runner. It does not reimplement the measurement: `rf_bench`
owns the instrument, the allowlist, chain resolution and redaction, and
`radio_session` owns the held serial session and DTR policy.

DURABILITY
----------
Output is JSONL, appended and FLUSHED after every level. A header record lands
before the first measurement and a summary record after the last. Kill the
process at any point and every completed level is already on disk with its raw
per-cycle values. There is no whole-file rewrite and nothing is buffered to the
end, so timeouts, crashes and Ctrl-C are all the same non-event.

Method and the reasoning behind every setting: docs/rf-bench-measurement.md
"""
from __future__ import annotations

import argparse
import datetime as _dt
import json
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import rf_bench  # noqa: E402
from radio_session import (RadioSession, extract_reply,  # noqa: E402
                            for_serial_class)

DEFAULTS = {
    "carrier_hz": 910_525_000,
    "points": 290,
    "rbw": "100",          # MUST exceed the 62.5 kHz occupied bandwidth
    "sweeptime": 0.4,      # longer than one burst
    "cycles": 11,          # odd: the median is then unambiguous
    "runs": 2,
    "settle": 3.0,
    "chain": "rc52-bench",
}


class SweepAborted(RuntimeError):
    pass


# --------------------------------------------------------------------------
# Level specs
# --------------------------------------------------------------------------

# The SX1262's own range. RadioLib SX1262::checkOutputPower rejects anything
# outside -9..22, so this is the hardware's set, not a chosen one.
CANONICAL_LO, CANONICAL_HI = -9, 22

def parse_levels(spec: str) -> list[int]:
    """Parse '16,18,20' or '-9,-8,-7' into an ordered, de-duplicated list.

    ONLY reachable behind --i-am-changing-the-method, for an owner-approved
    one-off diagnostic. A fleet run never calls this -- it uses the canonical
    -9..22.

    This docstring previously said gaps were "deliberate and preserved ... how a
    compression knee gets bracketed without spending bench time inside it." That
    was this script inventing test design. The 5-12,16-22 spec it advertised was
    run on two boards and copied onto a third, leaving every board on a
    different level set and the fleet table unreadable Tx-for-Tx. Gaps are not a
    feature. Do not reintroduce one.
    """
    out: list[int] = []
    for part in spec.split(","):
        part = part.strip()
        if not part:
            continue
        if "-" in part.lstrip("-"):
            lo_s, _, hi_s = part.partition("-")
            lo, hi = int(lo_s), int(hi_s)
            if hi < lo:
                raise ValueError(f"range '{part}' runs backwards")
            out.extend(range(lo, hi + 1))
        else:
            out.append(int(part))
    if not out:
        raise ValueError(f"no levels in spec '{spec}'")
    seen, ordered = set(), []
    for v in out:
        if v not in seen:
            seen.add(v)
            ordered.append(v)
    return ordered


# --------------------------------------------------------------------------
# Board resolution
# --------------------------------------------------------------------------

def resolve_board(registry: dict, name: str) -> dict:
    """Resolve a registry key to its serial and serial_class.

    Identity is the USB serial, never VID:PID -- VID:PID is a class shared
    across boards and one Espressif PID covers S3, C3, C6 and H2 alike (#503).
    """
    devices = (registry or {}).get("devices") or {}
    if name not in devices:
        raise KeyError(
            f"'{name}' is not in hardware-devices.yaml. Known: "
            f"{', '.join(sorted(devices))}"
        )
    entry = devices[name] or {}
    # The serial lives in one of two places. Older entries recorded it under
    # discriminators.windows.usb_serial and never got a top-level field, so
    # reading only the top level refuses boards that ARE identifiable -- it
    # refused wismesh1w-repeater, and the fallback probe then landed on a
    # different board that happened to share the 239A:8029 class.
    serial = entry.get("usb_serial")
    if not serial:
        serial = (((entry.get("discriminators") or {}).get("windows") or {})
                  .get("usb_serial"))
    if not serial:
        raise ValueError(
            f"'{name}' has no usb_serial recorded. Identity is the USB serial; "
            "this tool will not fall back to VID:PID, which is a class and "
            "would match a sibling board (#503)."
        )
    serial_class = entry.get("serial_class")
    dtr, rts = for_serial_class(serial_class)   # raises rather than defaulting
    return {"name": name, "usb_serial": str(serial),
            "serial_class": serial_class, "dtr": dtr, "rts": rts}


def parse_radio_params(text: str) -> dict:
    """Parse a `get radio` reply: '910.525,62.5,7,5' -> freq/bw/sf/cr."""
    parts = [p.strip() for p in (text or "").split(",")]
    if len(parts) < 2:
        raise ValueError(f"cannot parse radio params from {text!r}")
    out = {"freq_mhz": float(parts[0]), "bw_khz": float(parts[1])}
    if len(parts) > 2 and parts[2]:
        out["sf"] = int(parts[2])
    if len(parts) > 3 and parts[3]:
        out["cr"] = int(parts[3])
    return out


def check_radio_matches(radio_text: str, carrier_hz: int, rbw_khz: str,
                        tol_mhz: float = 0.001) -> dict:
    """Refuse to sweep a radio that is not where the analyser is looking.

    Zero span means the instrument sees ONE frequency. If the radio is
    transmitting somewhere else, every level reads the noise floor -- and a
    floor is not obviously wrong, it looks like a dead RF chain or a broken
    board. This epic burned a session on exactly that class of mismatch, and
    filed a hardware fault against a board that was fine.

    Also refuses when RBW does not exceed the occupied bandwidth: a narrow
    filter sees only part of the chirp and UNDER-reads, silently.
    """
    p = parse_radio_params(radio_text)
    want = carrier_hz / 1e6
    if abs(p["freq_mhz"] - want) > tol_mhz:
        raise SweepAborted(
            f"radio is on {p['freq_mhz']} MHz but the analyser is parked at "
            f"{want} MHz. In zero span that reads the noise floor at every "
            f"level, which looks like dead hardware. Set one to match the "
            f"other before sweeping."
        )
    if str(rbw_khz).lower() != "auto":
        try:
            if float(rbw_khz) <= p["bw_khz"]:
                raise SweepAborted(
                    f"RBW {rbw_khz} kHz does not exceed the signal's "
                    f"{p['bw_khz']} kHz occupied bandwidth. The filter would "
                    "see only part of the chirp and under-read every level."
                )
        except ValueError:
            pass
    return p


VERSION_RE = re.compile(
    r"Offband fork:\s*(?P<version>\S+)\s*\(\s*sha\s*(?P<sha>[0-9a-fA-F]+)\s*,"
    r"\s*(?P<branch>[^,]+?)\s*,\s*built\s*(?P<built>[^)]+?)\s*\)")
UPSTREAM_RE = re.compile(r"Upstream MeshCore:\s*(?P<upstream>[^(\r\n]+?)\s*\((?P<date>[^)]*)\)")

# The single-string reply, `<offband>-<meshcore>[-<build tag>]` (#1391).
#
# Anchored to a WHOLE line: the string is the entire reply, so a version-shaped
# token inside log chatter is not the board answering `version`.
#
# <offband> is one of exactly two things, and the grammar says so rather than
# accepting any word: a release version, or a short SHA. That is what keeps
# `unknown-1.17.0` (a build made without git) and a bare `1.17.0` (a build with
# no Offband stamp at all) from being read as an identity. The firmware-side
# grammar is scripts/offband_version.py on firmware-base.
OB_FIRST_RE = re.compile(
    r"^[ \t]*(?:->[ \t]*)?"
    r"(?P<ob>\d+(?:\.\d+){1,3}|[0-9a-f]{7,40})"
    r"-(?P<mc>\d+\.\d+\.\d+)"
    r"(?:-(?P<tag>[A-Za-z0-9][A-Za-z0-9_.\-]*))?"
    r"[ \t\r]*$", re.MULTILINE)

OB_FIRST_NOTE = (
    "identified by version string: this firmware's `version` reply is "
    "`<offband>-<meshcore>` and carries no sha, branch, build date or dirty "
    "flag (#1391). A tagless build reports its short sha as <offband>.")


def parse_version(text: str) -> dict:
    """Parse the `version` reply into the build's identity.

    The reply has had two shapes since the baseline firmware
    (`offband-v1.5.0-beta6`), and the runner reads both -- owner ruling
    2026-12-06, #2479: "accept any firmware from our baseline version and
    newer".

      two-line   built up to 2026-10-19 (#180):
                     Upstream MeshCore: <v> (<date>)
                     Offband fork: <git describe> (sha <sha>, <branch>, built <date>)
                 Only the first line carries the CLI's `->` marker, so
                 extract_reply() drops the Offband half. Parse the whole text.

      ob-first   built from 2026-10-19 (#1391, 68271fa9; composed at build
                 time since #2386, 3ec8a5ef):
                     <offband>-<meshcore>[-<build tag>]
                 <offband> is the release tag core ("1.7.1"), or the short SHA
                 when no offband-v* tag was reachable.

    The two do not identify a build equally well, and the result says which it
    was (`format`) instead of flattening them. The ob-first reply has no
    branch, no build date, no dirty flag, and no SHA on a tagged build; those
    keys are left OUT rather than filled with a guess, and `dirty` is None --
    unknown -- not False.

    `ver` is not a second source on two-line firmware: there it returns only
    the upstream string, identical across every Offband build. Identifying a
    measurement by that is what left every early file untraceable.
    """
    out = {"raw": (text or "").strip()}
    m = UPSTREAM_RE.search(text or "")
    if m:
        out["upstream"] = m.group("upstream").strip()
        out["upstream_build_date"] = m.group("date").strip()
    m = VERSION_RE.search(text or "")
    if m:
        out.update(format="two-line",
                   offband_version=m.group("version").strip(),
                   offband_sha=m.group("sha").strip(),
                   offband_branch=m.group("branch").strip(),
                   offband_build_date=m.group("built").strip())
        # A dirty tree means the SHA does NOT identify what was tested. Say so
        # in the artifact rather than letting a later reader assume it does.
        out["dirty"] = out["offband_version"].endswith("-dirty")
        return out
    m = OB_FIRST_RE.search(text or "")
    if m:
        ob, mc, tag = m.group("ob"), m.group("mc"), m.group("tag")
        out.update(format="ob-first",
                   reported="-".join(p for p in (ob, mc, tag) if p),
                   offband_version=ob, upstream=mc, build_tag=tag,
                   dirty=None, note=OB_FIRST_NOTE)
        if "." not in ob:
            # Tagless build: the Offband half IS the short SHA.
            out["offband_sha"] = ob
    return out


def has_build_identity(build: dict) -> bool:
    """True when the firmware identified itself as an Offband build.

    The one definition of "this run can state its firmware". It asks for an
    identity, not for a SHA: keying on the SHA refused every build that reports
    a release version instead (#2479).
    """
    return bool(build.get("offband_version"))


def identity_refusal_reason(build: dict) -> str:
    """Why a run cannot state its firmware. Three cases, three messages.

    They need different responses from the operator, so they must not share
    one sentence: "retry" printed over a reply that will never parse turns a
    deterministic refusal into something that reads as flaky.
    """
    cannot = "so this run cannot record the firmware it was measured on."
    if not extract_reply(build.get("raw", "")):
        return (f"the board did not answer `version`, {cannot} Retry -- the "
                "read is intermittent (#1035).")
    if build.get("upstream"):
        return ("the `version` reply stopped after its first line, and the "
                f"Offband build identity is on the second, {cannot} Retry -- "
                "the read is intermittent (#1035).")
    return ("the board answered `version`, but not in a form this runner "
            f"recognizes as an Offband build identity, {cannot} Retrying will "
            "not change that. Recognized: the two-line `Offband fork:` reply, "
            "and `<offband>-<meshcore>[-<tag>]` where <offband> is a release "
            "version or a short sha.")


def norm_serial(value: str | None) -> str:
    return (value or "").replace(":", "").replace("-", "").upper()


def find_port(usb_serial: str) -> str | None:
    import serial.tools.list_ports as lp
    want = norm_serial(usb_serial)
    for p in lp.comports():
        if norm_serial(p.serial_number) == want:
            return p.device
    return None


# --------------------------------------------------------------------------
# Durable output
# --------------------------------------------------------------------------

class JsonlWriter:
    """Append-and-flush writer. One record per line, durable on every write."""

    def __init__(self, path: str):
        self.path = path
        os.makedirs(os.path.dirname(os.path.abspath(path)) or ".", exist_ok=True)
        self._fh = open(path, "a", encoding="utf-8")

    def write(self, record: dict):
        safe = rf_bench._redact_deep(record)
        self._fh.write(json.dumps(safe, sort_keys=False) + "\n")
        self._fh.flush()
        os.fsync(self._fh.fileno())

    def close(self):
        if self._fh:
            self._fh.close()
            self._fh = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()
        return False


def _git_rev() -> str:
    try:
        here = os.path.dirname(os.path.abspath(__file__))
        return subprocess.run(
            ["git", "-C", here, "rev-parse", "--short", "HEAD"],
            capture_output=True, text=True, timeout=10,
        ).stdout.strip() or "unknown"
    except Exception:
        return "unknown"


def default_out_path(board: str) -> str:
    here = os.path.dirname(os.path.abspath(__file__))
    repo = os.path.dirname(here)
    stamp = _dt.datetime.now().strftime("%Y%m%d-%H%M%S")
    safe = "".join(c if c.isalnum() or c in "-_" else "-" for c in board)
    return os.path.join(repo, "docs", "measurements", f"{safe}-{stamp}.jsonl")


# --------------------------------------------------------------------------
# Measurement
# --------------------------------------------------------------------------

def floor_median(sa, samples: int = 4, dwell: float = 2.2) -> tuple[float, list]:
    """Ambient noise floor, as a median.

    A SINGLE sample catches a stray advert and reports a floor tens of dB too
    high; every threshold derived from it is then wrong. Observed three times in
    one session, and again on ST-P where one of four samples read +22.3 dBm.
    """
    sa.send("trigger auto")
    time.sleep(0.5)
    vals = []
    for _ in range(samples):
        sa.arm_hold()
        time.sleep(dwell)
        try:
            vals.append(sa.peak()["value_dbm"])
        except ValueError:
            pass
    if not vals:
        raise SweepAborted("could not read a noise floor at all")
    return rf_bench._true_median(sorted(vals)), vals


def probe_signal(sa, radio, fire, tx: int, floor: float,
                 settle: float, tries: int = 4,
                 expect_ack: str | None = None) -> float:
    """Measure the signal at one level, to derive the trigger from it.

    The ack check belongs HERE too, not only in gated_measure. This is where a
    dead-looking board aborts the run, so "no signal" and "the radio never
    acknowledged the send" must be told apart at exactly this point -- reporting
    the first when it was the second is how a firmware fault gets recorded as an
    RF fault.
    """
    sa.send(f"trigger {round(floor + 7, 1)}")
    sa.send("trigger normal")
    radio.send(f"set tx {tx}", 3.0)
    seen, acks, failed = [], [], 0
    for _ in range(tries):
        sa.arm_hold()
        ack = fire()
        if expect_ack is not None and expect_ack not in ("" if ack is None else str(ack)):
            failed += 1
            acks.append(("" if ack is None else str(ack))[:120])
            continue
        time.sleep(settle)
        try:
            seen.append(sa.peak()["value_dbm"])
        except ValueError:
            pass
    if failed:
        raise SweepAborted(
            f"the radio did not acknowledge {failed}/{tries} probe sends at "
            f"tx {tx} (replies: {acks}). This is a command or firmware fault, "
            "NOT evidence about the RF path -- do not read it as a dead radio."
        )
    if not seen:
        raise SweepAborted(f"no signal at tx {tx} (floor {floor:+.1f})")
    sig = rf_bench._true_median(sorted(seen))
    if sig <= floor + 6:
        raise SweepAborted(
            f"probe at tx {tx} found nothing above the floor "
            f"(floor {floor:+.1f}, probe {seen}). Sends WERE acknowledged, so "
            "the firmware attempted every transmit. Check the RF path."
        )
    return sig


def run_sweep(sa, radio, levels, cycles, settle, trigger, writer, run_index,
              deadline_at, fire, expect_ack) -> dict:
    results = {}
    prev = None
    # State carried purely so an abort can say WHERE the board stopped talking.
    # Without it the failure surfaces from the NEXT run's probe and names a
    # level that had nothing to do with it: on 2026-09-03 photon-c6 died at
    # tx -5, emitted 27 `level_rejected` records, was counted a completed run,
    # and reported "4/4 probe sends at tx 22". Two days were spent reading that
    # as a tx-22 problem. It was the fifth level of the run.
    last_ok_tx = None
    last_ok_at = None
    first_fail_tx = None
    consecutive_rejects = 0
    run_started_at = time.time()

    def _state(extra: str) -> str:
        el = time.time() - run_started_at
        ok = "none" if last_ok_tx is None else f"tx {last_ok_tx}"
        if last_ok_at is not None:
            ok += f" ({el - (time.time() - last_ok_at):.0f}s into the run)"
        bad = "n/a" if first_fail_tx is None else f"tx {first_fail_tx}"
        return (
            f"{extra}\n"
            f"  last level the board ACCEPTED : {ok}\n"
            f"  first level that FAILED       : {bad}\n"
            f"  levels measured this run      : {len(results)} of {len(levels)}\n"
            f"  elapsed this run              : {el:.0f}s\n"
            f"  board rebooted during run     : {radio.reset_detected()}\n"
            f"  NOTE: a tx level named by a later probe error is NOT where the "
            f"fault started. Read 'first level that FAILED' above."
        )

    for tx in levels:
        if time.time() > deadline_at:
            writer.write({"kind": "deadline", "run": run_index, "at_level": tx})
            break
        radio.send(f"set tx {tx}", 3.0)
        got = radio.reply("get tx", 3.0)
        if got != str(tx):
            # Never measure a level the board did not accept -- that silently
            # attributes one level's power to another.
            consecutive_rejects += 1
            if first_fail_tx is None:
                first_fail_tx = tx
            writer.write({"kind": "level_rejected", "run": run_index,
                          "tx": tx, "readback": got,
                          "consecutive": consecutive_rejects,
                          "last_ok_tx": last_ok_tx})
            print(f"     !! tx {tx} REJECTED (readback {got!r}) "
                  f"-- {consecutive_rejects} in a row", flush=True)
            # An empty readback means the board did not answer `get tx` at all.
            # Two in a row is not a bad level, it is a board that has stopped
            # talking, and every level after it is noise. Abort here, where the
            # information is, instead of grinding through the rest of the range.
            if consecutive_rejects >= 2:
                raise SweepAborted(_state(
                    f"the radio stopped acknowledging commands. {consecutive_rejects} "
                    f"consecutive levels rejected, readback {got!r} -- it is not "
                    f"answering `get tx`."))
            continue
        consecutive_rejects = 0
        m = rf_bench.gated_measure(sa, fire, cycles=cycles, settle=settle,
                                   trigger_dbm=trigger, expect_ack=expect_ack)

        # CRITICAL (Gemini review 2026-09-04) -- time-of-check to time-of-use.
        # `get tx` was confirmed above, but nothing stopped the board rebooting
        # between that readback and these bursts. A reboot restores boot-default
        # TX power, so the burst just measured may have been sent at a
        # completely different level than the one this record is about to be
        # labelled with -- a plausible, wrong number written under the wrong tx.
        # reset_detected() latches, so the first level where it turns true is
        # the boundary. Everything from here is void.
        if radio.reset_detected():
            writer.write({"kind": "level_void", "run": run_index, "tx": tx,
                          "reason": "board rebooted during or before this "
                                    "level -- measured power cannot be "
                                    "attributed to this tx setting",
                          "discarded": m.get("median_dbm")})
            raise SweepAborted(_state(
                f"the board REBOOTED at or before tx {tx}. A reboot restores "
                f"boot-default TX power, so the reading taken here "
                f"({m.get('median_dbm')}) cannot be attributed to tx {tx}. "
                f"Discarded rather than recorded."))
        rec = {
            "kind": "level", "run": run_index, "tx": tx,
            "median_dbm": m.get("median_dbm"),
            "deficit_db": (None if m.get("median_dbm") is None
                           else round(m["median_dbm"] - tx, 2)),
            "step_db": (None if prev is None or m.get("median_dbm") is None
                        else round(m["median_dbm"] - prev, 2)),
            "spread_db": m.get("spread_db"),
            "n": m.get("n"), "stale": m.get("stale"),
            "send_failed": m.get("send_failed"), "bad_acks": m.get("bad_acks"),
            "peak_failed": m.get("peak_failed"),
            "peak_errors": m.get("peak_errors"),
            "base_failed": m.get("base_failed"),
            "base_errors": m.get("base_errors"),
            "note": m.get("note"),
            "contested": m.get("contested"),
            "values": m.get("values"),          # raw captures, always kept
            "ts": _dt.datetime.now(_dt.timezone.utc).isoformat(),
        }
        writer.write(rec)                        # durable BEFORE the next level

        # A level where the radio never confirmed a send is not an RF result at
        # all. Say so loudly instead of letting it read as "weak board".
        # Every counted failure mode gets said out loud at the moment it
        # happens. A record in the JSONL is not enough -- the operator is
        # watching a console, and 27 silent rejections is what cost days.
        if m.get("peak_failed"):
            print(f"     !! tx {tx}: {m['peak_failed']}/{cycles} cycles gave an "
                  f"UNREADABLE peak -- instrument read fault, not RF. "
                  f"{m.get('peak_errors')}", flush=True)
        if m.get("base_failed"):
            print(f"     !! tx {tx}: {m['base_failed']} baseline read(s) FAILED "
                  f"-- stale detection was OFF for those cycles, so 'stale' "
                  f"understates. {m.get('base_errors')}", flush=True)
        if m.get("send_failed"):
            print(f"     !! {m['send_failed']}/{cycles} sends UNACKNOWLEDGED "
                  f"-- replies: {m.get('bad_acks')}", flush=True)
            if first_fail_tx is None:
                first_fail_tx = tx
            # Previously this only aborted when NOTHING was acknowledged. On
            # 2026-09-03 tx -5 got 10 of 11 sends refused and ONE lucky capture,
            # so `n` was truthy, the run carried on, and the board was already
            # gone. A level the board mostly refused is not a measurement, and
            # the levels after it were all rejected.
            # Threshold-free rule: MORE refusals than successes. `>= cycles`
            # was wrong and would not have caught the case it was written for
            # -- tx -5 refused 10 of 11 with one lucky capture, and 10 >= 11 is
            # false, so the run carried on past a board that had already gone.
            # `>=` not `>`: at 5 refused and 5 measured the level is not a
            # measurement either, and `>` accepted it (Gemini review).
            if m.get("send_failed") >= (m.get("n") or 0):
                raise SweepAborted(_state(
                    f"at tx {tx} the radio refused {m['send_failed']} of {cycles} "
                    f"sends and completed only {m.get('n') or 0} "
                    f"(replies: {m.get('bad_acks')}). More refused than "
                    f"measured -- that is a command or firmware fault, not a "
                    f"measurement."))
        if m.get("median_dbm") is not None:
            prev = m["median_dbm"]
            results[tx] = rec
            last_ok_tx = tx
            last_ok_at = time.time()
        print(f"{tx:>4} {rec['median_dbm'] if rec['median_dbm'] is None else format(rec['median_dbm'], '+9.2f')} "
              f"{'' if rec['step_db'] is None else format(rec['step_db'], '+7.2f')} "
              f"n={rec['n']} stale={rec['stale']} spread={rec['spread_db']}",
              flush=True)
    return results


# --------------------------------------------------------------------------
# CLI
# --------------------------------------------------------------------------

def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        prog="rf_sweep",
        description="Sweep conducted TX power across `set tx` levels for one board (#1011).",
    )
    p.add_argument("--board", required=True,
                   help="Device key in hardware-devices.yaml. Serial and "
                        "serial_class come from there; nothing is hardcoded.")
    p.add_argument("--levels", default=None,
                   help="OMIT THIS. The canonical set (-9..22, every level the "
                        "SX1262 accepts) is the default. Passing anything else "
                        "requires --i-am-changing-the-method and makes the run "
                        "non-comparable to every other board.")
    p.add_argument("--i-am-changing-the-method", action="store_true",
                   help="Owner-approved escape hatch for a deliberate one-off "
                        "diagnostic. Required before --levels is honoured. The "
                        "run is stamped non-comparable in its header.")
    p.add_argument("--sa-port", required=True,
                   help="Instrument serial port. Required: the tinySA has no "
                        "durable passive identity, so this is never guessed.")
    p.add_argument("--topology", required=True,
                   help="Physical path, radio to instrument, in your words. "
                        "Unrecorded wiring is what made two runs look like they "
                        "disagreed.")
    p.add_argument("--chain", default=DEFAULTS["chain"],
                   help="Named chain in hardware-devices.yaml rf_components.")
    p.add_argument("--carrier", type=float, default=DEFAULTS["carrier_hz"] / 1e6,
                   help="MHz. Must match the radio's configured frequency.")
    p.add_argument("--rbw", default=DEFAULTS["rbw"],
                   help="kHz. MUST exceed the signal's occupied bandwidth or "
                        "readings under-read regardless of everything else.")
    p.add_argument("--sweeptime", type=float, default=DEFAULTS["sweeptime"])
    p.add_argument("--points", type=int, default=DEFAULTS["points"])
    p.add_argument("--ext-gain", default=None,
                   help="Override the chain-derived offset. Normally omit.")
    p.add_argument("--cycles", type=int, default=DEFAULTS["cycles"])
    p.add_argument("--runs", type=int, default=DEFAULTS["runs"],
                   help="Independent repeats. One run does not bound repeatability.")
    p.add_argument("--settle", type=float, default=DEFAULTS["settle"])
    p.add_argument("--deadline", type=float, default=150.0,
                   help="Minutes. Default is generous ON PURPOSE: a 15-level "
                        "2-run sweep at 11 cycles takes ~75 min, and a 60-minute "
                        "default truncated one at tx 18. The deadline is a "
                        "runaway guard, not a schedule.")
    p.add_argument("--run-offset", type=int, default=0,
                   help="Number runs from N+1 instead of 1. Use when appending "
                        "another pass to an existing file so run numbers stay "
                        "unique -- two different passes both called 'run 2' are "
                        "indistinguishable once written.")
    p.add_argument("--fire", default="advert.zerohop",
                   help="CLI command that emits ONE burst.")
    p.add_argument("--fire-expect", default="OK",
                   help="Substring the radio's reply MUST contain for the send "
                        "to count. `advert.zerohop` answers 'OK - zerohop "
                        "advert sent'. Pass '' to disable, but understand what "
                        "you are giving up: without this, a send the firmware "
                        "never performed is scored as a missed capture, and a "
                        "radio that never transmitted looks exactly like one "
                        "that transmitted and was not heard.")
    p.add_argument("--out", default=None, help="JSONL path. Default docs/measurements/.")
    p.add_argument("--restore-tx", default=None,
                   help="Level to restore at exit. Default: the as-found level.")
    return p


def main(argv=None) -> int:
    args = build_parser().parse_args(argv)
    # THE CANONICAL SET IS NOT A DEFAULT TO BE OVERRIDDEN CASUALLY.
    #
    # -9..22 is every level the SX1262 accepts; RadioLib's checkOutputPower
    # rejects anything outside it. It is not a range anyone chose -- it is the
    # chip's. An earlier version of this file invented `5-12,16-22` with a
    # 13-15 hole and justified it in its own docstring; that spec then spread to
    # three boards and made the fleet table non-comparable board-to-board, which
    # cost a full re-measure of every radio. The level set is TEST DESIGN and
    # belongs to the owner, not to this script.
    if args.levels is None:
        levels = list(range(CANONICAL_LO, CANONICAL_HI + 1))
        method_deviation = None
    else:
        if not args.i_am_changing_the_method:
            raise SystemExit(
                f"REFUSING: --levels {args.levels!r} is not the canonical set "
                f"({CANONICAL_LO}..{CANONICAL_HI}). Every board in a comparison "
                "must be measured at the same levels by the same method, or the "
                "table cannot be read Tx-for-Tx.\n"
                "  * For a fleet run: omit --levels entirely.\n"
                "  * For a deliberate one-off diagnostic that the owner has "
                "approved: re-run with --i-am-changing-the-method. That run is "
                "stamped non-comparable and must not be added to the table."
            )
        levels = parse_levels(args.levels)
        method_deviation = {
            "levels_requested": args.levels,
            "canonical": f"{CANONICAL_LO}..{CANONICAL_HI}",
            "comparable": False,
            "why": "operator passed --i-am-changing-the-method",
        }

    registry = rf_bench.load_registry()
    board = resolve_board(registry, args.board)
    chain = rf_bench.resolve_chain(registry, args.chain)
    ext_gain = args.ext_gain if args.ext_gain is not None else str(chain["ext_gain"])

    port = find_port(board["usb_serial"])
    if not port:
        print(f"*** {args.board} is not attached (matched by USB serial, not "
              f"VID:PID) ***", file=sys.stderr)
        return 2

    carrier = int(round(args.carrier * 1e6))
    out_path = args.out or default_out_path(args.board)
    deadline_at = time.time() + args.deadline * 60

    sa = rf_bench.TinySASession(args.sa_port).open()
    sa.verify_identity("tinySA")
    sweep_readback = sa.configure(carrier, carrier, args.points,
                                  rbw=args.rbw, ext_gain=ext_gain)
    sa.send(f"sweeptime {args.sweeptime}")

    radio = RadioSession(port, dtr=board["dtr"], rts=board["rts"],
                         serial_class=board["serial_class"]).open()
    radio.read_for(5)
    as_found_tx = radio.reply("get tx", 3.0)
    # The key differs by firmware: `get radio` on 1.16/1.17, `get radio.freq`
    # on Offband 1.4.0. Try both rather than refuse a board that can answer.
    radio_params = ""
    for _key in ("get radio", "get radio.freq"):
        radio_params = radio.reply(_key, 3.0)
        if "," in radio_params:
            break
    # `version` (CommonCLI.cpp:643) carries BOTH halves -- the upstream string
    # and the Offband build identity. `ver` carries only the upstream half and
    # is identical across every Offband build, so asking for it up front buys
    # nothing and costs a round trip on a CLI that is measurably unreliable:
    # photon-c6 dropped `version` in 9 of 36 attempts on one sustained port
    # (#1035), while `ver` answered every time.
    #
    # So: ask `version` first, and only fall back to `ver` if it does not
    # answer -- at which point the upstream string is all that is still
    # obtainable, and a canonical run refuses below anyway.
    #
    # On firmware built from 2026-10-19 the two commands return the same
    # single string (#1391), so the order costs nothing there either. The
    # header's `firmware` is that string as reported.
    build = parse_version(radio.send("version", 4.0))
    version = build.get("reported") or build.get("upstream", "")
    if not has_build_identity(build):
        version = radio.reply("ver", 3.0) or version

    # Refuse BEFORE the first measurement, not after a whole sweep of floors.
    try:
        radio_checked = check_radio_matches(radio_params, carrier, args.rbw)
    except (SweepAborted, ValueError) as exc:
        print(f"*** REFUSING TO SWEEP: {exc}", file=sys.stderr)
        print(f"    radio reports: {radio_params!r}", file=sys.stderr)
        for c in (sa, radio):
            try:
                c.close()
            except Exception:
                pass
        return 3

    def fire():
        """Fire ONE burst and RETURN the radio's reply.

        The reply is not decoration. Discarding it -- which this did until
        #1011 -- means an unacknowledged send is scored as a stale cycle, so a
        radio that never attempted to transmit looks identical to one that
        transmitted and was not heard. Those are different faults.
        """
        return extract_reply(radio.send(args.fire, 1.5))

    writer = JsonlWriter(out_path)
    writer.write({
        "kind": "header",
        "ts": _dt.datetime.now(_dt.timezone.utc).isoformat(),
        "issue": 1011, "epic": 898, "git_rev": _git_rev(),
        "board": board["name"], "serial_class": board["serial_class"],
        "port": port, "firmware": version, "radio": radio_params,
        "build": build,
        "radio_parsed": radio_checked,
        "as_found_tx": as_found_tx,
        "topology": args.topology, "chain": chain,
        "instrument": {"port": args.sa_port, "banner": sa.banner.strip(),
                       "sweep_readback": sweep_readback, "rbw_khz": args.rbw,
                       "sweeptime_s": args.sweeptime, "ext_gain": ext_gain,
                       "points": args.points},
        "levels": levels, "method_deviation": method_deviation,
        "cycles": args.cycles, "runs": args.runs,
        "settle_s": args.settle, "fire_command": args.fire,
    })

    print(f"{args.board} on {port} | {radio_params} | as-found tx {as_found_tx}")
    print(f"  upstream MeshCore : {build.get('upstream', version)}")
    if build.get("format") == "ob-first":
        # Do not print `sha ?  ?  built ?` here: this firmware never reports
        # them, and a row of question marks reads as a failed read.
        print(f"  Offband build     : {build['offband_version']}"
              + (f"  build tag {build['build_tag']}" if build.get("build_tag") else ""))
        print(f"  {build['note']}")
    else:
        print(f"  Offband build     : {build.get('offband_version', 'UNKNOWN')}  "
              f"sha {build.get('offband_sha', '?')}  {build.get('offband_branch', '?')}  "
              f"built {build.get('offband_build_date', '?')}")
    if build.get("dirty"):
        print("  *** BUILD IS -dirty: the SHA does NOT identify what is running")

    # #1035: firmware is part of the pinned method, so a CANONICAL row that
    # cannot state what it ran on is not verifiable. This used to print a
    # warning and carry on, which turned a transient read failure into a
    # finished artifact that looked normal and could not say what produced it
    # -- two rows in the fleet now rest on a flash hash or on inference from
    # the upstream string instead of a build stamp.
    #
    # Refuse, the same way a non-canonical --levels is refused. A deliberate
    # deviation run may proceed: the failure is stamped into the artifact and
    # the row cannot be mistaken for canonical.
    #
    # #2479: the question is whether the board identified its build, not
    # whether it printed a SHA. Firmware from 2026-10-19 reports a release
    # version and no SHA; asking for the SHA refused every one of them.
    if not has_build_identity(build):
        print("  *** could not read an Offband build identity from `version`")
        # Gate on the FLAG, not on method_deviation: that is only populated
        # when --levels is also passed, so keying off it would have made the
        # escape hatch below unreachable for a canonical-levels run.
        if not args.i_am_changing_the_method:
            raise SystemExit(
                f"REFUSING: {identity_refusal_reason(build)}\n"
                "Firmware is part of the canonical method "
                "(docs/rf-bench-measurement.md section 0) and an artifact that "
                "cannot state it is not a canonical row.\n"
                f"  raw `version` reply: {build.get('raw', '')!r}\n"
                "If you need the sweep anyway, re-run with "
                "--i-am-changing-the-method, which records it as a deviation "
                "rather than a canonical row."
            )
        print("  *** deviation run: proceeding WITHOUT a firmware stamp")
    print(f"ZERO SPAN ASSERTED: {sweep_readback}")
    print(f"chain {chain['total_loss_db']} dB -> ext_gain {ext_gain}")
    print(f"writing {out_path}\n")

    completed = 0
    try:
        for run_index in range(args.run_offset + 1, args.run_offset + args.runs + 1):
            if time.time() > deadline_at:
                writer.write({"kind": "deadline", "run": run_index, "at_level": None})
                break
            print(f"--- run {run_index} of {args.runs} ---", flush=True)
            floor, floor_samples = floor_median(sa)
            sig = probe_signal(sa, radio, fire, levels[-1], floor, args.settle,
                               expect_ack=args.fire_expect)
            trigger = round((floor + sig) / 2.0, 1)
            writer.write({"kind": "run_start", "run": run_index,
                          "floor_dbm": floor, "floor_samples": floor_samples,
                          "probe_tx": levels[-1], "signal_dbm": sig,
                          "trigger_dbm": trigger})
            print(f"floor {floor:+.1f} (samples {floor_samples})  "
                  f"signal {sig:+.1f}  trigger {trigger:+.1f}", flush=True)
            run_sweep(sa, radio, levels, args.cycles, args.settle, trigger,
                      writer, run_index, deadline_at, fire, args.fire_expect)
            completed += 1
    except SweepAborted as exc:
        writer.write({"kind": "aborted", "reason": str(exc)})
        print(f"*** ABORTED: {exc}", file=sys.stderr)
    finally:
        restore = args.restore_tx or as_found_tx
        restored = None
        # CRITICAL (Gemini review 2026-09-04). These used to swallow. A failed
        # teardown is not a trivial event: it leaves the bench in an UNKNOWN
        # state for the next run. If `trigger auto` never lands the analyser
        # stays in `trigger normal`, and the next run's baseline read returns a
        # held trace instead of the floor -- so run N's silent cleanup failure
        # surfaces as run N+1's bizarre, unexplained result. That is the exact
        # class of error this whole rework exists to remove, and leaving it
        # here because it is "teardown" was the wrong call.
        teardown_errors = []
        try:
            sa.send("trigger auto")
        except Exception as exc:
            teardown_errors.append(f"trigger auto: {exc}")
            print(f"*** TEARDOWN FAILED -- analyser may still be in "
                  f"`trigger normal`, which will corrupt the NEXT run's "
                  f"baseline: {exc}", file=sys.stderr)
        try:
            if restore:
                radio.send(f"set tx {restore}", 3.0)
                restored = radio.reply("get tx", 3.0)
        except Exception as exc:
            teardown_errors.append(f"restore tx: {exc}")
            print(f"*** COULD NOT RESTORE TX: {exc}", file=sys.stderr)
        if restore and restored != str(restore):
            # Not an exception -- the command "succeeded" and the board simply
            # did not come back with the value. Silent until now.
            teardown_errors.append(
                f"restore tx readback mismatch: asked {restore!r}, "
                f"read {restored!r}")
            print(f"*** TX NOT RESTORED: asked {restore!r}, board reports "
                  f"{restored!r} -- it is NOT at the level you left it at",
                  file=sys.stderr)
        writer.write({"kind": "summary", "runs_completed": completed,
                      "restore_requested": restore, "restored_tx": restored,
                      "teardown_errors": teardown_errors,
                      "reset_detected": radio.reset_detected(),
                      "ts": _dt.datetime.now(_dt.timezone.utc).isoformat()})
        if radio.reset_detected():
            print("*** the board REBOOTED during this run -- levels after the "
                  "reboot are suspect (boot restores default TX power)",
                  file=sys.stderr)
        print(f"restored tx -> {restored}")
        for closeable in (sa, radio, writer):
            try:
                closeable.close()
            except Exception as exc:
                teardown_errors.append(f"close {type(closeable).__name__}: {exc}")
                print(f"*** FAILED TO CLOSE {type(closeable).__name__}: {exc}",
                      file=sys.stderr)
    # A failed teardown leaves the bench in an unknown state for the next run,
    # so it must not exit 0 -- a caller or a wrapper that only checks the exit
    # code would otherwise treat a poisoned bench as a clean finish.
    if teardown_errors:
        print(f"*** {len(teardown_errors)} TEARDOWN FAILURE(S) -- the bench is "
              f"NOT in a known state; check before the next run: "
              f"{teardown_errors}", file=sys.stderr)
        return 3
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
