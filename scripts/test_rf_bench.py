#!/usr/bin/env python3
"""Tests for rf_bench.py (#974).

Runs with no bench and no instrument: a fake serial transport implements the
tinySA console's command/response shape, so the allowlist, the identity gate,
the chain resolver and the marker parser are all exercised on the host.

The allowlist tests matter most. They are written to fail loudly if the policy
is ever loosened by accident -- a destructive verb reaching the instrument
would wipe the level calibration that #966 established.
"""
import os
import sys
import time
import pathlib
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import rf_bench  # noqa: E402


# --------------------------------------------------------------------------
# Fake transport
# --------------------------------------------------------------------------

class FakeSerial:
    """Minimal stand-in for a pyserial port speaking the tinySA console.

    Replies are modelled on real captured output, including the trailing
    prompt and the echoed command line.
    """

    REPLIES = {
        "version": "tinySA_v1.4-221-g43dc76f\nBuild Time: Mar  3 2026 - 14:42:32",
        "deviceid": "deviceid 1",
        "ext_gain": "-39.5",
        "sweep": "909525000 911525000 290",
        "rbw": "112kHz",
        "calc": "MAXH",
        "marker 1 peak": "1 145 910528460 1.51e+01",
        "marker": "1 145 910531904 1.51e+01",
    }

    def __init__(self, replies=None):
        self.replies = dict(self.REPLIES)
        if replies:
            self.replies.update(replies)
        self.written: list[str] = []
        self._pending = b""
        self.dsrdtr = None
        self.rtscts = None
        self.dtr = None
        self.rts = None

    # pyserial-ish surface
    def write(self, data: bytes):
        line = data.decode().strip()
        self.written.append(line)
        body = self.replies.get(line)
        if body is None:
            body = self.replies.get(line.split()[0], "")
        self._pending = f"{line}\n{body}\nch> ".encode()
        return len(data)

    def flush(self):
        pass

    @property
    def in_waiting(self) -> int:
        return len(self._pending)

    def read(self, n=1):
        out, self._pending = self._pending[:n], self._pending[n:]
        return out

    def reset_input_buffer(self):
        pass

    def close(self):
        pass


class DribblingFakeSerial(FakeSerial):
    """A transport that delivers a reply in fragments, with gaps.

    Real serial I/O does this: `read()` returns whatever has arrived and an
    EMPTY bytes object when its timeout expires mid-reply. The plain FakeSerial
    hands over the whole reply at once and therefore cannot exercise the read
    loop's termination logic at all -- which is how a truncation bug survived
    24 passing tests.
    """

    def __init__(self, *a, gap_every: int = 3, **kw):
        super().__init__(*a, **kw)
        self.gap_every = gap_every
        self._reads = 0

    @property
    def in_waiting(self) -> int:
        """Report a STALL periodically, exactly as a real port does mid-reply.

        The reader now drains `in_waiting` rather than asking for a fixed block,
        so the fragmentation this class exists to exercise has to show up here:
        0 means "nothing has arrived yet", and the read loop must keep waiting
        rather than treating it as end-of-reply.
        """
        self._reads += 1
        if self.gap_every and self._reads % self.gap_every == 0:
            return 0
        return 1 if self._pending else 0

    def read(self, n=1):
        out, self._pending = self._pending[:n], self._pending[n:]
        return out


def make_session(**kw) -> rf_bench.TinySASession:
    sess = rf_bench.TinySASession("COM_FAKE", transport=FakeSerial(), **kw)
    return sess.open()


# --------------------------------------------------------------------------
# Allowlist policy
# --------------------------------------------------------------------------

