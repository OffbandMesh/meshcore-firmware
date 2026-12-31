"""T-Deck Pro GUI build: panel, card and radio on one bus under ESP-IDF's lock (#2674, A2 #2714).

The T-Deck Pro's e-paper panel (CS 34), SX1262 (CS 3) and micro-SD (CS 48) share one
SPI bus: SCK 36, MOSI 33, MISO 47. The card's driver (SdCard.cpp) runs on ESP-IDF's
spi_master, on SPI2_HOST. Arduino-ESP32's SPIClass writes the same peripheral's
registers directly, outside the bus lock, so a SPIClass begun on these pins and an
ESP-IDF device on SPI2 corrupt each other's transfers. The owner ruled the fix on
2026-12-26 (plan §9 choice 1): all three devices go through ESP-IDF's bus lock, the
same model as the color T-Deck (Epic J #1434). This check is that rule for the GUI env:

    1. the GUI env sets PIN_SD_CS=48, the card's chip select, and only the GUI env
       does: the text UI env stays as it is (plan §9 choice 4). It is the same GPIO
       as TDECK_PRO_SD_CS, which the board drives high at boot: were they to differ,
       the card would be selected while another device talks
    2. target.cpp builds the GUI radio on EspSharedSpiHal on SPI2_HOST, and
       radio_init() calls std_init(nullptr) in the GUI build, since std_init(&spi)
       begins an Arduino SPIClass
    3. no source the GUI env builds begins an Arduino SPIClass, and the panel driver
       does not use GxEPD2, whose transfers go through one

The tree has passed since Epics B and C (#2699, #2700), and ci-green runs this check.

Out of scope: SafeBoot's low-battery screen (#2648). It runs GxEPD2 on Arduino SPI
before board.begin(), with the radio and card deselected, then deep-sleeps; nothing
on ESP-IDF's side of the bus exists yet. Plan §2.

Run: python scripts/check_tdeck_pro_shared_bus.py   (exit 1 with a list on failure)
"""
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_r8_tft_gui_env import flag, ini_sections, strip_comments  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
VARIANT = ROOT / "variants" / "lilygo_tdeck_pro"
INI = VARIANT / "platformio.ini"
TARGET = VARIANT / "target.cpp"
BOARD = VARIANT / "TDeckProBoard.cpp"
PANEL = ROOT / "src" / "helpers" / "gui" / "hw" / "EinkPanel.cpp"

HW = "LilyGo_TDeck_Pro_hw"
GUI_ENV = "env:LilyGo_TDeck_Pro_companion_radio_ble_gui_diag"
TEXT_ENV = "env:LilyGo_TDeck_Pro_companion_radio_ble_diag"
CARD_CS = "48"   # LilyGo's V1.1 schematic (#2015); TDECK_PRO_SD_CS in [LilyGo_TDeck_Pro_hw]

# Arduino-ESP32's own SPIClass instances, which a source can begin without declaring.
ARDUINO_SPI_NAMES = ("SPI", "SPI1", "SPI2", "SPI3")
# The opening line of a GUI branch: `#ifdef OFFBAND_GUI`, `#if defined(OFFBAND_GUI)`,
# `#if OFFBAND_GUI`, each possibly `&& ...`. Not `#ifndef` and not `!defined(...)`.
GUI_OPEN = re.compile(r"^\s*#\s*(?:ifdef\s+OFFBAND_GUI\b|if\s+(?:defined\s*\(\s*OFFBAND_GUI\s*\)|OFFBAND_GUI\b))")
PP_OPEN = re.compile(r"^\s*#\s*if(?:n?def)?\b")
PP_MID = re.compile(r"^\s*#\s*(?:elif|else)\b")
PP_CLOSE = re.compile(r"^\s*#\s*endif\b")


def gui_branches(code):
    """The body of every OFFBAND_GUI branch, up to its own #elif, #else or #endif.

    Nesting is counted, so an #if ... #endif inside the branch stays in it.
    """
    lines = code.splitlines()
    out = []
    for i, line in enumerate(lines):
        if not GUI_OPEN.match(line):
            continue
        depth, body = 0, []
        for inner in lines[i + 1:]:
            if PP_OPEN.match(inner):
                depth += 1
            elif PP_CLOSE.match(inner):
                if depth == 0:
                    break
                depth -= 1
            elif PP_MID.match(inner) and depth == 0:
                break
            body.append(inner)
        out.append("\n".join(body))
    return out


