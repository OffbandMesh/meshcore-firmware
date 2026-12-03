#!/usr/bin/env python
"""Offband #2302: prove that library archiving drops nothing an ESP32 image needs.

Why this exists
---------------
pioarduino turns `lib_archive` off unless the project sets it, so every library
object is linked whether anything calls it or not. #2302 turns archiving back on
in `[esp32_base]`, which saved 81.5 KB on the C6 repeater. Archiving changes what
the linker pulls in, and it can drop two kinds of object without a build error:

1. **A library's override of a weak function.** The linker pulls an archive
   member only to resolve a reference that is still undefined. A weak definition
   in the framework already resolves it, so a library's strong definition in an
   archive member nothing else needs is never pulled, and the weak default runs
   instead. Without archiving the object is linked and the strong one wins.
2. **A self-registering object.** An object whose only job is a static
   constructor that registers it somewhere, and that nothing else references, is
   never pulled from an archive. Without archiving it is linked and runs.

How it checks
-------------
Each env is built twice on the same platform: once as configured (archiving on)
and once with `lib_archive = no`, into its own build directory. `pio run` has no
per-option override, so the second build runs on a generated project config that
reads platformio.ini and then an override (see `off_conf_text`). The check fails
if that build still made library archives, so an override that didn't take can't
pass as a clean result.

- **Weak overrides.** In the archived image, every symbol that resolved to a
  weak definition, or stayed an undefined weak reference, is collected with
  `nm`. Then two sources of a strong definition are checked:
  - every library object and archive in the archived build (`nm` on them);
  - the unarchived image, where the same symbol is strongly defined.
  Either one means archiving dropped an override.
- **Constructors.** The constructor entries in each image's linker map are
  listed by object: `.init_array` on RISC-V, `.ctors` on xtensa. Any object that adds a constructor without archiving and not
  with it is a self-registering object archiving dropped.

Differences read and found safe are listed, each with its reason, in
REVIEWED_CONSTRUCTOR_DROPS and REVIEWED_WEAK; a weak entry also carries the
condition it holds under, checked on every image. Anything else is a finding.

A finding is a stop (plan §6): it names the symbol or object and its library.
Whether to keep archiving for that env or force the object in is the owner's.

Anything it can't read is a failure: a missing image, map or `nm`, a map with no
`.init_array` entries at all. A missing measurement is never a pass.

Usage
-----
    python scripts/check_lib_archive_links.py --build ENV [ENV ...]
        builds each env both ways (into .pio/build and .pio/build-noarchive),
        then checks it.
    python scripts/check_lib_archive_links.py ENV [ENV ...]
        checks builds that already exist.

Exit: 0 clean, 1 on any finding, 2 if an input can't be read or a build fails.
"""

import argparse
import collections
import glob
import os
import re
import shutil
import subprocess
import sys

ON_ROOT = os.path.join(".pio", "build")
OFF_ROOT = os.path.join(".pio", "build-noarchive")
# The off build's project config has to sit in the project root: PlatformIO takes
# the project directory from the config file's location.
OFF_CONF = "platformio.noarchive.ini"
OFF_OVERRIDE = os.path.join(OFF_ROOT, "lib_archive_off.ini")

# nm symbol types. Upper case is global. W/V: weak defined. w/v: weak undefined.
WEAK_TYPES = set("WVwv")
# Global types that are a real (strong) definition.
STRONG_TYPES = set("TDBRGSC")

ELF_MACHINES = {94: "xtensa", 243: "riscv32"}


class InputError(Exception):
    """An input the check needs is missing or unreadable."""


# ---------------------------------------------------------------- parsing

def parse_nm(text):
    """`nm` output -> list of (name, type). Handles both 'addr type name' and the
    'type name' form nm prints for undefined symbols. Archive member headers
    ('foo.o:') and blank lines are skipped."""
    out = []
    for line in text.splitlines():
        parts = line.split()
        if len(parts) == 3 and len(parts[1]) == 1:
            out.append((parts[2], parts[1]))
        elif len(parts) == 2 and len(parts[0]) == 1:
            out.append((parts[1], parts[0]))
    return out


def weak_symbols(elf_syms):
    """Names the image resolved to a weak definition, or left as a weak reference."""
    return {name for name, t in elf_syms if t in WEAK_TYPES}


def strong_symbols(syms):
    return {name for name, t in syms if t in STRONG_TYPES}