class TestCommandPolicy(unittest.TestCase):

    def test_query_and_setup_allowed(self):
        for cmd in ("version", "deviceid", "marker 1 peak", "sweep 1 2 290",
                    "rbw 100", "calc maxh", "ext_gain -39.5", "saveconfig"):
            self.assertEqual(rf_bench.classify(cmd), "allowed", cmd)

    def test_never_commands_refused_even_with_destructive_flag(self):
        """Calibration must be unreachable at ANY flag -- #966 is a human act."""
        for cmd in ("correction 0", "caloutput 30", "selftest", "touchcal", "zero 1"):
            with self.assertRaises(rf_bench.CommandRefused, msg=cmd):
                rf_bench.check_command(cmd, allow_destructive=True)

    def test_guarded_refused_by_default(self):
        for cmd in ("clearconfig 1234", "reset", "load 0", "save 0"):
            with self.assertRaises(rf_bench.CommandRefused, msg=cmd):
                rf_bench.check_command(cmd, allow_destructive=False)

    def test_guarded_permitted_only_with_explicit_flag(self):
        self.assertEqual(
            rf_bench.check_command("clearconfig 1234", allow_destructive=True),
            "clearconfig")

    def test_unknown_command_denied_not_passed_through(self):
        """Deny by default: a future firmware's new verb must not slip past."""
        for cmd in ("obliterate", "frobnicate 7", "nuke --all"):
            self.assertEqual(rf_bench.classify(cmd), "unknown", cmd)
            with self.assertRaises(rf_bench.CommandRefused):
                rf_bench.check_command(cmd, allow_destructive=True)

    def test_empty_command_refused(self):
        with self.assertRaises(rf_bench.CommandRefused):
            rf_bench.check_command("   ")

    def test_session_refuses_and_sends_nothing(self):
        sess = make_session()
        with self.assertRaises(rf_bench.CommandRefused):
            sess.send("clearconfig 1234")
        self.assertNotIn("clearconfig 1234", sess._ser.written)


# --------------------------------------------------------------------------
# Identity gate
# --------------------------------------------------------------------------

class TestIdentity(unittest.TestCase):

    def test_matching_firmware_accepted(self):
        sess = make_session()
        banner = sess.verify_identity("tinySA_v1.4-221-g43dc76f")
        self.assertIn("tinySA_v1.4-221", banner)

    def test_wrong_instrument_refused(self):
        sess = rf_bench.TinySASession(
            "COM_FAKE",
            transport=FakeSerial({"version": "NanoVNA-H 1.2.40"})).open()
        with self.assertRaises(rf_bench.IdentityMismatch):
            sess.verify_identity("tinySA")

    def test_no_expectation_accepts_anything(self):
        sess = rf_bench.TinySASession(
            "COM_FAKE", transport=FakeSerial({"version": "something else"})).open()
        self.assertTrue(sess.verify_identity(None))


# --------------------------------------------------------------------------
# Marker parsing
# --------------------------------------------------------------------------

class TestMarker(unittest.TestCase):

    def test_parses_real_capture(self):
        got = rf_bench.parse_marker("1 145 910528460 1.51e+01")
        self.assertEqual(got["index"], 145)
        self.assertEqual(got["freq_hz"], 910528460)
        self.assertAlmostEqual(got["value_dbm"], 15.1, places=3)

    def test_negative_and_plain_decimal(self):
        self.assertAlmostEqual(
            rf_bench.parse_marker("1 3 869618000 -74.9")["value_dbm"], -74.9)

    def test_garbage_raises(self):
        with self.assertRaises(ValueError):
            rf_bench.parse_marker("no marker here")

    def test_peak_goes_through_session(self):
        sess = make_session()
        got = sess.peak()
        self.assertEqual(got["index"], 145)
        self.assertIn("marker 1 peak", sess._ser.written)


# --------------------------------------------------------------------------
# Chain resolution
# --------------------------------------------------------------------------

REGISTRY = {
    "rf_components": {
        "pad-40db": {"loss_db": 39.5, "uncertainty_db": 0.5},
        "cable-sma-mm": {"loss_db": 0},
        "pigtail-unmeasured": {"loss_db": None},
        "chains": {
            "declared": {
                "order": ["pad-40db", "cable-sma-mm"],
                "total_loss_db": 39.5,
                "uncertainty_db": 0.5,
                "ext_gain": -39.5,
                "instrument_port": "HIGH",
            },
            "summed": {"order": ["pad-40db", "cable-sma-mm"]},
            "has-unknown": {"order": ["pigtail-unmeasured", "pad-40db"]},
        },
    }
}


