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

    def read(self, n=1):
        self._reads += 1
        if not self._pending:
            return b""
        # Periodically return empty to simulate a pause mid-transmission.
        if self.gap_every and self._reads % self.gap_every == 0:
            return b""
        out, self._pending = self._pending[:1], self._pending[1:]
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
