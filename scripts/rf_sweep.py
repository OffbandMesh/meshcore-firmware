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


def parse_version(text: str) -> dict:
    """Parse the `version` reply -- upstream AND Offband build identity.

    `ver` returns ONLY the upstream MeshCore string, which is identical across
    every Offband build. Identifying a measurement by it means the artifact
    cannot be tied to a build after the fact -- which is exactly what happened
    to every file measured before this was fixed.

    The reply spans two lines and only the first carries the CLI's `->` marker,
    so extract_reply() drops the Offband half. Parse the whole text.
    See CommonCLI.cpp:643.
    """
    out = {"raw": (text or "").strip()}
    m = UPSTREAM_RE.search(text or "")
    if m:
        out["upstream"] = m.group("upstream").strip()
        out["upstream_build_date"] = m.group("date").strip()
    m = VERSION_RE.search(text or "")
    if m:
        out.update(offband_version=m.group("version").strip(),
                   offband_sha=m.group("sha").strip(),
                   offband_branch=m.group("branch").strip(),
                   offband_build_date=m.group("built").strip())
        # A dirty tree means the SHA does NOT identify what was tested. Say so
        # in the artifact rather than letting a later reader assume it does.
        out["dirty"] = out["offband_version"].endswith("-dirty")
    return out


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
    for tx in levels:
        if time.time() > deadline_at:
            writer.write({"kind": "deadline", "run": run_index, "at_level": tx})
            break
        radio.send(f"set tx {tx}", 3.0)
        got = radio.reply("get tx", 3.0)
        if got != str(tx):
            # Never measure a level the board did not accept -- that silently
            # attributes one level's power to another.
            writer.write({"kind": "level_rejected", "run": run_index,
                          "tx": tx, "readback": got})
            continue
        m = rf_bench.gated_measure(sa, fire, cycles=cycles, settle=settle,
                                   trigger_dbm=trigger, expect_ack=expect_ack)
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
            "note": m.get("note"),
            "contested": m.get("contested"),
            "values": m.get("values"),          # raw captures, always kept
            "ts": _dt.datetime.now(_dt.timezone.utc).isoformat(),
        }
        writer.write(rec)                        # durable BEFORE the next level

        # A level where the radio never confirmed a send is not an RF result at
        # all. Say so loudly instead of letting it read as "weak board".
        if m.get("send_failed"):
            print(f"     !! {m['send_failed']}/{cycles} sends UNACKNOWLEDGED "
                  f"-- replies: {m.get('bad_acks')}", flush=True)
            if not m.get("n"):
                raise SweepAborted(
                    f"at tx {tx} the radio acknowledged NONE of {cycles} sends "
                    f"(replies: {m.get('bad_acks')}). That is a command or "
                    "firmware fault, not a measurement -- every level below "
                    "would be meaningless. Fix the send path before sweeping."
                )
        if m.get("median_dbm") is not None:
            prev = m["median_dbm"]
            results[tx] = rec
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
    version = radio.reply("ver", 3.0)
    # `version` (CommonCLI.cpp:643) carries the Offband build identity; `ver`
    # does not and is identical across every Offband build.
    build = parse_version(radio.send("version", 4.0))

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
    if not build.get("offband_sha"):
        print("  *** could not read an Offband build identity from `version`")
        # Gate on the FLAG, not on method_deviation: that is only populated
        # when --levels is also passed, so keying off it would have made the
        # escape hatch below unreachable for a canonical-levels run.
        if not args.i_am_changing_the_method:
            raise SystemExit(
                "REFUSING: no Offband build identity could be read from "
                "`version`, so this run cannot record the firmware it was "
                "measured on. Firmware is part of the canonical method "
                "(docs/rf-bench-measurement.md section 0) and an artifact that "
                "cannot state it is not a canonical row.\n"
                f"  raw `version` reply: {build.get('raw', '')!r}\n"
                "Retry -- the read is intermittent (#1035). If you need the "
                "sweep anyway, re-run with --i-am-changing-the-method, which "
                "records it as a deviation rather than a canonical row."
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
        try:
            sa.send("trigger auto")
        except Exception:
            pass
        try:
            if restore:
                radio.send(f"set tx {restore}", 3.0)
                restored = radio.reply("get tx", 3.0)
        except Exception as exc:
            print(f"*** COULD NOT RESTORE TX: {exc}", file=sys.stderr)
        writer.write({"kind": "summary", "runs_completed": completed,
                      "restore_requested": restore, "restored_tx": restored,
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
            except Exception:
                pass
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