class TestChain(unittest.TestCase):

    def test_declared_total_wins_over_summing(self):
        got = rf_bench.resolve_chain(REGISTRY, "declared")
        self.assertEqual(got["total_loss_db"], 39.5)
        self.assertEqual(got["ext_gain"], -39.5)
        self.assertIn("assembly", got["basis"])

    def test_sums_components_when_no_total_declared(self):
        got = rf_bench.resolve_chain(REGISTRY, "summed")
        self.assertEqual(got["total_loss_db"], 39.5)
        self.assertEqual(got["ext_gain"], -39.5)

    def test_unmeasured_component_refuses_rather_than_assuming_zero(self):
        with self.assertRaises(ValueError) as ctx:
            rf_bench.resolve_chain(REGISTRY, "has-unknown")
        self.assertIn("pigtail-unmeasured", str(ctx.exception))

    def test_unknown_chain_name(self):
        with self.assertRaises(KeyError):
            rf_bench.resolve_chain(REGISTRY, "nope")


# --------------------------------------------------------------------------
# Log artifact
# --------------------------------------------------------------------------

class TestLog(unittest.TestCase):

    def test_record_carries_topology_and_chain(self):
        rec = rf_bench.new_record("radio -> pigtail -> pad -> tinySA", {"chain": "x"})
        self.assertEqual(rec["topology"], "radio -> pigtail -> pad -> tinySA")
        self.assertEqual(rec["chain"]["chain"], "x")
        self.assertIn("timestamp_utc", rec)

    def test_written_log_is_redacted(self):
        """A secret assembled outside the session must still not reach disk."""
        import json
        import tempfile
        rec = rf_bench.new_record("t", None)
        rec["exchanges"] = [{"verb": "get", "sent": "get wifi.pwd",
                             "reply": "  > hunter2supersecret"}]
        with tempfile.TemporaryDirectory() as td:
            path = rf_bench.write_log(rec, os.path.join(td, "log.json"))
            with open(path, encoding="utf-8") as fh:
                body = fh.read()
            json.loads(body)  # still valid JSON after redaction
            self.assertNotIn("hunter2supersecret", body)

    def test_a_secret_used_as_a_dict_key_is_redacted(self):
        """A map keyed by device text (reply -> count) must not carry that
        text to disk: redaction covers keys, not only values."""
        out = rf_bench._redact_deep({"bad_acks": {"  > hunter2supersecret": 3}})
        self.assertNotIn("hunter2supersecret", repr(out))
        self.assertEqual(list(out["bad_acks"].values()), [3])

    def test_ordinary_keys_survive_redaction(self):
        rec = {"median_dbm": 1.5, "tx": -9, "run": 2, "spread_db": 0.5,
               "radio_parsed": {"freq_mhz": 910.525, "sf": 7}}
        self.assertEqual(rf_bench._redact_deep(rec), rec)

    def test_secret_is_redacted_at_capture_not_just_on_write(self):
        """The record must never HOLD a secret, even before it is written.

        Redacting the serialized document does not work -- JSON quoting breaks
        the line-anchored patterns log_redact uses, so the value must be
        scrubbed as it comes off the wire.
        """
        sess = rf_bench.TinySASession(
            "COM_FAKE",
            transport=FakeSerial({"info": "  > hunter2supersecret"})).open()
        sess.send("info")
        self.assertNotIn("hunter2supersecret", sess.exchanges[0]["reply"])


# --------------------------------------------------------------------------
# Held connection
# --------------------------------------------------------------------------

