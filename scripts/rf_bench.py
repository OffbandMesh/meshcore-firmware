#!/usr/bin/env python3
"""RF bench measurement harness -- drives a tinySA over its serial console (#974).

Epic #898 measures conducted TX power at the antenna port. Doing that by hand
produced numbers whose *conditions* were not recorded, and every problem we hit
was an unrecorded condition rather than a bad reading:

  * two runs disagreed by 0.69 dB -- different physical topologies, never written
    down, very nearly recorded as a repeatability finding that did not exist
  * a still photo showed a confident -41.66 dB while the live reading was
    wandering across a ~2 dB band
  * a calibration taken at one span and used at another shifted the answer ~1.5 dB
    with no visible indication

So the deliverable is not automation, it is a *log artifact*: every reading
carries the instrument identity, the offset in force AS READ BACK, the sweep
settings AS READ BACK, and the operator-declared physical topology. A reading
whose conditions are not recorded is not a measurement.

Design notes that are load-bearing:

  * ONE held serial connection. `pio-flash send` opens a port per command, and
    opening a port resets an ESP32 (DTR/RTS) -- that is why caplog exists. A
    7-point sweep would be ~14 reboots.
  * DTR/RTS are explicitly suppressed. The reset is caused by line state at open,
    not by any particular tool.
  * Command ALLOWLIST, deny by default. A blocklist would silently pass a future
    firmware's new destructive verb.
  * Identity is proven live. This instrument has no durable passive identity: its
    USB descriptor serial is the class default "400", and `deviceid` is a
    user-settable number. The operator names the port; we verify by `version`.

Owner decisions recorded 2026-08-23: drive both radio and instrument, zero-hop
adverts only, `ext_gain` and `saveconfig` permitted, `clearconfig`/`reset`
guardrailed.
"""
from __future__ import annotations

import argparse
import datetime as _dt
import json
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from log_redact import redact_text  # noqa: E402

# --------------------------------------------------------------------------
# Command policy -- ALLOWLIST. Anything not named here is refused.
# --------------------------------------------------------------------------

# Read-only / query. Safe in any quantity.
ALLOW_QUERY = {
    "version", "info", "deviceid", "vbat", "status", "threads",
    "marker", "data", "trace", "frequencies", "capture",
    # `help` prints the firmware's own command surface and changes nothing.
    # Added after the allowlist correctly refused it while establishing what
    # this instrument can actually do -- the answer to "what commands exist"
    # must come from the instrument, not from a wiki that did not match this
    # build, and not from guessing (which cost real bench time this session).
    "help",
}

# Measurement setup. Changes volatile instrument state only.
ALLOW_SETUP = {
    "sweep", "rbw", "scan", "scanraw", "trigger", "pause", "resume",
    "attenuate", "sweeptime", "mode", "calc", "spur", "if", "actual_freq",
}

# Offset. Permitted per owner ruling -- the alternative is a human remembering
# to set it every session, which is the single silent-error term in this epic.
ALLOW_OFFSET = {"ext_gain", "levelchange", "leveloffset", "level"}

# Persists volatile state to NVM. Permitted, but see require_readback below.
ALLOW_PERSIST = {"saveconfig"}

# Guardrailed: refused unless --allow-destructive is passed for this invocation.
GUARDED = {"clearconfig", "reset", "load", "recall", "save"}

# NEVER reachable, at any flag. Calibration is a deliberate human act (#966);
# automation must not be able to disturb it even by accident.
NEVER = {"correction", "caloutput", "touchcal", "selftest", "dac", "zero"}

ALLOWED = ALLOW_QUERY | ALLOW_SETUP | ALLOW_OFFSET | ALLOW_PERSIST

#: Commands whose effect must be read back and logged before `saveconfig` may run.
REQUIRE_READBACK = ALLOW_OFFSET | {"sweep", "rbw", "calc"}


class CommandRefused(RuntimeError):
    """Raised when a command is not permitted by policy."""


class InstrumentStateError(RuntimeError):
    """Raised when the instrument did not apply the state we asked for."""


class IdentityMismatch(RuntimeError):
    """Raised when the instrument on the named port is not the expected one."""


def classify(command: str) -> str:
    """Return the policy class of a console command line.

    Only the verb matters; arguments are not inspected, because the verb alone
    determines what the instrument will do with it.
    """
    verb = (command or "").strip().split()[0] if (command or "").strip() else ""
    if not verb:
        return "empty"
    if verb in NEVER:
        return "never"
    if verb in GUARDED:
        return "guarded"
    if verb in ALLOWED:
        return "allowed"
    return "unknown"


