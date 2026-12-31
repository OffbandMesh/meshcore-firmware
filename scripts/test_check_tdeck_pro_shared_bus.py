"""Tests for check_tdeck_pro_shared_bus.py (#2674, A2 #2714).

The real tree must pass, and so must a conforming one built on the color T-Deck's model
(Epic J #1434). Each rule has its own negative case so a check that passes everything
cannot slip through.

Run: python scripts/test_check_tdeck_pro_shared_bus.py
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_tdeck_pro_shared_bus as chk  # noqa: E402

# A conforming target.cpp: the color T-Deck's GUI branch, on the Pro's pins.
GOOD_TARGET = """\
#include <Arduino.h>
#include "target.h"

TDeckProBoard board;

#if defined(OFFBAND_GUI)
  // The panel, card and radio are three devices on SPI2 under ESP-IDF's bus lock.
  #include <helpers/radiolib/EspSharedSpiHal.h>
  static SPIClass s_unbegun_spi(FSPI);
  static EspSharedSpiHal s_radio_hal(s_unbegun_spi, SPI2_HOST, P_LORA_SCLK, P_LORA_MISO, P_LORA_MOSI,
                                     SHARED_BUS_MAX_TRANSFER);
  RADIO_CLASS radio = new Module(&s_radio_hal, P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY);
#else
  extern SPIClass SPI1;
  RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY, SPI1);
#endif

bool radio_init() {
#if defined(OFFBAND_GUI)
  return radio.std_init(nullptr);   // the HAL joins SPI2; no Arduino SPI to begin
#else
  return radio.std_init(&SPI1);
#endif
}
"""

# A conforming panel driver: ESP-IDF's spi_master, no GxEPD2, no SPIClass.
GOOD_PANEL = """\
#ifdef GUI_PANEL_EINK
#include "EinkPanel.h"
#include <driver/spi_master.h>
#include <MeshLog.h>

namespace {
spi_device_handle_t s_dev = nullptr;
}

bool EinkPanel::begin() {
  spi_device_interface_config_t dev = {};
  dev.spics_io_num = -1;   // CS by hand, one bus hold per command and its data
  return spi_bus_add_device(SPI2_HOST, &dev, &s_dev) == ESP_OK;
}
#endif
"""


def _real():
    return (chk.INI.read_text(encoding="utf-8"), chk.TARGET.read_text(encoding="utf-8"),
            chk.BOARD.read_text(encoding="utf-8"), chk.PANEL.read_text(encoding="utf-8"))


def _in_section(ini, section, old, new):
    """Replace `old` with `new` inside one [section] only, so a match elsewhere can't pass."""
    head = "[%s]\n" % section
    start = ini.index(head)
    nxt = ini.find("\n[", start + 1)
    end = nxt if nxt >= 0 else len(ini)
    body = ini[start:end]
    assert old in body, "sanity: %r must be in [%s]" % (old, section)
    return ini[:start] + body.replace(old, new, 1) + ini[end:]


def _good():
    return {"ini": _real()[0],"target": GOOD_TARGET, "board": _real()[2], "panel": GOOD_PANEL}


def _fails_with(fragment, **swap):
    parts = _good()
    parts.update(swap)
    got = chk.failures(**parts)
    assert any(fragment in f for f in got), "expected a failure naming %r, got %s" % (fragment, got)


# --- the real tree -----------------------------------------------------------

def test_the_real_gui_env_has_the_card():
    assert chk.card_failures(_real()[0]) == []


def test_the_real_radio_is_on_the_shared_bus():
    assert chk.radio_failures(_real()[1]) == []


def test_the_real_gui_begins_no_arduino_spi():
    _, target, board, panel = _real()
    assert chk.arduino_spi_failures(target, board, panel) == []


def test_the_main_entry_passes_on_the_real_tree():
    assert chk.real_failures() == []


# --- positive ----------------------------------------------------------------

def test_a_conforming_tree_passes():
    got = chk.failures(**_good())
    assert got == [], got


def test_an_unbegun_spiclass_for_the_hal_is_allowed():
    # ArduinoHal wants a SPIClass reference; never begun, it never takes the pins.
    assert "s_unbegun_spi" in GOOD_TARGET
    assert chk.spi_begins(GOOD_TARGET) == []


def test_ifdef_and_an_extra_condition_are_gui_branches():
    target = GOOD_TARGET.replace("#if defined(OFFBAND_GUI)\n  // The panel", "#ifdef OFFBAND_GUI\n  // The panel") \
                        .replace("bool radio_init() {\n#if defined(OFFBAND_GUI)",
                                 "bool radio_init() {\n#if defined(OFFBAND_GUI) && defined(P_LORA_SCLK)")
    assert chk.failures(**dict(_good(), target=target)) == []


