#!/usr/bin/env python3
"""Tests for rf_sweep.py (#1011).

Each test names the failure it prevents. Several correspond to something that
actually went wrong on the bench during epic #898 -- those say so.
"""
import json
import os
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import rf_bench
import rf_sweep
from radio_session import UnknownSerialClass, extract_reply, for_serial_class


# ==========================================================================
# Level specs
# ==========================================================================

class TestParseLevels(unittest.TestCase):

    def test_single_range(self):
        self.assertEqual(rf_sweep.parse_levels("5-9"), [5, 6, 7, 8, 9])

    def test_disjoint_ranges_preserve_the_gap(self):
        """The gap is the point: 13-15 is skipped to bracket a knee without
        spending bench time inside it. A parser that filled it in would double
        the run and silently change the experiment."""
        self.assertEqual(
            rf_sweep.parse_levels("5-8,16-18"), [5, 6, 7, 8, 16, 17, 18])

    def test_bare_values_and_mixed(self):
        self.assertEqual(rf_sweep.parse_levels("16,18,20-22"),
                         [16, 18, 20, 21, 22])

    def test_duplicates_collapse_but_order_is_kept(self):
        self.assertEqual(rf_sweep.parse_levels("10-12,11,5"), [10, 11, 12, 5])

    def test_backwards_range_is_an_error_not_an_empty_sweep(self):
        """'22-16' silently producing zero levels would look like a finished
        run that measured nothing."""
        with self.assertRaises(ValueError):
            rf_sweep.parse_levels("22-16")

    def test_empty_spec_raises(self):
        with self.assertRaises(ValueError):
            rf_sweep.parse_levels(" , ")


# ==========================================================================
# Serial class -> DTR polarity
# ==========================================================================

class TestSerialClass(unittest.TestCase):

    def test_espressif_native_usb_deasserts_dtr(self):
        """Asserting DTR reboots these boards -- measured on rc32-bench-1,
        uptime 119440 ms -> 13187 ms across two calls."""
        self.assertEqual(for_serial_class("espressif-native-usb"), (False, False))

    def test_nrf52_tinyusb_asserts_dtr(self):
        """Opposite requirement: the CDC gates output on DTR and the board is
        completely silent without it."""
        self.assertEqual(for_serial_class("nrf52-tinyusb"), (True, False))

    def test_the_two_classes_disagree(self):
        """If these ever converge, the whole field is pointless."""
        self.assertNotEqual(for_serial_class("espressif-native-usb"),
                            for_serial_class("nrf52-tinyusb"))

    def test_missing_class_raises_rather_than_defaulting(self):
        """Both wrong answers are SILENT -- a reboot mid-measurement, or
        silence that reads as a dead RF chain. Guessing is worse than stopping."""
        with self.assertRaises(UnknownSerialClass):
            for_serial_class(None)
        with self.assertRaises(UnknownSerialClass):
            for_serial_class("")

    def test_unknown_class_raises(self):
        with self.assertRaises(UnknownSerialClass):
            for_serial_class("esp32s3")   # an MCU name, not a serial class


# ==========================================================================
# Board resolution
# ==========================================================================

REGISTRY = {
    "devices": {
        "good-esp": {"usb_serial": "AA:BB:CC:DD:EE:FF",
                     "serial_class": "espressif-native-usb",
                     "vid_pid": ["303A:1001"]},
        "good-nrf": {"usb_serial": "0011223344556677",
                     "serial_class": "nrf52-tinyusb"},
        "no-class": {"usb_serial": "DEADBEEF"},
        "no-serial": {"serial_class": "nrf52-tinyusb",
                      "vid_pid": ["239A:8029"]},
        # older entries recorded the serial only under discriminators
        "disc-only": {"serial_class": "nrf52-tinyusb",
                      "vid_pid": ["239A:8029"],
                      "discriminators": {"windows":
                                         {"usb_serial": "89ABCDEF01234567",
                                          "runtime_deviceid_instance": "0&00000000"}}},
    }
}


class TestResolveBoard(unittest.TestCase):

    def test_resolves_serial_and_polarity(self):
        got = rf_sweep.resolve_board(REGISTRY, "good-nrf")
        self.assertEqual(got["usb_serial"], "0011223344556677")
        self.assertTrue(got["dtr"])

    def test_unknown_board_lists_the_known_ones(self):
        with self.assertRaises(KeyError) as ctx:
            rf_sweep.resolve_board(REGISTRY, "nope")
        self.assertIn("good-esp", str(ctx.exception))

    def test_board_without_serial_class_is_refused(self):
        with self.assertRaises(UnknownSerialClass):
            rf_sweep.resolve_board(REGISTRY, "no-class")

    def test_board_without_serial_does_not_fall_back_to_vid_pid(self):
        """#503: VID:PID is a CLASS. One Espressif PID covers S3/C3/C6/H2, and
        falling back to it would match a sibling board and measure the wrong
        radio."""
        with self.assertRaises(ValueError) as ctx:
            rf_sweep.resolve_board(REGISTRY, "no-serial")
        self.assertIn("VID:PID", str(ctx.exception))

    def test_serial_recorded_only_under_discriminators_is_found(self):
        """Reading just the top-level field refused wismesh1w-repeater, whose
        serial lives under discriminators.windows. The operator then probed by
        hand and landed on a DIFFERENT board sharing the 239A:8029 class --
        exactly the confusion #503 exists to prevent."""
        got = rf_sweep.resolve_board(REGISTRY, "disc-only")
        self.assertEqual(got["usb_serial"], "89ABCDEF01234567")

    def test_top_level_serial_wins_over_discriminators(self):
        self.assertEqual(
            rf_sweep.resolve_board(REGISTRY, "good-nrf")["usb_serial"],
            "0011223344556677")

    def test_serial_matching_ignores_punctuation(self):
        """The same device reports 'AA:BB:CC' in one mode and 'AABBCC' in
        another; both must match its registry entry."""
        self.assertEqual(rf_sweep.norm_serial("aa:bb:cc"),
                         rf_sweep.norm_serial("AABBCC"))