# RISC-V objects carry constructors in .init_array. Xtensa objects carry them in
# .ctors, which the IDF linker script gathers between __init_array_start and
# __init_array_end. Both are constructors.
INIT_RE = re.compile(r"^\s*(\.(?:init_array|ctors)(?:\.\S*)?)(?:\s+(0x[0-9a-fA-F]+)\s+(0x[0-9a-fA-F]+)\s+(\S.*))?\s*$")
ADDR_RE = re.compile(r"^\s+(0x[0-9a-fA-F]+)\s+(0x[0-9a-fA-F]+)\s+(\S.*)$")


def init_array_objects(map_text):
    """Linker map -> list of the object paths that put a non-empty .init_array
    input section into the image. GNU ld prints a long section name on its own
    line with the address, size and file on the next."""
    out = []
    lines = map_text.splitlines()
    # Only the memory map: the "Discarded input sections" block before it lists
    # sections that are NOT in the image, in the same line format.
    start = next((n for n, l in enumerate(lines) if l.startswith("Linker script and memory map")), None)
    if start is None:
        return out
    i = start
    while i < len(lines):
        m = INIT_RE.match(lines[i])
        if m:
            addr, size, path = m.group(2), m.group(3), m.group(4)
            if addr is None and i + 1 < len(lines):
                n = ADDR_RE.match(lines[i + 1])
                if n:
                    addr, size, path = n.group(1), n.group(2), n.group(3)
                    i += 1
            if path is not None and int(size, 16) > 0:
                out.append(path.strip())
        i += 1
    return out


def object_key(path, build_dir):
    """A name for an object that is the same whether it was linked loose or from an
    archive, and the same in both build directories.

    - `<build>/lib1a2/libRadioLib.a(Module.cpp.o)` and
      `<build>/lib1a2/RadioLib/Module.cpp.o` are both ('lib1a2', 'Module.cpp.o').
    - Anything else in the build dir keeps its path below the build dir.
    - An archive outside the build dir (the framework's) is ('libfoo.a', 'bar.o').
    """
    p = path.replace("\\", "/")
    member = None
    m = re.match(r"^(.*)\(([^()]+)\)$", p)
    if m:
        p, member = m.group(1), m.group(2)
    b = build_dir.replace("\\", "/").rstrip("/") + "/"
    rel = None
    low = p.lower()
    idx = low.find(b.lower())
    if idx >= 0:
        rel = p[idx + len(b):]
    if rel is not None:
        first = rel.split("/", 1)[0]
        if re.match(r"^lib[0-9a-f]+$", first):
            return (first, member or rel.rsplit("/", 1)[-1])
        return ("build", rel + ("(%s)" % member if member else ""))
    return (os.path.basename(p), member or "")


def constructor_diff(on_objects, off_objects, on_build, off_build):
    """Objects that add a constructor without archiving and not with it, as
    (key, count missing)."""
    on = collections.Counter(object_key(p, on_build) for p in on_objects)
    off = collections.Counter(object_key(p, off_build) for p in off_objects)
    return sorted((k, n - on.get(k, 0)) for k, n in off.items() if n > on.get(k, 0))


def reviewed_name(path, build_dir):
    """The name a reviewed entry uses for an object, with the build dir's lib<hash>
    folder removed, since the hash differs per env:

    - `<off>/lib4f2/RadioLib/utils/CRC.cpp.o` -> `RadioLib/utils/CRC.cpp.o`
    - `<build>/libFrameworkArduino.a(IPAddress.cpp.o)` -> `libFrameworkArduino.a(IPAddress.cpp.o)`
    - a framework or toolchain archive -> `libesp_wifi.a(wifi_init.c.obj)`
    """
    p = path.replace("\\", "/")
    member = None
    m = re.match(r"^(.*)\(([^()]+)\)$", p)
    if m:
        p, member = m.group(1), m.group(2)
    b = build_dir.replace("\\", "/").rstrip("/") + "/"
    idx = p.lower().find(b.lower())
    if idx >= 0:
        rel = p[idx + len(b):]
        parts = rel.split("/", 1)
        if re.match(r"^lib[0-9a-f]+$", parts[0]) and len(parts) == 2:
            rel = parts[1]
    else:
        rel = os.path.basename(p)
    return rel + ("(%s)" % member if member else "")