class TestHeldConnection(unittest.TestCase):

    def test_many_commands_reuse_one_transport(self):
        """One held session -- NOT a port open per command.

        pio-flash send opens a port per invocation, and opening a port resets an
        ESP32. A sweep driven that way would be a dozen reboots.
        """
        sess = make_session()
        transport = sess._ser
        for _ in range(8):
            sess.send("marker 1 peak")
        self.assertIs(sess._ser, transport)
        self.assertEqual(len(sess.exchanges), 8)

    def test_auto_reset_lines_suppressed_before_open(self):
        sess = make_session()
        self.assertIs(sess._ser.dsrdtr, None)  # injected transport, not configured
        # The real path sets dsrdtr/rtscts False before open(); see open().

    def test_fragmented_reply_is_not_truncated(self):
        """A reply arriving in pieces, with pauses, must arrive whole.

        `serial.read()` returns b"" when its timeout expires mid-reply. Breaking
        out of the read loop on that is silent data corruption: the remainder
        stays in the OS buffer and is prepended to the NEXT command's reply,
        wrecking two measurements at once.

        Found by Gemini review of #974. This test fails against the pre-fix loop.
        """
        sess = rf_bench.TinySASession(
            "COM_FAKE", transport=DribblingFakeSerial()).open()
        reply = sess.send("version", read_time=5.0)
        self.assertIn("Build Time", reply)
        self.assertIn("tinySA_v1.4-221-g43dc76f", reply)

    def test_fragmented_marker_parses(self):
        """The peak read must survive fragmentation too -- it is the measurement."""
        sess = rf_bench.TinySASession(
            "COM_FAKE", transport=DribblingFakeSerial()).open()
        raw = sess.send("marker 1 peak", read_time=5.0)
        got = rf_bench.parse_marker(raw)
        self.assertEqual(got["freq_hz"], 910528460)
        self.assertAlmostEqual(got["value_dbm"], 15.1, places=3)

    def test_no_reply_content_left_behind_after_a_fragmented_read(self):
        """No unconsumed reply CONTENT may remain to contaminate the next command.

        Trailing whitespace is acceptable: the loop stops as soon as the prompt
        token is seen, which can leave the space after 'ch>' unread, and
        _drain() discards it before the next send. What must never remain is
        actual reply text -- that is what gets prepended to the next command's
        answer and corrupts two measurements at once.
        """
        transport = DribblingFakeSerial()
        sess = rf_bench.TinySASession("COM_FAKE", transport=transport).open()
        sess.send("version", read_time=5.0)
        self.assertEqual(
            transport._pending.strip(), b"",
            "unread reply content remains -- it will corrupt the next reply")

    def test_prompt_must_be_the_whole_final_line(self):
        """A data line ending in the prompt characters must not end the read.

        Gemini review of #974: matching a bare suffix would let a reply
        containing 'ch>' terminate the read early and truncate the real answer.
        """
        self.assertTrue(rf_bench._at_prompt(b"1 145 910528460 1.51e+01\nch> "))
        self.assertTrue(rf_bench._at_prompt(b"ch>"))
        # Suffix-only matches must NOT count as a prompt:
        self.assertFalse(rf_bench._at_prompt(b"state changed to ch>"))
        self.assertFalse(rf_bench._at_prompt(b"foo\nsomething ch>"))
        self.assertFalse(rf_bench._at_prompt(b"1 145 910528460 1.51e+01"))

    def test_reply_containing_prompt_chars_is_not_truncated(self):
        sess = rf_bench.TinySASession(
            "COM_FAKE",
            transport=FakeSerial({"info": "state changed to ch>\nreal answer 42"})
        ).open()
        reply = sess.send("info", read_time=3.0)
        self.assertIn("real answer 42", reply)

    def test_every_exchange_is_recorded(self):
        sess = make_session()
        sess.send("version")
        sess.send("rbw")
        self.assertEqual([e["verb"] for e in sess.exchanges], ["version", "rbw"])
        self.assertTrue(all("reply" in e for e in sess.exchanges))


if __name__ == "__main__":
    unittest.main(verbosity=2)


# --------------------------------------------------------------------------
# Instrument state enforcement + contamination rejection
#
# These cover the two failures that cost the most bench time:
#   * a sweep command silently ignored (instrument clamped to LOW range),
#     producing noise that looked exactly like a dead RF chain;
#   * another radio's traffic captured by a windowed MAX HOLD and attributed
#     to the board under test, which led to asking the operator to unplug
#     hardware rather than fixing the method.
# --------------------------------------------------------------------------