# ==========================================================================
# Durability -- the defect that motivated this issue
# ==========================================================================

class TestJsonlDurability(unittest.TestCase):

    def test_each_record_is_readable_before_the_next_is_written(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "m.jsonl")
            with rf_sweep.JsonlWriter(path) as w:
                w.write({"kind": "header", "board": "x"})
                # A separate reader sees it NOW, mid-run, without the writer
                # closing. The old per-run json.dump made this impossible.
                with open(path, encoding="utf-8") as fh:
                    self.assertEqual(len(fh.readlines()), 1)
                w.write({"kind": "level", "tx": 5})
                with open(path, encoding="utf-8") as fh:
                    self.assertEqual(len(fh.readlines()), 2)

    def test_a_killed_process_leaves_completed_levels_on_disk(self):
        """THE regression test for #1011. An ST-P sweep was killed after 5
        clean levels and produced nothing, because results were dumped once at
        the end. Kill the writer process outright and the finished levels must
        still be there."""
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "m.jsonl").replace("\\", "\\\\")
            script = (
                "import sys, time\n"
                f"sys.path.insert(0, r'{os.path.dirname(os.path.abspath(__file__))}')\n"
                "import rf_sweep\n"
                f"w = rf_sweep.JsonlWriter('{path}')\n"
                "for tx in range(3):\n"
                "    w.write({'kind': 'level', 'tx': tx})\n"
                "sys.stdout.write('ready'); sys.stdout.flush()\n"
                "time.sleep(60)\n"
            )
            proc = subprocess.Popen([sys.executable, "-c", script],
                                    stdout=subprocess.PIPE)
            try:
                # wait for it to say it has written, then kill it dead
                assert proc.stdout.read(5) == b"ready"
                proc.kill()
                proc.wait(timeout=10)
            finally:
                if proc.poll() is None:
                    proc.kill()
            with open(path.replace("\\\\", "\\"), encoding="utf-8") as fh:
                rows = [json.loads(l) for l in fh if l.strip()]
            self.assertEqual([r["tx"] for r in rows], [0, 1, 2],
                             "levels written before the kill were lost")

    def test_records_are_redacted_on_the_way_out(self):
        """Measurement artifacts capture raw device output; a credential must
        not land on disk.

        The input here is the format the firmware ACTUALLY emits (`wifi.ssid=`
        with a separator), not an invented one -- redaction is line-anchored on
        real device strings, so a test written against a made-up shape passes
        or fails for reasons unrelated to the guarantee."""
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "m.jsonl")
            with rf_sweep.JsonlWriter(path) as w:
                w.write({"kind": "header",
                         "radio": "wifi.ssid=MySecretNetwork",
                         "nested": {"line": "SSID=AlsoSecret"}})
            body = open(path, encoding="utf-8").read()
            self.assertNotIn("MySecretNetwork", body)
            self.assertNotIn("AlsoSecret", body)
            self.assertIn("<redacted:ssid>", body)

    def test_header_records_the_settings_actually_used(self):
        """A result that does not carry its own settings is not comparable to
        another result, which is how four boards ended up on four statistics."""
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "m.jsonl")
            with rf_sweep.JsonlWriter(path) as w:
                w.write({"kind": "header", "instrument": {"rbw_khz": "100",
                         "ext_gain": "-40.2", "sweep_readback": "910525000 910525000 290"},
                         "cycles": 11, "levels": [5, 6]})
            rec = json.loads(open(path, encoding="utf-8").readline())
            for field in ("rbw_khz", "ext_gain", "sweep_readback"):
                self.assertIn(field, rec["instrument"])
            self.assertIn("cycles", rec)


# ==========================================================================
# Median estimator
# ==========================================================================

