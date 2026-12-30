"""T-Deck Pro env invariants: V1.1 pins, one shared SPI bus, a full diag surface (#2033, #2035).

The T-Deck Pro's e-paper panel (CS 34), SX1262 (CS 3) and micro-SD (CS 48) share one
SPI bus, SCK 36 / MOSI 33 / MISO 47. A pin routes to one SPI peripheral at a time, so:

    every pin matches LilyGo's V1.1 schematic and pin header (#2015)
    in the text build the radio uses the panel driver's own SPIClass (SPI1) and begins no
        second one; the GUI build's bus is check_tdeck_pro_shared_bus.py's (#2674)
    TDeckProBoard::begin() drives every chip-select high, and the radio's regulator on
    the radio carries LilyGo's V1.1 settings: TCXO 2.4 V, DIO2 as RF switch, 140 mA
    every env in the variant is a _diag env carrying the fleet diag surface (bring-up
        directive 2026-08-22), and each one is in the CI build matrix
    the GUI env (#2009) draws through the e-paper GuiPanel, and it alone turns on the
        GUI's card driver (PIN_SD_CS, on the parked pin), which runs the bus through the
        IDF; its diag image copies the log to the card
    the GUI env builds the 1-bit font set (fonts_eink/), which holds the same fonts as
        fonts/, every one at 1 bpp
    the GUI env selects the cst66xx touch driver (#2110, #2111) with INT 12 and RST 38,
        on the board's own I2C pins, and no second touch driver; UITask builds it on the
        board's Wire, and the driver never starts a bus (a second begin on the same pins
        breaks every device on them)
    the GUI env selects the TCA8418 keyboard (#2149, #2152), never the T-Deck's (its
        address, 0x55, is this board's fuel gauge); UITask builds it on the board's Wire
        with INT 15 and the key backlight, drains it all through a refresh, and never
        lets a Backspace repeat become Back; the driver never starts a bus; and the
        native suite runs the key-map tests
    the battery (#2144, A4 #2314): the board's voltage, percentage and external-power
        calls are its own, the BQ27220 is built on the board's Wire, nothing in the
        variant or the gauge's bus starts or opens a second I2C bus, boot applies the
        capacity setting, and the native suite runs the gauge and charger tests
    the screen-change set (#2168): the GUI env carries [gui_eink_speed], which sets every
        measured GUI_OPT_* flag, and so do the host envs that test the GUI as it ships
    low-voltage protection (#2146, C4 #2566), one policy: every env runs the cutoff and
        SafeBoot's gate at the ruled values, the cutoff at the sleep line and both below
        the wake line, SafeBoot reads the gauge (no Vbat pin, not disabled), and the
        native suite runs the cutoff and gate tests
    the charge profile (#2145, B1 #2561, B2 #2562): boot writes it, the 5 s charger read
        restores it, the write encodes the board's own profile, that profile holds the
        ruled values with the watchdog off, and the native suite runs its tests

Source assertions: the bench unit (C5, #2037) is what shows the panel and radio work.

Run: python scripts/test_tdeck_pro_env.py
"""
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_tdeck_pro_shared_bus import gui_branches  # noqa: E402
from test_r8_tft_gui_env import flag, ini_sections, strip_comments, undefines  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
VARIANT = ROOT / "variants" / "lilygo_tdeck_pro"
INI = VARIANT / "platformio.ini"
TARGET = VARIANT / "target.cpp"
BOARD = VARIANT / "TDeckProBoard.cpp"
BOARD_H = VARIANT / "TDeckProBoard.h"
GAUGE_WIRE = ROOT / "src" / "helpers" / "power" / "Bq27220Wire.h"
CHARGER_PROFILE = ROOT / "src" / "helpers" / "power" / "Bq25896Profile.h"
# Plan §9 choice 3 (b), LilyGo's profile for this cell, in the constant's field order:
# input limit, minimum system, fast charge, pre-charge, termination (mA / mV), target.
CHARGER_PROFILE_VALUES = (1000, 3300, 512, 128, 128, 4208)
# Plan §9 choice 5, recommended: the running cutoff at SafeBoot's sleep line, both below
# its wake line. Provisional until the owner rules.
LVP_VALUES = {"AUTO_SHUTDOWN_MILLIVOLTS": "3400", "DEFAULT_SAFE_BOOT_SLEEP_MV": "3400",
              "DEFAULT_SAFE_BOOT_WAKE_MV": "3700"}
# The cutoff and gate tests (#2563, #2564) and SafeBoot's own rules.
LVP_TESTS = ("test_tdeck_pro_lvp", "test_safeboot_wake", "test_low_batt_cutoff")
LVP_GATE_FLAGS = tuple(LVP_VALUES) + ("SAFEBOOT_GAUGE_BQ27220",)
# #2649: the active-high power enables SafeBoot holds off through its sleep.
HOLD_OFF_PINS = ("PIN_MODEM_EN", "PIN_KEYBOARD_LED", "PIN_DISPLAY_FRONTLIGHT", "P_LORA_EN")
VARIANT_HEADERS = sorted(VARIANT.glob("*.h"))
MAIN = ROOT / "examples" / "companion_radio" / "main.cpp"
# The battery's host tests (#2312, #2313): the gauge driver, the charger byte and
# read interval, and the percentage a screen shows.
BATTERY_TESTS = ("test_bq27220", "test_battery_chips", "test_battery_gauge", "test_charger_profile")
DISPLAY = ROOT / "src" / "helpers" / "ui" / "GxEPDDisplay.cpp"
EINK_PANEL = ROOT / "src" / "helpers" / "gui" / "hw" / "EinkPanel.cpp"
UITASK = ROOT / "examples" / "companion_radio" / "ui-gui" / "UITask.cpp"
TOUCH_DRIVER = ROOT / "src" / "helpers" / "gui" / "hw" / "Cst66xxTouch.cpp"
KB_DRIVER = ROOT / "src" / "helpers" / "gui" / "hw" / "Tca8418Keyboard.cpp"
ROOT_INI = ROOT / "platformio.ini"
KEYS_TEST = "test_tdeck_pro_keys"
FONTS = ROOT / "src" / "helpers" / "gui" / "fonts"
FONTS_EINK = ROOT / "src" / "helpers" / "gui" / "fonts_eink"
CI = ROOT / ".github" / "workflows" / "ci.yml"

HW = "LilyGo_TDeck_Pro_hw"
DIAG = "tdeck_pro_diag"
GUI_ENV = "env:LilyGo_TDeck_Pro_companion_radio_ble_gui_diag"
TEXT_ENV = "env:LilyGo_TDeck_Pro_companion_radio_ble_diag"
# What each env must set to draw on the right panel class.
ENV_FLAGS = {
    GUI_ENV: {"DISPLAY_CLASS": "GuiPanel", "GUI_PANEL_EINK": "1", "OFFBAND_GUI": "1"},
    TEXT_ENV: {"DISPLAY_CLASS": "GxEPDDisplay", "DISPLAY_ROTATION": "0"},
}

# LilyGo's V1.1 schematic and examples/factory2/utilities.h, branch HD-V2-250915 (#2015).
HW_PINS = {
    "P_LORA_SCLK": "36", "P_LORA_MISO": "47", "P_LORA_MOSI": "33", "P_LORA_NSS": "3",
    "P_LORA_RESET": "4", "P_LORA_DIO_1": "5", "P_LORA_BUSY": "6", "P_LORA_EN": "46",
    "PIN_DISPLAY_SCLK": "36", "PIN_DISPLAY_MISO": "47", "PIN_DISPLAY_MOSI": "33",
    "PIN_DISPLAY_CS": "34", "PIN_DISPLAY_DC": "35", "PIN_DISPLAY_BUSY": "37",
    "PIN_DISPLAY_RST": "16", "PIN_DISPLAY_FRONTLIGHT": "45", "TDECK_PRO_SD_CS": "48",
    "PIN_GPS_EN": "39", "PIN_MODEM_EN": "41", "PIN_KEYBOARD_LED": "42", "PIN_KEYBOARD_INT": "15",
    "PIN_BOARD_SDA": "13", "PIN_BOARD_SCL": "14", "PIN_USER_BTN": "0",
}
HW_FLAGS = {
    "EINK_DISPLAY_MODEL": "GxEPD2_310_GDEQ031T10",
    # LilyGo's V1.1 peri_lora.cpp: setTCXO(2.4), setDio2AsRfSwitch(), setCurrentLimit(140).
    "SX126X_DIO3_TCXO_VOLTAGE": "2.4f", "SX126X_DIO2_AS_RF_SWITCH": "true",
    "SX126X_CURRENT_LIMIT": "140",
}
# Touch (#2110): LilyGo examples/factory2/utilities.h, plan row 4. The chip found on
# tdeck-pro-1 (#2108) is the cst66xx family, and only that driver is supported.
TOUCH_PINS = {"PIN_TOUCH_INT": "12", "PIN_TOUCH_RST": "38"}
TOUCH_ON_BOARD_BUS = (("PIN_TOUCH_SDA", "PIN_BOARD_SDA"), ("PIN_TOUCH_SCL", "PIN_BOARD_SCL"))
OTHER_TOUCH_DRIVERS = ("TOUCH_GT911",)
SHARED_BUS = (("PIN_DISPLAY_SCLK", "P_LORA_SCLK"), ("PIN_DISPLAY_MOSI", "P_LORA_MOSI"),
              ("PIN_DISPLAY_MISO", "P_LORA_MISO"))
# The fleet diag surface, plus the panel's refresh timing that C5 (#2037) reads.
DIAG_SURFACE = ("OFFBAND_BOOT_BEACON", "OFFBAND_LOG_MIRROR_UART", "OFFBAND_FORCE_CAPLOG", "OFFBAND_EINK_TIMING")


def has_flag(body, name):
    """True if `-D NAME` (with or without a value) is set in the section, comments removed."""
    return re.search(r"-D\s+%s(?:=\S+)?(?:\s|$)" % re.escape(name), strip_comments(body, ";")) is not None


def matrix_envs(ci):
    """The env names in ci.yml's build matrix: the `- name` lines under `matrix: env:`.

    The list is interleaved with comment lines, so it runs until the first line that is
    neither a list item, a comment nor blank.
    """
    m = re.search(r"^\s*matrix:\s*\n\s*env:\s*\n", ci, re.M)
    if not m:
        return set()
    out = set()
    for line in ci[m.end():].splitlines():
        s = line.strip()
        if not s or s.startswith("#"):
            continue
        item = re.fullmatch(r"-\s*([\w.-]+)\s*(?:#.*)?", s)
        if not item:
            break
        out.add(item.group(1))
    return out


