"""Offband #2746 (#2740): the internal-RAM decision for GUI builds, kept free of
PlatformIO so it can be tested on a host.

Why this exists
---------------
On 2026-12-26 the R8 GUI build's fixed internal-RAM use had doubled, from about
110 KB to 221 KB, because the contact tables sat in internal RAM. The board
booted with 9.7 KB free, the TF card stopped mounting, and every build stayed
green (#2740). Nothing watched internal RAM, only flash.

What it measures
----------------
The image's fixed internal SRAM use, from the ELF's section headers: every
.iram0.* and .dram0.* section plus .noinit. On the ESP32-S3, IRAM and DRAM are
carved from the same internal SRAM, so code placed in IRAM costs heap as surely
as a .bss array. .dram0.dummy is excluded: it is the linker's placeholder for
the DRAM addresses that alias IRAM, already counted through .iram0.*.

What it does not measure
------------------------
Run-time allocations (BLE, LVGL, task stacks) never appear in an image. The
budget allows for them: for a board measured on a unit, the ceiling is today's
fixed use plus what the board can give up and still keep the after-boot floor
free. The boot report (OFFBAND_HEAP_STAGES) is where that number comes from.

The budget lives in scripts/ram_budget.json: one entry per GUI env, each with
`max_bytes` and the `evidence` it was set from. A GUI env with no entry fails:
a new board is covered by the guard the day it is added, not when someone
remembers it.
"""

import json
import os
import struct

BUDGET_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "ram_budget.json")

EXCLUDED = {".dram0.dummy"}


class GateError(Exception):
    """The gate couldn't measure. A missing measurement is never a pass."""


def section_sizes(elf_bytes):
    """Return {section name: size} from a 32-bit little-endian ELF image."""
    data = bytes(elf_bytes or b"")
    if len(data) < 52 or data[:4] != b"\x7fELF":
        raise GateError("not an ELF file")
    if data[4] != 1 or data[5] != 1:
        raise GateError("not a 32-bit little-endian ELF (class %d, data %d)" % (data[4], data[5]))
    shoff, = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 0x2E)
    if shentsize < 40 or shnum == 0 or shstrndx >= shnum or shoff + shnum * shentsize > len(data):
        raise GateError("the ELF's section table is missing or truncated")

    def header(i):
        return struct.unpack_from("<IIIIII", data, shoff + i * shentsize)

    _, _, _, _, str_off, str_size = header(shstrndx)
    if str_off + str_size > len(data):
        raise GateError("the ELF's section-name table is truncated")
    names = data[str_off:str_off + str_size]
    sizes = {}
    for i in range(shnum):
        name_off, _, _, _, _, size = header(i)
        end = names.find(b"\0", name_off)
        name = names[name_off:end if end >= 0 else len(names)].decode("ascii", "replace")
        if name:
            sizes[name] = sizes.get(name, 0) + size
    return sizes


SHT_SYMTAB = 2
SHN_UNDEF = 0  # a symbol's section index when the image only refers to it


def symbol_names(elf_bytes):
    """Return the set of names DEFINED in the ELF's symbol table (.symtab). An
    undefined reference (st_shndx SHN_UNDEF) is not counted: a name the image only
    refers to is not code the image carries."""
    data = bytes(elf_bytes or b"")
    section_sizes(data)  # the same header checks, so a bad file fails the same way
    shoff, = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", data, 0x2E)

    def header(i):  # name, type, flags, addr, offset, size, link, info, align, entsize
        return struct.unpack_from("<IIIIIIIIII", data, shoff + i * shentsize)

    for i in range(shnum):
        _, kind, _, _, off, size, link, _, _, entsize = header(i)
        if kind != SHT_SYMTAB:
            continue
        if entsize < 16 or link >= shnum or off + size > len(data):
            raise GateError("the ELF's symbol table is malformed")
        _, _, _, _, str_off, str_size, _, _, _, _ = header(link)
        if str_off + str_size > len(data):
            raise GateError("the ELF's symbol-name table is truncated")
        strings = data[str_off:str_off + str_size]
        names = set()
        for e in range(off, off + size - entsize + 1, entsize):
            name_off, _, _, _, _, shndx = struct.unpack_from("<IIIBBH", data, e)
            if shndx == SHN_UNDEF or name_off >= len(strings):
                continue
            end = strings.find(b"\0", name_off)
            name = strings[name_off:end if end >= 0 else len(strings)].decode("ascii", "replace")
            if name:
                names.add(name)
        return names
    raise GateError("the ELF has no symbol table: it was stripped")


