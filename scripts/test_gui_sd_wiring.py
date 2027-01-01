"""The SD archive's call sites (Epic I #1433, I8 #1704).

The archive's rules are host-tested (test/test_sd_archive). What those tests can't
see is whether the firmware USES them: a stored message whose delivery state or echo
count changes must also reach the card, or the card's copy keeps the old state
forever, with every test still green. So:

    every _gui_store.setDelivery / addEcho in MyMesh.cpp, and every store.setDelivery
    in ui-gui/UITask.cpp, is followed within a few lines by guiStoreChanged(...)
    MyMesh's loop drives GuiSd (_gui_sd.loop), and its begin() tags it (_gui_sd.begin)
    both are inside #ifdef PIN_SD_CS, so boards without a card compile none of it

And for the log on the card (#2863), over every env in every variant, so a new board
can't miss it:

    a diag env with a card sets OFFBAND_SD_DIAG_LOG, or a tester with no computer
    hands over a card with no log on it
    no other env with a card sets it
    an empty slot doesn't fill the saved crash log with ESP-IDF's mount errors (#3012)

Source assertions, not behavior: the bench (#1679) is what shows a card catching up.

Run: python scripts/test_gui_sd_wiring.py
"""
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_symbol_presence import effective_value, load_pio_sections  # noqa: E402
from test_r8_tft_gui_env import flag, undefines  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
MYMESH = ROOT / "examples" / "companion_radio" / "MyMesh.cpp"
UITASK = ROOT / "examples" / "companion_radio" / "ui-gui" / "UITask.cpp"
SDCARD = ROOT / "src" / "helpers" / "gui" / "hw" / "SdCard.cpp"
WINDOW = 4  # lines after a change in which the hook must appear

CHANGE = re.compile(r"\b(?:_gui_store|store)\.(?:setDelivery|addEcho)\s*\(")


def code_lines(text):
    """Lines with // comments removed, so a hook named in prose isn't a call."""
    return [l.split("//", 1)[0] for l in text.splitlines()]


def unhooked(text):
    """1-based line numbers of store changes with no guiStoreChanged after them."""
    lines = code_lines(text)
    bad = []
    for i, line in enumerate(lines):
        if CHANGE.search(line):
            window = "\n".join(lines[i:i + WINDOW + 1])
            if "guiStoreChanged(" not in window:
                bad.append(i + 1)
    return bad


def failures(mymesh, uitask):
    out = []
    for name, text in (("MyMesh.cpp", mymesh), ("UITask.cpp", uitask)):
        bad = unhooked(text)
        if bad:
            out.append("%s changes a stored message at line(s) %s without guiStoreChanged(): "
                       "the card's copy keeps the old state" % (name, bad))
    if not sum(1 for l in code_lines(mymesh) if CHANGE.search(l)):
        out.append("no store changes found in MyMesh.cpp: this check can't see what it protects")
    code = "\n".join(code_lines(mymesh))
    for call, why in (("_gui_sd.loop(", "nothing would ever reach the card"),
                      ("_gui_sd.begin(", "the archive would have no owner and never open")):
        m = code.find(call)
        if m < 0:
            out.append("MyMesh.cpp never calls %s): %s" % (call, why))
            continue
        before = code[:m]
        if before.rfind("#ifdef PIN_SD_CS") <= before.rfind("#endif"):
            out.append("%s) must sit inside #ifdef PIN_SD_CS, so cardless boards compile none of it"
                       % call)
    # Owner pick A (2026-10-21): a radio that has used a card remembers it, so an
    # empty slot after a reboot shows red. Both halves must be wired.
    ui = "\n".join(code_lines(uitask))
    if "guiSd().remember(" not in ui:
        out.append("UITask never passes the remembered card to GuiSd: after a reboot with the slot "
                   "empty, the disk would show nothing instead of red")
    if not re.search(r"gui\.sd_used\s*=\s*1", ui):
        out.append("UITask never records that a card has worked: the remembered flag would never be set")
    return out


def sets(sections, env, name):
    """True if `env` builds with NAME defined, its inherited flags included."""
    flags = effective_value(sections, env, "build_flags")
    removed = effective_value(sections, env, "build_unflags")
    return flag(flags, name) is not None and not undefines(flags, name) and flag(removed, name) is None


def is_diag(sections, env):
    """A diag env by its name, or by the boot beacon only diag builds may carry."""
    return "_diag" in env or sets(sections, env, "OFFBAND_BOOT_BEACON")


