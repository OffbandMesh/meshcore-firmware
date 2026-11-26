#!/usr/bin/env python
"""Self-test for check_lib_archive_links.py (#2302). Positive and negative cases.

Runs on synthetic nm output and linker-map text, so it needs no build and runs in
config-lint. The real check runs on built images (see its docstring)."""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_lib_archive_links as chk  # noqa: E402

FAILURES = []
ON = ".pio/build/Xiao_C6_repeater_"
OFF = "C:/Dev/x/.pio/build-noarchive/Xiao_C6_repeater_"


def expect(condition, label):
    print("  %s  %s" % ("pass" if condition else "FAIL", label))
    if not condition:
        FAILURES.append(label)


NM_ELF_ON = """\
42000010 T app_main
42000020 W esp_task_wdt_isr_user_handler
         w esp_ota_custom_hook
42000030 W _ZN6Stream9timedReadEv
3fc80000 B counter
"""

NM_ELF_OFF_SAME = NM_ELF_ON

NM_ELF_OFF_OVERRIDE = """\
42000010 T app_main
42000024 T esp_task_wdt_isr_user_handler
         w esp_ota_custom_hook
42000030 W _ZN6Stream9timedReadEv
"""

NM_LIB_CLEAN = """\

Module.cpp.o:
00000000 T _ZN6Module5beginEv
00000000 W _ZN6Stream9timedReadEv
         U esp_task_wdt_isr_user_handler

SX126x.cpp.o:
00000010 T _ZN6SX12625beginEv
"""

NM_LIB_OVERRIDE = """\

Hooks.cpp.o:
00000000 T esp_ota_custom_hook
"""

MAP_ON = """\
Discarded input sections

 .init_array    0x00000000        0x4 .pio/build/Xiao_C6_repeater_/lib4f2/libRadioLib.a(Gone.cpp.o)

Linker script and memory map

 *(SORT_BY_INIT_PRIORITY(.init_array.*))
 .init_array.00099
                0x42070a00        0x4 C:/pio/offband-55.03.311/packages/framework-arduinoespressif32-libs/esp32c6/lib/libesp_system.a(startup.c.obj)
 *(.init_array)
 .init_array    0x42070a04        0x4 .pio/build/Xiao_C6_repeater_/src/main.cpp.o
 .init_array    0x42070a08        0x4 .pio/build/Xiao_C6_repeater_/lib4f2/libRadioLib.a(Module.cpp.o)
 .init_array    0x42070a0c        0x0 .pio/build/Xiao_C6_repeater_/lib4f2/libRadioLib.a(Empty.cpp.o)
"""

MAP_OFF_SAME = """\
Linker script and memory map

 .init_array.00099
                0x42070a00        0x4 C:/pio/offband-55.03.311/packages/framework-arduinoespressif32-libs/esp32c6/lib/libesp_system.a(startup.c.obj)
 .init_array    0x42070a04        0x4 C:/Dev/x/.pio/build-noarchive/Xiao_C6_repeater_/src/main.cpp.o
 .init_array    0x42070a08        0x4 C:/Dev/x/.pio/build-noarchive/Xiao_C6_repeater_/lib4f2/RadioLib/Module.cpp.o
"""

# Xtensa: the IDF linker script gathers .ctors input sections (copied from a real
# Heltec_v3_repeater map, trimmed).
MAP_XTENSA = """\
Linker script and memory map

                0x3c141154                        __init_array_start = ABSOLUTE (.)
 *(EXCLUDE_FILE(*crtbegin.* *crtend.*) .ctors SORT_BY_NAME(.ctors.*))
 .ctors         0x3c141188        0x4 .pio/build/Heltec_v3_repeater/libe0f/libWiFi.a(WiFi.cpp.o)
 .ctors.00101
                0x3c14118c        0x4 .pio/build/Heltec_v3_repeater/src/main.cpp.o
                0x3c1411d0                        __init_array_end = ABSOLUTE (.)
"""

MAP_OFF_EXTRA =MAP_OFF_SAME + """\
 .init_array    0x42070a0c        0x4 C:/Dev/x/.pio/build-noarchive/Xiao_C6_repeater_/lib9c1/AsyncTCP/AsyncTCP.cpp.o
"""