# #2747. On quad-PSRAM ESP32-S3 boards Arduino adds PSRAM to the heap only after
# global constructors, so the tables need TableStorage's own add-to-heap step.
PSRAM_HOOK = "offband_table_psram_hook"
# offband::tableAlloc(size_t, TablePlace*), mangled. The "10" is its name's length,
# so offband::tableAllocWith ("14tableAllocWith") never matches, and the prefix
# stops before the parameter list, whose size_t letter differs by target.
TABLE_ALLOC_PREFIX = "_ZN7offband10tableAllocE"


def carries_tables(names):
    """True when the image links TableStorage's allocator, so it has tables to place.
    A repeater or room server that never builds a table has neither it nor the hook."""
    return any(n.startswith(TABLE_ALLOC_PREFIX) for n in names)


def iter_defines(cppdefines):
    """Yield (name, value) for every define in any of SCons's CPPDEFINES shapes:
    a string, a dict, or a list of strings, (name, value) pairs and dicts. A
    define given without a value has the value "1", as the compiler sees it."""
    if not cppdefines:
        return
    items = [cppdefines] if isinstance(cppdefines, (str, dict)) else cppdefines
    for d in items:
        if isinstance(d, dict):
            for name, value in d.items():
                yield str(name), ("1" if value is None else str(value))
        elif isinstance(d, (list, tuple)):
            if d:
                yield str(d[0]), (str(d[1]) if len(d) > 1 and d[1] is not None else "1")
        else:
            name, _, value = str(d).partition("=")
            yield name, (value or "1")


def define_value(cppdefines, wanted):
    """The value of a -D define in any of SCons's CPPDEFINES shapes, or None."""
    for name, value in iter_defines(cppdefines):
        if name == wanted:
            return value
    return None


def sdkconfig_boot_init(text):
    """True when an ESP-IDF sdkconfig.h turns on CONFIG_SPIRAM_BOOT_INIT, which
    adds PSRAM to the heap before global constructors run."""
    for line in str(text or "").splitlines():
        parts = line.split()
        if len(parts) >= 3 and parts[0] == "#define" and parts[1] == "CONFIG_SPIRAM_BOOT_INIT":
            return parts[2] != "0"
    return False


def is_quad_psram(memory_type):
    """True for the Arduino memory types whose PSRAM is quad SPI, e.g. qio_qspi."""
    return str(memory_type or "").strip().lower().endswith("_qspi")


def check_psram_hook(cppdefines, memory_type, elf_path, boot_init=False):
    """Returns (ok, line). A build that puts its tables in PSRAM on a quad-PSRAM
    board must carry PSRAM_HOOK; every other build is skipped with ok True. So is a
    build whose sdkconfig adds PSRAM to the heap at boot (boot_init), because
    TableStorage then compiles the step out and needs none.
    Raises GateError when it cannot read the ELF."""
    if define_value(cppdefines, "OFFBAND_TABLES_IN_PSRAM") != "1":
        return True, "skip  tables are not in PSRAM"
    if not is_quad_psram(memory_type):
        return True, "skip  memory type %s is not quad PSRAM" % (memory_type or "unknown")
    if boot_init:
        return True, "skip  sdkconfig adds PSRAM to the heap at boot (CONFIG_SPIRAM_BOOT_INIT)"
    try:
        with open(elf_path, "rb") as fh:
            names = symbol_names(fh.read())
    except OSError as exc:
        raise GateError("could not read %s (%s)" % (elf_path, exc))
    if not carries_tables(names):
        return True, "skip  the image builds no tables (no offband::tableAlloc)"
    if PSRAM_HOOK in names:
        return True, "OK    quad PSRAM (%s): the tables' add-to-heap step is built in" % memory_type
    return False, ("FAIL  quad PSRAM (%s) with tables in PSRAM, but %s is not in the image: the "
                   "tables will fall back to internal RAM (#2747)" % (memory_type, PSRAM_HOOK))