def target_failures(target):
    """In the text build the radio shares the panel driver's SPIClass and begins nothing else.

    The GUI build's branches are left out: check_tdeck_pro_shared_bus.py holds those.
    """
    code = strip_comments(target, "//")
    for body in gui_branches(code):
        code = code.replace(body, "")
    out = []
    if not re.search(r"extern\s+SPIClass\s+SPI1\s*;", code):
        out.append("target.cpp must use the panel's SPIClass (extern SPIClass SPI1): one bus, one SPIClass")
    if not re.search(r"new\s+Module\([^)]*,\s*SPI1\s*\)", code):
        out.append("the radio's Module must be built on SPI1, the panel's SPIClass")
    if re.search(r"\bSPIClass\s+(?!SPI1\b)\w+", code):
        out.append("target.cpp declares a second SPIClass: a second peripheral would take the panel's pins")
    if not re.search(r"radio\.std_init\(\s*&SPI1\s*\)", code):
        out.append("radio_init must call std_init(&SPI1): any other SPIClass takes the shared pins")
    return out


def hw_cs_failures(*sources):
    """Nothing on the shared bus turns on the SPI peripheral's hardware chip-select.

    SPIClass::begin() only records the SS pin; setHwCs(true) would hand it to the
    peripheral, which then asserts the panel's CS on every transfer, the radio's too.
    """
    for code in sources:
        if re.search(r"\bsetHwCs\s*\(\s*true\s*\)|\bspiAttachSS\s*\(", strip_comments(code, "//")):
            return ["hardware chip-select is enabled on the shared bus: the panel's CS would assert "
                    "during radio transfers"]
    return []


def eink_log_failures(display):
    """Under OFFBAND_EINK_TIMING the panel's init, refreshes and BUSY timeouts reach MeshLog.

    GxEPD2 reports a BUSY timeout only on Serial, which the capture never records.
    """
    code = strip_comments(display, "//")
    out = []
    for what, pat in (("the init time", r'MESH_DEBUG_PRINTLN\("eink: init \+ full refresh'),
                      ("each refresh time", r'MESH_DEBUG_PRINTLN\("eink: partial refresh'),
                      ("a BUSY timeout", r'MESH_DEBUG_PRINTLN\("eink: BUSY timeout')):
        if not re.search(pat, code):
            out.append("GxEPDDisplay must log %s through MeshLog under OFFBAND_EINK_TIMING" % what)
    return out


def eink_panel_failures(panel):
    """The GUI's e-paper panel: every refresh, and every one that fails, in the log.

    A refresh is named when it starts and timed when it ends (#2674 D1), so the check looks
    for each name at its start, the one line that times it, and the line that says one gave
    up, which is outside the timing flag.
    """
    code = strip_comments(panel, "//")
    out = []
    if not re.search(r'mesh_log_line\(\s*MLOG_BOOT\s*,\s*"\[gui\] eink: %s %lu ms', code):
        out.append("EinkPanel.cpp must log each refresh time through MeshLog")
    if not re.search(r'mesh_log_line\(\s*MLOG_BOOT\s*,\s*"\[gui\] eink: %s gave up after %lu ms: %s[^;]*'
                     r"ucFaultName\(\s*s_uc\.fault\(\)\s*\)", code):
        out.append("EinkPanel.cpp must log a refresh that failed, a BUSY timeout included, and why, "
                   "through MeshLog")
    for what in ("init + full refresh", "full refresh", "partial refresh"):
        if not re.search(r'startRefresh\([^;]*"%s"' % re.escape(what), code):
            out.append("EinkPanel.cpp must start the %s by that name, so its time is logged" % what)
    if not re.search(r"noteRefresh\(\s*s_what\s*,\s*millis\(\)\s*-\s*s_start_ms\s*\)", code):
        out.append("EinkPanel.cpp must time each refresh from its start to its end")
    if not (re.search(r"_init_ms\s*=\s*millis\(\)\s*-\s*t0\s*;", code)
            and re.search(r'noteRefresh\(\s*"init \+ full refresh"\s*,\s*_init_ms\s*\)', code)):
        out.append("EinkPanel.cpp must keep the init time in _init_ms for replayInitTiming()")
    return out


def init_replay_failures(uitask):
    """The panel's init line is logged in display.begin(), before log capture is on, so
    it reaches UART0 only; the GUI repeats it once capture is on (#2037)."""
    if not re.search(r"panel->replayInitTiming\(\)", strip_comments(uitask, "//")):
        return ["UITask.cpp must call panel->replayInitTiming() after LVGL starts: the panel's "
                "init line is written before log capture is on"]
    return []


def board_failures(board):
    """TDeckProBoard::begin() parks every chip-select high and powers the radio."""
    code = strip_comments(board, "//")
    out = []
    m = re.search(r"for\s*\(\s*int\s+cs\s*:\s*\{([^}]*)\}\s*\)\s*\{\s*pinMode\(\s*cs\s*,\s*OUTPUT\s*\)\s*;"
                  r"\s*digitalWrite\(\s*cs\s*,\s*HIGH\s*\)", code)
    pins = {p.strip() for p in m.group(1).split(",")} if m else set()
    for need in ("P_LORA_NSS", "PIN_DISPLAY_CS", "TDECK_PRO_SD_CS"):
        if need not in pins:
            out.append("TDeckProBoard::begin() must drive %s high: the three chips share one SPI bus" % need)
    if not re.search(r"digitalWrite\(\s*P_LORA_EN\s*,\s*HIGH\s*\)", code):
        out.append("TDeckProBoard::begin() must drive P_LORA_EN high: the radio's regulator is off otherwise")
    return out


def _real_fonts():
    color = {p.name for p in FONTS.glob("*.c")}
    eink = {p.name: p.read_text(errors="replace")[:4096] for p in FONTS_EINK.glob("*.c")}
    return color, eink


def eink_font_failures(gui_env, color, eink):
    """The e-paper GUI builds the 1-bit font set, and that set matches the color one (#2009).
    `color` is the set of file names in fonts/; `eink` maps each fonts_eink/ file name to its head."""
    out = []
    body = strip_comments(gui_env, ";")
    if "+<helpers/gui/fonts_eink/*.c>" not in body:
        out.append("[%s] must build +<helpers/gui/fonts_eink/*.c>: the 1-bit fonts" % GUI_ENV)
    if "+<helpers/gui/fonts/*.c>" in body:
        out.append("[%s] builds +<helpers/gui/fonts/*.c>: the anti-aliased fonts lose strokes on a "
                   "panel with no grey" % GUI_ENV)
    if set(eink) != color:
        out.append("fonts_eink/ must hold the same fonts as fonts/: missing %s, extra %s"
                   % (sorted(color - set(eink)), sorted(set(eink) - color)))
    for name, head in sorted(eink.items()):
        if not re.search(r"^ \* Bpp: 1$", head, re.M):
            out.append("fonts_eink/%s is not 1 bpp" % name)
    # The caps label: at 1 bit the 9 px condensed face drops N's diagonal (owner's pick, #2037).
    label = eink.get("ob_font_label_9.c", "")
    if label and not ("BarlowSemiCondensed-Medium.ttf" in label and re.search(r"^ \* Size: 10 px$", label, re.M)):
        out.append("fonts_eink/ob_font_label_9.c must be Barlow Semi Condensed Medium at 10 px: the 9 px "
                   "condensed face reads N as H at 1 bit")
    return out


def touch_failures(gui_env, hw, uitask, driver):
    """The GUI env's touch (#2110): the cst66xx driver, its pins, the board's bus and Wire.

    The chip shares the board bus with the keyboard, fuel gauge and charger, so it must
    use the board's SDA/SCL and its Wire, and the driver must never start the bus again.
    """
    out = []
    if not has_flag(gui_env, "TOUCH_CST66XX"):
        out.append("[%s] must set TOUCH_CST66XX: tdeck-pro-1's chip is the cst66xx family (#2108)" % GUI_ENV)
    for name in OTHER_TOUCH_DRIVERS:
        if has_flag(gui_env, name):
            out.append("[%s] sets %s as well as TOUCH_CST66XX: one chip, one driver" % (GUI_ENV, name))
    for name, want in TOUCH_PINS.items():
        if flag(gui_env, name) != want:
            out.append("[%s] must set %s=%s (LilyGo utilities.h); got %r" % (GUI_ENV, name, want, flag(gui_env, name)))
    for touch, board in TOUCH_ON_BOARD_BUS:
        if flag(gui_env, touch) is None or flag(gui_env, touch) != flag(hw, board):
            out.append("[%s] must set %s to %s (%r): touch is on the board bus; got %r"
                       % (GUI_ENV, touch, board, flag(hw, board), flag(gui_env, touch)))
    code = strip_comments(uitask, "//")
    if not re.search(r"defined\(\s*TOUCH_CST66XX\s*\)\s*\n\s*Cst66xxTouch\s+s_touch\(\s*Wire\s*\)\s*;", code):
        out.append("UITask.cpp must build the cst66xx driver on the board's Wire "
                   "(Cst66xxTouch s_touch(Wire) under TOUCH_CST66XX)")
    if re.search(r"\b(?:_wire|Wire)\s*\.\s*begin\s*\(", strip_comments(driver, "//")):
        out.append("Cst66xxTouch.cpp starts the I2C bus: the board has started it, and a second "
                   "begin on the same pins breaks every device on them")
    return out


def native_ignored(root_ini):
    """The tests [env:native]'s test_ignore names: its value runs over continuation lines."""
    m = re.search(r"^\[env:native\]\s*\n(.*?)(?=^\[)", root_ini, re.M | re.S)
    if not m:
        return None
    t = re.search(r"^test_ignore\s*=\s*(.*?)(?=^\S)", strip_comments(m.group(1), ";") + "\nend", re.M | re.S)
    return {n.strip() for n in re.split(r"[,\s]+", t.group(1)) if n.strip()} if t else set()


def native_filter(root_ini):
    """The tests [env:native]'s test_filter names, or an empty set when it runs them all."""
    m = re.search(r"^\[env:native\]\s*\n(.*?)(?=^\[)", root_ini, re.M | re.S)
    if not m:
        return set()
    t = re.search(r"^test_filter\s*=\s*(.*?)(?=^\S)", strip_comments(m.group(1), ";") + "\nend", re.M | re.S)
    return {n.strip() for n in re.split(r"[,\s]+", t.group(1)) if n.strip()} if t else set()