def gui_radio_branch(target):
    """The OFFBAND_GUI branch of target.cpp that builds the radio's Module, or None.

    radio_init() has its own OFFBAND_GUI branch; only the one constructing a Module
    counts here.
    """
    for body in gui_branches(strip_comments(target, "//")):
        if "Module(" in body:
            return body
    return None


def spi_begins(code):
    """Each `name.begin(` on an SPIClass: Arduino's own, or one the source declares."""
    names = set(ARDUINO_SPI_NAMES)
    names.update(re.findall(r"\bSPIClass\s*\*?\s*(\w+)\s*[(=;]", code))
    names.discard("SPIClass")
    return sorted(n for n in names if re.search(r"\b%s\s*(?:\.|->)\s*begin\s*\(" % re.escape(n), code))


def card_failures(ini):
    secs = ini_sections(ini)
    out = []
    for name in (HW, GUI_ENV, TEXT_ENV):
        if name not in secs:
            out.append("[%s] is missing from platformio.ini: the check cannot read it" % name)
    if out:
        return out
    got = flag(secs[GUI_ENV], "PIN_SD_CS")
    if got is None:
        out.append("the GUI env must set PIN_SD_CS=%s: without it the card driver is not built" % CARD_CS)
    elif got != CARD_CS:
        out.append("the GUI env sets PIN_SD_CS=%s; the card's chip select is GPIO %s" % (got, CARD_CS))
    parked = flag(secs[HW], "TDECK_PRO_SD_CS")
    if got is not None and parked != got:
        out.append("[%s] parks TDECK_PRO_SD_CS=%s at boot but the GUI env's card is on PIN_SD_CS=%s: "
                   "they must be the same GPIO" % (HW, parked, got))
    for name, body in secs.items():
        if name != GUI_ENV and flag(body, "PIN_SD_CS") is not None:
            out.append("[%s] sets PIN_SD_CS: only the GUI env joins the card to the bus "
                       "(the text UI env stays as it is, plan §9 choice 4)" % name)
    return out


def radio_failures(target):
    out = []
    branch = gui_radio_branch(target)
    if branch is None:
        out.append("target.cpp has no OFFBAND_GUI radio branch: the GUI radio would stay on an "
                   "Arduino SPIClass, outside ESP-IDF's bus lock")
    else:
        if not re.search(r"\bEspSharedSpiHal\s+\w+\s*\(\s*\w+\s*,\s*SPI2_HOST\b", branch):
            out.append("the GUI radio must use EspSharedSpiHal on SPI2_HOST, the card's bus")
        if not re.search(r"new\s+Module\(\s*&\w+", branch):
            out.append("the GUI radio's Module must be built on the shared-bus HAL")
    branches = gui_branches(strip_comments(target, "//"))
    std_init = r"\bradio\.std_init\(\s*([^)]*?)\s*\)"
    calls = [arg for body in branches for arg in re.findall(std_init, body)]
    if "nullptr" not in calls or any(arg != "nullptr" for arg in calls):
        out.append("radio_init must call std_init(nullptr) in the GUI build: std_init(&spi) "
                   "begins an Arduino SPIClass")
    return out


def arduino_spi_failures(target, board, panel):
    out = []
    sources = (("EinkPanel.cpp", strip_comments(panel, "//")),
               ("TDeckProBoard.cpp", strip_comments(board, "//")),
               ("target.cpp's GUI radio branch", gui_radio_branch(target) or ""))
    for where, code in sources:
        for name in spi_begins(code):
            out.append("%s begins the Arduino SPIClass %s: it writes the bus outside ESP-IDF's lock"
                       % (where, name))
    if re.search(r"#\s*include\s*[<\"]GxEPD2", sources[0][1]):
        out.append("EinkPanel.cpp uses GxEPD2: its transfers go through an Arduino SPIClass")
    return out


def failures(ini, target, board, panel):
    return card_failures(ini) + radio_failures(target) + arduino_spi_failures(target, board, panel)


def real_failures():
    return failures(INI.read_text(encoding="utf-8"), TARGET.read_text(encoding="utf-8"),
                    BOARD.read_text(encoding="utf-8"), PANEL.read_text(encoding="utf-8"))


if __name__ == "__main__":
    got = real_failures()
    for f in got:
        print("FAIL %s" % f)
    print("%d failure(s)" % len(got))
    sys.exit(1 if got else 0)
