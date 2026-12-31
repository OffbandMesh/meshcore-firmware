#!/usr/bin/env python
"""Offband #2613: tests for check_tone_engine_wired.py.

Run:  python scripts/test_check_tone_engine_wired.py
Exit: 0 on pass, nonzero with a clear failure message otherwise.

Negative cases first: a guard that is only ever run against a clean tree proves it
stays quiet, not that it catches anything.
"""

import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_tone_engine_wired as chk  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FAILURES = []


def expect(condition, label):
    print("  %s  %s" % ("pass" if condition else "FAIL", label))
    if not condition:
        FAILURES.append(label)


# A family wired the way ui-orig is: member, both overrides, notify() through the engine.
H_OK = """
class UITask : public AbstractUITask {
  offband::ToneEngine _tones;
public:
  void notify(UIEventType t = UIEventType::none) override;
  void notifyChannel(uint8_t channel_idx) override;
  offband::ToneEngine* toneEngine() override { return &_tones; }
};
"""
CPP_OK = """
void UITask::notify(UIEventType t) {
  offband::ToneEvent ev;
  if (offband::toneEventFor(t, ev)) _tones.playEvent(ev);
}
void UITask::notifyChannel(uint8_t channel_idx) {
  ChannelDetails ch;
  _tones.playChannel(the_mesh.getChannel(channel_idx, ch) ? ch.tune : offband::kChannelTuneUnset);
}
"""
# Today's ui-gui shape: hard-coded melodies, no engine.
H_GUI = """
class UITask : public AbstractUITask {
  genericBuzzer _buzzer;
public:
  void notify(UIEventType t = UIEventType::none) override;
};
"""
CPP_GUI = """
void UITask::notify(UIEventType t) {
  switch (t) {
    case UIEventType::channelMessage: _buzzer.play("kerplop:d=16,o=6,b=120:32g#,32c#"); break;
    default: break;
  }
}
"""


def has(findings, text):
    return any(text in f for f in findings)


def env(name, flags, src="", ui="ui-gui"):
    src = src or "+<../examples/companion_radio/%s/*.cpp>" % ui
    return ("env:" + name, [("build_flags", flags), ("build_src_filter", [src])])


def make_tree(families):
    """A temp repo root holding examples/companion_radio/<family>/UITask.{h,cpp}."""
    root = tempfile.mkdtemp(prefix="tone-wired-")
    for family, (h, cpp) in families.items():
        d = os.path.join(root, chk.UI_ROOT, family)
        os.makedirs(d)
        if h is not None:
            with open(os.path.join(d, "UITask.h"), "w", encoding="utf-8") as f:
                f.write(h)
        if cpp is not None:
            with open(os.path.join(d, "UITask.cpp"), "w", encoding="utf-8") as f:
                f.write(cpp)
    return root