def internal_bytes(sizes):
    """Fixed internal SRAM use: .iram0.*, .dram0.* (less the dummy) and .noinit."""
    counted = {n: s for n, s in sizes.items()
               if (n.startswith(".iram0.") or n.startswith(".dram0.") or n == ".noinit")
               and n not in EXCLUDED}
    if not any(n.startswith(".dram0.") for n in counted):
        raise GateError("no .dram0 sections: this is not an ESP32 image")
    return sum(counted.values())


def load_entry(env_name, path=BUDGET_FILE):
    """Return (max_bytes, evidence) for this env. Raises GateError when the file is
    unreadable, the env has no entry, or the entry is malformed."""
    try:
        with open(path, encoding="utf-8") as fh:
            doc = json.load(fh)
        envs = doc["envs"]
    except (OSError, ValueError, KeyError, TypeError) as exc:
        raise GateError("could not read the RAM budget %s (%s)" % (path, exc))
    entry = envs.get(env_name) if isinstance(envs, dict) else None
    if entry is None:
        raise GateError("%s is a GUI build with no internal-RAM budget: add it to %s, from a "
                        "build of this env and, once it has been measured on a unit, its boot report"
                        % (env_name, os.path.basename(path)))
    try:
        max_bytes = entry["max_bytes"]
        evidence = entry["evidence"]
    except (KeyError, TypeError):
        raise GateError("the RAM budget for %s needs max_bytes and evidence" % env_name)
    if not isinstance(max_bytes, int) or isinstance(max_bytes, bool) or max_bytes <= 0:
        raise GateError("the RAM budget for %s: max_bytes must be a positive whole number" % env_name)
    if not isinstance(evidence, str) or not evidence.strip():
        raise GateError("the RAM budget for %s: evidence must say where the number came from" % env_name)
    return max_bytes, evidence


def evaluate(used_bytes, max_bytes):
    """Return (ok, line). ok is False when the image is over its ceiling."""
    if not isinstance(used_bytes, int) or used_bytes <= 0:
        raise GateError("no internal-RAM figure to check")
    left = max_bytes - used_bytes
    line = "internal RAM %s bytes fixed, ceiling %s: %s bytes %s" % (
        format(used_bytes, ","), format(max_bytes, ","), format(abs(left), ","),
        "to spare" if left >= 0 else "OVER")
    return (left >= 0), ("OK    " if left >= 0 else "FAIL  ") + line


def is_gui(cppdefines):
    """True when the build defines OFFBAND_GUI, in any of SCons's CPPDEFINES shapes."""
    return any(name == "OFFBAND_GUI" for name, _ in iter_defines(cppdefines))


def check(env_name, cppdefines, elf_path, budget_path=BUDGET_FILE):
    """The whole decision for one build. Returns (ok, line); a non-GUI build is
    skipped with ok True. Raises GateError when it cannot measure."""
    if not is_gui(cppdefines):
        return True, "skip  not a GUI build"
    max_bytes, _ = load_entry(env_name, budget_path)
    try:
        with open(elf_path, "rb") as fh:
            sizes = section_sizes(fh.read())
    except OSError as exc:
        raise GateError("could not read %s (%s)" % (elf_path, exc))
    return evaluate(internal_bytes(sizes), max_bytes)
