#!/usr/bin/env python
"""Self-test for check_esp32_ota.py (#2391). Positive and negative cases."""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_esp32_ota as chk  # noqa: E402

FAILURES = []
ESP = "https://github.com/pioarduino/platform-espressif32/releases/download/55.03.311/platform-espressif32.zip"
OTA_DEPS = ["ESP32Async/ESPAsyncWebServer @ 3.10.3", "file://arch/esp32/AsyncElegantOTA"]
ADMIN = "-D ADMIN_PASSWORD='\"password\"'"


def expect(condition, label):
    print("  %s  %s" % ("pass" if condition else "FAIL", label))
    if not condition:
        FAILURES.append(label)


def env(name, flags, deps=OTA_DEPS, platform=ESP, unflags=None):
    opts = [["platform", platform], ["build_flags", flags], ["lib_deps", deps]]
    if unflags is not None:
        opts.append(["build_unflags", unflags])
    return ["env:" + name, opts]


def main():
    print("clean configs that must pass")
    f, n = chk.check_config([env("Xiao_C6_repeater_", ["-D USE_SX1262", ADMIN]),
                             env("heltec_v4_room_server", [ADMIN, "-D ROOM_PASSWORD='\"hello\"'"])])
    expect(f == [] and n == 2, "repeater and room server with OTA libraries and no disable flag (got %r)" % f)
    f, n = chk.check_config([env("Xiao_C6_repeater_", [ADMIN]),
                             env("Xiao_C6_companion_radio_ble_", ["-D DISABLE_WIFI_OTA=1"], deps=[])])
    expect(f == [] and n == 1, "a companion without ADMIN_PASSWORD is not checked (got %r)" % f)
    f, n = chk.check_config([env("Xiao_C6_repeater_", [ADMIN]),
                             env("RAK_4631_repeater", [ADMIN, "-D DISABLE_WIFI_OTA=1"], deps=[],
                                 platform="nordicnrf52")])
    expect(f == [] and n == 1, "a non-ESP32 env is not checked (got %r)" % f)
    f, n = chk.check_config([env("x_repeater", [ADMIN, "-D DISABLE_WIFI_OTA=1"],
                                 unflags=["-D DISABLE_WIFI_OTA=1"])])
    expect(f == [], "a disable flag that build_unflags removes is not a finding (got %r)" % f)

    print("defects that must fail")
    f, n = chk.check_config([env("Xiao_C6_repeater_", [ADMIN, "-D DISABLE_WIFI_OTA=1"])])
    expect(len(f) == 1 and "DISABLE_WIFI_OTA" in f[0], "the pre-#2391 C6 shape: OTA disabled (got %r)" % f)
    f, n = chk.check_config([env("x_repeater", [ADMIN, "-DDISABLE_WIFI_OTA"])])
    expect(len(f) == 1, "the flag with no space and no value is still found (got %r)" % f)
    f, n = chk.check_config([env("meshsmith_photon_esp32c6_e22p_30dbm_repeater", [ADMIN],
                                 deps=["robtillaart/CRC @ ^1.0.3"])])
    expect(len(f) == 1 and "ESPAsyncWebServer and AsyncElegantOTA" in f[0],
           "an env missing the OTA libraries, which fails to compile (got %r)" % f)
    f, n = chk.check_config([env("x_repeater", [ADMIN], deps=[OTA_DEPS[0]])])
    expect(len(f) == 1 and "AsyncElegantOTA" in f[0] and "ESPAsyncWebServer" not in f[0],
           "one of the two libraries missing names only that one (got %r)" % f)
    f, n = chk.check_config([env("x_repeater", [ADMIN, "-D DISABLE_WIFI_OTA=1"], deps=[])])
    expect(len(f) == 2, "both defects on one env are both reported (got %r)" % f)
    f, n = chk.check_config([env("Xiao_C6_companion_radio_ble_", ["-D BLE_PIN_CODE=1"])])
    expect(n == 0 and len(f) == 1 and "nothing to check" in f[0], "a config with no env to check (got %r)" % f)

    print("never prints a secret")
    secret = "-D ADMIN_PASSWORD='\"s3cr3t\"'"
    f, n = chk.check_config([env("x_repeater", [secret, "-D DISABLE_WIFI_OTA=1"], deps=[])])
    expect(n == 1 and not any("s3cr3t" in x for x in f), "findings name the flag, never its value (got %r)" % f)

    print("helpers")
    expect(chk.defines("-D DISABLE_WIFI_OTA=1", "DISABLE_WIFI_OTA")
           and chk.defines("-DDISABLE_WIFI_OTA", "DISABLE_WIFI_OTA")
           and not chk.defines("-D DISABLE_WIFI_OTA_LOG=1", "DISABLE_WIFI_OTA"),
           "defines() matches the name, not a longer name that starts with it")
    expect(chk.flatten(None) == "" and chk.flatten(["a", "b"]) == "a\nb", "flatten lists and None")

    if FAILURES:
        print("\n%d FAILED" % len(FAILURES))
        return 1
    print("\nall passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