def check_command(command: str, allow_destructive: bool = False) -> str:
    """Authorize a command, or raise CommandRefused.

    Deny by default: an unrecognized verb is refused rather than passed through,
    so a future firmware's new destructive command cannot arrive unnoticed.
    """
    kind = classify(command)
    verb = command.strip().split()[0] if command.strip() else "(empty)"
    if kind == "allowed":
        return verb
    if kind == "never":
        raise CommandRefused(
            f"'{verb}' is never permitted from this tool. Calibration and "
            "self-test are deliberate human actions (#966); automation must not "
            "be able to disturb them."
        )
    if kind == "guarded":
        if allow_destructive:
            return verb
        raise CommandRefused(
            f"'{verb}' is guarded -- it can destroy instrument state, including "
            "the level calibration. Re-run with --allow-destructive for this "
            "invocation if that is genuinely intended."
        )
    raise CommandRefused(
        f"'{verb}' is not in the allowlist. Refusing rather than passing an "
        "unrecognized command through to the instrument."
    )


# --------------------------------------------------------------------------
# Instrument session -- ONE held connection
# --------------------------------------------------------------------------

PROMPT = b"ch> "
PROMPT_TOKEN = b"ch>"


def _at_prompt(buf: bytes) -> bool:
    """True when the buffer ends at a fresh console prompt.

    Requires the prompt to be the WHOLE final line, not merely a suffix. A
    reply line that happens to end in the prompt characters would otherwise
    terminate the read early and truncate the real reply -- the same class of
    corruption as breaking out on an empty read.
    """
    tail = buf.rstrip()
    if not tail.endswith(PROMPT_TOKEN):
        return False
    return tail.rsplit(b"\n", 1)[-1].strip() == PROMPT_TOKEN