def test_a_statement_before_the_gui_std_init_passes():
    # Gemini review 2026-12-27: the first version wanted `return` on the very next line.
    target = GOOD_TARGET.replace("  return radio.std_init(nullptr);",
                                 "  MESH_DEBUG_PRINTLN(\"radio on SPI2\");\n  return radio.std_init(nullptr);")
    assert chk.failures(**dict(_good(), target=target)) == []


def test_a_nested_block_stays_inside_the_gui_branch():
    target = GOOD_TARGET.replace("  #include <helpers/radiolib/EspSharedSpiHal.h>",
                                 "  #ifdef OFFBAND_BUS_BASELINE\n  #define X 1\n  #endif\n"
                                 "  #include <helpers/radiolib/EspSharedSpiHal.h>")
    assert chk.failures(**dict(_good(), target=target)) == []


def test_comments_do_not_count():
    panel = GOOD_PANEL.replace("#include <MeshLog.h>",
                               "#include <MeshLog.h>\n// was: #include <GxEPD2_BW.h> and SPI1.begin(36, 47, 33, 34);")
    assert chk.failures(**dict(_good(), panel=panel)) == []


# --- rule 1: the card's chip select -----------------------------------------

def test_negative_no_card_cs_is_caught():
    _fails_with("must set PIN_SD_CS", ini=_in_section(_real()[0], chk.GUI_ENV, "-D PIN_SD_CS=48", ""))


def test_negative_the_wrong_card_cs_is_caught():
    _fails_with("sets PIN_SD_CS=47",
                ini=_in_section(_real()[0], chk.GUI_ENV, "-D PIN_SD_CS=48", "-D PIN_SD_CS=47"))


def test_negative_the_card_cs_only_in_a_comment_is_caught():
    _fails_with("must set PIN_SD_CS",
                ini=_in_section(_real()[0], chk.GUI_ENV, "-D PIN_SD_CS=48", "; -D PIN_SD_CS=48"))


def test_negative_a_parked_pin_that_is_not_the_cards_is_caught():
    _fails_with("must be the same GPIO",
                ini=_in_section(_real()[0], chk.HW, "-D TDECK_PRO_SD_CS=48", "-D TDECK_PRO_SD_CS=47"))


def test_negative_no_parked_pin_is_caught():
    _fails_with("must be the same GPIO", ini=_in_section(_real()[0], chk.HW, "-D TDECK_PRO_SD_CS=48", ""))


def test_negative_the_card_cs_on_the_text_env_is_caught():
    ini = _in_section(_real()[0], chk.TEXT_ENV, "build_flags =", "build_flags =\n  -D PIN_SD_CS=48")
    _fails_with("[%s] sets PIN_SD_CS" % chk.TEXT_ENV, ini=ini)


def test_negative_the_card_cs_in_the_hw_section_is_caught():
    ini = _in_section(_real()[0], chk.HW,"-D TDECK_PRO_SD_CS=48", "-D TDECK_PRO_SD_CS=48\n  -D PIN_SD_CS=48")
    _fails_with("[%s] sets PIN_SD_CS" % chk.HW, ini=ini)


def test_negative_the_card_cs_in_any_other_section_is_caught():
    ini = _in_section(_real()[0], "tdeck_pro_diag", "build_flags =", "build_flags =\n  -D PIN_SD_CS=48")
    _fails_with("[tdeck_pro_diag] sets PIN_SD_CS", ini=ini)
    ini = _real()[0] + "\n[env:LilyGo_TDeck_Pro_another]\nbuild_flags =\n  -D PIN_SD_CS\n"
    _fails_with("[env:LilyGo_TDeck_Pro_another] sets PIN_SD_CS", ini=ini)


def test_negative_a_renamed_gui_env_is_not_a_silent_pass():
    ini = _real()[0].replace("[%s]" % chk.GUI_ENV, "[env:LilyGo_TDeck_Pro_gui_renamed]")
    _fails_with("is missing from platformio.ini", ini=ini)


# --- rule 2: the radio on ESP-IDF -------------------------------------------

def test_negative_the_radio_on_arduino_spi_in_the_gui_is_caught():
    target = GOOD_TARGET.replace("#if defined(OFFBAND_GUI)\n  // The panel", "#if 0\n  // The panel")
    _fails_with("no OFFBAND_GUI radio branch", target=target)


