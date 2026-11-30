"""Host tests for _cap_serial.py's soak-capture options (#2375).

Run: python scripts/test_cap_serial_soak.py
  or python -m pytest scripts/test_cap_serial_soak.py -q

--usb-serial, --reconnect and --wall-clock exist so one tool, with its redaction,
can run an unattended soak capture across device resets. No serial hardware is
touched: the pure helpers are called directly, and main() runs end to end against
a fake pyserial module that serves scripted reads and loses the port once.
"""
import importlib.util
import sys
import tempfile
import types
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
_spec = importlib.util.spec_from_file_location("_cap_serial", ROOT / "scripts" / "_cap_serial.py")
cap = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cap)

FAILED = []


def check(cond, name, detail=""):
    if cond:
        print("PASS %s" % name)
    else:
        FAILED.append(name)
        print("FAIL %s%s" % (name, (": " + detail) if detail else ""))


class Port:
    def __init__(self, device, serial_number):
        self.device = device
        self.serial_number = serial_number
        self.vid = 0x303A
        self.description = "USB JTAG/serial debug unit"


# ---------------------------------------------------------------------------
# Pure helpers
# ---------------------------------------------------------------------------

def test_find_port_by_usb_serial():
    ports = [Port("COM7", "0001A2B3"), Port("COM20", "0123456789AB")]
    check(cap.find_port_by_usb_serial("0123456789AB", ports) == "COM20",
          "finds the port by exact serial")
    check(cap.find_port_by_usb_serial("01:23:45:67:89:ab", ports) == "COM20",
          "colons and case are ignored")
    check(cap.find_port_by_usb_serial("FFFFFFFFFFFF", ports) is None,
          "an absent device returns None, not another port")
    check(cap.find_port_by_usb_serial("", ports) is None,
          "an empty serial matches nothing",
          "a port with no serial number must not match an empty request")
    check(cap.find_port_by_usb_serial("0123", [Port("COM3", None)]) is None,
          "a port with no serial number is skipped")


def test_wall_clock_prefix():
    import time
    t = time.mktime((2026, 11, 29, 21, 15, 54, 0, 0, -1)) + 0.5504
    check(cap.wall_clock_prefix(t) == "21:15:54.550",
          "HH:MM:SS.mmm in host local time", cap.wall_clock_prefix(t))
    check(len(cap.wall_clock_prefix()) == 12, "the live clock has the same shape")


def test_wait_and_reopen():
    clock = [0.0]
    sleeps = []

    def sleep(dt):
        sleeps.append(dt)
        clock[0] += dt

    seen = iter([None, None, "COM21", "COM21"])
    opens = []

    def open_port(name):
        opens.append(name)
        if len(opens) == 1:
            raise OSError("driver not ready")   # first open after reappearing fails
        return "port-object"

    obj, name = cap.wait_and_reopen(lambda: next(seen), open_port, deadline=10.0,
                                    sleep=sleep, now=lambda: clock[0])
    check(obj == "port-object" and name == "COM21",
          "reopens once the device reappears, under its new name", repr((obj, name)))
    check(opens == ["COM21", "COM21"], "a failed first open is retried, not fatal", repr(opens))

    clock[0] = 0.0
    obj, name = cap.wait_and_reopen(lambda: None, open_port, deadline=1.0,
                                    sleep=sleep, now=lambda: clock[0])
    check(obj is None and name is None, "gives up at the deadline when the device never returns")


# ---------------------------------------------------------------------------
# main() end to end, against a fake pyserial
# ---------------------------------------------------------------------------

class FakeSerialException(Exception):
    pass


def install_fake_serial(script, ports_by_phase):
    """script: list of items per read -- bytes, or the string 'LOSE' to fail once.

    ports_by_phase: what comports() returns before the loss and after it.
    """
    state = {"lost": False, "stale": None, "opens": [], "reads": list(script)}

    class Serial:
        def __init__(self):
            self.port = None
            self.baudrate = None
            self.timeout = None
            self.dtr = False
            self.rts = False
            self.is_open = False

        def open(self):
            state["opens"].append((self.port, self.dtr))
            self.is_open = True

        def read(self, n):
            if not state["reads"] or (state["stale"] and self.port == state["stale"]):
                import time
                time.sleep(0.01)   # a real read waits out its timeout
                return b""
            item = state["reads"].pop(0)
            if item == "LOSE":
                state["lost"] = True
                raise FakeSerialException("device reports readiness to read but returned no data")
            if item == "VANISH":
                # The port leaves the list but this handle never raises: it just
                # reads nothing, forever. Only a presence check can see this.
                state["lost"] = True
                state["stale"] = self.port
                return b""
            return item

        def write(self, b):
            pass

        def flush(self):
            pass

        def close(self):
            self.is_open = False

    def comports():
        return ports_by_phase[1] if state["lost"] else ports_by_phase[0]

    serial_mod = types.ModuleType("serial")
    serial_mod.Serial = Serial
    serial_mod.SerialException = FakeSerialException
    tools = types.ModuleType("serial.tools")
    lp = types.ModuleType("serial.tools.list_ports")
    lp.comports = comports
    tools.list_ports = lp
    serial_mod.tools = tools
    sys.modules["serial"] = serial_mod
    sys.modules["serial.tools"] = tools
    sys.modules["serial.tools.list_ports"] = lp
    return state


