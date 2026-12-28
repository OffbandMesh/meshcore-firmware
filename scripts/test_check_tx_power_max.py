#!/usr/bin/env python3
"""Offband #2761: tests for check_tx_power_max.py.

Run:  python scripts/test_check_tx_power_max.py
Exit: 0 on pass, nonzero with a clear failure message otherwise.
Stdlib only, no PlatformIO: each case feeds the REAL evaluate() a resolved config
in the shape `pio project config --json-output` returns.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_tx_power_max as chk  # noqa: E402

FAILURES = []
NRF = "nordicnrf52"


def expect(condition, label):
    if condition:
        print("  pass  %s" % label)
    else:
        print("  FAIL  %s" % label)
        FAILURES.append(label)


def env(name, flags, platform=NRF, unflags=None):
    opts = [["platform", platform], ["build_flags", flags]]
    if unflags is not None:
        opts.append(["build_unflags", unflags])
    return ["env:" + name, opts]


def main():
    print("positive: the patterns that must pass")
    n, f = chk.evaluate([env("g2", ["-D LORA_TX_POWER=7", "-D MAX_LORA_TX_POWER=19"])])
    expect(n == 1 and f == [], "boot under the maximum (Station G2 today)")
    n, f = chk.evaluate([env("w12", ["-D LORA_TX_POWER=4 -D MAX_LORA_TX_POWER=4"])])
    expect(n == 1 and f == [], "boot equal to the maximum, joined on one line (W12 today)")
    n, f = chk.evaluate([env("l1", ["-D LORA_TX_POWER=22"])])
    expect(n == 0 and f == [], "no maximum set: not checked")
    n, f = chk.evaluate([env("t", ["-D LORA_TX_POWER=30", "-D MAX_LORA_TX_POWER=22"],
                             platform="native")])
    expect(n == 0 and f == [], "native host-test envs are skipped")
    n, f = chk.evaluate([env("a", ["-D LORA_TX_POWER=30", "-D LORA_TX_POWER=10",
                                   "-D MAX_LORA_TX_POWER=22"])])
    expect(f == [], "the last -D wins, as for the compiler")
    n, f = chk.evaluate([env("a", ["-D LORA_TX_POWER=-4", "-D MAX_LORA_TX_POWER=4"])])
    expect(f == [], "a negative boot value reads as a number")
    n, f = chk.evaluate([env("a", ["-D LORA_TX_POWER=10 ; -D LORA_TX_POWER=30",
                                   "-D MAX_LORA_TX_POWER=22"])])
    expect(f == [], "an ini ; comment is not read as a flag")
    n, f = chk.evaluate([env("a", ["-D LORA_TX_POWER=22", "-D MAX_LORA_TX_POWER=19"],
                             unflags=["-D MAX_LORA_TX_POWER"])])
    expect(n == 0 and f == [], "a maximum removed by build_unflags is not checked")

    print("negative: the patterns that must fail")
    n, f = chk.evaluate([env("bad", ["-D LORA_TX_POWER=22", "-D MAX_LORA_TX_POWER=19"])])
    expect(len(f) == 1 and "above its own" in f[0], "boot above the maximum")
    n, f = chk.evaluate([env("bad", ["-D LORA_TX_POWER=10", "-D MAX_LORA_TX_POWER=22",
                                     "-D LORA_TX_POWER=30"])])
    expect(len(f) == 1, "a later -D raising the boot value above the maximum")
    n, f = chk.evaluate([env("bad", ["-D MAX_LORA_TX_POWER=19"])])
    expect(len(f) == 1 and "no LORA_TX_POWER" in f[0], "a maximum with no boot value")
    n, f = chk.evaluate([env("bad", ["-D LORA_TX_POWER=7", "-D MAX_LORA_TX_POWER=PA_MAX"])])
    expect(len(f) == 1 and "not a plain integer" in f[0], "a maximum the check can't read")
    n, f = chk.evaluate([env("bad", ["-D LORA_TX_POWER=7", "-D MAX_LORA_TX_POWER=19",
                                     "-U MAX_LORA_TX_POWER", "-D MAX_LORA_TX_POWER=4"])])
    expect(len(f) == 1, "-U then a lower redefinition is what the compiler sees")
    n, f = chk.evaluate([env("bad", ["-D LORA_TX_POWER=7", "-D MAX_LORA_TX_POWER=19"],
                             unflags=["-D LORA_TX_POWER=7"])])
    expect(len(f) == 1 and "no LORA_TX_POWER" in f[0],
           "a boot value removed by build_unflags leaves the maximum unpaired")

    if FAILURES:
        print("\n%d case(s) failed." % len(FAILURES))
        return 1
    print("\nall cases pass.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
