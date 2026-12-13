#!/usr/bin/env python
"""Offband #2430: tests for check_gps_mode_writers.py.

Run:  python scripts/test_check_gps_mode_writers.py
Exit: 0 on pass, nonzero with a clear failure message otherwise.

Negative cases first: a guard that is only ever run against a clean tree proves it
stays quiet, not that it catches anything.
"""

import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_gps_mode_writers as chk  # noqa: E402

FAILURES = []


def expect(condition, label):
    print("  %s  %s" % ("pass" if condition else "FAIL", label))
    if not condition:
        FAILURES.append(label)


def hits(code, path="examples/companion_radio/X.cpp"):
    findings, _marked = chk.check_source(path.replace("/", os.sep), code)
    return findings


def kinds(code):
    return [k for _no, k, _line in hits(code)]


def main():
    print("catches an unmarked write")
    expect(kinds("_prefs.gps_enabled = 0;\n") == ["assignment"], "a plain assignment to gps_enabled")
    expect(kinds("_prefs.gps_mode = 2;\n") == ["assignment"], "a plain assignment to gps_mode")
    expect(kinds("p->gps_enabled = 0;\n") == ["assignment"], "a write through any pointer, not only _prefs")
    expect(kinds("NodePrefs& p = x; p.gps_mode=1;\n") == ["assignment"], "no space around =")
    expect(kinds("_prefs.gps_enabled |= 1;\n") == ["assignment"], "a compound assignment")
    expect(kinds("_prefs.gps_mode <<= 1;\n") == ["assignment"], "a shift assignment")
    expect(kinds("_prefs.gps_mode++;\n") == ["increment or decrement"], "a postfix increment")
    expect(kinds("--_prefs.gps_enabled;\n") == ["increment or decrement"], "a prefix decrement")
    expect(kinds("file.read((uint8_t *)&_prefs.gps_enabled, 1);\n") == ["address taken"],
           "its address taken through a cast, as a file read does")
    expect(kinds("memcpy(&prefs->gps_mode, src, 1);\n") == ["address taken"], "its address taken bare")
    expect(kinds('def("en", _parent->gps_enabled);\n') == ["serializer binding"], "a serializer binding")
    expect(kinds("gpsSelectionRestore(sel, a, b);\n") == ["restore through references"],
           "a restore call, which writes through references")
    expect(kinds("memset(&_prefs, 0, sizeof(_prefs));\n") == ["whole prefs struct overwritten"],
           "a memset of the whole prefs struct")
    expect(kinds("memcpy(&prefs, &loaded, sizeof(NodePrefs));\n") == ["whole prefs struct overwritten"],
           "a memcpy onto the whole prefs struct")
    expect(kinds("memcpy((uint8_t*)&_prefs, buf, n);\n") == ["whole prefs struct overwritten"],
           "a memcpy onto it through a cast")
    expect(kinds("*_node_prefs = other;\n") == ["whole prefs struct overwritten"],
           "a struct copy through the UI's prefs pointer")
    expect(kinds("char q = '\\'';\n_prefs.gps_enabled = 0;\n") == ["assignment"],
               "a write after an escaped-quote char literal")
    expect(kinds("char b = '\\\\';\n_prefs.gps_mode = 1;\n") == ["assignment"],
           "a write after an escaped-backslash char literal")
    expect(kinds('const char* h = R"(a "quote" and // not a comment)";\n_prefs.gps_mode = 1;\n') == ["assignment"],
           "a write after a raw string holding a quote and //")
    expect(kinds('const char* h = R"x(one )" two)x";\n_prefs.gps_enabled = 0;\n') == ["assignment"],
           "a write after a raw string with a delimiter")
    expect(len(hits("int x;\n_prefs.gps_enabled = 0;\n")) == 1 and hits("int x;\n_prefs.gps_enabled = 0;\n")[0][0] == 2,
           "reports the right line number")
    expect(len(hits("a.gps_mode = 1;\nb.gps_enabled = 0;\n")) == 2, "reports every write, not only the first")
    expect(kinds("_prefs.gps_mode\n    = 0;\n") == ["assignment"], "an assignment split before its =")
    expect(kinds("_prefs.gps_enabled\n\n  |= 1;\n") == ["assignment"],
           "a compound assignment split across a blank line")
    expect(kinds("_prefs.gps_mode  // why\n    = 0;\n") == ["assignment"],
           "a split assignment with a comment after the field")
    expect(len(hits("int x;\n_prefs.gps_mode\n  = 0;\n")) == 1 and hits("int x;\n_prefs.gps_mode\n  = 0;\n")[0][0] == 2,
           "a split assignment reports the field's line")
    expect(kinds("_prefs.gps_enabled = 0;  // gps-writer:\n") == ["assignment"],
           "a marker with no reason does not count")
    expect(kinds("_prefs.gps_enabled = 0;  // gps writer: reason\n") == ["assignment"],
           "a misspelt marker does not count")

    print("stays quiet on a read or a marked writer")
    expect(hits("if (_prefs.gps_enabled == 0) {}\n") == [], "an equality test")
    expect(hits("if (_prefs.gps_mode != 2) {}\n") == [], "an inequality test")
    expect(hits("bool b = x <= _prefs.gps_mode;\n") == [], "a <= comparison")
    expect(hits("bool b = _prefs.gps_mode >= x;\n") == [], "a >= comparison")
    expect(hits("x = gpsModeFromPrefs(_prefs.gps_mode, _prefs.gps_enabled);\n") == [], "passing it by value")
    expect(hits("if (a && _prefs.gps_enabled) {}\n") == [], "a logical and")
    expect(hits("// _prefs.gps_enabled = 0;\n") == [], "a line comment")
    expect(hits("/* _prefs.gps_mode = 1;\n   p->gps_enabled = 0; */\n") == [], "a block comment across lines")
    expect(hits('log("gps_enabled = 0");\n') == [], "text in a string literal")
    expect(hits('log(R"(_prefs.gps_enabled = 0;)");\n') == [], "text in a raw string")
    expect(hits('log("http://x"); int y = 1;\n') == [], "// inside a string is not a comment")
    expect(hits("_prefs = node_prefs;\n") == [], "pointing at the prefs, not copying them")
    expect(hits("NodePrefs* _prefs = nullptr;\n") == [], "declaring a prefs pointer")
    expect(hits("  NodePrefs *prefs = the_mesh.getNodePrefs();\n") == [], "declaring one with the star on the name")
    expect(hits("memcpy(_prefs.node_name, src, n);\n") == [], "a memcpy into another field")
    expect(hits("if (*_node_prefs == other) {}\n") == [], "comparing the struct")
    expect(hits('int ERROR_LEN = sizeof("ERROR");\n_prefs.gps_mode = 1; // gps-writer: test\n') == [],
           "an identifier ending in R before a string is not a raw string")
    expect(hits("uint8_t gps_enabled_seen = 0;\n") == [], "a different name that starts the same")
    expect(hits("_prefs.gps_enabled = 0;  // gps-writer: boot default\n") == [], "a marked writer")
    expect(hits("bool on = _prefs.gps_enabled\n    == 1;\n") == [], "a comparison split before its ==")
    expect(hits("return _prefs.gps_mode\n    ;\n") == [], "a read that ends its line")
    expect(hits("_prefs.gps_mode\n    = 0;  // gps-writer: split, marked at the end\n") == [],
           "a split writer marked at the end of the statement")
    expect(chk.check_source(os.path.join("src", "helpers", "GpsPowerMode.h"), "stored_mode = sel.mode;\n")[0] == [],
           "the pure rule's own definition file")
    expect(chk.check_source(os.path.join("src", "helpers", "CommonCLI.cpp"), "_prefs->gps_enabled = 1;\n")[0] == [],
           "CommonCLI, the other roles' prefs")

    print("fails closed")
    tmp = tempfile.mkdtemp()
    try:
        expect(chk.main(tmp) == 1, "no sources at all")
        os.makedirs(os.path.join(tmp, "src"))
        with open(os.path.join(tmp, "src", "a.cpp"), "w") as fh:
            fh.write("int x = 0;\n")
        expect(chk.main(tmp) == 1, "sources, but no marked writer")
        with open(os.path.join(tmp, "src", "b.cpp"), "w") as fh:
            fh.write("void f() { _prefs.gps_enabled = 0;  // gps-writer: test\n}\n")
        expect(chk.main(tmp) == 0, "a marked writer and nothing else passes")
        with open(os.path.join(tmp, "src", "c.cpp"), "w") as fh:
            fh.write("void g() { _prefs.gps_mode = 0; }\n")
        expect(chk.main(tmp) == 1, "an unmarked write beside it fails")
    finally:
        shutil.rmtree(tmp)

    print("the tree")
    expect(chk.main() == 0, "the tree as it stands is clean")

    if FAILURES:
        print("\n%d FAILED" % len(FAILURES))
        return 1
    print("\nall passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