class TinySASession:
    """A held serial console session against a tinySA.

    The connection is opened once and held. DTR/RTS are suppressed explicitly:
    the reset-on-open behaviour that bites ESP32 boards is caused by line state
    at open, and while an STM32 CDC device is not expected to reset, we do not
    rely on that expectation.
    """

    def __init__(self, port: str, baud: int = 115200, timeout: float = 1.0,
                 allow_destructive: bool = False, transport=None):
        self.port = port
        self.baud = baud
        self.timeout = timeout
        self.allow_destructive = allow_destructive
        self._ser = transport          # injectable for tests
        self._owns = transport is None
        self.exchanges: list[dict] = []
        self.banner: str | None = None

    # -- lifecycle ---------------------------------------------------------

    def open(self):
        if self._ser is None:
            try:
                import serial
            except ImportError:
                raise RuntimeError("pyserial not available; pip install pyserial")
            self._ser = serial.Serial()
            self._ser.port = self.port
            self._ser.baudrate = self.baud
            self._ser.timeout = self.timeout
            # Suppress the auto-reset lines before the port is opened.
            self._ser.dsrdtr = False
            self._ser.rtscts = False
            self._ser.open()
            try:
                self._ser.dtr = False
                self._ser.rts = False
            except Exception:
                # Not every backend exposes these; suppression at open is the
                # part that matters and it has already been applied.
                pass
            time.sleep(0.2)
            self._drain()
        return self

    def close(self):
        if self._ser is not None and self._owns:
            try:
                self._ser.close()
            except Exception:
                pass

    def __enter__(self):
        return self.open()

    def __exit__(self, *exc):
        self.close()
        return False

    # -- io ----------------------------------------------------------------

    def _drain(self):
        try:
            self._ser.reset_input_buffer()
        except Exception:
            pass

    def send(self, command: str, read_time: float = 1.5) -> str:
        """Authorize, send, and read the reply. Every exchange is recorded."""
        verb = check_command(command, self.allow_destructive)
        self._drain()
        self._ser.write((command + "\r").encode("utf-8"))
        try:
            self._ser.flush()
        except Exception:
            pass

        # Read until the prompt, or the deadline. Do NOT break merely because a
        # read came back empty: serial.read() returns b"" whenever its timeout
        # expires mid-reply, and bailing there truncates the reply AND leaves
        # the remainder in the OS buffer, where it is prepended to the next
        # command's reply -- corrupting two measurements at once. Measured
        # against a fragmenting transport, the old logic returned 2 bytes of a
        # version banner. (Gemini review of #974; test_fragmented_reply_*)
        # Read only what has actually arrived.
        #
        # `read(n)` returns when n bytes are read OR the port timeout expires.
        # A tinySA reply is a few dozen bytes and never 512, so `read(512)`
        # blocked for the FULL 1.0 s port timeout on every single command
        # before handing back bytes that arrived in milliseconds -- then the
        # prompt check below matched and broke the loop, a second too late.
        #
        # At ~8 instrument commands per gated cycle and 11 cycles per level
        # that was ~88 s of dead wait per level, against 48 s of real settle:
        # a 32-level x 2-run board sweep spent over an hour and a half doing
        # nothing. Measured 143 s per level before this change.
        #
        # Draining `in_waiting` never blocks on the timeout, so the early
        # prompt-break finally works. Deadline, prompt semantics and the
        # anti-truncation rule below are all unchanged -- this alters only how
        # long we wait for data that has already been delivered, not what is
        # read or when the instrument is asked for it.
        deadline = time.time() + read_time
        buf = bytearray()
        while time.time() < deadline:
            pending = self._ser.in_waiting
            if pending:
                buf.extend(self._ser.read(pending))
                if _at_prompt(buf):
                    break
            else:
                time.sleep(0.01)

        # Redact AT CAPTURE, before the text enters the record. Redacting the
        # serialized JSON later does not work: quoting breaks the line-anchored
        # patterns the redactor relies on, and a secret inside a JSON string
        # sails straight through. Same failure shape as #382, where a spliced
        # reply defeated a column-anchored rule and put an SSID in a file.
        reply = redact_text(_clean_reply(buf.decode("utf-8", "replace"), command))
        self.exchanges.append({"verb": verb, "sent": command, "reply": reply})
        return reply

    # -- identity ----------------------------------------------------------

    def verify_identity(self, expect_firmware: str | None) -> str:
        """Prove which instrument is on this port before anything else runs.

        No durable passive identity exists for this device, so the operator
        names the port and we confirm by asking the instrument who it is. Same
        shape as pio-flash's bridge MAC verify.
        """
        banner = self.send("version", read_time=2.0)
        self.banner = banner
        if expect_firmware and expect_firmware not in banner:
            raise IdentityMismatch(
                f"Instrument on {self.port} does not match the expected firmware.\n"
                f"  expected to contain: {expect_firmware}\n"
                f"  got: {banner!r}\n"
                "Refusing to measure with an unidentified instrument."
            )
        return banner

    # -- convenience readbacks --------------------------------------------

    def read_ext_gain(self) -> str:
        return self.send("ext_gain")

    def read_sweep(self) -> str:
        return self.send("sweep")

    def read_rbw(self) -> str:
        return self.send("rbw")

    def read_calc(self) -> str:
        return self.send("calc")

    def peak(self, marker: int = 1) -> dict:
        """Return the trace maximum.

        The marker does NOT track the peak by default -- bare `marker` reports
        whatever index it is parked at, which is trace centre regardless of
        where the signal is. `marker <n> peak` is required, and the difference
        is not subtle.
        """
        raw = self.send(f"marker {marker} peak")
        return parse_marker(raw)


    # -- state enforcement -------------------------------------------------
    #
    # These exist because a measurement was taken against an instrument that
    # had silently clamped itself to its LOW input range (350 MHz max) and was
    # IGNORING every 910 MHz sweep command. The readings were noise at the
    # wrong frequency, which is indistinguishable from a dead RF chain -- two
    # rounds of connector re-seating were spent before anyone read the state
    # back. Setting a value is not knowing it took.

    def configure(self, start_hz: int, stop_hz: int, points: int = 290,
                  rbw: str = "100", ext_gain: str | None = "-39.5",
                  high_input: bool = True) -> str:
        """Configure the sweep and PROVE it applied. Raises if it did not.

        `ext_gain` cannot be read back on this firmware (the bare command
        returns usage text only), and switching input mode may clear it, so it
        is always re-sent rather than assumed to be carried over.
        """
        if high_input:
            self.send("mode high input", read_time=3.0)
            time.sleep(2.0)
        self.send(f"sweep {int(start_hz)} {int(stop_hz)} {int(points)}")
        self.send(f"rbw {rbw}")
        if ext_gain is not None:
            self.send(f"ext_gain {ext_gain}")
        time.sleep(1.0)
        readback = _clean_reply(self.send("sweep", read_time=2.5), "sweep").strip()
        if f"{int(start_hz)} {int(stop_hz)}" not in readback:
            raise InstrumentStateError(
                f"sweep did not apply: readback {readback!r}, expected "
                f"{int(start_hz)} {int(stop_hz)}. The instrument is NOT on the "
                f"requested frequency -- refusing to measure."
            )
        return readback

    def arm_hold(self):
        """Clear MAX HOLD and re-arm it, so accumulation starts empty."""
        self.send("calc off")
        self.send("calc maxh")
        time.sleep(0.6)

    def passive_baseline(self, seconds: float = 30.0, samples: int = 3) -> dict:
        """Watch with NOTHING commanded. Establishes what the air already holds.

        A bench with other radios on it is normal and must not have to be
        dismantled to take a measurement. But whatever is already arriving has
        to be MEASURED, not assumed absent -- otherwise another node's traffic
        gets attributed to the board under test.
        """
        self.arm_hold()
        seen = []
        read_failed, read_errors = 0, []
        for _ in range(max(1, samples)):
            time.sleep(max(1.0, seconds / max(1, samples)))
            try:
                seen.append(self.peak()["value_dbm"])
            except ValueError as exc:
                # SAFELANE section 6. Silently dropping these is worse here
                # than in a level: if EVERY read fails, `seen` is empty and
                # this returned quiet=None -- which reads like "nothing on the
                # air" when the truth is "the instrument told us nothing".
                read_failed += 1
                if len(read_errors) < 3:
                    read_errors.append(str(exc)[:120])
                continue
        return {"samples": seen,
                "max_dbm": max(seen) if seen else None,
                "read_failed": read_failed,
                "read_errors": read_errors,
                # quiet is None when we do not KNOW, and the caller must not
                # read that as quiet. read_failed says which kind of None.
                "quiet": (max(seen) < -55.0) if seen else None}