class TestInstrumentState(unittest.TestCase):

    def test_configure_raises_when_sweep_is_ignored(self):
        """A clamped instrument must REFUSE to measure, not return noise."""
        # Instrument reports 350 MHz zero-span no matter what we ask for.
        sess = rf_bench.TinySASession(
            "COM_FAKE",
            transport=FakeSerial({"sweep": "350000000 350000000 290"})).open()
        with self.assertRaises(rf_bench.InstrumentStateError) as ctx:
            sess.configure(909525000, 911525000, 290)
        self.assertIn("did not apply", str(ctx.exception))

    def test_configure_accepts_when_readback_matches(self):
        sess = rf_bench.TinySASession(
            "COM_FAKE",
            transport=FakeSerial({"sweep": "909525000 911525000 290"})).open()
        got = sess.configure(909525000, 911525000, 290)
        self.assertIn("909525000 911525000", got)

    def test_configure_always_resends_ext_gain(self):
        """ext_gain cannot be read back, so it must never be assumed carried."""
        sess = rf_bench.TinySASession(
            "COM_FAKE",
            transport=FakeSerial({"sweep": "909525000 911525000 290"})).open()
        sess.configure(909525000, 911525000, 290, ext_gain="-39.5")
        self.assertIn("ext_gain -39.5", sess._ser.written)


class TestGatedMeasure(unittest.TestCase):

    def _sess(self, readings):
        """A session whose successive peak() calls return `readings`."""
        sess = rf_bench.TinySASession("COM_FAKE", transport=FakeSerial()).open()
        seq = list(readings)
        sess.peak = lambda marker=1: {"marker": 1, "index": 145,
                                      "freq_hz": 910525000,
                                      "value_dbm": seq.pop(0)}
        return sess

    def test_median_rejects_a_minority_of_foreign_bursts(self):
        """Another radio landing in some cycles must NOT move the answer.

        This is the -16.80 failure: a windowed max captured a foreign signal
        and reported it as the board's output across every tx level.
        """
        # Ours is +13.1; a much stronger foreign burst lands in 3 of 12 cycles.
        readings = [13.1, 13.1, -16.8, 13.1, 13.1, -16.8,
                    13.1, 13.1, 13.1, -16.8, 13.1, 13.1]
        got = rf_bench.gated_measure(self._sess(readings), fire=lambda: None,
                                     cycles=12, settle=0)
        self.assertAlmostEqual(got["median_dbm"], 13.1, places=3)
        self.assertNotAlmostEqual(got["median_dbm"], -16.8, places=3)

    def test_max_would_have_been_wrong_where_median_is_right(self):
        """Demonstrates why max is not the figure of merit."""
        readings = [13.1] * 11 + [26.1]       # one stray high event
        got = rf_bench.gated_measure(self._sess(readings), fire=lambda: None,
                                     cycles=12, settle=0)
        self.assertAlmostEqual(got["median_dbm"], 13.1, places=3)
        self.assertAlmostEqual(got["max_dbm"], 26.1, places=3)   # max is fooled

    def test_cycles_at_ambient_floor_are_rejected_not_averaged(self):
        readings = [-46.8, 13.1, -46.8, 13.1, 13.1, 13.1]
        got = rf_bench.gated_measure(self._sess(readings), fire=lambda: None,
                                     cycles=6, settle=0, baseline_dbm=-46.8)
        self.assertEqual(got["n"], 4)
        self.assertEqual(len(got["rejected_at_or_below_baseline"]), 2)
        self.assertAlmostEqual(got["median_dbm"], 13.1, places=3)

    def test_no_signal_above_baseline_reports_honestly(self):
        """If nothing rose above ambient, say so -- do not invent a number."""
        got = rf_bench.gated_measure(self._sess([-46.8] * 6), fire=lambda: None,
                                     cycles=6, settle=0, baseline_dbm=-46.8)
        self.assertIsNone(got["median_dbm"])
        self.assertEqual(got["n"], 0)
        self.assertIn("ambient", got["note"])

    def test_contested_flag_set_when_cycles_disagree(self):
        readings = [13.1, 13.1, 22.0, 13.1, 19.0, 13.1]
        got = rf_bench.gated_measure(self._sess(readings), fire=lambda: None,
                                     cycles=6, settle=0)
        self.assertTrue(got["contested"])

    def test_each_cycle_rearms_the_hold(self):
        """Per-cycle clearing is what makes a reading attributable at all."""
        sess = self._sess([13.1] * 4)
        rf_bench.gated_measure(sess, fire=lambda: None, cycles=4, settle=0)
        self.assertEqual(sess._ser.written.count("calc maxh"), 4)

    def test_fire_is_called_once_per_cycle(self):
        calls = []
        rf_bench.gated_measure(self._sess([13.1] * 5),
                               fire=lambda: calls.append(1), cycles=5, settle=0)
        self.assertEqual(len(calls), 5)