def keyboard_failures(gui_env, uitask, kb_driver, root_ini):
    """The GUI env's keyboard (#2149-#2152): the TCA8418 driver on the board's Wire.

    TDECK_KEYBOARD is the T-Deck's own keyboard, an ESP32-C3 polled at 0x55. On this board
    0x55 is the BQ27220 fuel gauge, so that driver must never be selected here.
    """
    out = []
    if not has_flag(gui_env, "TDECK_PRO_KEYBOARD"):
        out.append("[%s] must set TDECK_PRO_KEYBOARD: the keyboard is a TCA8418 (#2149)" % GUI_ENV)
    if has_flag(gui_env, "TDECK_KEYBOARD"):
        out.append("[%s] sets TDECK_KEYBOARD: that is the T-Deck's keyboard, and its address 0x55 is "
                   "this board's fuel gauge" % GUI_ENV)
    code = strip_comments(uitask, "//")
    if not re.search(r"Tca8418Keyboard\s+s_keyboard\(\s*Wire\s*,\s*PIN_KEYBOARD_INT\s*,\s*PIN_KEYBOARD_LED\s*\)\s*;",
                     code):
        out.append("UITask.cpp must build the keyboard on the board's Wire with its INT and backlight pins "
                   "(Tca8418Keyboard s_keyboard(Wire, PIN_KEYBOARD_INT, PIN_KEYBOARD_LED))")
    if not re.search(r"lvglSetBusyClient\(\s*\[\]\s*\(\s*\)\s*\{\s*s_keyboard\.service\(\)\s*;\s*\}\s*\)", code):
        out.append("UITask.cpp must drain the keyboard during a refresh (lvglSetBusyClient): its FIFO "
                   "holds 10 events, and the UI takes no key until the refresh ends")
    if not re.search(r"s_keyboard\.read\(\s*&repeat\b", code) or not re.search(r"if\s*\(\s*repeat\s*\)\s*continue\s*;",
                                                                           code):
        out.append("UITask.cpp must drop a Backspace repeat the field didn't take: as Back, holding "
                   "Backspace would walk out of the screen")
    # #2167: sentence capitals need the keyboard's tapped Shift, or a sentence
    # can never start lowercase.
    if (not re.search(r"s_keyboard\.read\(\s*&repeat\s*,\s*&tapped_shift\s*\)", code)
            or not re.search(r"_shell\.typeKey\(\s*k\s*,\s*char\(b\)\s*,\s*tapped_shift\s*\)", code)
            or not re.search(r"_shell\.setKeyboardSentenceCaps\(\s*true\s*\)", code)):
        out.append("UITask.cpp must turn on sentence capitals and pass the keyboard's tapped Shift to "
                   "typeKey: without it a sentence can never start lowercase (#2167)")
    if re.search(r"\b(?:_wire|Wire)\s*\.\s*begin\s*\(", strip_comments(kb_driver, "//")):
        out.append("Tca8418Keyboard.cpp starts the I2C bus: the board has started it, and a second begin "
                   "on the same pins breaks every device on them")
    ignored = native_ignored(root_ini)
    if ignored is None:
        out.append("platformio.ini has no [env:native]: the key-map tests can't run")
    elif KEYS_TEST in ignored:
        out.append("[env:native] ignores %s: CI would never run the key-map tests" % KEYS_TEST)
    if not (ROOT / "test" / KEYS_TEST).is_dir():
        out.append("test/%s is missing" % KEYS_TEST)
    return out


# #2168: the e-paper screen-change set, measured on tdeck-pro-1. Each one leaves
# every frame as it was; together they took opening a 40-message conversation
# from 556 ms to about 150 ms of rebuild.
SPEED = "gui_eink_speed"
SPEED_FLAGS = ("GUI_OPT_LABEL_ORDER", "GUI_OPT_FIXED_LABEL", "GUI_OPT_LAZY", "GUI_OPT_INPLACE",
               "GUI_OPT_NO_CLICK_FOCUS", "GUI_OPT_ONE_REBUILD", "GUI_OPT_TAB_ON_PRESS", "GUI_OPT_TAP_GAP")
# The host envs that build the GUI as the T-Deck Pro ships it.
SPEED_HOST_ENVS = ("env:native_gui_bench_opt", "env:native_gui_shell", "env:native_gui_lock")


def speed_failures(gui_env, root_ini):
    """The GUI env carries the screen-change set (#2168), and so do the host tests of that build."""
    out = []
    ref = "${%s.build_flags}" % SPEED
    if ref not in strip_comments(gui_env, ";"):
        out.append("[%s] must carry %s: without it a screen change is back to a full rebuild (#2168)"
                   % (GUI_ENV, ref))
    secs = ini_sections(root_ini)
    if SPEED not in secs:
        return out + ["platformio.ini has no [%s]: the T-Deck Pro's screen-change set is gone" % SPEED]
    for name in SPEED_FLAGS:
        if not has_flag(secs[SPEED], name):
            out.append("[%s] must set %s (#2168)" % (SPEED, name))
    for env in SPEED_HOST_ENVS:
        if env not in secs:
            out.append("platformio.ini has no [%s]: CI can't test the T-Deck Pro's GUI as it ships" % env)
        elif ref not in strip_comments(secs[env], ";"):
            out.append("[%s] must carry %s: CI would test a GUI the T-Deck Pro doesn't run" % (env, ref))
    return out


def _cpp_code(text):
    """C++ with both comment forms removed, so prose naming a pattern doesn't read as code."""
    return strip_comments(re.sub(r"/\*.*?\*/", " ", text, flags=re.S), "//")


def _body(code, qualified):
    """The body of `qualified()`'s definition, up to its closing brace at column 0, or None."""
    m = re.search(r"%s\s*\(\s*\)\s*\{(.*?)^\}" % re.escape(qualified), code, re.S | re.M)
    return m.group(1) if m else None


def lvp_failures(hw, envs, root_ini, headers=None):
    """Low-voltage protection (#2146): the running cutoff and SafeBoot's gate are one policy.

    The cutoff decides when the board stops, SafeBoot when it starts again. If the cutoff
    sat above the sleep line, a board powered off by it would boot straight back up and
    trip it again; below it, SafeBoot's floor would never be reached at runtime. And the
    T-Deck Pro has no Vbat pin, so without the gauge flag SafeBoot compiles to nothing.
    """
    out = []
    for env, body in sorted(envs.items()):
        name = env.split(":", 1)[1]
        got = {}
        for flag_name, want in LVP_VALUES.items():
            v = flag(body, flag_name) or flag(hw, flag_name)
            got[flag_name] = v
            if undefines(body, flag_name) or undefines(hw, flag_name):
                out.append("%s undefines %s: low-voltage protection is one policy (#2146)" % (name, flag_name))
            elif v != want:
                out.append("%s must set %s=%s (plan §9 choice 5); got %r" % (name, flag_name, want, v))
        try:
            cut, slp, wake = (int(got[k]) for k in ("AUTO_SHUTDOWN_MILLIVOLTS", "DEFAULT_SAFE_BOOT_SLEEP_MV",
                                                    "DEFAULT_SAFE_BOOT_WAKE_MV"))
        except (TypeError, ValueError):
            cut = slp = wake = None
        if cut is not None and not (cut == slp < wake):
            out.append("%s: the cutoff (%d), SafeBoot's sleep line (%d) and wake line (%d) have drifted: the "
                       "cutoff must equal the sleep line and both sit below the wake line" % (name, cut, slp, wake))
        if not (has_flag(body, "SAFEBOOT_GAUGE_BQ27220") or has_flag(hw, "SAFEBOOT_GAUGE_BQ27220")) \
                or undefines(body, "SAFEBOOT_GAUGE_BQ27220") or undefines(hw, "SAFEBOOT_GAUGE_BQ27220"):
            out.append("%s must set SAFEBOOT_GAUGE_BQ27220: the board has no Vbat pin, so SafeBoot reads "
                       "the gauge or nothing" % name)
        # #2730: without it, a low cell on USB keeps the radio asleep and dark.
        if not (has_flag(body, "SAFEBOOT_CHARGER_BQ25896") or has_flag(hw, "SAFEBOOT_CHARGER_BQ25896")) \
                or undefines(body, "SAFEBOOT_CHARGER_BQ25896") or undefines(hw, "SAFEBOOT_CHARGER_BQ25896"):
            out.append("%s must set SAFEBOOT_CHARGER_BQ25896: without it SafeBoot holds a low cell asleep "
                       "on USB, dark until the cell charges, or for good if it can't (#2730)" % name)
        # #2649: SafeBoot sleeps before board.begin(), so it must hold these off itself. The
        # modem (41) and the keyboard LED (42) come out of reset pulled up, and a SafeBoot
        # sleep with them left that way took power-on resets and left the board unpowered.
        hold = flag(body, "SAFEBOOT_HOLD_OFF_PINS") or flag(hw, "SAFEBOOT_HOLD_OFF_PINS") or ""
        held = set(p for p in hold.split(",") if p)
        for pin in HOLD_OFF_PINS:
            if pin not in held:
                out.append("%s: SAFEBOOT_HOLD_OFF_PINS must list %s, or SafeBoot's sleep leaves it as "
                           "the reset left it (#2649)" % (name, pin))
        # #2648: without the screen, a refused boot leaves the home screen up and the board
        # looks awake while it sleeps. The radio and card must be deselected on the shared bus.
        if not (has_flag(body, "SAFEBOOT_EINK_SCREEN") or has_flag(hw, "SAFEBOOT_EINK_SCREEN")):
            out.append("%s must set SAFEBOOT_EINK_SCREEN: a refused boot would leave the last frame "
                       "on the e-paper (#2648)" % name)
        if not (has_flag(body, "OFFBAND_CUTOFF_TO_SAFEBOOT") or has_flag(hw, "OFFBAND_CUTOFF_TO_SAFEBOOT")):
            out.append("%s must set OFFBAND_CUTOFF_TO_SAFEBOOT: the running cutoff would leave the "
                       "last frame up and sleep with no wake (#2648)" % name)
        desel = flag(body, "SAFEBOOT_EINK_DESELECT_PINS") or flag(hw, "SAFEBOOT_EINK_DESELECT_PINS") or ""
        for pin in ("P_LORA_NSS", "TDECK_PRO_SD_CS"):
            if pin not in desel.split(","):
                out.append("%s: SAFEBOOT_EINK_DESELECT_PINS must list %s, or it can answer on the "
                           "panel's bus while SafeBoot draws (#2648)" % (name, pin))
        for off in ("SAFE_BOOT_DISABLED", "PIN_VBAT_READ", "SAFEBOOT_PIN_VBAT_READ"):
            # Any spelling, -D NAME or -DNAME: either one turns it on.
            if any(re.search(r"-D\s*%s(?:=\S*)?(?:\s|$)" % off, strip_comments(b, ";")) for b in (body, hw)):
                out.append("%s sets %s: SafeBoot's source on this board is the gauge" % (name, off))
        for sec_name, sec in ((name, body), (HW, hw)):
            m = re.search(r"^\s*build_unflags\s*=(.*?)(?=^\S|\Z)", strip_comments(sec, ";"), re.S | re.M)
            for f in LVP_GATE_FLAGS:
                if m and re.search(r"\b%s\b" % f, m.group(1)):
                    out.append("[%s] build_unflags removes %s: low-voltage protection is one policy (#2146)"
                               % (sec_name, f))
    # The flags must come from the ini, where this check reads them: a header that
    # redefines or undefines one would change the image behind the check's back.
    for hdr in headers if headers is not None else [(h.name, h.read_text()) for h in VARIANT_HEADERS]:
        code = _cpp_code(hdr[1])
        for f in LVP_GATE_FLAGS + ("SAFE_BOOT_DISABLED", "PIN_VBAT_READ", "SAFEBOOT_PIN_VBAT_READ"):
            if re.search(r"#\s*(?:define|undef)\s+%s\b" % f, code):
                out.append("%s defines or undefines %s: the low-voltage settings live in platformio.ini" % (hdr[0], f))
    ignored = native_ignored(root_ini)
    filt = native_filter(root_ini)
    for t in LVP_TESTS:
        if ignored is not None and t in ignored:
            out.append("[env:native] ignores %s: CI would never run the low-voltage tests" % t)
        if filt and t not in filt:
            out.append("[env:native]'s test_filter leaves out %s: CI would never run the low-voltage tests" % t)
        if not (ROOT / "test" / t).is_dir():
            out.append("test/%s is missing" % t)
    return out