def _clean_reply(text: str, echoed_command: str) -> str:
    """Strip the echoed command and the trailing prompt from a console reply."""
    out = text.replace("\r", "")
    lines = [ln for ln in out.split("\n")]
    if lines and lines[0].strip() == echoed_command.strip():
        lines = lines[1:]
    while lines and lines[-1].strip() in ("ch>", ""):
        lines.pop()
    return "\n".join(lines).strip()


MARKER_RE = re.compile(
    r"^\s*(\d+)\s+(\d+)\s+(\d+)\s+([-+0-9.eE]+)\s*$", re.MULTILINE
)


def parse_marker(raw: str) -> dict:
    """Parse a tinySA marker report: '<n> <index> <freq_hz> <value>'."""
    m = MARKER_RE.search(raw or "")
    if not m:
        raise ValueError(f"could not parse marker reply: {raw!r}")
    return {
        "marker": int(m.group(1)),
        "index": int(m.group(2)),
        "freq_hz": int(m.group(3)),
        "value_dbm": float(m.group(4)),
    }


# --------------------------------------------------------------------------
# Chain resolution -- rf_components in hardware-devices.yaml
# --------------------------------------------------------------------------

def _true_median(ordered: list[float]) -> float:
    """Median that does not lean.

    `ordered[len(ordered)//2]` is the UPPER of the two middles at even N. For a
    burst measurement whose contamination mode is stray HIGH captures from other
    radios, that leans toward the contaminant. Averaging the two middles removes
    the lean; an odd sample count avoids the question entirely.
    """
    n = len(ordered)
    if n % 2:
        return ordered[n // 2]
    return (ordered[n // 2 - 1] + ordered[n // 2]) / 2.0


def gated_measure(sess, fire, cycles: int = 12, settle: float = 6.0,
                  baseline_dbm: float | None = None,
                  trigger_dbm: float | None = None,
                  expect_ack: str | None = None) -> dict:
    """Measure a burst source by GATING each reading to one commanded burst.

    WHY THIS SHAPE
    --------------
    The obvious method -- arm MAX HOLD, let it run over a window, read the peak
    -- captures every burst in that window regardless of who sent it. On a mesh
    bench that means another node's traffic is silently attributed to the board
    under test. It produced a reading frozen at -16.80 dBm across three
    different tx settings, which is the signature of measuring someone else's
    radio, and it led to a request that the operator physically unplug boards.
    That request was wrong: a bench has other radios on it, and the measurement
    has to tolerate that.

    Here each cycle is: clear the hold -> fire ONE burst -> read. The commanded
    burst is present in EVERY cycle; ambient traffic is present in only some.
    The MEDIAN therefore converges on the commanded signal and rejects the rest,
    with no need for a sterile bench.

    Reports median as the figure of merit. `max` is retained for continuity but
    is NOT the answer -- a running maximum inflates with sample count and one
    stray event carries the whole level.

    TRIGGERING (trigger_dbm)
    ------------------------
    Free-running, the analyser is between sweeps when most bursts fire --
    measured 0/10 captured free-running against 10/10 triggered. Passing
    `trigger_dbm` arms a level trigger so the burst itself defines the capture
    instant.

    Derive that level from the SIGNAL, not the floor: a trigger placed just
    above the noise fires on noise, spends the capture, and misses the real
    burst. That produced spreads of 44-65 dB on RAK4631. Midway between the
    measured floor and the measured signal is the working rule.

    A triggered cycle that never fires returns the PREVIOUSLY HELD trace, which
    is indistinguishable from data. Each cycle therefore reads a post-clear
    baseline first and discards any reading identical to it as `stale`.

    MEDIAN, NOT UPPER-MEDIAN
    ------------------------
    `sorted(v)[len(v)//2]` takes the upper of the two middles at even N, which
    leans toward exactly the stray-high captures the gating exists to reject.
    True median here; prefer an odd `cycles` so the question does not arise.

    ACK CHECKING (expect_ack)
    ------------------------
    `fire()` returns the radio's reply. If the burst command was NOT
    acknowledged, the cycle is VOID -- not stale, not a low reading. Folding an
    unacknowledged send into `stale` makes a radio that never attempted to
    transmit indistinguishable from one that transmitted and was not heard, and
    those have completely different causes. Counted separately and reported.
    """
    vals, rejected, stale, send_failed, bad_acks = [], [], 0, 0, []
    # Every way a cycle can fail gets a counter. Anything without one is the
    # prohibited silent tier (SAFELANE section 6).
    peak_failed, peak_errors = 0, []
    base_failed, base_errors = 0, []
    for _ in range(cycles):
        base = None
        base_ok = True
        if trigger_dbm is not None:
            # Release the trigger before clearing. arm_hold() clears the MAX
            # HOLD calc but NOT the trigger state -- still armed in `normal`,
            # nothing new crosses it and the trace keeps HOLDING the last
            # burst, so the "baseline" read below would be the signal.
            sess.send("trigger auto")
            sess.arm_hold()
            time.sleep(0.8)
            try:
                base = sess.peak()["value_dbm"]
            except ValueError as exc:
                # SAFELANE section 6: this used to set base=None silently, and
                # `base is None` DISABLES stale detection for the whole level.
                # A failed baseline read therefore turned off a guard without
                # anyone knowing -- worse than losing a sample.
                base = None
                base_ok = False
                base_failed += 1
                base_errors.append(str(exc)[:120])
            sess.send(f"trigger {trigger_dbm}")
            sess.send("trigger normal")
            if not base_ok:
                # CRITICAL (Gemini review 2026-09-04). Counting the failure was
                # not enough. With `base is None` the stale check below is
                # SKIPPED, so a held trace from the previous cycle is appended
                # to `vals` as a real measurement -- the failed baseline does
                # not merely reduce visibility, it disables the guard against
                # wrong numbers. A cycle whose baseline could not be read is
                # VOID; it cannot be checked for staleness, so it must not
                # contribute a value.
                continue
        else:
            sess.arm_hold()
        ack = fire()
        if expect_ack is not None:
            text = "" if ack is None else str(ack)
            if expect_ack not in text:
                # The radio did not confirm it sent. This cycle measured
                # nothing and must NOT be scored as stale -- a transmit that
                # was never attempted is a different fault from one that was
                # not heard.
                send_failed += 1
                if len(bad_acks) < 3:
                    bad_acks.append(text[:120])
                continue
        time.sleep(settle)
        try:
            m = sess.peak()
        except ValueError as exc:
            # SAFELANE section 6: previously a bare `continue`. The sample
            # vanished with no counter and no message, so `n` shrank for a
            # reason that appeared nowhere -- stale, send_failed and rejected
            # were all counted, this was not.
            peak_failed += 1
            if len(peak_errors) < 3:
                peak_errors.append(str(exc)[:120])
            continue
        v = m["value_dbm"]
        # Never triggered: the held trace is unchanged from the baseline.
        if base is not None and abs(v - base) < 0.01:
            stale += 1
            continue
        # A cycle at or below the ambient floor caught nothing of ours.
        if baseline_dbm is not None and v <= baseline_dbm + 1.0:
            rejected.append(v)
            continue
        vals.append(v)

    if not vals:
        if send_failed:
            note = (f"THE RADIO NEVER CONFIRMED A SEND ({send_failed}/{cycles} "
                    f"unacknowledged). This is a command/firmware fault, NOT an "
                    f"RF measurement. Replies seen: {bad_acks}")
        elif peak_failed:
            note = (f"could not parse a peak on {peak_failed}/{cycles} cycles "
                    f"-- INSTRUMENT read fault, not an RF result. "
                    f"Errors: {peak_errors}")
        elif stale:
            note = f"no cycle triggered ({stale}/{cycles} returned the held trace)"
        else:
            note = "no cycle rose above the measured ambient baseline"
        return {"median_dbm": None, "n": 0, "rejected": rejected, "stale": stale,
                "send_failed": send_failed, "bad_acks": bad_acks,
                "peak_failed": peak_failed, "peak_errors": peak_errors,
                "base_failed": base_failed, "base_errors": base_errors,
                "note": note}

    ordered = sorted(vals)
    median = _true_median(ordered)
    spread = ordered[-1] - ordered[0]
    return {
        "median_dbm": median,          # <- the figure of merit
        "max_dbm": ordered[-1],        # retained for continuity, not the answer
        "min_dbm": ordered[0],
        "spread_db": spread,
        "n": len(vals),
        "rejected_at_or_below_baseline": rejected,
        "stale": stale,
        "send_failed": send_failed,
        "bad_acks": bad_acks,
        # Cycles lost to an unreadable instrument, and baseline reads that
        # failed. A non-zero base_failed means stale detection was OFF for
        # those cycles, so `stale` understates.
        "peak_failed": peak_failed,
        "peak_errors": peak_errors,
        "base_failed": base_failed,
        "base_errors": base_errors,
        "values": vals,
        # A wide spread means cycles disagreed -- ambient traffic is landing in
        # some of them. The median still holds, but say so rather than hide it.
        "contested": spread > 3.0,
    }


def load_registry(repo_root: str | None = None) -> dict:
    """Load hardware-devices.yaml from the ONE per-host location.

    Path resolution belongs to `offband_state` (#1012/#1013) and is not
    duplicated here: the registry is a single per-host file OUTSIDE every
    checkout, and a second copy of the lookup is how a stale checkout-local
    registry silently shadows the real one.

    This used to hunt for "the clone that has hardware-devices.yaml" via the
    git common dir. That hunt was a workaround for the registry being
    checkout-local, and it broke the moment the file moved -- it went looking
    in the primary clone and reported the registry missing.

    `repo_root` is retained only so tests can point at a fixture directory.
    """
    import yaml
    if repo_root is not None:
        path = os.path.join(repo_root, "hardware-devices.yaml")
    else:
        from offband_state import registry_path
        path = str(registry_path())
    with open(path, encoding="utf-8") as fh:
        return yaml.safe_load(fh)


def resolve_chain(registry: dict, chain_name: str) -> dict:
    """Resolve a named RF chain to its total loss and the offset it implies.

    A chain may declare `total_loss_db` directly -- that is the owner stating
    the figure for the assembled path, and it wins over summing components.
    Summing is the fallback for chains that have not been characterized as a
    whole.
    """
    rf = (registry or {}).get("rf_components") or {}
    chains = rf.get("chains") or {}
    if chain_name not in chains:
        raise KeyError(
            f"chain '{chain_name}' is not defined in hardware-devices.yaml "
            f"(known: {', '.join(sorted(chains)) or 'none'})"
        )
    chain = chains[chain_name]

    if chain.get("total_loss_db") is not None:
        return {
            "chain": chain_name,
            "total_loss_db": float(chain["total_loss_db"]),
            "uncertainty_db": chain.get("uncertainty_db"),
            "ext_gain": chain.get("ext_gain", -float(chain["total_loss_db"])),
            "basis": "chain total_loss_db (measured as an assembly)",
            "components": list(chain.get("order") or []),
            "instrument_port": chain.get("instrument_port"),
        }

    total = 0.0
    unknown = []
    for name in chain.get("order") or []:
        comp = rf.get(name) or {}
        loss = comp.get("loss_db")
        if loss is None:
            unknown.append(name)
        else:
            total += float(loss)
    if unknown:
        raise ValueError(
            f"chain '{chain_name}' has components with no measured loss: "
            f"{', '.join(unknown)}. Either measure them, or declare a "
            "total_loss_db on the chain. Refusing to treat unknown as zero."
        )
    return {
        "chain": chain_name,
        "total_loss_db": round(total, 3),
        "uncertainty_db": chain.get("uncertainty_db"),
        "ext_gain": -round(total, 3),
        "basis": "sum of component loss_db",
        "components": list(chain.get("order") or []),
        "instrument_port": chain.get("instrument_port"),
    }


# --------------------------------------------------------------------------
# Log artifact
# --------------------------------------------------------------------------

def new_record(topology: str, chain: dict | None) -> dict:
    return {
        "timestamp_utc": _dt.datetime.now(_dt.timezone.utc).isoformat(),
        "topology": topology,
        "chain": chain,
        "instrument": {},
        "radio": {},
        "readings": [],
        "exchanges": [],
    }


def _redact_deep(obj):
    """Redact every string in a nested structure, before serialization.

    Applied per-value rather than to the serialized document: once a value is
    inside a JSON string, quoting and escaping break the line-oriented patterns
    log_redact depends on, and a secret passes through untouched.
    """
    if isinstance(obj, str):
        return redact_text(obj)
    if isinstance(obj, dict):
        # Keys too. A dict keyed by device text (a reply-to-count map, say)
        # carried that text to disk unredacted (Gemini review, 2026-12-11).
        return {(redact_text(k) if isinstance(k, str) else k): _redact_deep(v)
                for k, v in obj.items()}
    if isinstance(obj, list):
        return [_redact_deep(v) for v in obj]
    return obj


def write_log(record: dict, path: str) -> str:
    """Write the measurement record, redacted, as JSON.

    Redaction is not optional: this captures raw device output, and a firmware
    defect once spliced a CLI reply mid-word and defeated a line-anchored
    redactor, putting a node private key in a capture file.

    Session capture already redacts each reply as it arrives; this second pass
    covers anything assembled by other means, since the cost of a miss is a
    credential on disk.
    """
    safe = _redact_deep(record)
    payload = json.dumps(safe, indent=2, sort_keys=False)
    os.makedirs(os.path.dirname(os.path.abspath(path)) or ".", exist_ok=True)
    with open(path, "w", encoding="utf-8") as fh:
        fh.write(payload)
        fh.write("\n")
    return path


# --------------------------------------------------------------------------
# CLI
# --------------------------------------------------------------------------

def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        prog="rf_bench",
        description="Drive a tinySA over its serial console and record measurements (#974).",
    )
    p.add_argument("--port", required=True,
                   help="Serial port of the instrument. REQUIRED -- this device has "
                        "no durable passive identity, so the tool never guesses.")
    p.add_argument("--topology", required=True,
                   help="Physical path, radio to instrument, in your words. REQUIRED: "
                        "the tool cannot see your wiring, and unrecorded wiring is "
                        "what made two runs look like they disagreed.")
    p.add_argument("--chain", help="Named chain from hardware-devices.yaml rf_components.")
    p.add_argument("--expect-firmware", default="tinySA",
                   help="Substring the instrument's version banner must contain.")
    p.add_argument("--baud", type=int, default=115200)
    p.add_argument("--log", help="Path for the JSON log artifact.")
    p.add_argument("--allow-destructive", action="store_true",
                   help="Permit guarded commands (clearconfig/reset/...) for this run only.")

    sub = p.add_subparsers(dest="mode", required=True)

    s = sub.add_parser("identify", help="Verify the instrument and dump its state.")
    s.set_defaults(func=cmd_identify)

    s = sub.add_parser("interactive", help="Send commands one at a time; log everything.")
    s.add_argument("commands", nargs="*", help="Commands to run in order.")
    s.set_defaults(func=cmd_interactive)

    s = sub.add_parser("peak", help="Configure for a burst measurement and read the peak.")
    s.add_argument("--center", type=float, default=910.525, help="MHz")
    s.add_argument("--span", type=float, default=2.0, help="MHz")
    s.add_argument("--points", type=int, default=290)
    s.add_argument("--rbw", default="100", help="kHz, or 'auto'")
    s.add_argument("--dwell", type=float, default=60.0,
                   help="Seconds to accumulate MAX HOLD before reading.")
    s.set_defaults(func=cmd_peak)

    return p


def _session_from_args(args) -> TinySASession:
    return TinySASession(args.port, baud=args.baud,
                         allow_destructive=args.allow_destructive)


def _capture_instrument_state(sess: TinySASession) -> dict:
    return {
        "port": sess.port,
        "version": sess.banner,
        "deviceid": sess.send("deviceid"),
        "ext_gain": sess.read_ext_gain(),
        "sweep": sess.read_sweep(),
        "rbw": sess.read_rbw(),
        "calc": sess.read_calc(),
    }


def cmd_identify(args, sess: TinySASession, record: dict) -> int:
    record["instrument"] = _capture_instrument_state(sess)
    print(json.dumps(record["instrument"], indent=2))
    return 0


def cmd_interactive(args, sess: TinySASession, record: dict) -> int:
    record["instrument"] = _capture_instrument_state(sess)
    for cmd in args.commands:
        try:
            reply = sess.send(cmd)
        except CommandRefused as exc:
            print(f"REFUSED: {exc}", file=sys.stderr)
            return 2
        print(f"{cmd}\n{reply}\n")
    return 0


def cmd_peak(args, sess: TinySASession, record: dict) -> int:
    start = int((args.center - args.span / 2) * 1e6)
    stop = int((args.center + args.span / 2) * 1e6)

    sess.send(f"sweep {start} {stop} {args.points}")
    sess.send(f"rbw {args.rbw}")
    # Clear then re-arm, so the hold starts empty at these settings rather than
    # carrying peaks accumulated under a different span.
    #
    # ⚠ [hypothesis: untested] That `calc off` then `calc maxh` actually RESETS
    # the accumulation is conventional analyser behaviour but is NOT verified on
    # this firmware. If `maxh` resumed an existing buffer instead, every run
    # after the first would silently report the highest peak ever seen at that
    # frequency, and the logged `calc` readback would still just say MAXH.
    # To verify: hold a strong signal, note the peak, remove the signal, run
    # this sequence, and confirm the peak falls to the noise floor.
    sess.send("calc off")
    sess.send("calc maxh")

    record["instrument"] = _capture_instrument_state(sess)

    print(f"accumulating MAX HOLD for {args.dwell:.0f}s ...", file=sys.stderr)
    deadline = time.time() + args.dwell
    last = None
    peak_failed = 0
    while time.time() < deadline:
        time.sleep(min(10.0, max(1.0, args.dwell / 6)))
        try:
            last = sess.peak()
        except ValueError as exc:
            peak_failed += 1
            print(f"  !! unreadable peak ({peak_failed}): {exc}",
                  file=sys.stderr, flush=True)
            continue
        record["readings"].append({"at": _dt.datetime.now(_dt.timezone.utc).isoformat(),
                                   **last})
        print(f"  peak {last['value_dbm']:+.1f} dBm @ "
              f"{last['freq_hz']/1e6:.4f} MHz", file=sys.stderr)

    if last is None:
        print("no marker reading obtained", file=sys.stderr)
        return 1

    print(json.dumps(last, indent=2))
    return 0


def main(argv=None) -> int:
    args = build_parser().parse_args(argv)

    chain = None
    if args.chain:
        chain = resolve_chain(load_registry(), args.chain)
        print(f"chain '{chain['chain']}': {chain['total_loss_db']} dB "
              f"(ext_gain {chain['ext_gain']}) -- {chain['basis']}", file=sys.stderr)

    record = new_record(args.topology, chain)

    sess = _session_from_args(args)
    try:
        sess.open()
        sess.verify_identity(args.expect_firmware)
    except IdentityMismatch as exc:
        print(f"REFUSED: {exc}", file=sys.stderr)
        return 2
    except Exception as exc:
        print(f"could not open {args.port}: {exc}", file=sys.stderr)
        return 1

    try:
        rc = args.func(args, sess, record)
    finally:
        record["exchanges"] = sess.exchanges
        if args.log:
            write_log(record, args.log)
            print(f"log written: {args.log}", file=sys.stderr)
        sess.close()
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
