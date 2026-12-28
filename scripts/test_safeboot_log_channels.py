"""SafeBoot's log lines reach the bench rig (#1211).

SafeBoot prints its battery reading early in boot, when nothing is listening on a
native-USB board's USB port. Sent through mesh_log_print(), the line also reaches
the raw UART log mirror that the bench rig reads. This guard fails if a SafeBoot
line goes back to a bare Serial.printf, or if the low-battery path sleeps before
the mirror has sent its line.
Run: python scripts/test_safeboot_log_channels.py
  or python -m pytest scripts/test_safeboot_log_channels.py -q
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = (ROOT / "src" / "SafeBoot.cpp").read_text()


def test_no_safeboot_line_prints_straight_to_serial():
    assert not re.search(r"Serial\.print(f|ln)?\s*\(\s*\"\[SafeBoot\]", SRC), \
        "a [SafeBoot] line bypasses MeshLog; use mesh_log_print(MLOG_BOOT, ...)"


def test_both_battery_lines_go_through_mesh_log_print():
    # Two "below" lines since #1687: one names a sleep time, one does not, because an
    # nRF52 in SYSTEM_OFF has no timer to name (#1690). A third, "is low, but the charger
    # reports external power", is the boot on USB (#2730).
    lines = re.findall(r"mesh_log_print\(\s*MLOG_BOOT\s*,\s*\"\[SafeBoot\] Vbat=%u mV (\w+)", SRC)
    assert sorted(lines) == ["below", "below", "is", "stable"], lines


def test_the_button_line_goes_through_mesh_log_print():
    # #2039: a refusal that leaves the button unarmed has to say what the pin read.
    assert re.search(r"mesh_log_print\(\s*MLOG_BOOT\s*,\s*\"\[SafeBoot\] button P%u\.%02u: first=%d last=%d", SRC), \
        "the [SafeBoot] button line is missing or bypasses MeshLog"


def test_the_esp32_button_line_goes_through_mesh_log_print():
    # #2647: the ESP32 sleep says what the button read and whether its wake is armed.
    assert re.search(r"mesh_log_print\(\s*MLOG_BOOT\s*,\s*\"\[SafeBoot\] button GPIO%d: level=%d", SRC), \
        "the ESP32 [SafeBoot] button line is missing or bypasses MeshLog"


def test_negative_a_button_line_on_serial_is_caught():
    bad = SRC.replace('mesh_log_print(MLOG_BOOT,\n                       "[SafeBoot] button P',
                      'Serial.printf(\n                       "[SafeBoot] button P')
    assert bad != SRC, "fixture no longer matches SafeBoot.cpp's text"
    assert re.search(r"Serial\.print(f|ln)?\s*\(\s*\"\[SafeBoot\]", bad)
    assert not re.search(r"mesh_log_print\(\s*MLOG_BOOT\s*,\s*\"\[SafeBoot\] button P", bad)


def test_negative_an_esp32_button_line_on_serial_is_caught():
    bad = SRC.replace('mesh_log_print(MLOG_BOOT, "[SafeBoot] button GPIO',
                      'Serial.printf("[SafeBoot] button GPIO')
    assert bad != SRC, "fixture no longer matches SafeBoot.cpp's text"
    assert re.search(r"Serial\.print(f|ln)?\s*\(\s*\"\[SafeBoot\]", bad)
    assert not re.search(r"mesh_log_print\(\s*MLOG_BOOT\s*,\s*\"\[SafeBoot\] button GPIO", bad)


def test_low_battery_path_drains_the_mirror_before_sleeping():
    below = SRC.rindex('"[SafeBoot] Vbat=%u mV below')
    drain = SRC.find("meshLogDrainUart();", below)
    sleep = SRC.find("enterSafeBootSleep(sleep_secs, wake);", below)
    assert below < drain < sleep, \
        "the low-battery path must call meshLogDrainUart() after its line and before enterSafeBootSleep()"


if __name__ == "__main__":
    failures = 0
    for name, fn in sorted(globals().items()):
        if name.startswith("test_") and callable(fn):
            try:
                fn()
                print(f"PASS {name}")
            except AssertionError as e:
                failures += 1
                print(f"FAIL {name}: {e}")
    print(f"\n{failures} failure(s)")
    sys.exit(1 if failures else 0)