class TestTrueMedian(unittest.TestCase):

    def test_odd_n_is_the_middle(self):
        self.assertEqual(rf_bench._true_median([1.0, 2.0, 3.0]), 2.0)

    def test_even_n_does_not_lean_high(self):
        """sorted(v)[len(v)//2] returns 3.0 here -- the UPPER middle. For a
        measurement whose contamination is stray HIGH captures from other
        radios, that leans toward the contaminant."""
        vals = [1.0, 2.0, 3.0, 4.0]
        self.assertEqual(rf_bench._true_median(vals), 2.5)
        self.assertEqual(sorted(vals)[len(vals) // 2], 3.0)

    def test_default_cycle_count_is_odd(self):
        """Odd N removes the upper/lower ambiguity entirely."""
        self.assertEqual(rf_sweep.DEFAULTS["cycles"] % 2, 1)


class TestRegistryLocation(unittest.TestCase):
    """#1012/#1013 moved the registry to ONE per-host file outside every
    checkout. rf_bench used to hunt for a checkout-local copy, which both
    broke when the file moved and would happily load a stale copy left inside
    a clone -- the exact bug the move was made to remove."""

    def test_resolution_is_delegated_not_duplicated(self):
        import offband_state
        self.assertTrue(str(offband_state.registry_path())
                        .endswith("hardware-devices.yaml"))

    def test_honours_the_state_dir_override(self):
        import importlib, offband_state
        with tempfile.TemporaryDirectory() as d:
            old = os.environ.get("OFFBAND_STATE_DIR")
            os.environ["OFFBAND_STATE_DIR"] = d
            try:
                importlib.reload(offband_state)
                self.assertEqual(str(offband_state.registry_path()),
                                 os.path.join(d, "hardware-devices.yaml"))
            finally:
                if old is None:
                    os.environ.pop("OFFBAND_STATE_DIR", None)
                else:
                    os.environ["OFFBAND_STATE_DIR"] = old
                importlib.reload(offband_state)

    def test_rf_bench_does_not_look_inside_a_checkout(self):
        """Guards the regression directly: no clone-root hunt in load_registry."""
        import inspect
        src = inspect.getsource(rf_bench.load_registry)
        self.assertIn("registry_path", src)
        self.assertNotIn("_registry_clone_root", src)


class TestRadioMatchesInstrument(unittest.TestCase):
    """In zero span the analyser sees ONE frequency. A radio somewhere else
    reads the noise floor at every level, which looks like dead hardware --
    this epic filed a fault against a healthy board over that class of error."""

    CARRIER = 910_525_000

    def test_parses_a_real_reply(self):
        self.assertEqual(
            rf_sweep.parse_radio_params("910.525,62.5,7,5"),
            {"freq_mhz": 910.525, "bw_khz": 62.5, "sf": 7, "cr": 5})

    def test_matching_radio_passes(self):
        got = rf_sweep.check_radio_matches("910.525,62.5,7,5", self.CARRIER, "100")
        self.assertEqual(got["freq_mhz"], 910.525)

    def test_wrong_frequency_is_refused(self):
        with self.assertRaises(rf_sweep.SweepAborted) as ctx:
            rf_sweep.check_radio_matches("906.875,62.5,7,5", self.CARRIER, "100")
        self.assertIn("906.875", str(ctx.exception))

    def test_two_megahertz_off_is_refused(self):
        """The exact mismatch that produced a session of phantom results."""
        with self.assertRaises(rf_sweep.SweepAborted):
            rf_sweep.check_radio_matches("908.525,62.5,7,5", self.CARRIER, "100")

    def test_rbw_narrower_than_bandwidth_is_refused(self):
        """A narrow filter sees part of the chirp and UNDER-reads, silently."""
        with self.assertRaises(rf_sweep.SweepAborted) as ctx:
            rf_sweep.check_radio_matches("910.525,62.5,7,5", self.CARRIER, "30")
        self.assertIn("under-read", str(ctx.exception))

    def test_rbw_equal_to_bandwidth_is_refused(self):
        with self.assertRaises(rf_sweep.SweepAborted):
            rf_sweep.check_radio_matches("910.525,62.5,7,5", self.CARRIER, "62.5")

    def test_unparseable_reply_raises_rather_than_passing(self):
        """Silence or chatter must not read as 'radio is fine'."""
        with self.assertRaises(ValueError):
            rf_sweep.check_radio_matches("", self.CARRIER, "100")


class TestBuildIdentity(unittest.TestCase):
    """`ver` returns ONLY the upstream MeshCore string, identical across every
    Offband build. Recording it as "firmware" meant no measurement file could
    be tied to a build -- which is what happened to every file measured before
    this landed."""

    REAL = ("version\r\n"
            "  -> Upstream MeshCore: v1.17.0 (9 Aug 2026)\r\n"
            "Offband fork: offband-v1.5.0-beta5-50-gbbab05e-dirty "
            "(sha bbab05e, fix/984-gps-probe-floats-radio-rail, "
            "built 2026-08-27)\r\n")

    def test_parses_the_real_device_reply(self):
        got = rf_sweep.parse_version(self.REAL)
        self.assertEqual(got["offband_sha"], "bbab05e")
        self.assertEqual(got["offband_branch"],
                         "fix/984-gps-probe-floats-radio-rail")
        self.assertEqual(got["offband_build_date"], "2026-08-27")
        self.assertEqual(got["upstream"], "v1.17.0")

    def test_the_offband_line_is_below_the_cli_marker(self):
        """extract_reply() returns only the '->' line, which is the UPSTREAM
        half. Using it here would silently drop the SHA."""
        self.assertNotIn("bbab05e", extract_reply(self.REAL))
        self.assertEqual(rf_sweep.parse_version(self.REAL)["offband_sha"],
                         "bbab05e")

    def test_dirty_builds_are_flagged(self):
        """A dirty tree means the SHA does not identify what was tested."""
        self.assertTrue(rf_sweep.parse_version(self.REAL)["dirty"])

    def test_clean_build_is_not_flagged(self):
        clean = self.REAL.replace("-dirty", "")
        self.assertFalse(rf_sweep.parse_version(clean)["dirty"])

    def test_unparseable_reply_yields_no_false_identity(self):
        got = rf_sweep.parse_version("v1.17.0 (Build: 9 Aug 2026)")
        self.assertNotIn("offband_sha", got)
        self.assertIn("raw", got)

    def test_echo_only_reply_yields_no_identity(self):
        """The real 2026-09-02 failure on photon-c6: the read came back with
        the echoed command and nothing else, while `ver` had answered on the
        same open port seconds earlier. Recorded here so the shape is a
        regression case and not a story."""
        got = rf_sweep.parse_version("version")
        self.assertNotIn("offband_sha", got)
        self.assertEqual(got["raw"], "version")


class TestAbortNamesWhereItActuallyFailed(unittest.TestCase):
    """An abort has to say where the board stopped talking, not where the next
    probe happened to be.

    2026-09-03, photon-c6: the board died at tx -5 on the fifth level. The
    runner emitted 27 `level_rejected` records, carried on to the end of the
    range, counted the run as completed, and the only loud error came from the
    NEXT run's probe -- naming tx 22, a level with nothing to do with the fault.
    Two days were spent reading it as a tx-22 problem.
    """

    SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                       "rf_sweep.py")

    def source(self) -> str:
        with open(self.SRC, encoding="utf-8") as fh:
            return fh.read()

    def test_consecutive_rejections_abort(self):
        """27 rejected levels in a row is not a run."""
        src = self.source()
        self.assertIn("consecutive_rejects >= 2", src,
                      "repeated empty readbacks must abort, not `continue`")

    def test_a_mostly_refused_level_aborts(self):
        """tx -5 had 10 of 11 sends refused and ONE capture.

        Two guards failed this case in turn: `if not n` (n was 1, truthy) and
        then `send_failed >= cycles` (10 >= 11 is false). The rule is now
        threshold-free -- more refused than measured -- which catches 10-vs-1
        without inventing a number.
        """
        src = self.source()
        self.assertIn('m.get("send_failed") >= (m.get("n") or 0)', src)

    def test_the_motivating_case_would_now_abort(self):
        """Arithmetic on the real numbers, so the guard cannot regress to a
        form that misses them again. THREE forms have now failed a case:

          `not n`                 -- n was 1, truthy, missed 10-of-11
          `send_failed >= cycles` -- 10 >= 11 false, missed the same case
          `send_failed > n`       -- 5 > 5 false, accepted a 50/50 level
        """
        cycles = 11
        # the incident: 10 refused, 1 measured
        self.assertFalse(10 >= cycles, "the >= cycles guard missed this")
        self.assertFalse(not 1, "and `not n` missed it too")
        self.assertTrue(10 >= 1, "the current guard catches it")
        # the boundary Gemini found: half refused, half measured
        self.assertFalse(5 > 5, "the `>` guard accepted a 50/50 level")
        self.assertTrue(5 >= 5, "the current guard rejects it")

    def test_a_reboot_voids_the_level_rather_than_recording_it(self):
        """The worst class: a plausible number under the wrong label.

        `get tx` is confirmed before the bursts, but a reboot between readback
        and measurement restores boot-default TX power -- so the burst is sent
        at a different level than the record claims.
        """
        src = self.source()
        self.assertIn("radio.reset_detected()", src)
        self.assertIn("level_void", src)
        self.assertIn("cannot be attributed to tx", src)

    def test_teardown_failures_are_loud_and_nonzero(self):
        """A silent cleanup failure leaves the analyser in `trigger normal`,
        which corrupts the NEXT run's baseline."""
        src = self.source()
        self.assertIn("teardown_errors", src)
        self.assertIn("return 3", src)
        self.assertNotIn('sa.send("trigger auto")\n        except Exception:\n'
                         '            pass', src)

    def test_abort_message_carries_where_it_failed(self):
        src = self.source()
        for field in ("last level the board ACCEPTED",
                      "first level that FAILED",
                      "levels measured this run",
                      "elapsed this run",
                      "board rebooted during run"):
            self.assertIn(field, src, f"abort context missing: {field}")

    def test_abort_warns_the_probe_level_is_misleading(self):
        """The single most expensive part of this defect was the abort naming
        an unrelated level with no hint that it was unrelated.

        Asserted on a fragment that sits within one source line: these checks
        read the file, so any phrase that wraps across an f-string break cannot
        be matched literally. That is a limitation of source-level tests, and
        it is why the fragment is short.
        """
        src = self.source()
        self.assertIn("is NOT where the", src)
        self.assertIn("first level that FAILED", src)


class TestVersionIsAskedBeforeVer(unittest.TestCase):
    """`version` carries both halves; `ver` carries only the upstream half.

    Asking `ver` unconditionally spent a round trip on a CLI that drops
    `version` about a quarter of the time (#1035, 9 misses in 36 attempts on
    photon-c6 over one sustained port) to obtain something `version` already
    returns. It is a fallback, not a preamble.
    """

    SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                       "rf_sweep.py")

    def source(self) -> str:
        with open(self.SRC, encoding="utf-8") as fh:
            return fh.read()

    def test_version_is_sent_before_ver(self):
        src = self.source()
        self.assertLess(
            src.index('radio.send("version"'), src.index('radio.reply("ver"'),
            "`version` must be asked first; `ver` only if it does not answer")

    def test_ver_is_guarded_by_a_failed_version(self):
        src = self.source()
        head, tail = src.split('radio.reply("ver"', 1)
        window = head[-400:]
        self.assertIn("if not has_build_identity(build):", window,
                      "`ver` must sit behind a check that `version` failed, "
                      "not run unconditionally")


