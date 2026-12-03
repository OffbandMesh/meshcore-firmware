#!/usr/bin/env python
"""Self-test for size_matrix.py (#2278): map parsing, attribution, the pulled-by trace,
the grid, and the SPIFFS data set. Synthetic map text shaped like GNU ld's output."""

import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import size_matrix as sm  # noqa: E402

FAILURES = []

MAP = """Archive member included to satisfy reference by file (symbol)

C:/pio/x/liblwip.a(tcp.o)
                              .pio/build/E/lib8b7/AsyncTCP/AsyncTCP.cpp.o (tcp_write)
C:/pio/x/libnet80211.a(ieee.o)
                              C:/pio/x/libwpa_supplicant.a(main.o) (esp_wifi_internal_tx)

Discarded input sections

 .text.unused   0x00000000       0x40 .pio/build/E/src/helpers/Dead.cpp.o

Memory Configuration

Linker script and memory map

.flash.text     0x42000020      0x300
 .text.a        0x42000020      0x100 .pio/build/E/src/helpers/A.cpp.o
 .text.a_function_with_a_very_long_name_that_ld_wraps_onto_the_next_line
                0x42000120       0x80 C:/pio/x/liblwip.a(tcp.o)
 .text.b        0x420001a0      0x180 .pio/build/E/lib71f/libRadioLib.a(Module.cpp.o)
.flash.rodata   0x3c000000      0x200
 .rodata.x.str1.4
                0x3c000000      0x150 .pio/build/E/lib688/SPI/SPI.cpp.o
 .rodata.y      0x3c000150       0xb0 .pio/build/E/src/main.cpp.o
.eh_frame       0x3c000200       0x40
.dram0.bss      0x3fc00000     0x1000
"""


def expect(condition, label):
    print("  %s  %s" % ("pass" if condition else "FAIL", label))
    if not condition:
        FAILURES.append(label)