def _body_args(code, qualified):
    """Like _body(), for a definition that takes arguments."""
    m = re.search(r"%s\s*\([^)]*\)\s*\{(.*?)^\}" % re.escape(qualified), code, re.S | re.M)
    return m.group(1) if m else None


def _charger_body(cpp, name):
    """TDeckProBoard::<name>()'s body, plus refreshCharger()'s when it calls that (#2731).

    The charger read moved into refreshCharger() so isExternalPowered() and
    isChargeBlocked() share it; what the read must do is checked wherever it now lives.
    """
    body = _body(cpp, "TDeckProBoard::" + name)
    if body is not None and re.search(r"\brefreshCharger\s*\(", body):
        body += _body(cpp, "TDeckProBoard::refreshCharger") or ""
    return body


def charger_profile_failures(board, profile):
    """The charge profile (#2145): written at boot, restored when the charger drops it.

    A1 (#2311) found the BQ25896 running a 2048 mA fast charge on the 1400 mAh cell with
    its 40 s watchdog on, and the gauge measured 45.5 C. Lose the boot write and the board
    goes back to that; lose the restore and the first charger reset does the same.
    """
    out = []
    cpp = _cpp_code(board)
    begin = _body(cpp, "TDeckProBoard::begin")
    if begin is None or not re.search(r"\bapplyChargerProfile\s*\(", begin):
        out.append("TDeckProBoard::begin() must write the charge profile (applyChargerProfile): "
                   "without it the charger runs its own 2048 mA defaults")
    ext = _charger_body(cpp, "isExternalPowered")
    if ext is None or not (re.search(r"\bchargerProfileMismatch\s*\(", ext)
                           and re.search(r"\bapplyChargerProfile\s*\(", ext)):
        out.append("TDeckProBoard::isExternalPowered() must restore the charge profile "
                   "(chargerProfileMismatch, applyChargerProfile): a charger reset would put its "
                   "defaults back for good")
    apply = _body_args(cpp, "TDeckProBoard::applyChargerProfile")
    if apply is None or not re.search(r"\bencodeChargerProfile\s*\(\s*kTDeckProChargerProfile\b", apply):
        out.append("TDeckProBoard::applyChargerProfile() must encode kTDeckProChargerProfile: "
                   "any other profile is one the owner didn't rule")
    prof = _cpp_code(profile)
    # One definition, here, of plain decimal literals in field order: an expression, a
    # cast or a designated initializer can hide a value this can't read, so it fails.
    defs = re.findall(r"\bkTDeckProChargerProfile\s*=\s*\{([^}]*)\}", prof)
    items = [v.strip() for v in defs[0].split(",") if v.strip()] if len(defs) == 1 else None
    got = tuple(int(v) for v in items) if items and all(re.fullmatch(r"\d+", v) for v in items) else items
    if got != CHARGER_PROFILE_VALUES:
        out.append("kTDeckProChargerProfile must be defined once, as %s in plain literals (plan §9 "
                   "choice 3); got %s" % (CHARGER_PROFILE_VALUES, got if defs else "no definition"))
    if re.search(r"\bkTDeckProChargerProfile\s*=", cpp):
        out.append("TDeckProBoard.cpp defines its own kTDeckProChargerProfile: it would shadow the "
                   "ruled one in Bq25896Profile.h")
    m = re.search(r"\bkReg07Fixed\s*=\s*([^;]*);", prof)
    lit = m.group(1).strip() if m else None
    if lit is None or not re.fullmatch(r"0[xX][0-9A-Fa-f]+|0[bB][01]+|\d+", lit):
        out.append("Bq25896Profile.h must define kReg07Fixed as one literal: REG07 carries the "
                   "watchdog, and an expression can't be read here; got %r" % lit)
    else:
        v = int(lit, 0)
        if v & 0x30:
            out.append("kReg07Fixed turns the charger's watchdog on (REG07 b5:4 = %d): the charger "
                       "would drop the profile 40 s after each write" % ((v >> 4) & 3))
    return out


def battery_failures(board_h, board, gauge_wire, main, root_ini):
    """The battery reading (#2144): the board's own calls, on the board's one I2C bus.

    Without the overrides every reader falls back to ESP32Board's ADC read of a pin this
    board doesn't wire, and the status bar, the app and telemetry show an empty cell. The
    gauge, the charger, touch and the keyboard share SDA 13 / SCL 14; a second bus or a
    second begin on those pins breaks every device on them.
    """
    out = []
    h = _cpp_code(board_h)
    cpp = _cpp_code(board)
    # What each definition must read: the gauge's cached reading, or the charger's byte.
    for sig, name, source, what in (
            (r"uint16_t\s+getBattMilliVolts\s*\(\s*\)", "getBattMilliVolts", "refreshGauge", "the gauge"),
            (r"int\s+getBattPercent\s*\(\s*\)", "getBattPercent", "refreshGauge", "the gauge"),
            (r"bool\s+isExternalPowered\s*\(\s*\)", "isExternalPowered", "externalAfterRead", "the charger")):
        if not re.search(sig + r"\s*(?:override|final)(?:\s+(?:override|final))?\s*;", h):
            out.append("TDeckProBoard.h must override %s(): without it the battery reads from a pin "
                       "this board doesn't wire" % name)
        body = _charger_body(cpp, name)
        if body is None:
            out.append("TDeckProBoard.cpp must define TDeckProBoard::%s()" % name)
        elif not re.search(r"\b%s\s*\(" % source, body):
            out.append("TDeckProBoard::%s() must read %s (%s): anything else is a guess at the "
                       "battery" % (name, what, source))
    # #2731: a charger with power that won't charge is noticed on every build, from the
    # same read, and the UI can ask. Without the override the base class answers false.
    if not re.search(r"bool\s+isChargeBlocked\s*\(\s*\)\s*(?:override|final)(?:\s+(?:override|final))?\s*;", h):
        out.append("TDeckProBoard.h must override isChargeBlocked(): without it a charger that has "
                   "power but won't charge goes unreported (#2731)")
    blocked = _charger_body(cpp, "isChargeBlocked")
    if blocked is None or not re.search(r"\bchargeBlockFeed\s*\(", blocked):
        out.append("TDeckProBoard::isChargeBlocked() must feed the charge-block detector from the "
                   "charger read (chargeBlockFeed) (#2731)")
    if not re.search(r"_gauge_bus\s*[({]\s*Wire\s*[)}]", h):
        out.append("TDeckProBoard.h must build the fuel gauge on the board's Wire (_gauge_bus(Wire)): "
                   "it shares SDA 13 / SCL 14 with the charger, touch and the keyboard")
    for where, code in (("TDeckProBoard.h", h), ("TDeckProBoard.cpp", cpp), ("Bq27220Wire.h", _cpp_code(gauge_wire))):
        if re.search(r"\bWire1\b|\bTwoWire\s*[({]|\bTwoWire\s+\w+\s*[({=;]", code):
            out.append("%s opens a second I2C controller: the gauge and charger are on the board's Wire" % where)
        if re.search(r"\b\w+\s*(?:\.|->)\s*begin\s*\(\s*(?:PIN_BOARD_SDA|13\b|\))", code):
            out.append("%s starts an I2C bus: ESP32Board::begin() has, and a second begin on the same "
                       "pins breaks every device on them" % where)
    if not re.search(r"board\.setBatteryCapacity\s*\(", _cpp_code(main)):
        out.append("main.cpp must apply the battery-capacity setting at boot (board.setBatteryCapacity): "
                   "the gauge's percentage is only right for the cell it was told about (#2312)")
    ignored = native_ignored(root_ini)
    filt = native_filter(root_ini)
    for t in BATTERY_TESTS:
        if ignored is not None and t in ignored:
            out.append("[env:native] ignores %s: CI would never run the battery tests" % t)
        if filt and t not in filt:
            out.append("[env:native]'s test_filter leaves out %s: CI would never run the battery tests" % t)
        if not (ROOT / "test" / t).is_dir():
            out.append("test/%s is missing" % t)
    return out