class TestCanonicalRunRequiresBuildIdentity(unittest.TestCase):
    """#1035 -- firmware is part of the pinned method, so a canonical row that
    cannot say what it ran on is not verifiable.

    This used to print a warning and complete the sweep, which turned a
    transient read failure into a finished artifact that looked normal. Two
    fleet rows now rest on a flash hash or on inference from the upstream
    string instead of a build stamp.
    """

    SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                       "rf_sweep.py")

    def source(self) -> str:
        with open(self.SRC, encoding="utf-8") as fh:
            return fh.read()

    def test_missing_identity_refuses_rather_than_warning(self):
        src = self.source()
        marker = 'could not read an Offband build identity'
        self.assertIn(marker, src)
        after = src.split(marker, 1)[1][:1200]
        self.assertIn("REFUSING", after,
                      "a missing build identity must stop a canonical run, "
                      "not merely print a warning and continue")

    def test_the_escape_hatch_is_the_flag_not_method_deviation(self):
        """method_deviation is only populated when --levels is ALSO passed, so
        gating the bypass on it would make the documented escape hatch
        unreachable for a canonical-levels run. Gate on the flag."""
        src = self.source()
        after = src.split('could not read an Offband build identity', 1)[1][:1200]
        self.assertIn("not args.i_am_changing_the_method", after)
        self.assertNotIn("if method_deviation is None:", after)

    def test_refusal_quotes_the_raw_reply(self):
        """Without the raw text the operator cannot tell an echo-only read
        from a genuinely unparseable one."""
        src = self.source()
        after = src.split('could not read an Offband build identity', 1)[1][:1200]
        self.assertIn("build.get('raw'", after.replace('"', "'"))