# Constructors the unarchived image links and the archived one doesn't, reviewed
# one by one (#2302). Each is a constructor that sets up only its own object, so
# when nothing in the image references the object, dropping both is the point of
# archiving. Without archiving, every object of every library a build compiles is
# linked, so a BLE companion carries the whole WiFi stack; archiving links only
# what something references. A drop not listed here fails the check: a
# constructor that registers itself somewhere the rest of the image reads is the
# case archiving breaks, and it has to be read before it is listed.
REVIEWED_CONSTRUCTOR_DROPS = {
    "WiFi/WiFi.cpp.o":
        "the global WiFiClass WiFi; its STA and AP members save `this` in file-static "
        "pointers that only their own event handlers read",
    "Network/NetworkManager.cpp.o":
        "the global NetworkManager Network; empty constructor",
    "libFrameworkArduino.a(IPAddress.cpp.o)":
        "the constants INADDR_NONE and IN6ADDR_ANY",
    "libesp_wifi.a(wifi_init.c.obj)":
        "IDF: sets the WiFi driver's own default log level; links with the WiFi driver",
    "libesp_hw_support.a(adc2_init_cal.c.obj)":
        "IDF: ADC2 calibration for WiFi; pulled only by wifi_init.c.obj (adc2_cal_include), "
        "so it links whenever the WiFi driver does",
    "libmbedcrypto.a(esp_ds_common.c.obj)":
        "IDF: creates the digital-signature peripheral's own lock (esp_ds_conn_lock)",
    "LittleFS/LittleFS.cpp.o":
        "the global LittleFSFS LittleFS; allocates its own implementation object",
    "Update/Updater.cpp.o":
        "the global UpdateClass Update; member initializers only",
    "AsyncTCP/AsyncTCP.cpp.o":
        "file-static queue and task handle, initialized to empty",
    "AsyncElegantOTA/AsyncElegantOTA.cpp.o":
        "the global AsyncElegantOtaClass AsyncElegantOTA",
    "RadioLib/utils/CRC.cpp.o":
        "the global RadioLibCRCInstance; unreferenced on SX127x boards",
    "RadioLib/modules/SX126x/SX126x_LR_FHSS.cpp.o":
        "a file-static RadioLibConvCode; unreferenced on SX127x boards",
    "Arduino_LPS22HB/BARO.cpp.o":
        "the global LPS22HBClass BARO, which stores its bus reference",
    "libstdc++.a(locale-inst.o)":
        "explicit instantiations of the char locale facets; the constructor initializes "
        "each facet's own static id, behind guard variables",
    "libstdc++.a(cxx11-locale-inst.o)":
        "as locale-inst.o, for the C++11 string ABI",
    "libstdc++.a(wlocale-inst.o)":
        "as locale-inst.o, for wchar_t",
    "libstdc++.a(cxx11-wlocale-inst.o)":
        "as locale-inst.o, for wchar_t and the C++11 string ABI",
}

TIMER_API_RE = re.compile(r"^(x|pv|v|ux)Timer")


def timer_task_unused(on_elf_syms):
    """True when the archived image calls no FreeRTOS software-timer API.

    FreeRTOS's tasks.c carries a weak xTimerCreateTimerTask that does nothing;
    timers.c has the real one, and links only when something uses a timer API.
    vTaskStartScheduler always calls xTimerCreateTimerTask, so it is bound
    strongly whenever timers.c is linked. With no other timer symbol in the image,
    the weak binding means there is no timer task because nothing posts to one."""
    names = {n for n, _t in on_elf_syms}
    return not any(TIMER_API_RE.match(n) for n in names if n != "xTimerCreateTimerTask")


# Weak bindings the unarchived image makes strong, accepted only when the
# condition holds in the archived image.
REVIEWED_WEAK = {
    "xTimerCreateTimerTask": (
        timer_task_unused,
        "the unarchived build links Network/NetworkEvents.cpp.o, which needs event "
        "groups, which need timers.c; the archived image uses no timer API, so it "
        "rightly starts no timer task"),
}


def split_reviewed(weak, ctors, on_syms, off_objects, off_dir):
    """Splits findings into (unreviewed weak, unreviewed ctors, reviewed lines).
    A constructor finding is reviewed only if every off-build object behind its key
    has a reviewed name."""
    names = collections.defaultdict(set)
    for p in off_objects:
        names[object_key(p, off_dir)].add(reviewed_name(p, off_dir))
    bad_weak, bad_ctors, reviewed = [], [], []
    for name, src in weak:
        entry = REVIEWED_WEAK.get(name)
        if src == "the unarchived image" and entry and entry[0](on_syms):
            reviewed.append("weak %s: %s" % (name, entry[1]))
        else:
            bad_weak.append((name, src))
    for key, n in ctors:
        objs = names.get(key) or {"%s(%s)" % key}
        if all(o in REVIEWED_CONSTRUCTOR_DROPS for o in objs):
            reviewed.extend("constructor %s: %s" % (o, REVIEWED_CONSTRUCTOR_DROPS[o]) for o in sorted(objs))
        else:
            bad_ctors.append((key, n))
    return bad_weak, bad_ctors, reviewed