def main():
    print("parsing")
    syms = chk.parse_nm(NM_ELF_ON)
    expect(("esp_ota_custom_hook", "w") in syms and ("app_main", "T") in syms,
           "nm lines with and without an address")
    expect(chk.weak_symbols(syms) == {"esp_task_wdt_isr_user_handler", "esp_ota_custom_hook",
                                      "_ZN6Stream9timedReadEv"},
           "weak set holds weak definitions and weak references only")
    lib = chk.parse_nm(NM_LIB_CLEAN)
    expect(chk.strong_symbols(lib) == {"_ZN6Module5beginEv", "_ZN6SX12625beginEv"},
           "archive member headers skipped; W and U are not strong")
    objs = chk.init_array_objects(MAP_ON)
    expect(len(objs) == 3 and objs[0].endswith("libesp_system.a(startup.c.obj)"),
           "a long section name with its address on the next line (got %r)" % objs)
    expect(not any("Empty.cpp.o" in o for o in objs), "a zero-size .init_array entry is not a constructor")
    expect(not any("Gone.cpp.o" in o for o in objs), "the discarded-sections block is not the image")
    xt = chk.init_array_objects(MAP_XTENSA)
    expect(xt == [".pio/build/Heltec_v3_repeater/libe0f/libWiFi.a(WiFi.cpp.o)",
                  ".pio/build/Heltec_v3_repeater/src/main.cpp.o"],
           "xtensa .ctors entries are constructors; the EXCLUDE_FILE pattern line is not (got %r)" % xt)
    expect(chk.init_array_objects(" .init_array    0x1        0x4 a.o\n") == [],
           "a map with no memory-map header yields nothing, which check_env treats as an error")
    expect(chk.object_key(ON + "/lib4f2/libRadioLib.a(Module.cpp.o)", ON)
           == chk.object_key(OFF + "/lib4f2/RadioLib/Module.cpp.o", OFF) == ("lib4f2", "Module.cpp.o"),
           "an archived and a loose library object get one key, across build dirs")
    expect(chk.object_key(ON + "/src/main.cpp.o", ON) == chk.object_key(OFF + "/src/main.cpp.o", OFF),
           "src objects get one key across build dirs")
    expect(chk.object_key("C:\\pio\\pk\\lib\\libfoo.a(bar.o)", ON) == ("libfoo.a", "bar.o"),
           "a framework archive outside the build dir, Windows separators")
    expect(chk.object_key(".PIO/BUILD/Xiao_C6_repeater_/lib4f2/x.o", ON) == ("lib4f2", "x.o"),
           "build-dir match ignores case (Windows paths)")

    print("clean images that must pass")
    expect(chk.weak_override_findings(syms, {"lib4f2/libRadioLib.a": lib}, chk.parse_nm(NM_ELF_OFF_SAME)) == [],
           "no library defines a weak-bound symbol strongly")
    expect(chk.constructor_diff(chk.init_array_objects(MAP_ON), chk.init_array_objects(MAP_OFF_SAME), ON, OFF) == [],
           "the same constructors with archiving on and off")

    print("defects that must fail")
    f = chk.weak_override_findings(syms, {"lib7aa/libHooks.a": chk.parse_nm(NM_LIB_OVERRIDE)}, [])
    expect(f == [("esp_ota_custom_hook", "lib7aa/libHooks.a")],
           "a library's strong definition of a weak reference, left in its archive (got %r)" % f)
    f = chk.weak_override_findings(syms, {}, chk.parse_nm(NM_ELF_OFF_OVERRIDE))
    expect(f == [("esp_task_wdt_isr_user_handler", "the unarchived image")],
           "the unarchived image binds strongly what the archived one binds weakly (got %r)" % f)
    f = chk.constructor_diff(chk.init_array_objects(MAP_ON), chk.init_array_objects(MAP_OFF_EXTRA), ON, OFF)
    expect(f == [(("lib9c1", "AsyncTCP.cpp.o"), 1)],
           "an object with a constructor linked only without archiving (got %r)" % f)
    two = MAP_OFF_SAME + MAP_OFF_SAME.splitlines(True)[-1]
    f = chk.constructor_diff(chk.init_array_objects(MAP_ON), chk.init_array_objects(two), ON, OFF)
    expect(f == [(("lib4f2", "Module.cpp.o"), 1)], "counts matter, not just presence (got %r)" % f)

    print("reviewed differences")
    expect(chk.reviewed_name(OFF + "/lib4f2/RadioLib/utils/CRC.cpp.o", OFF) == "RadioLib/utils/CRC.cpp.o",
           "a loose library object is named by library and path, without the hash folder")
    expect(chk.reviewed_name(ON + "/libFrameworkArduino.a(IPAddress.cpp.o)", ON)
           == "libFrameworkArduino.a(IPAddress.cpp.o)", "the build's own core archive")
    expect(chk.reviewed_name("C:\\pio\\pk\\esp32c3\\lib\\libesp_wifi.a(wifi_init.c.obj)", OFF)
           == "libesp_wifi.a(wifi_init.c.obj)", "a framework archive, Windows separators")
    wifi_off = [OFF + "/lib0e1/WiFi/WiFi.cpp.o"]
    wifi_key = chk.object_key(wifi_off[0], OFF)
    bw, bc, rv = chk.split_reviewed([], [(wifi_key, 1)], [], wifi_off, OFF)
    expect(bw == [] and bc == [] and len(rv) == 1 and "WiFi/WiFi.cpp.o" in rv[0],
           "a listed constructor drop is reviewed, with its reason (got %r %r)" % (bc, rv))
    other_off = [OFF + "/lib0e1/OtherLib/WiFi.cpp.o"]
    bw, bc, rv = chk.split_reviewed([], [(chk.object_key(other_off[0], OFF), 1)], [], other_off, OFF)
    expect(bc and not rv, "the same file name from another library is not reviewed (got %r)" % rv)
    two = [OFF + "/lib0e1/WiFi/WiFi.cpp.o", OFF + "/lib0e1/WiFi/extra/WiFi.cpp.o"]
    k = chk.object_key(two[0], OFF)
    expect(k == chk.object_key(two[1], OFF), "two same-named objects in one library share a key")
    bw, bc, rv = chk.split_reviewed([], [(k, 1)], [], two, OFF)
    expect(bc == [(k, 1)] and not rv,
           "a shared key with one unreviewed object behind it stays a finding (got %r)" % rv)
    reg_off = [OFF + "/lib0e1/SomeLib/Registrar.cpp.o"]
    bw, bc, rv = chk.split_reviewed([], [(chk.object_key(reg_off[0], OFF), 1)], [], reg_off, OFF)
    expect(bc == [(("lib0e1", "Registrar.cpp.o"), 1)] and not rv, "an unlisted drop stays a finding")
    no_timers = [("xTimerCreateTimerTask", "W"), ("app_main", "T")]
    timers = no_timers + [("xTimerCreate", "T")]
    tf = [("xTimerCreateTimerTask", "the unarchived image")]
    bw, bc, rv = chk.split_reviewed(tf, [], no_timers, [], OFF)
    expect(bw == [] and len(rv) == 1, "the weak timer-task stub is reviewed when no timer API is linked")
    bw, bc, rv = chk.split_reviewed(tf, [], timers, [], OFF)
    expect(bw == tf and not rv, "it stays a finding when the archived image uses a timer API")
    lf = [("xTimerCreateTimerTask", "lib7aa/libTimers.a")]
    bw, bc, rv = chk.split_reviewed(lf, [], no_timers, [], OFF)
    expect(bw == lf, "a library's strong definition of it is never reviewed away")

    print("the unarchived build's config")
    text = chk.off_conf_text(".pio\\build-noarchive\\lib_archive_off.ini")
    lines = [l.strip() for l in text.splitlines()]
    expect(lines.index("platformio.ini") < lines.index(".pio/build-noarchive/lib_archive_off.ini"),
           "platformio.ini is read before the override, so the override wins")
    expect("lib_archive = no" in chk.OVERRIDE_TEXT and chk.OVERRIDE_TEXT.startswith("[esp32_base]"),
           "the override turns archiving off in esp32_base, where it is turned on")

    print("unreadable input is an error, never a pass")
    try:
        chk.elf_machine(os.path.abspath(__file__))
        expect(False, "a non-ELF file raises")
    except chk.InputError:
        expect(True, "a non-ELF file raises")
    try:
        chk.read(os.path.join(os.path.dirname(os.path.abspath(__file__)), "no-such-file.map"))
        expect(False, "a missing map raises")
    except chk.InputError:
        expect(True, "a missing map raises")

    if FAILURES:
        print("\n%d FAILED" % len(FAILURES))
        return 1
    print("\nall passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