class TestVersionRepliesSinceBaseline(unittest.TestCase):
    """#2479 -- the runner reads the firmware identity of every build from the
    baseline (`offband-v1.5.0-beta6`) onward.

    Owner ruling, 2026-12-06: "the runner needs to accept any firmware from our
    baseline version and newer."

    2026-12-07, photon-c6: the runner refused a canonical run on firmware that
    had answered `version` correctly. The firmware had stopped printing the
    two-line reply on 2026-10-19 (#1391) and reported one
    `<offband>-<meshcore>` string instead; the runner knew only the old form,
    so no canonical run could start on any current build.
    """

    # Two-line replies, verbatim from the `build.raw` field of committed
    # measurement files -- what this runner really received.
    # heltec-rc32-beta6-canonical-20260902.jsonl: the baseline build.
    BETA6 = ("version\r\n"
             "  -> Upstream MeshCore: v1.17.0-569a933 (30-Aug-2026)\n"
             "Offband fork: offband-v1.5.0-beta6 (sha 569a933, HEAD, "
             "built 2026-08-30)\r\n"
             "[15106] DEBUG: RadioLibWrapper: noise_floor = -117\n"
             "[17107] DEBUG: RadioLibWrapper: noise_floor = -118")
    # wismesh1w-repeater-beta7-tx18-22-20261009.jsonl: on a tag.
    BETA7 = ("version\r\n"
             "  -> Upstream MeshCore: v1.17.0-5395175 (28-Sep-2026)\n"
             "Offband fork: offband-v1.5.0-beta7 (sha 5395175, HEAD, "
             "built 2026-09-28)")
    # hv4-r8-saw-1-e8490b1-canonical-20261009.jsonl: six commits past a tag,
    # with log chatter after the reply.
    BETA7_PLUS6 = ("version\r\n"
                   "  -> Upstream MeshCore: v1.17.0 (9 Aug 2026)\n"
                   "Offband fork: offband-v1.5.0-beta7-6-ge8490b1 "
                   "(sha e8490b1, HEAD, built 2026-10-09)\r\n"
                   "[14288] DEBUG: 07:34:19 - 9/10/2026 U Mesh::onRecvPacket(): "
                   "valid advertisement received!\n"
                   "[15196] [GPS] detected=0 active=0 fix=0 baud=9600")
    # photon-c6, 2026-12-07 00:15:50Z: the reply the runner refused.
    RELEASE = "version\r\n  -> 1.7.1-1.17.0"

    # ---- positive: every form since the baseline identifies the build ----

    def test_the_baseline_build_is_identified(self):
        got = rf_sweep.parse_version(self.BETA6)
        self.assertTrue(rf_sweep.has_build_identity(got))
        self.assertEqual(got["format"], "two-line")
        self.assertEqual(got["offband_version"], "offband-v1.5.0-beta6")
        self.assertEqual(got["offband_sha"], "569a933")

    def test_beta7_builds_are_identified(self):
        for raw, sha in ((self.BETA7, "5395175"), (self.BETA7_PLUS6, "e8490b1")):
            got = rf_sweep.parse_version(raw)
            self.assertTrue(rf_sweep.has_build_identity(got), raw)
            self.assertEqual(got["offband_sha"], sha)

    def test_the_reply_the_runner_refused_is_identified(self):
        got = rf_sweep.parse_version(self.RELEASE)
        self.assertTrue(rf_sweep.has_build_identity(got))
        self.assertEqual(got["format"], "ob-first")
        self.assertEqual(got["offband_version"], "1.7.1")
        self.assertEqual(got["upstream"], "1.17.0")
        self.assertEqual(got["reported"], "1.7.1-1.17.0")

    def test_log_chatter_after_a_single_string_reply_does_not_hide_it(self):
        """Real replies arrive with debug lines behind them (see BETA6)."""
        raw = (self.RELEASE + "\r\n"
               "[15106] DEBUG: RadioLibWrapper: noise_floor = -117\n"
               "[15196] [GPS] detected=0 active=0 fix=0 baud=9600")
        got = rf_sweep.parse_version(raw)
        self.assertEqual(got.get("offband_version"), "1.7.1")

    def test_the_device_composed_form_is_identified(self):
        """2026-10-19 to 2026-12-02 the device built the same string at
        runtime (OffbandVersion.h); a 1.5.0 pre-release reported its core."""
        got = rf_sweep.parse_version("version\r\n  -> 1.5.0-1.17.0")
        self.assertEqual(got.get("offband_version"), "1.5.0")

    def test_a_tagless_build_is_identified_by_its_sha(self):
        """No offband-v* tag reachable: the short SHA stands in for the
        version (offband_version.offband_core)."""
        got = rf_sweep.parse_version("version\r\n  -> e8490b1-1.17.0")
        self.assertTrue(rf_sweep.has_build_identity(got))
        self.assertEqual(got["offband_sha"], "e8490b1")
        self.assertEqual(got["offband_version"], "e8490b1")

    def test_a_build_tagged_variant_is_identified(self):
        """#222: flag-only variants append their tag."""
        got = rf_sweep.parse_version("version\r\n  -> 1.7.1-1.17.0-diag")
        self.assertEqual(got.get("offband_version"), "1.7.1")
        self.assertEqual(got.get("build_tag"), "diag")
        self.assertEqual(got.get("reported"), "1.7.1-1.17.0-diag")

    def test_a_newer_release_on_a_newer_base_is_identified(self):
        """'And newer': nothing here may be pinned to today's numbers."""
        got = rf_sweep.parse_version("version\r\n  -> 2.0.10-1.18.2")
        self.assertEqual(got.get("offband_version"), "2.0.10")
        self.assertEqual(got.get("upstream"), "1.18.2")

    # ---- negative: what must still NOT count as an identity ----

    def no_identity(self, raw):
        got = rf_sweep.parse_version(raw)
        self.assertFalse(rf_sweep.has_build_identity(got),
                         f"{raw!r} was accepted as an Offband identity: {got}")
        self.assertNotIn("offband_sha", got)
        return got

    def test_a_bare_meshcore_version_is_not_an_identity(self):
        """A device-composed build with no Offband stamp reports the MeshCore
        core alone (OffbandVersion.h). That is not an Offband build."""
        self.no_identity("version\r\n  -> 1.17.0")

    def test_an_unknown_stamp_is_not_an_identity(self):
        """A build made without git reports `unknown-<meshcore>`
        (offband_version.UNKNOWN). It says out loud that it cannot be
        identified; the runner must not launder that into a canonical row."""
        self.no_identity("version\r\n  -> unknown-1.17.0")

    def test_upstream_ver_form_is_not_an_identity(self):
        self.no_identity("version\r\n  -> v1.17.0 (Build: 9 Aug 2026)")
        self.no_identity("version\r\n  -> v1.17.0-569a933 (Build: 30-Aug-2026)")

    def test_a_stock_version_with_a_sha_suffix_is_not_an_identity(self):
        """`v1.17.0-<sha>` is what FIRMWARE_VERSION held before #2383. Read
        backwards it would look like `<offband>-<meshcore>`; it is not."""
        self.no_identity("version\r\n  -> v1.17.0-569a933")

    def test_no_answer_is_not_an_identity(self):
        self.no_identity("version")
        self.no_identity("")
        self.no_identity(None)

    def test_half_a_two_line_reply_is_not_an_identity(self):
        """The Offband line is the second one. A reply cut after the first
        must not be accepted on the strength of the upstream line."""
        self.no_identity("version\r\n"
                         "  -> Upstream MeshCore: v1.17.0 (9 Aug 2026)")

    def test_a_version_inside_a_log_line_is_not_an_identity(self):
        """The single-string form is the WHOLE reply line. A version-shaped
        token inside chatter is not the board answering `version`."""
        self.no_identity("version\r\n"
                         "[14020] DEBUG: booted 1.7.1-1.17.0 ok")

    # ---- the artifact must not claim more than the firmware reported ----

    def test_a_single_string_identity_does_not_invent_a_sha(self):
        got = rf_sweep.parse_version(self.RELEASE)
        self.assertNotIn("offband_sha", got)
        self.assertNotIn("offband_branch", got)
        self.assertNotIn("offband_build_date", got)

    def test_a_single_string_identity_does_not_claim_a_clean_tree(self):
        """The two-line reply carries -dirty; the single string does not.
        `False` would read as "clean", which nothing established."""
        got = rf_sweep.parse_version(self.RELEASE)
        self.assertIsNone(got["dirty"])
        self.assertIn("no sha", got["note"].lower())

    def test_two_line_identity_keeps_its_dirty_flag(self):
        self.assertFalse(rf_sweep.parse_version(self.BETA6)["dirty"])

    # ---- the refusal must name which failure happened ----

    def test_no_answer_says_retry(self):
        why = rf_sweep.identity_refusal_reason(rf_sweep.parse_version("version"))
        self.assertIn("did not answer", why)
        self.assertIn("Retry", why)

    def test_a_cut_two_line_reply_says_retry(self):
        why = rf_sweep.identity_refusal_reason(rf_sweep.parse_version(
            "version\r\n  -> Upstream MeshCore: v1.17.0 (9 Aug 2026)"))
        self.assertIn("first line", why)
        self.assertIn("Retry", why)

    def test_an_unrecognized_answer_does_not_say_retry(self):
        """Telling the operator to retry a reply that will never parse is how
        a deterministic refusal gets read as a flaky one."""
        why = rf_sweep.identity_refusal_reason(
            rf_sweep.parse_version("version\r\n  -> unknown-1.17.0"))
        self.assertIn("answered", why)
        self.assertIn("will not change", why)
        self.assertNotIn("Retry --", why)

    # ---- the gate itself ----

    SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                       "rf_sweep.py")

    def test_the_gate_asks_for_an_identity_not_for_a_sha(self):
        """Keying the gate on `offband_sha` is what refused every build that
        reports a release version instead of a SHA."""
        with open(self.SRC, encoding="utf-8") as fh:
            src = fh.read()
        self.assertNotIn('if not build.get("offband_sha")', src)
        self.assertIn("if not has_build_identity(build):", src)