def weak_override_findings(on_elf_syms, lib_syms_by_file, off_elf_syms):
    """Symbols the archived image binds weakly that a library defines strongly.
    lib_syms_by_file: {library file: [(name, type)]}. Returns [(symbol, source)]."""
    weak = weak_symbols(on_elf_syms)
    findings = set()
    for lib, syms in lib_syms_by_file.items():
        for name in strong_symbols(syms) & weak:
            findings.add((name, lib))
    for name in strong_symbols(off_elf_syms) & weak:
        findings.add((name, "the unarchived image"))
    return sorted(findings)


# ---------------------------------------------------------------- tools

def elf_machine(path):
    try:
        with open(path, "rb") as f:
            head = f.read(20)
    except OSError as exc:
        raise InputError("can't read %s: %s" % (path, exc))
    if len(head) < 20 or head[:4] != b"\x7fELF":
        raise InputError("%s is not an ELF file" % path)
    order = "little" if head[5] == 1 else "big"
    return int.from_bytes(head[18:20], order)


def find_nm(elf):
    """The nm from this project's package store that reads this image's architecture."""
    arch = ELF_MACHINES.get(elf_machine(elf))
    if arch is None:
        raise InputError("%s: unknown ELF machine %d" % (elf, elf_machine(elf)))
    out = subprocess.run(["pio", "project", "config", "--json-output"], capture_output=True, text=True)
    pkgs = None
    try:
        import json
        for name, opts in json.loads(out.stdout):
            if name == "platformio":
                pkgs = dict(opts).get("packages_dir")
    except ValueError:
        pass
    if not pkgs:
        raise InputError("can't read [platformio] packages_dir to find nm")
    pattern = os.path.join(pkgs, "toolchain-*", "bin", "%s-*-nm*" % arch)
    hits = sorted(h for h in glob.glob(pattern) if os.path.isfile(h))
    if not hits:
        raise InputError("no %s nm under %s" % (arch, pkgs))
    return hits[0]


def run_nm(nm, path):
    r = subprocess.run([nm, path], capture_output=True, text=True, errors="replace")
    if r.returncode != 0:
        raise InputError("nm failed on %s: %s" % (path, r.stderr.strip()))
    return parse_nm(r.stdout)


def library_files(build_dir):
    """Every library object and archive in a build: the lib<hash>/ folders."""
    files = []
    for libdir in glob.glob(os.path.join(build_dir, "lib*")):
        if not os.path.isdir(libdir) or not re.match(r"^lib[0-9a-f]+$", os.path.basename(libdir)):
            continue
        for root, _dirs, names in os.walk(libdir):
            for n in names:
                if n.endswith(".a") or n.endswith(".o"):
                    files.append(os.path.join(root, n))
    return sorted(files)