class TestEveryFailureModeIsCounted(unittest.TestCase):
    """SAFELANE section 6: the silent tier does not exist.

    `stale`, `send_failed` and `rejected` were counted and reported. Two
    failure modes were not: a peak that would not parse (the sample vanished
    on a bare `continue`, so `n` shrank for a reason recorded nowhere) and a
    failed baseline read (which sets base=None and thereby DISABLES stale
    detection for the level, without saying so).
    """

    SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                       "rf_bench.py")
    SWEEP = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                         "rf_sweep.py")

    def read(self, p) -> str:
        with open(p, encoding="utf-8") as fh:
            return fh.read()

    def test_peak_parse_failures_are_counted(self):
        src = self.read(self.SRC)
        self.assertIn("peak_failed += 1", src,
                      "an unparseable peak must be counted, not dropped")

    def test_baseline_failures_are_counted(self):
        src = self.read(self.SRC)
        self.assertIn("base_failed += 1", src)

    def test_both_counters_reach_the_caller(self):
        src = self.read(self.SRC)
        for k in ('"peak_failed"', '"base_failed"',
                  '"peak_errors"', '"base_errors"'):
            self.assertIn(k, src, f"{k} must be returned to the caller")

    def test_the_runner_prints_them(self):
        """A JSONL record is not enough -- the operator watches a console."""
        sweep = self.read(self.SWEEP)
        self.assertIn("UNREADABLE peak", sweep)
        self.assertIn("baseline read(s) FAILED", sweep)

    def test_no_bare_continue_left_on_a_peak_failure(self):
        """The shape that hid it: `except ValueError:` followed immediately by
        `continue`, at ANY indent, with nothing recorded in between.

        Written indentation-agnostically because the first version of this test
        only matched a 12-space indent and missed the instance in
        passive_baseline at a different depth. It found one and let one through.
        """
        import re
        src = self.read(self.SRC)
        bare = re.findall(r"except ValueError[^:]*:\s*\n\s*continue\b", src)
        self.assertEqual(bare, [],
                         "a peak failure must be counted before continuing")

    def test_a_failed_baseline_voids_the_cycle(self):
        """Counting it was not enough (Gemini review 2026-09-04).

        With base=None the stale check `abs(v - base) < 0.01` is SKIPPED, so a
        held trace from the previous cycle gets appended to `vals` as a real
        measurement. The failed baseline does not merely reduce visibility --
        it disables the guard against wrong numbers, so the cycle must not
        contribute a value at all.
        """
        src = self.read(self.SRC)
        self.assertIn("base_ok = False", src)
        self.assertIn("if not base_ok:", src)

    def test_passive_baseline_distinguishes_quiet_from_unknown(self):
        """It returned quiet=None both when the bench was quiet-unknown and
        when every read failed. Those are not the same and a caller cannot
        tell them apart without read_failed."""
        src = self.read(self.SRC)
        self.assertIn('"read_failed"', src)
        self.assertIn("read_failed += 1", src)