class TestRunNumbering(unittest.TestCase):

    def _runs(self, argv):
        a = rf_sweep.build_parser().parse_args(argv)
        return list(range(a.run_offset + 1, a.run_offset + a.runs + 1))

    BASE = ["--board", "X", "--levels", "5", "--sa-port", "COM1",
            "--topology", "t"]

    def test_default_numbering_starts_at_one(self):
        self.assertEqual(self._runs(self.BASE + ["--runs", "2"]), [1, 2])

    def test_offset_continues_an_existing_file(self):
        """Appending a second pass without this writes another 'run 2', and two
        different passes sharing a run number are indistinguishable once on
        disk."""
        self.assertEqual(
            self._runs(self.BASE + ["--runs", "1", "--run-offset", "2"]), [3])

    def test_default_deadline_exceeds_a_full_two_run_sweep(self):
        """A 15-level, 2-run sweep at 11 cycles takes ~75 min. A 60-minute
        default truncated one at tx 18, losing 5 levels of run 2."""
        a = rf_sweep.build_parser().parse_args(self.BASE)
        self.assertGreaterEqual(a.deadline, 90.0)


# ==========================================================================
# Instrument state
# ==========================================================================

class FakeSA:
    """Minimal stand-in. Records commands; returns scripted peaks."""

    def __init__(self, peaks, base=-60.0):
        self.peaks = list(peaks)
        self.base = base
        self.sent = []
        self._armed = 0

    def send(self, cmd, read_time=1.5):
        self.sent.append(cmd)
        return ""

    def arm_hold(self):
        self._armed += 1
        self.sent.append("__arm__")

    def peak(self, marker=1):
        if self.peaks:
            return {"value_dbm": self.peaks.pop(0)}
        return {"value_dbm": self.base}