def main():
    print("sections and image size")
    t = sm.section_totals(MAP)
    expect(t.get(".flash.text") == 0x300 and t.get(".dram0.bss") == 0x1000, "output sections are read (got %r)" % t)
    expect(sm.loaded_bytes(MAP) == 0x300 + 0x200 + 0x40, "the image sum counts loaded sections, not .bss")
    nrf = ".text           0x00026000    0x5a000\n.data           0x20006000      0x400\n"
    expect(sm.loaded_bytes(nrf) is None, "a map with no ESP32 sections is no measurement, not 0")

    print("attribution")
    code = sm.attribute(MAP, sm.CODE)
    expect(code == {"[our src]": 0x100, "liblwip.a": 0x80, "[lib] RadioLib": 0x180},
           "code by library: our src, a framework archive, an archived PlatformIO lib (got %r)" % code)
    expect(".text.unused" not in MAP.split("Linker script")[1] and code.get("[our src]") == 0x100,
           "discarded input sections are not counted")
    ro = sm.attribute(MAP, {".flash.rodata"})
    expect(ro == {"[lib] SPI": 0x150, "[our src]": 0xb0}, "a loose library object and a wrapped line (got %r)" % ro)
    ro_s = sm.attribute(MAP, {".flash.rodata"}, skip_strings=True)
    expect(ro_s == {"[our src]": 0xb0}, "--skip-strings leaves out the merged string pool (got %r)" % ro_s)

    print("owner()")
    for path, want in [("C:/pio/packages/fw/libpp.a(wdev.o)", "libpp.a"),
                       (".pio/build/E/lib71f/libRadioLib.a(Module.cpp.o)", "[lib] RadioLib"),
                       (".pio/build/E/lib688/SPI/SPI.cpp.o", "[lib] SPI"),
                       (".pio/build/E/src/helpers/A.cpp.o", "[our src]"),
                       (".pio/build/E/examples/simple_repeater/main.cpp.o", "[lib] simple_repeater")]:
        expect(sm.owner(path) == want, "%s -> %s (got %r)" % (path, want, sm.owner(path)))

    print("pulled-by trace")
    p = sm.pulled_by(MAP, r"liblwip\.a")
    expect(p == [("C:/pio/x/liblwip.a(tcp.o)", ".pio/build/E/lib8b7/AsyncTCP/AsyncTCP.cpp.o", "tcp_write")],
           "names the object and symbol that pulled a member in (got %r)" % p)
    expect(sm.pulled_by(MAP, r"libnothere\.a") == [], "a pattern with no match returns nothing")

    print("grid")
    old = {"E1": {"image": 1000 * 1024, "slot": 1280 * 1024, "ram": 70 * 1024, "image_estimated": False},
           "E2": {"image": 500 * 1024, "slot": 1920 * 1024, "ram": 40 * 1024, "image_estimated": False}}
    new = {"E1": {"image": 1100 * 1024, "slot": 1280 * 1024, "ram": 72 * 1024, "image_estimated": True}}
    g = sm.grid(old, new)
    expect("| `E1` | 1,000 | ~1,100 | +100 (+10.0%) | 1,280 | 86% | 180 | 70 -> 72 |" in g,
           "a row with growth, fill, left and the ~ estimate mark (got %r)" % g.splitlines()[2])
    expect("| `E2` | 500 | - |" in g, "an env missing from the new run is shown, not dropped")

    print("SPIFFS data set")
    f = sm.companion_files(350, 40, True)
    expect(f["contacts3"] == 152 * 350 and f["spare"] == 152 * 350 and f["channels2"] == 68 * 40,
           "record sizes from the write code, with rewrite room")
    expect(sum(1 for k in f if k.startswith("bl/")) == 350, "one advert file per contact")
    expect("spare" not in sm.companion_files(10, 1, False), "no rewrite room when not asked for")

    print("serial package install before parallel builds")
    calls = []

    class Done:
        def __init__(self, rc, text=""):
            self.returncode, self.stdout, self.stderr = rc, text, ""

    real_run, real_build = sm.subprocess.run, sm.build_one
    out = os.path.join(os.path.dirname(os.path.abspath(__file__)), ".size_matrix_test_out")
    os.environ["MSYSTEM"] = "MINGW64"
    try:
        sm.subprocess.run = lambda cmd, **kw: calls.append((cmd, kw)) or Done(0)
        rc = sm.install_packages(".", ["A_repeater", "B_companion"])
        expect(rc == 0 and len(calls) == 2, "two serial steps for every env (got %d calls)" % len(calls))
        expect(calls[0][0] == ["pio", "pkg", "install", "-e", "A_repeater", "-e", "B_companion"],
               "pkg install names every env (got %r)" % calls[0][0])
        expect(calls[1][0] == ["pio", "project", "metadata", "-e", "A_repeater", "-e", "B_companion"],
               "then project metadata names every env, which sets the toolchain up (got %r)" % calls[1][0])
        expect(all("MSYSTEM" not in kw["env"] for _c, kw in calls),
               "started without MSYSTEM, or pioarduino's tool installer refuses to run")
        flags = sm.build_env()["PLATFORMIO_BUILD_FLAGS"]
        expect(all(kw["env"].get("PLATFORMIO_BUILD_FLAGS") == flags for _c, kw in calls),
               "the setup step uses the builds' flags, so the project checksum it writes "
               "matches and no build deletes .pio/build under the others")

        # pioarduino reports a failed tool install in its output and exits 0.
        calls[:] = []
        sm.subprocess.run = lambda cmd, **kw: calls.append(cmd) or Done(
            0, "Resolving A_repeater dependencies...\nidf_tools.py installation failed (rc=1). Tail:\n")
        expect(sm.install_packages(".", ["A_repeater"]) != 0 and len(calls) == 1,
               "a tool-install failure inside an exit-0 pio is a failure, and stops there")

        secret = '-D ADMIN_PASSWORD=\\"hunter2\\"'
        tail = sm._redacted_tail("Processing A\n  %s\n  \"defines\": [\"X=1\"]\nError: boom\n" % secret)
        expect("hunter2" not in tail and "defines" not in tail and "Error: boom" in tail,
               "a failure tail never prints a define (got %r)" % tail)
        tail = sm._redacted_tail("Connecting\n[Error] auth failed, password hunter2\nToken: abc\nError: boom\n")
        expect("hunter2" not in tail and "abc" not in tail and "Error: boom" in tail,
               "a failure tail drops a line naming a credential, define or not (got %r)" % tail)

        built = []
        sm.build_one = lambda tree, out, env: built.append(env)
        sm.subprocess.run = lambda cmd, **kw: Done(1)
        args = type("A", (), {"out": out, "envs": ["A_repeater"], "tree": ".", "workers": 2})()
        rc = sm.cmd_build(args)
        expect(rc == 2 and built == [], "a failed install stops the run before any build (rc %r, built %r)"
               % (rc, built))

        sm.subprocess.run = lambda cmd, **kw: Done(0)
        sm.build_one = lambda tree, o, env: {"env": env, "ok": env != "B_companion", "secs": 1,
                                              "image": 10, "image_estimated": False}
        args.envs = ["A_repeater", "B_companion"]
        expect(sm.cmd_build(args) == 1, "a run with a failed env does not exit 0")
        args.envs = ["A_repeater"]
        expect(sm.cmd_build(args) == 0, "a run with every env built exits 0")
    finally:
        sm.subprocess.run, sm.build_one = real_run, real_build
        os.environ.pop("MSYSTEM", None)
        if os.path.isdir(out):
            shutil.rmtree(out)

    print("a failed build never reports an earlier build's image")
    tree = os.path.join(os.path.dirname(os.path.abspath(__file__)), ".size_matrix_test_tree")
    bdir = os.path.join(tree, ".pio", "build", "A_repeater")
    os.makedirs(bdir, exist_ok=True)
    for name in ("firmware.bin", "firmware.elf", "firmware.map"):
        with open(os.path.join(bdir, name), "w") as fh:
            fh.write("stale")
    try:
        sm.subprocess.run = lambda cmd, **kw: Done(1)
        r = sm.build_one(tree, tree, "A_repeater")
        expect(not r["ok"] and r["image"] is None,
               "the stale image is gone before the build, so a failed build has none (got %r)" % r["image"])

        # The failed build itself writes a map. Only an overflow makes it a size.
        mp = os.path.join(bdir, "firmware.map")

        def failed_link(log_text):
            def run(cmd, **kw):
                with open(mp, "w") as fh:
                    fh.write(MAP)
                kw["stdout"].write(log_text)
                return Done(1)
            return run

        sm.subprocess.run = failed_link("*** [checkprogsize] pioarduino-build.py: The system cannot find the file\n")
        r = sm.build_one(tree, tree, "A_repeater")
        expect(r["image"] is None, "a failed link that left a map is not a size, unless it overflowed (got %r)"
               % r["image"])
        sm.subprocess.run = failed_link("ld: region `iram0_0_seg' overflowed by 1024 bytes\n")
        r = sm.build_one(tree, tree, "A_repeater")
        expect(r["image"] is not None and r["image_estimated"],
               "an image that overflows its region is measured from its map, marked estimated (got %r)" % r["image"])
        sm.subprocess.run = failed_link("Error: The program size (1405009 bytes) is greater than maximum "
                                        "allowed (1310720 bytes)\n")
        r = sm.build_one(tree, tree, "A_repeater")
        expect(r["image"] is not None and r["image_estimated"],
               "an image over its app partition is measured from its map, marked estimated (got %r)" % r["image"])
    finally:
        sm.subprocess.run = real_run
        shutil.rmtree(tree)

    if FAILURES:
        print("\n%d failure(s)." % len(FAILURES))
        return 1
    print("\nall cases passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