def card_log_failures(sections):
    out, diag_cards = [], 0
    for env in sorted(s for s in sections if s.startswith("env:")):
        if not sets(sections, env, "PIN_SD_CS"):
            continue
        logs = sets(sections, env, "OFFBAND_SD_DIAG_LOG")
        if not is_diag(sections, env):
            if logs:
                out.append("[%s] must not set OFFBAND_SD_DIAG_LOG: only a diag build writes its "
                           "log to the card" % env)
            continue
        diag_cards += 1
        if not logs:
            out.append("[%s] has a card (PIN_SD_CS) and must set OFFBAND_SD_DIAG_LOG: a tester "
                       "hands the log over on the card" % env)
    if not diag_cards:
        out.append("no diag env with a card found: this check can't see what it protects")
    return out


def _real():
    return MYMESH.read_text(encoding="utf-8"), UITASK.read_text(encoding="utf-8")


def _fails_with(fragment, mymesh=None, uitask=None):
    m, u = _real()
    got = failures(mymesh if mymesh is not None else m, uitask if uitask is not None else u)
    assert any(fragment in f for f in got), "expected %r, got %s" % (fragment, got)


def test_the_real_tree_passes():
    got = failures(*_real())
    assert not got, "\n".join(got)


def test_negative_a_delivery_change_without_the_hook_is_caught():
    m, _ = _real()
    _fails_with("without guiStoreChanged", mymesh=m.replace("guiStoreChanged(_gui_ack_seq[i]);", "", 1))


def test_negative_an_echo_without_the_hook_is_caught():
    m, _ = _real()
    _fails_with("without guiStoreChanged", mymesh=m.replace("guiStoreChanged(seq);", "", 1))


def test_negative_a_failed_send_without_the_hook_is_caught():
    _, u = _real()
    _fails_with("UITask.cpp changes", uitask=u.replace("the_mesh.guiStoreChanged(seq);", ""))


def test_negative_a_new_unhooked_change_is_caught():
    _, u = _real()
    _fails_with("UITask.cpp changes", uitask=u + "\nvoid x() { store.setDelivery(1, Delivery::Failed); }\n")


def test_negative_dropping_the_loop_call_is_caught():
    m, _ = _real()
    _fails_with("never calls _gui_sd.loop(", mymesh=re.sub(r"_gui_sd\.loop\([^;]*;", "", m))


def test_negative_the_loop_call_outside_its_guard_is_caught():
    m, _ = _real()
    moved = m.replace("  #ifdef PIN_SD_CS\n  _gui_sd.loop(", "  _gui_sd.loop(", 1)
    assert moved != m, "sanity: the guarded loop call must be found"
    _fails_with("inside #ifdef PIN_SD_CS", mymesh=moved)


def test_negative_forgetting_to_remember_is_caught():
    _, u = _real()
    _fails_with("never passes the remembered card",
                uitask=u.replace("the_mesh.guiSd().remember(", "(void)("))


def test_negative_never_setting_the_flag_is_caught():
    _, u = _real()
    _fails_with("never records that a card has worked", uitask=u.replace("gui.sd_used = 1", "gui.sd_used = 0"))


def test_negative_a_hook_named_in_a_comment_does_not_count():
    assert unhooked("store.setDelivery(1, x);\n// then guiStoreChanged(1)\n") == [1]


def driver_error_failures(sdcard):
    """ESP-IDF's mount errors: off while the slot is empty, on for anything else."""
    code = "\n".join(code_lines(sdcard))
    out = []
    if not re.search(r'esp_log_level_set\("vfs_fat_sdmmc",\s*on\s*\?\s*ESP_LOG_INFO\s*:\s*ESP_LOG_NONE\)', code):
        out.append("driverErrors() must switch ESP-IDF's vfs_fat_sdmmc messages")
    start = code.find("MountOutcome SdCard::mount()")
    end = code.find("bool SdCard::probe()")
    if start < 0 or end < start:
        return out + ["SdCard::mount() not found: this check can't see what it protects"]
    mount = code[start:end]
    if not re.search(r"driverErrors\(false\);\s*return MountOutcome::NoCard;", mount):
        out.append("an empty slot must turn ESP-IDF's mount errors off: one every 3 s pushes "
                   "everything else out of the saved crash log")
    if not re.search(r"driverErrors\(true\);\s*return MountOutcome::Unreadable;", mount):
        out.append("a card that won't mount must turn ESP-IDF's errors back on: they say why")
    if not re.search(r"if \(e == ESP_OK\) \{\s*driverErrors\(true\);", mount):
        out.append("a mounted card must turn ESP-IDF's errors back on")
    return out


def _driver_fails_with(fragment, old, new):
    text = SDCARD.read_text(encoding="utf-8")
    assert old in text, "sanity: %r must be in SdCard.cpp" % old
    got = driver_error_failures(text.replace(old, new))
    assert any(fragment in f for f in got), "expected %r, got %s" % (fragment, got)