def run_main(args, script, ports_by_phase):
    saved = {k: sys.modules.get(k) for k in ("serial", "serial.tools", "serial.tools.list_ports")}
    state = install_fake_serial(script, ports_by_phase)
    try:
        with tempfile.TemporaryDirectory() as d:
            out = Path(d) / "cap.log"
            try:
                cap.main(args + ["--out", str(out), "--no-auto-dtr"])
                code = 0
            except SystemExit as e:
                code = e.code
            text = out.read_text(encoding="utf-8") if out.exists() else ""
    finally:
        for k, v in saved.items():
            if v is None:
                sys.modules.pop(k, None)
            else:
                sys.modules[k] = v
    return code, text, state


SN = "0123456789AB"
BEFORE = [[Port("COM20", SN)], [Port("COM21", SN)]]
SCRIPT = [b"[100] before the reset\n", b"[200] partial ", "LOSE",
          b"rst:0x15 (USB_UART_CHIP_RESET)\n", b"[boot] up\n"]


def test_reconnect_follows_the_device_across_a_reset():
    code, text, state = run_main(["--usb-serial", SN, "--reconnect", "--secs", "2"],
                                 SCRIPT, BEFORE)
    check(code == 0, "a reconnecting capture runs to its end", "exit=%r" % code)
    check("before the reset" in text and "[boot] up" in text,
          "lines from before AND after the reset are both in the log", text)
    check("[[port lost on COM20" in text, "the loss is written to the log, not just the console")
    check("[[port reopened on COM21]]" in text,
          "it reopens under the NEW port name, found by serial", text)
    check("[200] partial" in text, "a partial line at the loss is kept")
    check([p for p, _ in state["opens"]] == ["COM20", "COM21"],
          "exactly one reopen, on the new port", repr(state["opens"]))


def test_without_reconnect_a_loss_still_stops_the_capture():
    code, text, state = run_main(["--usb-serial", SN, "--secs", "2"], SCRIPT, BEFORE)
    check("before the reset" in text, "lines before the loss are kept")
    check("[boot] up" not in text,
          "without --reconnect the capture stops at the loss, as before")
    check(len(state["opens"]) == 1, "no reopen without --reconnect", repr(state["opens"]))


def test_wall_clock_prefixes_every_line_and_redaction_still_runs():
    script = [b"[100] plain line\n", b"[110] wifi.psk: hunter2hunter2\n"]
    code, text, _ = run_main(["--usb-serial", SN, "--wall-clock", "--secs", "1"],
                             script, BEFORE)
    lines = [l for l in text.splitlines() if l]
    check(lines and all(l[0] == "[" and l[13:15] == "] " for l in lines),
          "every line starts with [HH:MM:SS.mmm]", repr(lines))
    check("hunter2hunter2" not in text, "redaction still runs with --wall-clock", text)


def test_without_wall_clock_lines_are_unchanged():
    code, text, _ = run_main(["--usb-serial", SN, "--secs", "1"], [b"[100] plain line\n"], BEFORE)
    check("[100] plain line\n" in text and not text.startswith("[[") and
          text.splitlines()[0] == "[100] plain line",
          "no prefix unless --wall-clock is given", repr(text))


def test_reopen_dtr():
    check(cap.reopen_dtr(True, False, 0x303A) is True,
          "native USB keeps DTR asserted across a reopen")
    check(cap.reopen_dtr(True, False, 0x10C4) is False,
          "a CP210x that came back is never given unforced DTR",
          "DTR can reset a UART-bridge board (#386)")
    check(cap.reopen_dtr(False, False, 0x303A) is False, "DTR off stays off")
    check(cap.reopen_dtr(False, True, 0x10C4) is True, "--dtr forced still wins")


def test_a_port_that_vanishes_without_raising_is_still_caught():
    script = [b"[100] before\n", "VANISH", b"[boot] after\n"]
    code, text, state = run_main(["--usb-serial", SN, "--reconnect", "--secs", "5"],
                                 script, BEFORE)
    check("[[port lost on COM20" in text,
          "a stale handle reading empty is detected by the presence check", text)
    check("[boot] after" in text and "[[port reopened on COM21]]" in text,
          "and the capture follows the device to its new port", text)


def test_reconnect_by_port_name_follows_the_serial():
    code, text, state = run_main(["--port", "COM20", "--reconnect", "--secs", "2"],
                                 SCRIPT, BEFORE)
    check("[[port reopened on COM21]]" in text and "[boot] up" in text,
          "--port with --reconnect follows the device's serial to a renamed port", text)


def test_absent_serial_without_reconnect_is_an_error():
    code, text, _ = run_main(["--usb-serial", "FFFFFFFFFFFF", "--secs", "1"], [], BEFORE)
    check(code not in (0, None), "an absent --usb-serial device is a clear error", "exit=%r" % code)


def main():
    test_find_port_by_usb_serial()
    test_wall_clock_prefix()
    test_wait_and_reopen()
    test_reconnect_follows_the_device_across_a_reset()
    test_without_reconnect_a_loss_still_stops_the_capture()
    test_wall_clock_prefixes_every_line_and_redaction_still_runs()
    test_without_wall_clock_lines_are_unchanged()
    test_absent_serial_without_reconnect_is_an_error()
    test_reopen_dtr()
    test_a_port_that_vanishes_without_raising_is_still_caught()
    test_reconnect_by_port_name_follows_the_serial()
    print()
    print("%d failure(s)" % len(FAILED))
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
