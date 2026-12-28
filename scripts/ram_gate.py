# Offband #2746 (#2740): PlatformIO post-build step. Fails a GUI build whose fixed
# internal-RAM use is over its ceiling in scripts/ram_budget.json, and fails a GUI
# build that has no ceiling. Every other build is skipped. It also fails any build
# that puts its tables in PSRAM on a quad-PSRAM board without TableStorage's
# add-to-heap step (#2747), whether or not it is a GUI build. The decision lives in
# scripts/ram_gate_core.py, which is host-tested by scripts/test_ram_gate.py.
#
# If it can't measure (no ELF, unreadable budget), it fails: a missing measurement
# is never a pass, as in scripts/size_gate.py.

import os
import sys

Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

sys.path.insert(0, os.path.join(env.subst("$PROJECT_DIR"), "scripts"))  # noqa: F821
import ram_gate_core as core  # noqa: E402

elf = env.subst("$BUILD_DIR/${PROGNAME}.elf")  # noqa: F821


def memory_type(env):
    """The board's Arduino memory type (qio_qspi, qio_opi, ...), with any
    board_build.arduino.memory_type override applied. Empty when there is none."""
    try:
        return env.BoardConfig().get("build.arduino.memory_type", "")
    except Exception:  # no board (native env): nothing to check
        return ""


def psram_boot_init(env):
    """True when the sdkconfig.h this build compiles against turns on
    CONFIG_SPIRAM_BOOT_INIT. False when it says otherwise or none is found, so the
    check then falls back to the memory type alone."""
    for inc in env.get("CPPPATH", []):
        path = os.path.join(env.subst(str(inc)), "sdkconfig.h")
        if os.path.isfile(path):
            try:
                with open(path, encoding="utf-8", errors="replace") as fh:
                    return core.sdkconfig_boot_init(fh.read())
            except OSError:
                return False
    return False


def ram_gate_action(source, target, env):
    name = env.subst("$PIOENV")
    defines = env.get("CPPDEFINES", [])
    try:
        ok, line = core.check(name, defines, elf)
        hook_ok, hook_line = True, None
        if core.define_value(defines, "OFFBAND_TABLES_IN_PSRAM") == "1":
            # #2747: a quad-PSRAM build must carry the tables' add-to-heap step.
            hook_ok, hook_line = core.check_psram_hook(defines, memory_type(env), elf,
                                                       psram_boot_init(env))
    except core.GateError as exc:
        print("ram-gate: FAIL  %s: %s" % (name, exc))
        env.Exit(1)
        return
    print("ram-gate: %s  [%s]" % (line, name))
    if hook_line:
        print("psram-hook: %s  [%s]" % (hook_line, name))
    if not (ok and hook_ok):
        env.Exit(1)


# Same wiring as size_gate.py: an always-built alias on the ELF, with buildprog
# depending on it, so a build restored from cache still runs the check.
gate = env.Alias("offband_ram_gate", elf, ram_gate_action)  # noqa: F821
env.AlwaysBuild(gate)  # noqa: F821
env.Depends("buildprog", gate)  # noqa: F821
