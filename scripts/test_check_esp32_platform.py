#!/usr/bin/env python
"""Self-test for check_esp32_platform.py (#2304). Positive and negative cases."""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_esp32_platform as chk  # noqa: E402

FAILURES = []
URL = "https://github.com/pioarduino/platform-espressif32/releases/download/%s/platform-espressif32.zip"
PIN = URL % "55.03.311"


def expect(condition, label):
    print("  %s  %s" % ("pass" if condition else "FAIL", label))
    if not condition:
        FAILURES.append(label)


def config(base_platform=PIN, envs=None, base=True):
    """A minimal resolved config, shaped like `pio project config --json-output`.
    envs: {name: (platform, lib_archive)}; lib_archive None leaves it unset."""
    cfg = []
    if base:
        opts = [["lib_archive", "yes"]]
        if base_platform is not None:
            opts.insert(0, ["platform", base_platform])
        cfg.append(["esp32_base", opts])
    if envs is None:
        envs = {"Xiao_C6_repeater_": (PIN, "yes"), "heltec_v4_companion_radio_ble": (PIN, "yes")}
    for name, (platform, archive) in envs.items():
        opts = [["platform", platform]]
        if archive is not None:
            opts.append(["lib_archive", archive])
        cfg.append(["env:" + name, opts])
    return cfg


def main():
    print("clean configs that must pass")
    expect(chk.check_config(config()) == [], "every ESP32 env on the pin, archiving on")
    expect(chk.check_config(config(envs={"s3": (PIN, "yes"), "rak": ("nordicnrf52", None),
                                         "pico": ("raspberrypi", None), "native": ("native", None)})) == [],
           "non-ESP32 envs are ignored, archiving and all")
    expect(chk.check_config(config(envs={"s3": (PIN, "True"), "c3": (PIN, "1")})) == [],
           "lib_archive spellings PlatformIO accepts as true")

    print("defects that must fail")
    f = chk.check_config(config(envs={"s3": (PIN, "yes"), "c6": (URL % "53.03.13-1", "yes")}))
    expect(len(f) == 1 and f[0].startswith("c6:") and "53.03.13-1" in f[0],
           "an env that sets its own pioarduino version (got %r)" % f)
    f = chk.check_config(config(envs={"s3": ("platformio/espressif32@6.11.0", "yes")}))
    expect(len(f) == 1 and "6.11.0" in f[0], "an env back on the registry espressif32 (got %r)" % f)
    f = chk.check_config(config(envs={"s3": ("espressif32", "yes")}))
    expect(len(f) == 1 and "s3:" in f[0], "an env on an unversioned espressif32 (got %r)" % f)
    f = chk.check_config(config(envs={"s3": ("https://github.com/someone/platform-espressif32.git", "yes")}))
    expect(len(f) == 1 and "someone" in f[0], "an env on a fork of the platform (got %r)" % f)
    f = chk.check_config(config(envs={"s3": (PIN, "no")}))
    expect(len(f) == 1 and "lib_archive is 'no'" in f[0], "an env that turns archiving off (got %r)" % f)
    f = chk.check_config(config(envs={"s3": (PIN, None)}))
    expect(len(f) == 1 and "(unset)" in f[0], "an env where archiving doesn't resolve (got %r)" % f)
    f = chk.check_config(config(envs={"s3": (URL % "53.03.13-1", "no")}))
    expect(len(f) == 2, "both defects on one env are both reported (got %r)" % f)
    f = chk.check_config(config(base=False))
    expect(len(f) == 1 and "[esp32_base] is missing" in f[0], "no [esp32_base] (got %r)" % f)
    f = chk.check_config(config(base_platform=None))
    expect(len(f) == 1 and "sets no platform" in f[0], "[esp32_base] with no platform (got %r)" % f)
    f = chk.check_config(config(base_platform="platformio/espressif32@6.11.0",
                                envs={"s3": ("platformio/espressif32@6.11.0", "yes")}))
    expect(len(f) == 1 and "not a versioned pioarduino" in f[0],
           "[esp32_base] pinned to something that isn't a pioarduino release (got %r)" % f)
    f = chk.check_config(config(base_platform="platformio/espressif32@6.11.0",
                                envs={"s3": ("platformio/espressif32@6.11.0", None),
                                      "c6": (URL % "53.03.13-1", None)}))
    expect(len(f) == 4 and any(x.startswith("c6: platform") for x in f)
           and sum("(unset)" in x for x in f) == 2,
           "the pre-#2302 tree shape: base, the C6 split and archiving, all reported (got %r)" % f)
    branch = "https://github.com/pioarduino/platform-espressif32.git#develop"
    f = chk.check_config(config(base_platform=branch, envs={"s3": (branch, "yes")}))
    expect(len(f) == 1 and "not a versioned pioarduino" in f[0], "[esp32_base] on a branch (got %r)" % f)
    f = chk.check_config(config(envs={"rak": ("nordicnrf52", None)}))
    expect(len(f) == 1 and "no env uses an espressif32" in f[0], "a config with no ESP32 env (got %r)" % f)

    print("helpers")
    expect(chk.flatten(["a", "b"]) == "a\nb" and chk.flatten(None) == "", "flatten lists and None")
    expect(chk.is_esp32_platform("Platformio/ESPRESSIF32") and not chk.is_esp32_platform("nordicnrf52"),
           "ESP32 platform match is case-insensitive and excludes others")

    if FAILURES:
        print("\n%d FAILED" % len(FAILURES))
        return 1
    print("\nall passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