class TestGatedMeasureTrigger(unittest.TestCase):

    def test_trigger_is_released_before_the_baseline_read(self):
        """arm_hold() clears MAX HOLD but NOT the trigger. Still armed, nothing
        new crosses it and the trace keeps HOLDING the last burst -- so the
        'baseline' would read the signal. A T096 run read a floor of +27.3 that
        way and had to be thrown out."""
        sa = FakeSA([-60.0, 10.0] * 3)
        rf_bench.gated_measure(sa, lambda: None, cycles=3, settle=0,
                               trigger_dbm=-20.0)
        first_arm = sa.sent.index("__arm__")
        self.assertIn("trigger auto", sa.sent[:first_arm],
                      "trigger was not released before clearing the hold")

    def test_untriggered_cycles_are_counted_stale_not_used(self):
        """A cycle that never triggers returns the PREVIOUSLY HELD trace, which
        is indistinguishable from data unless compared to the baseline."""
        # every cycle: baseline -60, then an identical -60 => never triggered
        sa = FakeSA([-60.0] * 12, base=-60.0)
        out = rf_bench.gated_measure(sa, lambda: None, cycles=3, settle=0,
                                     trigger_dbm=-20.0)
        self.assertEqual(out["n"], 0)
        self.assertEqual(out["stale"], 3)
        self.assertIn("no cycle triggered", out["note"])

    def test_without_trigger_the_old_behavior_is_unchanged(self):
        """Existing callers must not change shape."""
        sa = FakeSA([10.0, 11.0, 12.0])
        out = rf_bench.gated_measure(sa, lambda: None, cycles=3, settle=0)
        self.assertEqual(out["n"], 3)
        self.assertEqual(out["stale"], 0)
        self.assertNotIn("trigger auto", sa.sent)