def failures(ini, target, board, ci, display=None, panel=None, fonts=None, uitask=None, driver=None,
             kb_driver=None, root_ini=None, board_h=None, gauge_wire=None, main=None, profile=None):
    out = target_failures(target) + board_failures(board)
    uitask = uitask if uitask is not None else UITASK.read_text()
    driver = driver if driver is not None else TOUCH_DRIVER.read_text()
    kb_driver = kb_driver if kb_driver is not None else KB_DRIVER.read_text()
    root_ini = root_ini if root_ini is not None else ROOT_INI.read_text()
    out += battery_failures(board_h if board_h is not None else BOARD_H.read_text(), board,
                            gauge_wire if gauge_wire is not None else GAUGE_WIRE.read_text(),
                            main if main is not None else MAIN.read_text(), root_ini)
    out += charger_profile_failures(board, profile if profile is not None else CHARGER_PROFILE.read_text())
    out += init_replay_failures(uitask)
    display = display if display is not None else DISPLAY.read_text()
    panel = panel if panel is not None else EINK_PANEL.read_text()
    out += hw_cs_failures(target, board, display, panel) + eink_log_failures(display)
    out += eink_panel_failures(panel)
    secs = ini_sections(ini)
    for s in (HW, DIAG, GUI_ENV, TEXT_ENV):
        if s not in secs:
            return ["[%s] is missing: this check cannot see what it is protecting" % s]
    hw, diag = secs[HW], secs[DIAG]
    out += eink_font_failures(secs[GUI_ENV], *(fonts if fonts is not None else _real_fonts()))
    out += touch_failures(secs[GUI_ENV], hw, uitask, driver)
    out += keyboard_failures(secs[GUI_ENV], uitask, kb_driver, root_ini)
    out += speed_failures(secs[GUI_ENV], root_ini)
    # Octal PSRAM needs GPIO33-37, which carry this board's SPI bus and panel.
    m = re.search(r"^\s*board_build\.arduino\.memory_type\s*=\s*(\S+)", strip_comments(hw, ";"), re.M)
    if not m or m.group(1) != "qio_qspi":
        out.append("[%s] must set board_build.arduino.memory_type = qio_qspi: the PSRAM is quad, and "
                   "GPIO33-37 are the SPI bus; got %r" % (HW, m.group(1) if m else None))
    for s, want in ENV_FLAGS.items():
        for name, value in want.items():
            if flag(secs[s], name) != value:
                out.append("[%s] must set %s=%s; got %r" % (s, name, value, flag(secs[s], name)))
    for s, body in secs.items():
        if s != GUI_ENV and has_flag(body, "PIN_SD_CS"):
            out.append("[%s] sets PIN_SD_CS: only the GUI env's radio shares the bus with the card's "
                       "driver" % s)
    if flag(secs[GUI_ENV], "PIN_SD_CS") != HW_PINS["TDECK_PRO_SD_CS"]:
        out.append("[%s] must set PIN_SD_CS=%s, the pin the board parks (TDECK_PRO_SD_CS); got %r"
                   % (GUI_ENV, HW_PINS["TDECK_PRO_SD_CS"], flag(secs[GUI_ENV], "PIN_SD_CS")))
    if not has_flag(secs[GUI_ENV], "OFFBAND_SD_DIAG_LOG"):
        out.append("[%s] must set OFFBAND_SD_DIAG_LOG: a diag image copies its log to the card" % GUI_ENV)

    for name, want in HW_PINS.items():
        if flag(hw, name) != want:
            out.append("%s must be %s (LilyGo's V1.1 schematic, #2015); got %r" % (name, want, flag(hw, name)))
    for name, want in HW_FLAGS.items():
        if flag(hw, name) != want:
            out.append("%s must be %s; got %r" % (name, want, flag(hw, name)))
    for a, b in SHARED_BUS:
        if flag(hw, a) != flag(hw, b):
            out.append("%s and %s must match: the panel and the radio are one bus" % (a, b))
    for name in DIAG_SURFACE:
        if not has_flag(diag, name):
            out.append("[%s] must set %s: it is part of the fleet diag surface" % (DIAG, name))

    envs = {s: body for s, body in secs.items() if s.startswith("env:")}
    if not envs:
        out.append("the variant defines no env: this check cannot see what it is protecting")
    in_ci = matrix_envs(ci)
    for s, body in sorted(envs.items()):
        name = s.split(":", 1)[1]
        if not name.endswith("_diag"):
            out.append("%s is not a _diag env: bring-up ships only _diag envs" % name)
        if "${%s.build_flags}" % DIAG not in strip_comments(body, ";"):
            out.append("%s must carry ${%s.build_flags}: the fleet diag surface" % (name, DIAG))
        if name not in in_ci:
            out.append("%s is not in ci.yml's build matrix" % name)
    out += lvp_failures(hw, envs, root_ini)
    return out


def _real():
    return INI.read_text(), TARGET.read_text(), BOARD.read_text(), CI.read_text()


def _fails_with(fragment, ini=None, target=None, board=None, ci=None):
    r = _real()
    got = failures(ini if ini is not None else r[0], target if target is not None else r[1],
                   board if board is not None else r[2], ci if ci is not None else r[3])
    assert any(fragment in f for f in got), "expected a failure naming %r, got %s" % (fragment, got)


def _sub(text, old, new):
    assert old in text, "sanity: %r must be in the file" % old
    return text.replace(old, new, 1)


def test_the_real_tree_passes():
    got = failures(*_real())
    assert not got, "\n".join(got)


def test_negative_a_wrong_schematic_pin_is_caught():
    _fails_with("PIN_DISPLAY_RST must be 16", ini=_sub(_real()[0], "-D PIN_DISPLAY_RST=16", "-D PIN_DISPLAY_RST=-1"))


def test_negative_the_panel_off_the_radio_bus_is_caught():
    _fails_with("one bus", ini=_sub(_real()[0], "-D PIN_DISPLAY_MOSI=33", "-D PIN_DISPLAY_MOSI=11"))


def test_negative_the_wrong_tcxo_voltage_is_caught():
    _fails_with("SX126X_DIO3_TCXO_VOLTAGE must be 2.4f",
                ini=_sub(_real()[0], "-D SX126X_DIO3_TCXO_VOLTAGE=2.4f", "-D SX126X_DIO3_TCXO_VOLTAGE=1.8f"))


def test_negative_a_diag_flag_missing_is_caught():
    _fails_with("must set OFFBAND_FORCE_CAPLOG", ini=_sub(_real()[0], "-D OFFBAND_FORCE_CAPLOG", ""))


def test_negative_the_refresh_timing_missing_is_caught():
    _fails_with("must set OFFBAND_EINK_TIMING", ini=_sub(_real()[0], "  -D OFFBAND_EINK_TIMING\n", ""))


def test_negative_a_diag_flag_only_in_a_comment_is_caught():
    _fails_with("must set OFFBAND_BOOT_BEACON",
                ini=_sub(_real()[0], "  -D OFFBAND_BOOT_BEACON", "  ; -D OFFBAND_BOOT_BEACON"))


def test_negative_an_env_without_the_diag_block_is_caught():
    _fails_with("must carry ${tdeck_pro_diag.build_flags}",
                ini=_sub(_real()[0], "  ${tdeck_pro_diag.build_flags}\n", ""))


def test_negative_a_non_diag_env_is_caught():
    _fails_with("is not a _diag env", ini=_real()[0] + "\n[env:LilyGo_TDeck_Pro_companion_radio_ble]\n"
                "extends = LilyGo_TDeck_Pro_hw\nbuild_flags =\n  ${tdeck_pro_diag.build_flags}\n")


def test_negative_dropping_the_env_from_ci_is_caught():
    _fails_with("not in ci.yml's build matrix",
                ci=_sub(_real()[3], "- LilyGo_TDeck_Pro_companion_radio_ble_diag\n", ""))


def test_negative_the_radio_on_its_own_spiclass_is_caught():
    _fails_with("second SPIClass", target=_sub(_real()[1], "extern SPIClass SPI1;", "extern SPIClass SPI1;\nstatic SPIClass spi;"))


def test_negative_the_text_radio_on_the_gui_branch_only_is_caught():
    # The GUI branch's radio must not stand in for the text build's.
    _fails_with("built on SPI1", target=_sub(_real()[1], "P_LORA_BUSY, SPI1);", "P_LORA_BUSY);"))


def test_negative_radio_init_on_another_bus_is_caught():
    _fails_with("std_init(&SPI1)", target=_sub(_real()[1], "radio.std_init(&SPI1)", "radio.std_init()"))


def test_negative_the_sd_cs_left_floating_is_caught():
    _fails_with("must drive TDECK_PRO_SD_CS high", board=_sub(_real()[2], ", TDECK_PRO_SD_CS}", "}"))


def test_negative_octal_psram_is_caught():
    _fails_with("memory_type = qio_qspi", ini=_sub(_real()[0], "board_build.arduino.memory_type = qio_qspi",
                                                    "board_build.arduino.memory_type = qio_opi"))


def test_negative_the_board_default_psram_mode_is_caught():
    _fails_with("memory_type = qio_qspi", ini=_sub(_real()[0], "board_build.arduino.memory_type = qio_qspi\n", ""))


def test_negative_the_card_driver_on_every_env_is_caught():
    _fails_with("[LilyGo_TDeck_Pro_hw] sets PIN_SD_CS", ini=_sub(
        _real()[0], "  -D TDECK_PRO_SD_CS=48\n", "  -D TDECK_PRO_SD_CS=48\n  -D PIN_SD_CS=48\n"))


def test_negative_the_card_on_another_pin_is_caught():
    _fails_with("must set PIN_SD_CS=48", ini=_sub(_real()[0], "  -D PIN_SD_CS=48\n", "  -D PIN_SD_CS=47\n"))


def test_negative_the_card_left_off_is_caught():
    _fails_with("must set PIN_SD_CS=48", ini=_sub(_real()[0], "  -D PIN_SD_CS=48\n", ""))


def test_negative_the_card_log_left_out_is_caught():
    _fails_with("must set OFFBAND_SD_DIAG_LOG", ini=_sub(_real()[0], "  -D OFFBAND_SD_DIAG_LOG\n", ""))


def test_negative_the_gui_env_on_the_tft_panel_is_caught():
    _fails_with("must set GUI_PANEL_EINK=1", ini=_sub(_real()[0], "  -D GUI_PANEL_EINK=1\n", ""))


def test_negative_the_gui_env_on_the_text_ui_is_caught():
    _fails_with("must set DISPLAY_CLASS=GuiPanel",
                ini=_sub(_real()[0], "-D DISPLAY_CLASS=GuiPanel", "-D DISPLAY_CLASS=GxEPDDisplay"))


def test_negative_dropping_the_gui_env_from_ci_is_caught():
    _fails_with("not in ci.yml's build matrix",
                ci=_sub(_real()[3], "- LilyGo_TDeck_Pro_companion_radio_ble_gui_diag\n", ""))