def main():
    print("catches")
    f = chk.check_family("ui-gui", H_GUI, CPP_GUI)
    expect(has(f, "holds no offband::ToneEngine member"), "today's ui-gui shape is reported")

    f = chk.check_family("ui-x", H_OK.replace(" override { return &_tones; }", " { return &_tones; }"), CPP_OK)
    expect(has(f, "does not override toneEngine()"), "toneEngine() without override is reported")

    f = chk.check_family("ui-x", H_OK.replace("return &_tones;", "return nullptr;"), CPP_OK)
    expect(has(f, "toneEngine() does not return &_tones"), "toneEngine() returning null is reported")

    f = chk.check_family("ui-x", H_OK.replace("  void notifyChannel(uint8_t channel_idx) override;\n", ""), CPP_OK)
    expect(has(f, "does not override notifyChannel()"), "a missing notifyChannel() override is reported")

    f = chk.check_family("ui-x", H_OK, CPP_OK.replace("_tones.playChannel(", "notify(UIEventType::channelMessage); (void)("))
    expect(has(f, "notifyChannel() does not call _tones.playChannel()"),
           "notifyChannel() that skips playChannel is reported")

    f = chk.check_family("ui-x", H_OK, CPP_OK.replace("_tones.playEvent(ev);", "_buzzer.play(\"x:d=4:c\");"))
    expect(has(f, "notify() does not call _tones.playEvent()"), "notify() with a hard-coded tune is reported")

    f = chk.check_family("ui-x", H_OK, CPP_OK.replace("_tones.playEvent(ev);", "// _tones.playEvent(ev);"))
    expect(has(f, "notify() does not call _tones.playEvent()"), "a commented-out playEvent does not count")

    f = chk.check_family("ui-x", H_OK.replace("offband::ToneEngine _tones;", "// offband::ToneEngine _tones;"), CPP_OK)
    expect(has(f, "holds no offband::ToneEngine member"), "a commented-out member does not count")

    f = chk.check_family("ui-x", H_OK, CPP_OK.replace("void UITask::notify(UIEventType t)", "void UITask::other(UIEventType t)"))
    expect(has(f, "notify() was not found"), "a missing notify() is reported")

    # A call that looks like a definition must not stand in for notify()'s body.
    h = H_OK.replace("  void notify(UIEventType t = UIEventType::none) override;\n",
                     "  void notify(UIEventType t = UIEventType::none) override;\n"
                     "  void poke() { if (notify(x)) { _tones.playEvent(e); } }\n")
    f = chk.check_family("ui-x", h, CPP_OK.replace("_tones.playEvent(ev);", "_buzzer.play(\"x\");"))
    expect(has(f, "notify() does not call _tones.playEvent()"), "a call site is not read as notify()'s body")

    print("buzzer envs")
    cfg = [
        ("platformio", [("default_envs", "x")]),
        env("gui_buzz", ["-D PIN_BUZZER=6", "-D OFFBAND_GUI=1"]),
        env("gui_quiet", ["-D OFFBAND_GUI=1"]),
        env("gui_lookalike", ["-D PIN_BUZZER_EN=5"]),
        ("env:flags_only", [("build_flags", ["-D PIN_BUZZER=4", "-I examples/companion_radio/ui-new"]),
                            ("build_src_filter", ["+<*.cpp>"])]),
        env("orig_buzz", "-D PIN_BUZZER=25", ui="ui-orig"),
    ]
    cfg += [
        ("env:src_flags", [("build_flags", ["-D X=1"]), ("build_src_flags", ["-DPIN_BUZZER=7"]),
                           ("build_src_filter", ["+<../examples/companion_radio/ui-tiny/*.cpp>"])]),
        ("env:unflagged", [("build_flags", ["-D PIN_BUZZER=7"]), ("build_unflags", ["-D PIN_BUZZER"]),
                           ("build_src_filter", ["+<../examples/companion_radio/ui-tiny/*.cpp>"])]),
        ("env:backslash", [("build_flags", ["-D PIN_BUZZER=7"]),
                           ("build_src_filter", ["+<..\\examples\\companion_radio\\ui-x\\*.cpp>"])]),
    ]
    fam = chk.buzzer_families(cfg)
    envs = [e for f in fam.values() for e in f]
    expect(sorted(fam.get("ui-gui", {})) == ["gui_buzz"], "only the PIN_BUZZER env counts for ui-gui")
    expect("gui_quiet" not in envs, "an env without PIN_BUZZER is skipped")
    expect("gui_lookalike" not in envs, "PIN_BUZZER_EN is not PIN_BUZZER")
    expect(sorted(fam.get("ui-new", {})) == ["flags_only"], "a family named only by -I is found")
    expect(sorted(fam.get("ui-orig", {})) == ["orig_buzz"], "build_flags given as one string, not a list, is read")
    expect(sorted(fam.get("ui-tiny", {})) == ["src_flags"], "-DPIN_BUZZER in build_src_flags counts")
    expect("unflagged" not in envs, "PIN_BUZZER removed by build_unflags does not count")
    expect(sorted(fam.get("ui-x", {})) == ["backslash"], "a backslashed path is read")
    expect("OFFBAND_GUI" in fam["ui-gui"]["gui_buzz"], "an env's other defines are kept for guards")
    expect(chk.buzzer_families([env("q", ["-D X=1"])]) == {}, "no buzzer env yields no families")
    expect("PIN_BUZZER" not in chk.env_defines([("build_flags", ["-D PIN_BUZZER=1", "-U PIN_BUZZER"])]),
           "-U in the flags undefines")
    expect("PIN_BUZZER" not in chk.env_defines([("build_flags", ["-D PIN_BUZZER=1"]),
                                                ("build_unflags", ["-D PIN_BUZZER=1"])]),
           "-D NAME=value in build_unflags removes it")

    print("source details")
    f = chk.check_family("ui-x", H_OK, CPP_OK.replace("_tones.playEvent(ev);", 'LOG("_tones.playEvent(ev);");'))
    expect(has(f, "notify() does not call _tones.playEvent()"), "a call inside a string literal does not count")
    h = H_OK.replace("void notify(UIEventType t = UIEventType::none) override;",
                     "void notify(UIEventType t = UIEventType(0)) override { _tones.playEvent(ev(t)); }")
    expect(chk.check_family("ui-x", h, CPP_OK.replace("void UITask::notify(", "void UITask::other(")) == [],
           "nested parentheses in a default argument are read")
    h = H_OK.replace("offband::ToneEngine _tones;", "offband::ToneEngine _spare;\n  offband::ToneEngine _tones;")
    expect(chk.check_family("ui-x", h, CPP_OK) == [], "a second member does not hide the one in use")

    print("guards")
    g = "#ifdef PIN_BUZZER\n#if defined(PIN_BUZZER) && defined(ENGINE)\n  offband::ToneEngine _tones;\n#endif\n#endif\n"
    expect(chk.member_guards(g) == ({"PIN_BUZZER", "ENGINE"}, set(), None), "#ifdef and #if defined() && are read")
    expect(chk.member_guards("#ifndef NO_TUNES\nToneEngine _t;\n#endif\n") == (set(), {"NO_TUNES"}, None),
           "#ifndef is read")
    expect(chk.member_guards("#ifdef A\n#endif\nToneEngine _t;\n") == (set(), set(), None),
           "a closed #ifdef does not apply")
    expect(chk.member_guards("#ifdef A\nx;\n#else\nToneEngine _t;\n#endif\n")[2] is not None,
           "an #else branch is a problem, not a pass")
    expect(chk.member_guards("#if FOO > 1\nToneEngine _t;\n#endif\n")[2] is not None,
           "an expression the check cannot read is a problem")
    expect(chk.member_guards("#endif\nToneEngine _t;\n")[2] is not None, "an #endif with no #if is a problem")
    envs = {"good": {"PIN_BUZZER", "ENGINE"}, "bad": {"PIN_BUZZER"}}
    f = chk.compiled_out_findings("ui-orig", g, envs)
    expect(len(f) == 1 and "[env:bad]" in f[0] and "without ENGINE" in f[0], "an env without the guard macro fails")
    f = chk.compiled_out_findings("ui-x", "#ifndef NO_TUNES\nToneEngine _t;\n#endif\n", {"q": {"PIN_BUZZER", "NO_TUNES"}})
    expect(has(f, "with NO_TUNES"), "an env defining an #ifndef macro fails")
    f = chk.compiled_out_findings("ui-x", "#if FOO > 1\nToneEngine _t;\n#endif\n", {"q": {"PIN_BUZZER"}})
    expect(has(f, "cannot be evaluated"), "an unreadable guard fails closed")

    print("tree and known gaps")
    cfg = [env("a", ["-D PIN_BUZZER=6"], ui="ui-gui"), env("b", ["-D PIN_BUZZER=4"], ui="ui-tiny")]
    root = make_tree({"ui-gui": (H_GUI, CPP_GUI), "ui-tiny": (H_GUI, CPP_GUI)})
    try:
        notes = []
        f = chk.check_tree(root, cfg, known_gaps={"ui-tiny": 1}, notes=notes)
        expect(has(f, "ui-gui/UITask.h holds no"), "an unlisted family fails")
        expect(not has(f, "ui-tiny"), "a known gap does not fail")
        expect(has(notes, "ui-tiny") and has(notes, "[known gap, #1]"), "a known gap is noted with its issue")
    finally:
        shutil.rmtree(root)

    root = make_tree({"ui-gui": (H_OK, CPP_OK), "ui-tiny": (H_OK, CPP_OK)})
    try:
        f = chk.check_tree(root, cfg, known_gaps={"ui-tiny": 1})
        expect(has(f, "KNOWN_GAPS lists ui-tiny (#1), but it no longer fails"), "a stale wired gap fails")
        f = chk.check_tree(root, cfg, known_gaps={"ui-gui:compiled-out": 2})
        expect(has(f, "KNOWN_GAPS lists ui-gui:compiled-out (#2), but it no longer fails"),
               "a stale compiled-out gap fails")
        f = chk.check_tree(root, cfg[:1], known_gaps={"ui-tiny": 1})
        expect(has(f, "no env builds it with PIN_BUZZER any more"), "a gap with no buzzer env fails")
        f = chk.check_tree(root, cfg, known_gaps={})
        expect(f == [], "two wired families and no gaps pass")
    finally:
        shutil.rmtree(root)

    guarded = H_OK.replace("  offband::ToneEngine _tones;\n",
                           "#if defined(PIN_BUZZER) && defined(ENGINE)\n  offband::ToneEngine _tones;\n#endif\n")
    root = make_tree({"ui-orig": (guarded, CPP_OK)})
    try:
        cfg2 = [env("on", ["-D PIN_BUZZER=1", "-D ENGINE=1"], ui="ui-orig"),
                env("off", ["-D PIN_BUZZER=1"], ui="ui-orig")]
        f = chk.check_tree(root, cfg2, known_gaps={})
        expect(len(f) == 1 and "[env:off]" in f[0], "a wired family's compiled-out env fails")
        notes = []
        f = chk.check_tree(root, cfg2, known_gaps={"ui-orig:compiled-out": 3}, notes=notes)
        expect(f == [] and has(notes, "[env:off]"), "a known compiled-out gap is a note")
        f = chk.check_tree(root, cfg2[:1], known_gaps={})
        expect(f == [], "an env that defines the guard macro passes")
        # #2855: a required env fails even under a family-wide gap; a required env that
        # builds the engine passes; one that no longer exists fails.
        notes = []
        cfg3 = cfg2 + [env("off2", ["-D PIN_BUZZER=1"], ui="ui-orig")]
        f = chk.check_tree(root, cfg3, known_gaps={"ui-orig:compiled-out": 3}, notes=notes,
                           required_envs={"off": 9})
        expect(len(f) == 1 and "[env:off]" in f[0] and "must build the engine (#9)" in f[0],
               "a required env that compiles the engine out fails despite the gap")
        expect(not has(notes, "[env:off]") and has(notes, "[env:off2]"),
               "a required env's finding is not also a note; the others still are")
        f = chk.check_tree(root, cfg2, known_gaps={"ui-orig:compiled-out": 3},
                           required_envs={"off": 9})
        expect(has(f, "ui-orig:compiled-out (#3), but it no longer fails"),
               "a gap left holding only a required env is stale")
        f = chk.check_tree(root, cfg2, known_gaps={"ui-orig:compiled-out": 3},
                           required_envs={"on": 9})
        expect(f == [], "a required env that builds the engine passes")
        f = chk.check_tree(root, cfg2, known_gaps={"ui-orig:compiled-out": 3},
                           required_envs={"gone": 9})
        expect(has(f, "[env:gone] must build the ToneEngine (#9), but it no longer builds"),
               "a required env that no longer exists fails")
        f = chk.check_tree(root, cfg2[:1], known_gaps={}, required_envs={"onn": 9})
        expect(len(f) == 1 and "[env:onn]" in f[0], "a required env name matches exactly")
        expect({"MeshTracker_X1_companion_radio_ble", "MeshTracker_X1_companion_radio_usb"}
               <= set(chk.REQUIRED_ENGINE_ENVS), "both X1 companion envs are required")
    finally:
        shutil.rmtree(root)
    root = make_tree({"ui-orig": (H_GUI, CPP_GUI)})
    try:
        f = chk.check_tree(root, cfg2, known_gaps={"ui-orig:compiled-out": 3})
        expect(not has(f, "no longer fails"), "a compiled-out gap is not stale while its family's wiring fails")
    finally:
        shutil.rmtree(root)

    root = make_tree({"ui-gui": (H_OK, None)})
    try:
        f = chk.check_tree(root, cfg[:1], known_gaps={})
        expect(has(f, "ui-gui/UITask.cpp not found"), "a missing source fails closed")
    finally:
        shutil.rmtree(root)

    f = chk.check_tree(ROOT, [env("q", ["-D X=1"])], known_gaps={})
    expect(has(f, "nothing was confirmed"), "no buzzer env at all fails closed")

    print("passes")
    expect(chk.check_family("ui-x", H_OK, CPP_OK) == [], "a family wired as ui-orig is passes")
    inline = H_OK.replace("  void notify(UIEventType t = UIEventType::none) override;\n",
                          "  void notify(UIEventType t) override { offband::ToneEvent e; "
                          "if (offband::toneEventFor(t, e)) _tones.playEvent(e); }\n")
    expect(chk.check_family("ui-x", inline, CPP_OK.split("void UITask::notifyChannel")[0].replace(
        "void UITask::notify", "void UITask::unused") + "void UITask::notifyChannel" +
        CPP_OK.split("void UITask::notifyChannel")[1]) == [], "an inline notify() body is read")
    twice = CPP_OK + "\n#else\nvoid UITask::notify(UIEventType t) { (void)t; }\n"
    expect(chk.check_family("ui-x", H_OK, twice) == [], "notify() under #if/#else passes when one branch plays")
    for family in ("ui-orig", "ui-new"):
        d = os.path.join(ROOT, chk.UI_ROOT, family)
        with open(os.path.join(d, "UITask.h"), encoding="utf-8") as fh, \
             open(os.path.join(d, "UITask.cpp"), encoding="utf-8") as fc:
            h = fh.read()
            expect(chk.check_family(family, h, fc.read()) == [], "the real %s sources pass" % family)
            expect(chk.member_guards(h)[2] is None, "the real %s member guard is readable" % family)

    if FAILURES:
        print("\n%d FAILED" % len(FAILURES))
        return 1
    print("\nall passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