class TestPassiveBaseline(unittest.TestCase):

    def test_busy_bench_is_reported_not_assumed_quiet(self):
        sess = rf_bench.TinySASession("COM_FAKE", transport=FakeSerial()).open()
        seq = [-46.8, -43.8, -46.8]
        sess.peak = lambda marker=1: {"marker": 1, "index": 140,
                                      "freq_hz": 910493858,
                                      "value_dbm": seq.pop(0)}
        got = sess.passive_baseline(seconds=0.03, samples=3)
        self.assertAlmostEqual(got["max_dbm"], -43.8, places=3)
        self.assertFalse(got["quiet"])

    def test_quiet_bench_reports_quiet(self):
        sess = rf_bench.TinySASession("COM_FAKE", transport=FakeSerial()).open()
        seq = [-68.8, -70.1, -69.4]
        sess.peak = lambda marker=1: {"marker": 1, "index": 3,
                                      "freq_hz": 909600000,
                                      "value_dbm": seq.pop(0)}
        got = sess.passive_baseline(seconds=0.03, samples=3)
        self.assertTrue(got["quiet"])


class TestHelpAllowed(unittest.TestCase):
    """`help` is read-only and is how the command surface gets established.

    It was refused by the allowlist while investigating the instrument's
    amplitude resolution. Read-only introspection belongs in ALLOW_QUERY --
    but ONLY that: this must not become a hole through which anything else
    passes.
    """

    def test_help_is_allowed(self):
        self.assertEqual(rf_bench.classify("help"), "allowed")
        self.assertEqual(rf_bench.check_command("help"), "help")

    def test_help_did_not_widen_the_allowlist(self):
        """Adding help must not have loosened anything else."""
        for cmd in ("correction 0", "caloutput 30", "selftest", "touchcal", "zero 1"):
            with self.assertRaises(rf_bench.CommandRefused, msg=cmd):
                rf_bench.check_command(cmd, allow_destructive=True)
        for cmd in ("clearconfig 1234", "reset"):
            with self.assertRaises(rf_bench.CommandRefused, msg=cmd):
                rf_bench.check_command(cmd, allow_destructive=False)
        for cmd in ("helpme", "help_destroy", "obliterate"):
            self.assertEqual(rf_bench.classify(cmd), "unknown", cmd)


class TestReadReturnsPromptly(unittest.TestCase):
    """The reply loop must not wait for bytes that already arrived.

    `read(n)` returns when n bytes are read OR the port timeout expires. Asking
    for a fixed 512-byte block therefore blocked for the FULL port timeout on
    every command, because a tinySA reply is a few dozen bytes and never 512.
    The prompt check then matched and broke the loop -- a second too late.

    At ~8 instrument commands per gated cycle and 11 cycles per level that was
    ~88 s of dead wait per level. A 32-level, 2-run board sweep measured 143 s
    per level, of which only 48 s was real settle. Across a nine-board fleet
    re-measure it was most of a working day spent waiting on nothing.
    """

    def test_send_returns_without_burning_the_read_window(self):
        sess = make_session()
        started = time.time()
        reply = sess.send("version", read_time=5.0)
        elapsed = time.time() - started
        self.assertIn("tinySA", reply)
        self.assertLess(
            elapsed, 0.5,
            f"send() took {elapsed:.2f}s for a reply that was already waiting; "
            "the read window is being burned instead of draining in_waiting",
        )

    def test_still_waits_out_a_stalling_transport(self):
        """Promptness must not become truncation: a stalled reply still waits."""
        sess = rf_bench.TinySASession(
            "COM_FAKE", transport=DribblingFakeSerial(gap_every=2)).open()
        reply = sess.send("version", read_time=5.0)
        self.assertIn("tinySA", reply)

    def test_no_fixed_block_read(self):
        """Guard the mechanism itself, not just the timing."""
        src = pathlib.Path(rf_bench.__file__).read_text(encoding="utf-8")
        self.assertNotIn(
            "self._ser.read(512)", src,
            "fixed-size block read reintroduced -- it blocks for the whole port "
            "timeout on every short reply",
        )
        self.assertIn("self._ser.in_waiting", src)