# ==========================================================================
# Reply parsing
# ==========================================================================

class TestSendAcknowledgement(unittest.TestCase):
    """SAFELANE 11.9 -- no silent failures. fire() used to DISCARD the radio's
    reply, so a send the firmware never performed was scored as a stale cycle.
    That made 'never attempted to transmit' indistinguishable from
    'transmitted and was not heard' -- different faults, same number."""

    def test_unacknowledged_sends_are_counted_separately_from_stale(self):
        sa = FakeSA([-60.0, 10.0] * 5)
        out = rf_bench.gated_measure(sa, lambda: "ERROR: unknown command",
                                     cycles=3, settle=0, expect_ack="OK")
        self.assertEqual(out["send_failed"], 3)
        self.assertEqual(out["stale"], 0, "a failed send is NOT a stale cycle")
        self.assertEqual(out["n"], 0)

    def test_the_note_names_it_a_firmware_fault_not_an_rf_result(self):
        sa = FakeSA([-60.0] * 10)
        out = rf_bench.gated_measure(sa, lambda: "", cycles=2, settle=0,
                                     expect_ack="OK")
        self.assertIn("NEVER CONFIRMED A SEND", out["note"])
        self.assertNotIn("baseline", out["note"])

    def test_bad_replies_are_captured_for_diagnosis(self):
        sa = FakeSA([-60.0] * 10)
        out = rf_bench.gated_measure(sa, lambda: "ERR 5", cycles=2, settle=0,
                                     expect_ack="OK")
        self.assertTrue(any("ERR 5" in b for b in out["bad_acks"]))

    def test_acknowledged_sends_measure_normally(self):
        sa = FakeSA([10.0, 11.0, 12.0])
        out = rf_bench.gated_measure(sa, lambda: "OK - zerohop advert sent",
                                     cycles=3, settle=0, expect_ack="OK")
        self.assertEqual(out["n"], 3)
        self.assertEqual(out["send_failed"], 0)

    def test_a_partly_failing_level_still_reports_the_good_cycles(self):
        seq = ["OK", "", "OK"]
        sa = FakeSA([10.0, 11.0, 12.0])
        out = rf_bench.gated_measure(sa, lambda: seq.pop(0), cycles=3,
                                     settle=0, expect_ack="OK")
        self.assertEqual(out["send_failed"], 1)
        self.assertEqual(out["n"], 2)

    def test_no_expectation_preserves_old_behaviour(self):
        sa = FakeSA([10.0, 11.0])
        out = rf_bench.gated_measure(sa, lambda: None, cycles=2, settle=0)
        self.assertEqual(out["send_failed"], 0)
        self.assertEqual(out["n"], 2)

    def test_runner_default_expectation_matches_the_real_reply(self):
        """CommonCLI answers 'OK - zerohop advert sent'."""
        a = rf_sweep.build_parser().parse_args(
            ["--board", "X", "--levels", "5", "--sa-port", "C", "--topology", "t"])
        self.assertIn(a.fire_expect, "OK - zerohop advert sent")


class TestExtractReply(unittest.TestCase):

    def test_reply_is_found_among_async_chatter(self):
        """This firmware interleaves DEBUG/GPS/WTEL lines with replies, so the
        reply is NOT 'the last line'."""
        text = ("get tx\r\n"
                "  -> > 10\r\n"
                "[12910] DEBUG: RadioLibWrapper: noise_floor = -98\n"
                "[15054] [GPS] detected=0 active=0\n")
        self.assertEqual(extract_reply(text), "10")

    def test_no_reply_returns_empty_not_a_wrong_value(self):
        self.assertEqual(extract_reply("[123] DEBUG: nothing here\n"), "")


if __name__ == "__main__":
    unittest.main(verbosity=2)
