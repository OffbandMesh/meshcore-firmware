# Offband #2746 (#2740): PlatformIO post-build step. Fails a GUI build whose fixed
# internal-RAM use is over its ceiling in scripts/ram_budget.json, and fails a GUI
# build that has no ceiling. Every other build is skipped. The decision lives in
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


def ram_gate_action(source, target, env):
    name = env.subst("$PIOENV")
    try:
        ok, line = core.check(name, env.get("CPPDEFINES", []), elf)
    except core.GateError as exc:
        print("ram-gate: FAIL  %s: %s" % (name, exc))
        env.Exit(1)
        return
    print("ram-gate: %s  [%s]" % (line, name))
    if not ok:
        env.Exit(1)


# Same wiring as size_gate.py: an always-built alias on the ELF, with buildprog
# depending on it, so a build restored from cache still runs the check.
gate = env.Alias("offband_ram_gate", elf, ram_gate_action)  # noqa: F821
env.AlwaysBuild(gate)  # noqa: F821
env.Depends("buildprog", gate)  # noqa: F821