def _panel_fails_with(fragment, panel):
    r = _real()
    got = failures(r[0], r[1], r[2], r[3], panel=panel)
    assert any(fragment in f for f in got), "expected a failure naming %r, got %s" % (fragment, got)


def test_negative_the_gui_panel_busy_timeout_left_to_serial_is_caught():
    _panel_fails_with("BUSY timeout", _sub(EINK_PANEL.read_text(), 'mesh_log_line(MLOG_BOOT, "[gui] eink: %s gave up',
                                           'Serial.printf("[gui] eink: %s gave up'))


def test_negative_the_gui_panel_failure_without_its_reason_is_caught():
    _panel_fails_with("and why", _sub(EINK_PANEL.read_text(), "(millis() - s_start_ms), ucFaultName(s_uc.fault()),",
                                      '(millis() - s_start_ms), "failed",'))


def test_negative_the_gui_panel_unnamed_partial_is_caught():
    _panel_fails_with("start the partial refresh", _sub(EINK_PANEL.read_text(), ': "partial refresh"', ': "refresh"'))


def test_negative_the_gui_panel_untimed_refresh_is_caught():
    _panel_fails_with("time each refresh", _sub(EINK_PANEL.read_text(),
                                                "  noteRefresh(s_what, millis() - s_start_ms);\n", ""))


def test_negative_the_init_time_not_kept_is_caught():
    _panel_fails_with("keep the init time in _init_ms",
                      _sub(EINK_PANEL.read_text(), "  _init_ms = millis() - t0;\n", ""))


def test_negative_the_init_line_not_replayed_is_caught():
    r = _real()
    uit = _sub(UITASK.read_text(), "panel->replayInitTiming();", "")
    got = failures(r[0], r[1], r[2], r[3], uitask=uit)
    assert any("replayInitTiming() after LVGL starts" in f for f in got), got


def test_negative_hardware_cs_in_the_gui_panel_is_caught():
    _panel_fails_with("hardware chip-select", _sub(EINK_PANEL.read_text(), "    pinMode(PIN_DISPLAY_CS, OUTPUT);\n",
                                                   "    SPI1.setHwCs(true);\n    pinMode(PIN_DISPLAY_CS, OUTPUT);\n"))


def test_negative_the_radio_left_unpowered_is_caught():
    _fails_with("must drive P_LORA_EN high",
                board=_sub(_real()[2], "digitalWrite(P_LORA_EN, HIGH);", "digitalWrite(P_LORA_EN, LOW);"))


def test_negative_hardware_cs_on_the_shared_bus_is_caught():
    disp = _sub(DISPLAY.read_text(), "  display.init(115200, true, 2, false);",
                "  SPI1.setHwCs(true);\n  display.init(115200, true, 2, false);")
    r = _real()
    got = failures(r[0], r[1], r[2], r[3], display=disp)
    assert any("hardware chip-select" in f for f in got), got


def test_negative_a_busy_timeout_left_to_serial_is_caught():
    disp = DISPLAY.read_text().replace('MESH_DEBUG_PRINTLN("eink: BUSY timeout', 'Serial.printf("eink: BUSY timeout')
    r = _real()
    got = failures(r[0], r[1], r[2], r[3], display=disp)
    assert any("a BUSY timeout" in f for f in got), got


def _fonts_fail_with(fragment, ini=None, fonts=None):
    r = _real()
    got = failures(ini if ini is not None else r[0], r[1], r[2], r[3], fonts=fonts)
    assert any(fragment in f for f in got), "expected a failure naming %r, got %s" % (fragment, got)


def test_negative_the_gui_env_on_the_color_fonts_is_caught():
    ini = _sub(_real()[0], "+<helpers/gui/fonts_eink/*.c>", "+<helpers/gui/fonts/*.c>")
    _fonts_fail_with("must build +<helpers/gui/fonts_eink/*.c>", ini=ini)
    _fonts_fail_with("anti-aliased fonts lose strokes", ini=ini)


def test_negative_a_4bpp_font_in_the_eink_set_is_caught():
    color, eink = _real_fonts()
    eink = dict(eink)
    eink["ob_font_label_9.c"] = eink["ob_font_label_9.c"].replace(" * Bpp: 1", " * Bpp: 4")
    _fonts_fail_with("ob_font_label_9.c is not 1 bpp", fonts=(color, eink))


def test_negative_the_condensed_9px_label_is_caught():
    color, eink = _real_fonts()
    eink = dict(eink)
    eink["ob_font_label_9.c"] = (eink["ob_font_label_9.c"].replace("BarlowSemiCondensed-Medium.ttf",
                                                                  "BarlowCondensed-Regular.ttf")
                                 .replace(" * Size: 10 px", " * Size: 9 px"))
    _fonts_fail_with("must be Barlow Semi Condensed Medium at 10 px", fonts=(color, eink))


def test_negative_a_font_missing_from_the_eink_set_is_caught():
    color, eink = _real_fonts()
    eink = {k: v for k, v in eink.items() if k != "ob_font_clock_46.c"}
    _fonts_fail_with("missing ['ob_font_clock_46.c']", fonts=(color, eink))


def _touch_fails_with(fragment, ini=None, uitask=None, driver=None):
    r = _real()
    got = failures(ini if ini is not None else r[0], r[1], r[2], r[3], uitask=uitask, driver=driver)
    assert any(fragment in f for f in got), "expected a failure naming %r, got %s" % (fragment, got)


def test_negative_the_touch_driver_not_selected_is_caught():
    _touch_fails_with("must set TOUCH_CST66XX", ini=_sub(_real()[0], "  -D TOUCH_CST66XX\n", ""))


def test_negative_a_second_touch_driver_is_caught():
    _touch_fails_with("sets TOUCH_GT911 as well",
                      ini=_sub(_real()[0], "  -D TOUCH_CST66XX\n", "  -D TOUCH_CST66XX\n  -D TOUCH_GT911\n"))


def test_negative_the_wrong_touch_int_pin_is_caught():
    _touch_fails_with("must set PIN_TOUCH_INT=12", ini=_sub(_real()[0], "-D PIN_TOUCH_INT=12", "-D PIN_TOUCH_INT=15"))


def test_negative_the_touch_reset_missing_is_caught():
    _touch_fails_with("must set PIN_TOUCH_RST=38", ini=_sub(_real()[0], "  -D PIN_TOUCH_RST=38\n", ""))


def test_negative_touch_off_the_board_bus_is_caught():
    _touch_fails_with("must set PIN_TOUCH_SDA to PIN_BOARD_SDA",
                      ini=_sub(_real()[0], "-D PIN_TOUCH_SDA=13", "-D PIN_TOUCH_SDA=18"))


def test_negative_touch_bus_pins_missing_is_caught():
    _touch_fails_with("must set PIN_TOUCH_SCL to PIN_BOARD_SCL", ini=_sub(_real()[0], "  -D PIN_TOUCH_SCL=14\n", ""))


def test_negative_the_driver_on_a_second_wire_is_caught():
    _touch_fails_with("on the board's Wire",
                      uitask=_sub(UITASK.read_text(), "Cst66xxTouch s_touch(Wire);", "Cst66xxTouch s_touch(Wire1);"))


def test_negative_the_driver_starting_the_bus_is_caught():
    _touch_fails_with("starts the I2C bus", driver=_sub(TOUCH_DRIVER.read_text(), "  _present = false;\n",
                                                        "  _present = false;\n  _wire.begin(13, 14);\n"))


def _kb_fails_with(fragment, ini=None, uitask=None, kb_driver=None, root_ini=None):
    r = _real()
    got = failures(ini if ini is not None else r[0], r[1], r[2], r[3], uitask=uitask, kb_driver=kb_driver,
                   root_ini=root_ini)
    assert any(fragment in f for f in got), "expected a failure naming %r, got %s" % (fragment, got)


def test_negative_the_keyboard_not_selected_is_caught():
    _kb_fails_with("must set TDECK_PRO_KEYBOARD", ini=_sub(_real()[0], "  -D TDECK_PRO_KEYBOARD\n", ""))


def test_negative_the_tdeck_keyboard_on_the_fuel_gauge_address_is_caught():
    _kb_fails_with("this board's fuel gauge",
                   ini=_sub(_real()[0], "  -D TDECK_PRO_KEYBOARD\n", "  -D TDECK_PRO_KEYBOARD\n  -D TDECK_KEYBOARD=1\n"))


def test_negative_the_wrong_keyboard_int_pin_is_caught():
    _fails_with("PIN_KEYBOARD_INT must be 15", ini=_sub(_real()[0], "-D PIN_KEYBOARD_INT=15", "-D PIN_KEYBOARD_INT=12"))


def test_negative_the_keyboard_on_a_second_wire_is_caught():
    _kb_fails_with("on the board's Wire with its INT", uitask=_sub(
        UITASK.read_text(), "Tca8418Keyboard s_keyboard(Wire, PIN_KEYBOARD_INT, PIN_KEYBOARD_LED);",
        "Tca8418Keyboard s_keyboard(Wire1, PIN_KEYBOARD_INT, PIN_KEYBOARD_LED);"))


def test_negative_the_keyboard_not_drained_in_a_refresh_is_caught():
    _kb_fails_with("during a refresh", uitask=_sub(UITASK.read_text(), "lvglSetBusyClient([]() { s_keyboard.service(); });", ""))


def test_negative_a_repeat_that_becomes_back_is_caught():
    _kb_fails_with("drop a Backspace repeat", uitask=_sub(UITASK.read_text(), "      if (repeat) continue;\n", ""))


def test_negative_the_tapped_shift_not_passed_is_caught():
    _kb_fails_with("tapped Shift to typeKey", uitask=_sub(UITASK.read_text(), "_shell.typeKey(k, char(b), tapped_shift)",
                                                          "_shell.typeKey(k, char(b))"))


def test_negative_sentence_caps_not_turned_on_is_caught():
    _kb_fails_with("turn on sentence capitals", uitask=_sub(UITASK.read_text(),
                                                            "  _shell.setKeyboardSentenceCaps(true);\n", ""))


def test_negative_the_keyboard_driver_starting_the_bus_is_caught():
    _kb_fails_with("Tca8418Keyboard.cpp starts the I2C bus", kb_driver=_sub(
        KB_DRIVER.read_text(), "  if (!_presence.probe(_wire)) return false;\n",
        "  _wire.begin(13, 14);\n  if (!_presence.probe(_wire)) return false;\n"))