def test_negative_the_hal_on_another_host_is_caught():
    _fails_with("EspSharedSpiHal on SPI2_HOST", target=GOOD_TARGET.replace("SPI2_HOST", "SPI3_HOST"))


def test_negative_the_module_off_the_hal_is_caught():
    target = GOOD_TARGET.replace("new Module(&s_radio_hal, P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY)",
                                 "new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY, s_unbegun_spi)")
    _fails_with("built on the shared-bus HAL", target=target)


def test_negative_radio_init_beginning_arduino_spi_is_caught():
    target = GOOD_TARGET.replace("return radio.std_init(nullptr);", "return radio.std_init(&SPI1);")
    _fails_with("std_init(nullptr)", target=target)


def test_negative_a_second_gui_std_init_on_arduino_spi_is_caught():
    target = GOOD_TARGET.replace("  return radio.std_init(nullptr);",
                                 "  if (!radio.std_init(nullptr)) return radio.std_init(&SPI1);\n  return true;")
    _fails_with("std_init(nullptr)", target=target)


def test_negative_a_not_gui_branch_is_not_taken_for_the_gui():
    # `#if !defined(OFFBAND_GUI)` builds the Arduino radio; it must not read as the GUI branch.
    target = GOOD_TARGET.replace("#if defined(OFFBAND_GUI)\n  // The panel", "#if !defined(OFFBAND_GUI)\n  // The panel")
    _fails_with("no OFFBAND_GUI radio branch", target=target)


def test_negative_a_begin_after_a_nested_block_is_caught():
    # Gemini review 2026-12-27: a branch cut at the inner #endif would miss this.
    target = GOOD_TARGET.replace("  RADIO_CLASS radio = new Module(&s_radio_hal",
                                 "  #ifdef OFFBAND_BUS_BASELINE\n  #define X 1\n  #endif\n"
                                 "  static bool s_b = (s_unbegun_spi.begin(36, 47, 33), true);\n"
                                 "  RADIO_CLASS radio = new Module(&s_radio_hal")
    _fails_with("GUI radio branch begins the Arduino SPIClass s_unbegun_spi", target=target)


# --- rule 3: no Arduino SPIClass begun --------------------------------------

def test_negative_the_panel_beginning_spi1_is_caught():
    panel = GOOD_PANEL.replace("  spi_device_interface_config_t dev = {};",
                               "  SPI1.begin(36, 47, 33, 34);\n  spi_device_interface_config_t dev = {};")
    _fails_with("EinkPanel.cpp begins the Arduino SPIClass SPI1", panel=panel)


def test_negative_the_panel_beginning_its_own_spiclass_is_caught():
    panel = GOOD_PANEL.replace("spi_device_handle_t s_dev = nullptr;",
                               "spi_device_handle_t s_dev = nullptr;\nSPIClass s_panel_spi(FSPI);") \
                      .replace("  spi_device_interface_config_t dev = {};",
                               "  s_panel_spi.begin(36, 47, 33, 34);\n  spi_device_interface_config_t dev = {};")
    _fails_with("begins the Arduino SPIClass s_panel_spi", panel=panel)


def test_negative_the_panel_on_gxepd2_is_caught():
    _fails_with("uses GxEPD2", panel=GOOD_PANEL.replace("#include <MeshLog.h>", "#include <GxEPD2_BW.h>"))


def test_negative_the_board_beginning_spi_is_caught():
    board = _real()[2] + "\nvoid offband_probe() { SPI.begin(36, 47, 33); }\n"
    _fails_with("TDeckProBoard.cpp begins the Arduino SPIClass SPI", board=board)


def test_negative_the_gui_branch_beginning_the_hal_spiclass_is_caught():
    target = GOOD_TARGET.replace("  RADIO_CLASS radio = new Module(&s_radio_hal",
                                 "  static bool s_b = (s_unbegun_spi.begin(36, 47, 33), true);\n"
                                 "  RADIO_CLASS radio = new Module(&s_radio_hal")
    _fails_with("GUI radio branch begins the Arduino SPIClass s_unbegun_spi", target=target)


if __name__ == "__main__":
    n_fail = n_pass = 0
    for name, fn in sorted(globals().items()):
        if name.startswith("test_") and callable(fn):
            try:
                fn()
                n_pass += 1
                print("PASS %s" % name)
            except AssertionError as e:
                n_fail += 1
                print("FAIL %s: %s" % (name, e))
    print("\n%d passed, %d failure(s)" % (n_pass, n_fail))
    sys.exit(1 if n_fail else 0)