def test_the_real_card_driver_keeps_an_empty_slot_quiet():
    got = driver_error_failures(SDCARD.read_text(encoding="utf-8"))
    assert not got, "\n".join(got)


def test_negative_an_empty_slot_left_noisy_is_caught():
    _driver_fails_with("an empty slot must", "driverErrors(false);", "")


def test_negative_the_errors_staying_off_is_caught():
    _driver_fails_with("a card that won't mount", "driverErrors(true);", "")
    _driver_fails_with("a mounted card", "driverErrors(true);", "")


def test_negative_the_silencing_only_in_a_comment_is_caught():
    _driver_fails_with("an empty slot must", "driverErrors(false);", "// driverErrors(false);")


def test_negative_another_log_tag_is_caught():
    _driver_fails_with("vfs_fat_sdmmc messages", '"vfs_fat_sdmmc"', '"sdmmc_cmd"')


T_DECK = "env:LilyGo_TDeck_companion_radio_ble_gui_diag"
CARD_DIAGS = (T_DECK, "env:LilyGo_TDeck_Pro_companion_radio_ble_gui_diag",
              "env:heltec_v4_r8_tft_companion_radio_ble_gui_diag")


def _sections(**envs):
    """Made-up sections: a board with a card, and the envs given as build_flags."""
    out = {"board": {"build_flags": "-D PIN_SD_CS=39"}}
    for name, flags in envs.items():
        out["env:" + name] = {"extends": "board", "build_flags": "${board.build_flags}\n" + flags}
    return out


def test_every_real_card_diag_env_writes_its_log_to_the_card():
    sections = load_pio_sections(str(ROOT))
    got = card_log_failures(sections)
    assert not got, "\n".join(got)
    for env in CARD_DIAGS:   # the three there are: the check must see each one
        assert is_diag(sections, env) and sets(sections, env, "PIN_SD_CS"), "%s not seen" % env


def test_negative_each_real_card_diag_env_without_the_log_is_caught():
    for env in CARD_DIAGS:
        sections = load_pio_sections(str(ROOT))
        flags = sections[env]["build_flags"]
        sections[env]["build_flags"] = flags.replace("-D OFFBAND_SD_DIAG_LOG", "")
        assert sections[env]["build_flags"] != flags, "sanity: %s must set the flag itself" % env
        got = card_log_failures(sections)
        assert len(got) == 1 and "[%s] has a card" % env in got[0], got


def test_a_diag_env_with_the_log_passes():
    assert card_log_failures(_sections(new_diag="-D OFFBAND_SD_DIAG_LOG")) == []


def test_negative_a_new_board_with_an_inherited_card_is_caught():
    got = card_log_failures(_sections(new_diag=""))
    assert len(got) == 1 and "[env:new_diag] has a card" in got[0], got


def test_negative_a_diag_env_known_only_by_its_beacon_is_caught():
    got = card_log_failures(_sections(bench="-D OFFBAND_BOOT_BEACON"))
    assert len(got) == 1 and "[env:bench] has a card" in got[0], got


def test_negative_the_log_in_a_comment_does_not_count():
    got = card_log_failures(_sections(new_diag="-D X=1 ; -D OFFBAND_SD_DIAG_LOG"))
    assert len(got) == 1 and "[env:new_diag] has a card" in got[0], got


def test_negative_the_log_removed_by_unflags_is_caught():
    sections = _sections(new_diag="-D OFFBAND_SD_DIAG_LOG")
    sections["env:new_diag"]["build_unflags"] = "-D OFFBAND_SD_DIAG_LOG"
    got = card_log_failures(sections)
    assert len(got) == 1 and "[env:new_diag] has a card" in got[0], got


def test_negative_a_release_env_writing_its_log_to_the_card_is_caught():
    got = card_log_failures(_sections(ok_diag="-D OFFBAND_SD_DIAG_LOG", release="-D OFFBAND_SD_DIAG_LOG"))
    assert len(got) == 1 and "[env:release] must not set" in got[0], got


def test_a_diag_env_without_a_card_is_left_alone():
    sections = _sections(ok_diag="-D OFFBAND_SD_DIAG_LOG")
    sections["env:cardless_diag"] = {"build_flags": "-D OFFBAND_BOOT_BEACON"}
    assert card_log_failures(sections) == []


def test_negative_finding_no_card_diag_env_is_not_a_silent_pass():
    got = card_log_failures({"env:x_diag": {"build_flags": "-D X"}})
    assert len(got) == 1 and "can't see what it protects" in got[0], got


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