def test_negative_the_key_map_tests_ignored_is_caught():
    root = ROOT_INI.read_text()
    _kb_fails_with("never run the key-map tests",
                   root_ini=_sub(root, "test_ignore = test_kiss_modem,", "test_ignore = test_kiss_modem, test_tdeck_pro_keys,"))


def test_negative_the_key_map_tests_ignored_on_a_continuation_line_is_caught():
    root = ROOT_INI.read_text()
    _kb_fails_with("never run the key-map tests",
                   root_ini=_sub(root, "test_ignore = test_kiss_modem,", "test_ignore =\n  test_tdeck_pro_keys\n  test_kiss_modem,"))


def _batt_fails_with(fragment, board=None, board_h=None, gauge_wire=None, main=None, root_ini=None, profile=None):
    r = _real()
    got = failures(r[0], r[1], board if board is not None else r[2], r[3], root_ini=root_ini,
                   board_h=board_h, gauge_wire=gauge_wire, main=main, profile=profile)
    assert any(fragment in f for f in got), "expected a failure naming %r, got %s" % (fragment, got)


def test_negative_the_battery_override_dropped_is_caught():
    _batt_fails_with("must override getBattMilliVolts()", board_h=_sub(
        BOARD_H.read_text(), "  uint16_t getBattMilliVolts() override;\n", ""))


def test_negative_the_external_power_definition_dropped_is_caught():
    cpp = BOARD.read_text()
    start = cpp.index("bool TDeckProBoard::isExternalPowered() {")
    _batt_fails_with("must define TDeckProBoard::isExternalPowered()", board=cpp[:start])


def test_negative_the_percent_override_dropped_is_caught():
    _batt_fails_with("must override getBattPercent()", board_h=_sub(
        BOARD_H.read_text(), "  int getBattPercent() override;\n", ""))


def test_negative_the_gauge_on_a_second_wire_is_caught():
    _batt_fails_with("on the board's Wire (_gauge_bus(Wire))", board_h=_sub(
        BOARD_H.read_text(), "_gauge_bus(Wire)", "_gauge_bus(Wire1)"))


def test_negative_the_charger_on_a_second_controller_is_caught():
    _batt_fails_with("TDeckProBoard.cpp opens a second I2C controller", board=_sub(
        BOARD.read_text(), "Wire.beginTransmission(kChargerAddr);", "Wire1.beginTransmission(kChargerAddr);"))


def test_negative_a_new_twowire_in_the_board_is_caught():
    _batt_fails_with("TDeckProBoard.h opens a second I2C controller", board_h=_sub(
        BOARD_H.read_text(), "  offband::power::Bq27220 _gauge;\n",
        "  offband::power::Bq27220 _gauge;\n  TwoWire _bus2 = TwoWire(1);\n"))


def test_negative_the_gauge_bus_starting_the_bus_is_caught():
    _batt_fails_with("Bq27220Wire.h starts an I2C bus", gauge_wire=_sub(
        GAUGE_WIRE.read_text(), "    _wire.beginTransmission(_addr);", "    _wire.begin(13, 14);\n    _wire.beginTransmission(_addr);"))


def test_negative_the_capacity_not_applied_at_boot_is_caught():
    _batt_fails_with("apply the battery-capacity setting at boot", main=_sub(
        MAIN.read_text(), "board.setBatteryCapacity(", "board.getStockBatteryCapacity() + ("))


def test_negative_the_battery_tests_ignored_is_caught():
    root = ROOT_INI.read_text()
    _batt_fails_with("never run the battery tests",
                     root_ini=_sub(root, "test_ignore = test_kiss_modem,", "test_ignore = test_kiss_modem, test_bq27220,"))


def test_negative_the_override_hidden_in_a_block_comment_is_caught():
    _batt_fails_with("must override getBattMilliVolts()", board_h=_sub(
        BOARD_H.read_text(), "  uint16_t getBattMilliVolts() override;\n", "  /* uint16_t getBattMilliVolts() override; */\n"))


def test_negative_a_constant_battery_reading_is_caught():
    cpp = BOARD.read_text()
    start = cpp.index("uint16_t TDeckProBoard::getBattMilliVolts() {")
    end = cpp.index("\n}\n", start) + 3
    _batt_fails_with("getBattMilliVolts() must read the gauge",
                     board=cpp[:start] + "uint16_t TDeckProBoard::getBattMilliVolts() {\n  return 3700;\n}\n" + cpp[end:])


def test_negative_external_power_not_from_the_charger_is_caught():
    cpp = BOARD.read_text()
    _batt_fails_with("isExternalPowered() must read the charger",
                     board=_sub(cpp, "_ext = externalAfterRead(ok, ok ? r[kChargerRegStatus] : 0, _ext, _ext_fails);",
                                "_ext = true;"))


def test_negative_the_charge_block_override_dropped_is_caught():
    _batt_fails_with("must override isChargeBlocked()", board_h=_sub(
        BOARD_H.read_text(), "  bool isChargeBlocked() override;\n", ""))


def test_negative_the_charge_block_detector_not_fed_is_caught():
    cpp = BOARD.read_text()
    _batt_fails_with("must feed the charge-block detector", board=_sub(
        cpp, "chargeBlockFeed(_chg_block, ok,", "ChargeBlockEvent::None; (void)(_chg_block, ok,"))


def test_negative_the_charger_read_dropped_from_the_shared_refresh_is_caught():
    cpp = BOARD.read_text()
    _batt_fails_with("isExternalPowered() must read the charger", board=_sub(
        cpp, "  refreshCharger();\n  return _ext;", "  return _ext;"))


def test_negative_a_brace_initialized_second_bus_started_is_caught():
    cpp = BOARD.read_text() + "\nTwoWire s_bus2{1};\nvoid startBus2() {\n  s_bus2.begin(13, 14);\n}\n"
    got = failures(*_real()[:2], cpp, _real()[3])
    assert any("TDeckProBoard.cpp opens a second I2C controller" in f for f in got), got
    assert any("TDeckProBoard.cpp starts an I2C bus" in f for f in got), got


def test_negative_a_test_filter_leaving_out_the_battery_tests_is_caught():
    root = ROOT_INI.read_text()
    _batt_fails_with("test_filter leaves out test_bq27220",
                     root_ini=_sub(root, "test_ignore = test_kiss_modem,", "test_filter = test_tdeck_pro_keys\ntest_ignore = test_kiss_modem,"))


def test_negative_the_gui_env_without_the_speed_set_is_caught():
    _kb_fails_with("must carry ${gui_eink_speed.build_flags}",
                   ini=_sub(_real()[0], "  ${gui_eink_speed.build_flags}\n", ""))


def test_negative_the_speed_set_only_in_a_comment_is_caught():
    _kb_fails_with("must carry ${gui_eink_speed.build_flags}",
                   ini=_sub(_real()[0], "  ${gui_eink_speed.build_flags}\n", "  ; ${gui_eink_speed.build_flags}\n"))


def test_negative_a_flag_dropped_from_the_speed_set_is_caught():
    root = ROOT_INI.read_text()
    _kb_fails_with("[gui_eink_speed] must set GUI_OPT_LAZY", root_ini=_sub(root, "  -D GUI_OPT_LAZY\n", ""))


def test_negative_the_speed_section_renamed_is_caught():
    root = ROOT_INI.read_text()
    _kb_fails_with("has no [gui_eink_speed]", root_ini=_sub(root, "[gui_eink_speed]", "[gui_eink_fast]"))


def test_negative_a_host_test_without_the_speed_set_is_caught():
    root = ROOT_INI.read_text()
    shipped = "  -I examples/companion_radio/ui-gui\n  ${gui_eink_speed.build_flags}   ; as the T-Deck Pro ships it (#2168)\ntest_build_src = yes\ntest_filter = test_gui_lock"
    _kb_fails_with("[env:native_gui_lock] must carry",
                   root_ini=_sub(root, shipped, shipped.replace("  ${gui_eink_speed.build_flags}   ; as the T-Deck Pro ships it (#2168)\n", "")))


def test_prose_and_brace_init_are_not_flagged():
    h = _sub(BOARD_H.read_text(), "_gauge_bus(Wire)", "_gauge_bus{Wire}")
    h = _sub(h, "  offband::power::Bq27220 _gauge;\n",
             "  offband::power::Bq27220 _gauge;\n  /* never Wire1, never Wire.begin(13, 14) */\n  // nor TwoWire(1)\n")
    got = battery_failures(h, BOARD.read_text(), GAUGE_WIRE.read_text(), MAIN.read_text(), ROOT_INI.read_text())
    assert not got, got


def test_negative_the_boot_profile_write_dropped_is_caught():
    _batt_fails_with("must write the charge profile", board=_sub(
        BOARD.read_text(), '_chg_failed = applyChargerProfile(r, "boot") != 0;', "_chg_failed = false;"))


def test_negative_the_profile_restore_dropped_is_caught():
    _batt_fails_with("must restore the charge profile", board=_sub(
        BOARD.read_text(), '_chg_failed = applyChargerProfile(r, "restored") != 0;', "_chg_failed = false;"))


def test_negative_a_restore_that_never_checks_is_caught():
    _batt_fails_with("must restore the charge profile", board=_sub(
        BOARD.read_text(), "if (chargerProfileMismatch(kTDeckProChargerProfile, r, kProfileSpan) &&",
        "if (true &&"))


def test_negative_another_profile_written_is_caught():
    _batt_fails_with("must encode kTDeckProChargerProfile", board=_sub(
        BOARD.read_text(), "encodeChargerProfile(kTDeckProChargerProfile, vals)",
        "encodeChargerProfile(ChargerProfile{1000, 3300, 2048, 128, 128, 4208}, vals)"))


def test_negative_a_drifted_profile_value_is_caught():
    _batt_fails_with("kTDeckProChargerProfile must be", profile=_sub(
        CHARGER_PROFILE.read_text(), "    512,   // fast charge, mA", "    2048,  // fast charge, mA"))


def test_negative_the_watchdog_left_on_is_caught():
    _batt_fails_with("turns the charger's watchdog on", profile=_sub(
        CHARGER_PROFILE.read_text(), "kReg07Fixed = 0x8D;", "kReg07Fixed = 0x9D;"))


def test_negative_a_profile_value_as_an_expression_is_caught():
    _batt_fails_with("in plain literals", profile=_sub(
        CHARGER_PROFILE.read_text(), "    512,   // fast charge, mA", "    256 * 2,   // fast charge, mA"))