def read(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError as exc:
        raise InputError("can't read %s: %s" % (path, exc))


def off_conf_text(override_path):
    """The project config for the unarchived build.

    `pio run` has no per-option override, so the off build runs on a generated
    config that reads platformio.ini (and through it every extra config it names)
    and then a one-line override. PlatformIO reads each file's extra_configs in
    order, so the override is read last and wins."""
    return ("; Generated by scripts/check_lib_archive_links.py (#2302). Deleted when it exits.\n"
            "[platformio]\nextra_configs =\n    platformio.ini\n    %s\n" % override_path.replace("\\", "/"))


OVERRIDE_TEXT = "[esp32_base]\nlib_archive = no\n"


def write_off_conf():
    os.makedirs(OFF_ROOT, exist_ok=True)
    with open(OFF_OVERRIDE, "w", encoding="utf-8") as fh:
        fh.write(OVERRIDE_TEXT)
    with open(OFF_CONF, "w", encoding="utf-8") as fh:
        fh.write(off_conf_text(OFF_OVERRIDE))


def remove_off_conf():
    for p in (OFF_CONF, OFF_OVERRIDE):
        if os.path.isfile(p):
            os.remove(p)


def build(env, off):
    cmd = ["pio", "run", "-e", env]
    envvars = dict(os.environ)
    # pioarduino's tool installer refuses to run when MSYSTEM is set (Git Bash on
    # Windows), and the build then fails for want of a compiler it never installed.
    envvars.pop("MSYSTEM", None)
    # The constructor check reads the linker map. This is the same flag
    # scripts/size_matrix.py builds with, so its builds serve as the archived side.
    envvars["PLATFORMIO_BUILD_FLAGS"] = "-Wl,-Map,${BUILD_DIR}/firmware.map"
    if off:
        cmd += ["-c", OFF_CONF]
        envvars["PLATFORMIO_BUILD_DIR"] = os.path.abspath(OFF_ROOT)
        # Always from clean. Reusing an earlier build dir here once gave an image
        # byte-identical to the archived one, with the old archives still in it.
        stale = os.path.join(OFF_ROOT, env)
        if os.path.isdir(stale):
            shutil.rmtree(stale)
    r = subprocess.run(cmd, env=envvars, capture_output=True, text=True, errors="replace")
    if r.returncode != 0:
        # Usage errors and some tool failures go to stderr only.
        tail = "\n".join((r.stdout + "\n" + r.stderr).strip().splitlines()[-15:])
        raise InputError("%s build (archiving %s) failed:\n%s" % (env, "off" if off else "on", tail))


def check_env(env):
    on_dir, off_dir = os.path.join(ON_ROOT, env), os.path.join(OFF_ROOT, env)
    on_elf, off_elf = os.path.join(on_dir, "firmware.elf"), os.path.join(off_dir, "firmware.elf")
    for p in (on_elf, off_elf):
        if not os.path.isfile(p):
            raise InputError("no image at %s" % p)
    nm = find_nm(on_elf)
    on_syms, off_syms = run_nm(nm, on_elf), run_nm(nm, off_elf)
    libs = {}
    for lf in library_files(on_dir):
        libs[os.path.relpath(lf, on_dir)] = run_nm(nm, lf)
    if not libs:
        raise InputError("%s: no library objects or archives under %s" % (env, on_dir))
    off_archives = [f for f in library_files(off_dir) if f.endswith(".a")]
    if off_archives:
        # An override that didn't apply would compare archived with archived and pass.
        raise InputError("%s: the unarchived build still made library archives (%s), so "
                         "lib_archive = no did not apply" % (env, os.path.relpath(off_archives[0], off_dir)))
    weak = weak_override_findings(on_syms, libs, off_syms)

    on_map, off_map = read(os.path.join(on_dir, "firmware.map")), read(os.path.join(off_dir, "firmware.map"))
    on_ctors, off_ctors = init_array_objects(on_map), init_array_objects(off_map)
    if not on_ctors or not off_ctors:
        raise InputError("%s: a linker map lists no .init_array entries, so the constructor "
                         "check can't tell anything" % env)
    ctors = constructor_diff(on_ctors, off_ctors, on_dir, off_dir)
    weak, ctors, reviewed = split_reviewed(weak, ctors, on_syms, off_ctors, off_dir)
    return weak, ctors, reviewed, len(weak_symbols(on_syms)), len(libs), len(on_ctors), len(off_ctors)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("envs", nargs="+")
    ap.add_argument("--build", action="store_true", help="build each env both ways first")
    ap.add_argument("--workers", type=int, default=1, help="envs built at once, with --build")
    ap.add_argument("--verbose", action="store_true", help="list each reviewed difference and its reason")
    args = ap.parse_args(argv)

    def prepare(env):
        """Build one env both ways; returns an error string, or None."""
        try:
            build(env, off=False)
            build(env, off=True)
        except InputError as exc:
            return str(exc)
        return None

    build_errors = {}
    if args.build:
        import concurrent.futures as cf
        write_off_conf()
        try:
            with cf.ThreadPoolExecutor(max_workers=max(1, args.workers)) as ex:
                for env, err in zip(args.envs, ex.map(prepare, args.envs)):
                    if err:
                        build_errors[env] = err
        finally:
            remove_off_conf()

    status = 0
    for env in args.envs:
        try:
            if env in build_errors:
                raise InputError(build_errors[env])
            weak, ctors, reviewed, nweak, nlibs, non, noff = check_env(env)
        except InputError as exc:
            print("ERROR %s: %s" % (env, exc))
            status = max(status, 2)
            continue
        if weak or ctors:
            print("FAIL  %s" % env)
            for name, src in weak:
                print("        weak override lost: %s, strong in %s" % (name, src))
            for (lib, obj), n in ctors:
                print("        constructor dropped: %s in %s (%d)" % (obj, lib, n))
            status = max(status, 1)
        else:
            print("OK    %s  (%d weak symbols vs %d library files; constructors %d on, %d off; "
                  "%d reviewed differences)" % (env, nweak, nlibs, non, noff, len(reviewed)))
        if args.verbose:
            for line in reviewed:
                print("        reviewed %s" % line)
    return status


if __name__ == "__main__":
    sys.exit(main())