def test_negative_a_shadowing_profile_in_the_board_is_caught():
    _batt_fails_with("defines its own kTDeckProChargerProfile", board=_sub(
        BOARD.read_text(), "namespace {\n", "namespace {\nconstexpr offband::power::ChargerProfile "
        "kTDeckProChargerProfile = {1000, 3300, 2048, 128, 128, 4208};\n"))


def test_negative_the_watchdog_hidden_in_an_expression_is_caught():
    _batt_fails_with("as one literal", profile=_sub(
        CHARGER_PROFILE.read_text(), "kReg07Fixed = 0x8D;", "kReg07Fixed = 0x8D | (1 << 4);"))


def test_a_binary_reg07_literal_is_read():
    prof = _sub(CHARGER_PROFILE.read_text(), "kReg07Fixed = 0x8D;", "kReg07Fixed = 0b10001101;")
    assert not charger_profile_failures(BOARD.read_text(), prof)


def test_negative_the_profile_tests_ignored_is_caught():
    root = ROOT_INI.read_text()
    _batt_fails_with("ignores test_charger_profile",
                     root_ini=_sub(root, "test_ignore = test_kiss_modem,", "test_ignore = test_charger_profile, test_kiss_modem,"))


def _lvp_fails_with(fragment, ini):
    got = failures(ini, *_real()[1:])
    assert any(fragment in f for f in got), "expected a failure naming %r, got %s" % (fragment, got)


def test_negative_the_cutoff_drifting_from_the_sleep_line_is_caught():
    ini = _sub(_real()[0], "  -D AUTO_SHUTDOWN_MILLIVOLTS=3400\n", "  -D AUTO_SHUTDOWN_MILLIVOLTS=3300\n")
    _lvp_fails_with("have drifted", ini)
    _lvp_fails_with("must set AUTO_SHUTDOWN_MILLIVOLTS=3400", ini)


def test_negative_one_env_overriding_the_sleep_line_is_caught():
    ini = _sub(_real()[0], "  -D OFFLINE_QUEUE_SIZE=256\nbuild_src_filter = ${LilyGo_TDeck_Pro_hw.build_src_filter}\n"
               "  +<helpers/ui/GxEPDDisplay.cpp>",
               "  -D OFFLINE_QUEUE_SIZE=256\n  -D DEFAULT_SAFE_BOOT_SLEEP_MV=3200\n"
               "build_src_filter = ${LilyGo_TDeck_Pro_hw.build_src_filter}\n  +<helpers/ui/GxEPDDisplay.cpp>")
    _lvp_fails_with("LilyGo_TDeck_Pro_companion_radio_ble_diag: the cutoff (3400), SafeBoot's sleep line (3200)", ini)


def test_negative_the_wake_line_at_the_sleep_line_is_caught():
    _lvp_fails_with("have drifted", _sub(_real()[0], "  -D DEFAULT_SAFE_BOOT_WAKE_MV=3700\n",
                                         "  -D DEFAULT_SAFE_BOOT_WAKE_MV=3400\n"))


def test_negative_the_cutoff_missing_is_caught():
    _lvp_fails_with("must set AUTO_SHUTDOWN_MILLIVOLTS=3400",
                    _sub(_real()[0], "  -D AUTO_SHUTDOWN_MILLIVOLTS=3400\n", ""))


def test_negative_the_cutoff_undefined_in_an_env_is_caught():
    ini = _sub(_real()[0], "  -D OFFBAND_GUI=1\n", "  -D OFFBAND_GUI=1\n  -U AUTO_SHUTDOWN_MILLIVOLTS\n")
    _lvp_fails_with("undefines AUTO_SHUTDOWN_MILLIVOLTS", ini)


def test_negative_safeboot_without_the_gauge_is_caught():
    _lvp_fails_with("must set SAFEBOOT_GAUGE_BQ27220", _sub(
        _real()[0], "  -D SAFEBOOT_GAUGE_BQ27220=1   ; no Vbat divider: SafeBoot reads the BQ27220 (#2564)\n", ""))


_CHARGER_LINE = ("  -D SAFEBOOT_CHARGER_BQ25896=1 ; on external power SafeBoot boots a low cell instead of "
                 "holding it asleep (#2730)\n")


def test_negative_safeboot_without_the_charger_check_is_caught():
    _lvp_fails_with("must set SAFEBOOT_CHARGER_BQ25896", _sub(_real()[0], _CHARGER_LINE, ""))


def test_negative_safeboot_charger_check_undefined_is_caught():
    _lvp_fails_with("must set SAFEBOOT_CHARGER_BQ25896", _sub(
        _real()[0], "  -D OFFBAND_GUI=1\n", "  -D OFFBAND_GUI=1\n  -U SAFEBOOT_CHARGER_BQ25896\n"))


_HOLD_LINE = "  -D SAFEBOOT_HOLD_OFF_PINS=PIN_MODEM_EN,PIN_KEYBOARD_LED,PIN_DISPLAY_FRONTLIGHT,P_LORA_EN\n"


def test_negative_safeboot_without_the_power_hold_is_caught():
    _lvp_fails_with("must list PIN_MODEM_EN", _sub(_real()[0], _HOLD_LINE, ""))


def test_negative_the_modem_missing_from_the_power_hold_is_caught():
    ini = _sub(_real()[0], _HOLD_LINE,
               "  -D SAFEBOOT_HOLD_OFF_PINS=PIN_KEYBOARD_LED,PIN_DISPLAY_FRONTLIGHT,P_LORA_EN\n")
    _lvp_fails_with("must list PIN_MODEM_EN", ini)
    got = failures(ini, *_real()[1:])
    assert not any("must list PIN_KEYBOARD_LED" in f for f in got), got


def test_negative_safeboot_without_the_eink_screen_is_caught():
    _lvp_fails_with("must set SAFEBOOT_EINK_SCREEN",
                    _sub(_real()[0], "  -D SAFEBOOT_EINK_SCREEN=1\n", ""))


def test_negative_the_cutoff_without_the_safeboot_handoff_is_caught():
    _lvp_fails_with("must set OFFBAND_CUTOFF_TO_SAFEBOOT",
                    _sub(_real()[0], "  -D OFFBAND_CUTOFF_TO_SAFEBOOT=1\n", ""))


def test_negative_the_card_left_selected_while_safeboot_draws_is_caught():
    ini = _sub(_real()[0], "  -D SAFEBOOT_EINK_DESELECT_PINS=P_LORA_NSS,TDECK_PRO_SD_CS\n",
               "  -D SAFEBOOT_EINK_DESELECT_PINS=P_LORA_NSS\n")
    _lvp_fails_with("must list TDECK_PRO_SD_CS", ini)
    got = failures(ini, *_real()[1:])
    assert not any("must list P_LORA_NSS" in f for f in got), got


def test_negative_safeboot_disabled_is_caught():
    _lvp_fails_with("sets SAFE_BOOT_DISABLED", _sub(
        _real()[0], "  -D OFFBAND_GUI=1\n", "  -D OFFBAND_GUI=1\n  -D SAFE_BOOT_DISABLED\n"))


def test_negative_the_lvp_tests_ignored_is_caught():
    root = ROOT_INI.read_text()
    for t in LVP_TESTS:
        got = failures(*_real(), root_ini=_sub(root, "test_ignore = test_kiss_modem,",
                                               "test_ignore = %s, test_kiss_modem," % t))
        assert any("ignores %s" % t in f for f in got), (t, got)


def test_negative_a_test_filter_leaving_out_the_lvp_tests_is_caught():
    root = ROOT_INI.read_text()
    got = failures(*_real(), root_ini=_sub(root, "test_ignore = test_kiss_modem,",
                                           "test_filter = test_tdeck_pro_keys\ntest_ignore = test_kiss_modem,"))
    for t in LVP_TESTS:
        assert any("test_filter leaves out %s" % t in f for f in got), (t, got)


def test_negative_the_gauge_flag_undefined_in_an_env_is_caught():
    _lvp_fails_with("must set SAFEBOOT_GAUGE_BQ27220", _sub(
        _real()[0], "  -D OFFBAND_GUI=1\n", "  -D OFFBAND_GUI=1\n  -U SAFEBOOT_GAUGE_BQ27220\n"))


def test_negative_safeboot_disabled_without_a_space_is_caught():
    _lvp_fails_with("sets SAFE_BOOT_DISABLED", _sub(
        _real()[0], "  -D OFFBAND_GUI=1\n", "  -D OFFBAND_GUI=1\n  -DSAFE_BOOT_DISABLED\n"))


def test_negative_build_unflags_removing_the_cutoff_is_caught():
    _lvp_fails_with("build_unflags removes AUTO_SHUTDOWN_MILLIVOLTS", _sub(
        _real()[0], "build_src_filter = ${LilyGo_TDeck_Pro_hw.build_src_filter}\n  +<helpers/gui/*.cpp>",
        "build_unflags = -D AUTO_SHUTDOWN_MILLIVOLTS=3400\n"
        "build_src_filter = ${LilyGo_TDeck_Pro_hw.build_src_filter}\n  +<helpers/gui/*.cpp>"))


def test_negative_a_header_redefining_the_cutoff_is_caught():
    secs = ini_sections(_real()[0])
    envs = {s: b for s, b in secs.items() if s.startswith("env:")}
    got = lvp_failures(secs[HW], envs, ROOT_INI.read_text(),
                       headers=[("variant.h", "#undef AUTO_SHUTDOWN_MILLIVOLTS\n#define AUTO_SHUTDOWN_MILLIVOLTS 3000\n")])
    assert any("variant.h defines or undefines AUTO_SHUTDOWN_MILLIVOLTS" in f for f in got), got


def test_the_real_variant_headers_pass_the_lvp_check():
    secs = ini_sections(_real()[0])
    envs = {s: b for s, b in secs.items() if s.startswith("env:")}
    assert VARIANT_HEADERS, "the variant has no headers: this check cannot see what it is protecting"
    assert not lvp_failures(secs[HW], envs, ROOT_INI.read_text())


def test_negative_a_renamed_section_is_not_a_silent_pass():
    _fails_with("is missing", ini=_sub(_real()[0], "[LilyGo_TDeck_Pro_hw]", "[LilyGo_TDeckPro_hw]"))


if __name__ == "__main__":
    n_fail = 0
    for name, fn in sorted(globals().items()):
        if name.startswith("test_") and callable(fn):
            try:
                fn()
                print("PASS %s" % name)
            except AssertionError as e:
                n_fail += 1
                print("FAIL %s: %s" % (name, e))
    print("\n%d failure(s)" % n_fail)
    sys.exit(1 if n_fail else 0)
