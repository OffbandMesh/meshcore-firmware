#!/usr/bin/env python
"""Offband #1942: tests for check_wifi_start_guard.py.

Run:  python scripts/test_check_wifi_start_guard.py
Exit: 0 on pass, nonzero with a clear failure message otherwise. Stdlib only.

Each case runs the real check_tree() over a fixture tree in a temp dir. Most are
negative: a guard tested only against a clean tree proves it stays quiet, not that it
catches anything.
"""

import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_wifi_start_guard as chk  # noqa: E402

FAILURES = []


def expect(condition, label):
    print("  %s  %s" % ("pass" if condition else "FAIL", label))
    if not condition:
        FAILURES.append(label)


LIFECYCLE = """\
inline WifiStep wifiLifecycleTick(const WifiLife& cur, const WifiInputs& in) {
  switch (cur.state) {
    case WifiState::Off:
      if (!wifiStartHasMemory(in.internal_free, in.internal_largest)) {
        out.action = WifiAction::Refuse;
      } else {
        out.action = WifiAction::Start;
      }
      return out;
    case WifiState::Ready:
      out.action = WifiAction::Join;
      return out;
  }
}
"""

LINK = """\
void WifiLink::tick(uint32_t now_ms) {
  wifiStationLogDrain();
  perform(step.action);
}

void WifiLink::beginJoin() {
  if (_life.state != WifiState::Associating) return;
  wifiStationLogJoining();
  WiFi.begin(_ssid, _password);
}

void WifiLink::perform(WifiAction action) {
  switch (action) {
    case WifiAction::Start:
      heap_caps_malloc_extmem_enable(kWifiMallocInternalMaxB);
      wifiStationLogJoining();
      if (esp_coex_preference_set(ESP_COEX_PREFER_BALANCE) != ESP_OK) log("coex-balance-failed", -1);
      WiFi.mode(WIFI_STA);
      beginJoin();
      return;
    case WifiAction::Join:
      beginJoin();
      return;
    case WifiAction::BeginDrain:
      esp_wifi_scan_stop();
      return;
    case WifiAction::Shutdown:
      WiFi.mode(WIFI_OFF);
      heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);
      return;
  }
}

void WifiLink::scanTick(uint32_t now_ms) {
  if (_life.state != WifiState::Up && _life.state != WifiState::Ready) return;
  WiFi.scanNetworks(true, true);
}
"""

INI = """\
[base]
build_flags = -D BASE
build_src_filter = +<*.cpp>

[gui]
build_flags = ${base.build_flags} -D OFFBAND_GUI=1
build_src_filter = ${base.build_src_filter} +<helpers/esp32/*.cpp>

[env:a_gui]
extends = gui

[env:b_gui]
extends = gui

[env:c_gui]
extends = gui
build_flags = ${gui.build_flags} -D EXTRA

[env:repeater]
build_flags = -D WIFI_SSID='"x"' -D ADMIN_PASSWORD='"p"'
build_src_filter = +<helpers/wifi_observer/*.cpp>
"""

BLE = """\
void SerialBLEInterface::begin(const char* prefix, char* name, uint32_t pin_code) {
  startStack();
}
bool SerialBLEInterface::startStack() {
  if (!NimBLEDevice::init(dev_name)) return false;
  pServer->setCallbacks(this, false);
  return true;
}
void SerialBLEInterface::stopStack() {
  const bool ok = NimBLEDevice::deinit(true);
}
bool SerialBLEInterface::restartStack() {
  if (!offband::bleStartHasMemory(free_before, largest_before)) return false;
  return startStack();
}
void SerialBLEInterface::enable() {
  if (!pServer && !restartStack()) return;
}
void SerialBLEInterface::disable() {
  stopStack();
}
size_t SerialBLEInterface::checkRecvFrame(uint8_t dest[]) {
  if (!pServer) return 0;
  return pServer->getConnectedCount();
}
"""

FILES = {
    "src/helpers/esp32/SerialBLEInterface.cpp": BLE,
    "src/helpers/esp32/SerialBLEInterface.h": "#ifdef OFFBAND_GUI\n  #define OFFBAND_BLE_FULL_OFF\n#endif\n",
    "src/helpers/WifiLifecycle.h": LIFECYCLE,
    "src/helpers/esp32/WifiLink.cpp": LINK,
    "examples/companion_radio/main.cpp":
        "#ifdef WIFI_SSID\n  WiFi.begin(WIFI_SSID, WIFI_PWD);\n#endif\n",
    "src/helpers/wifi_observer/WifiBootstrap.cpp": "void f() { WiFi.mode(WIFI_STA); }\n",
    "src/helpers/esp32/ESPNOWRadio.cpp": "void ESPNOWRadio::init() { WiFi.mode(WIFI_STA); }\n",
    "src/helpers/esp32/ESPNOWRadio.h": "class ESPNOWRadio {};\n",
    "variants/generic_espnow/target.cpp": "ESPNOWRadio radio;\n",
    "src/helpers/Other.cpp": "// WiFi.begin(a, b) in a comment\nconst char* s = \"WiFi.begin(\";\n"
                             "void g() { WiFi.mode(WIFI_OFF); }\n",
}

EXEMPT = {
    "examples/companion_radio/main.cpp": ("flag", "WIFI_SSID", "plain Wi-Fi companion"),
    "src/helpers/wifi_observer/WifiBootstrap.cpp": ("src", "helpers/wifi_observer", "observer"),
    "src/helpers/esp32/ESPNOWRadio.cpp": ("unref", "ESPNOWRadio", "ESP-NOW radio"),
}


def run(changes=None, exempt=None, ini=INI):
    root = tempfile.mkdtemp(prefix="wifiguard-")
    try:
        files = dict(FILES)
        files.update(changes or {})
        for rel, text in files.items():
            if text is None:
                continue
            p = os.path.join(root, rel)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "w", encoding="utf-8") as f:
                f.write(text)
        ini_path = os.path.join(root, "platformio.ini")
        with open(ini_path, "w", encoding="utf-8") as f:
            f.write(ini)
        return chk.check_tree(root, exempt=EXEMPT if exempt is None else exempt, ini_paths=[ini_path])
    finally:
        shutil.rmtree(root, ignore_errors=True)


def has(problems, needle):
    return any(needle in p for p in problems)


def main():
    p = run()
    expect(p == [], "a clean fixture passes (got %r)" % p)

    p = run({"src/helpers/New.cpp": "void h() { WiFi.begin(\"a\", \"b\"); }\n"})
    expect(has(p, "src/helpers/New.cpp:1"), "a new start outside the lifecycle fails")

    p = run({"src/helpers/New.cpp": "void h() { esp_wifi_start(); }\n"})
    expect(has(p, "src/helpers/New.cpp"), "esp_wifi_start() counts as a start")

    p = run({"src/helpers/New.cpp": "void h() { WiFi.softAP(\"x\"); }\n"})
    expect(has(p, "src/helpers/New.cpp"), "softAP() counts as a start")

    p = run({"src/helpers/New.cpp": "void h() { WiFi.scanNetworks(); }\n"})
    expect(has(p, "src/helpers/New.cpp"), "a scan counts as a start, since it turns station mode on")

    expect(not has(run(), "Other.cpp"), "comments, strings and WIFI_OFF are not starts")

    p = run({"src/helpers/New.cpp": "void h(wifi_mode_t m) { WiFi.mode(m); }\n"})
    expect(has(p, "src/helpers/New.cpp"), "a mode passed in a variable counts as a start")

    p = run({"src/helpers/New.cpp": "void h(bool on) { WiFi.enableSTA(on); }\n"})
    expect(has(p, "src/helpers/New.cpp"), "enableSTA() with a variable counts as a start")

    p = run({"src/helpers/New.cpp": "void h() { WiFi.enableSTA(false); WiFi.mode(WIFI_MODE_NULL); }\n"})
    expect(not has(p, "src/helpers/New.cpp"), "enableSTA(false) and WIFI_MODE_NULL are not starts")

    p = run({"lib/foo/foo.cpp": "void h() { WiFi.begin(\"a\", \"b\"); }\n"})
    expect(has(p, "lib/foo/foo.cpp"), "a start in lib/ fails too")

    link = LINK.replace("    case WifiAction::Shutdown:\n      WiFi.mode(WIFI_OFF);",
                        "    case WifiAction::Shutdown:\n      WiFi.begin(_ssid, _password);")
    p = run({"src/helpers/esp32/WifiLink.cpp": link})
    expect(has(p, "outside `case WifiAction::Start:`"), "a start in another case of WifiLink fails")

    scan_guard = "  if (_life.state != WifiState::Up && _life.state != WifiState::Ready) return;\n"
    p = run({"src/helpers/esp32/WifiLink.cpp": LINK.replace(scan_guard, "")})
    expect(has(p, "only when up or ready"), "a scan without the \"only when up or ready\" return fails")

    link = LINK.replace(scan_guard, "  if (_life.state == WifiState::Draining) return;\n")
    p = run({"src/helpers/esp32/WifiLink.cpp": link})
    expect(has(p, "only when up or ready"), "a scan let through with Wi-Fi off fails")

    link = LINK.replace("  if (_life.state != WifiState::Associating) return;\n", "")
    p = run({"src/helpers/esp32/WifiLink.cpp": link})
    expect(has(p, "beginJoin() doesn't return first"), "a join the machine didn't choose fails")

    link = LINK.replace("return;\n  wifiStationLogJoining();\n  WiFi.begin(_ssid, _password);\n",
                        "return;\n  WiFi.begin(_ssid, _password);\n  wifiStationLogJoining();\n")
    p = run({"src/helpers/esp32/WifiLink.cpp": link})
    expect(has(p, "beginJoin() joins before"), "a join logged after it began fails")

    link = LINK.replace("  perform(step.action);\n", "  perform(step.action);\n  beginJoin();\n")
    p = run({"src/helpers/esp32/WifiLink.cpp": link})
    expect(has(p, "beginJoin() called outside"), "a join from outside the machine's two cases fails")

    link = LINK.replace("  WiFi.scanNetworks(true, true);", "  WiFi.begin(_ssid, _password);\n  WiFi.scanNetworks(true, true);")
    p = run({"src/helpers/esp32/WifiLink.cpp": link})
    expect(has(p, "outside `case WifiAction::Start:`"), "WiFi.begin() outside beginJoin() fails")

    link = LINK.replace("      heap_caps_malloc_extmem_enable(kWifiMallocInternalMaxB);\n",
                        "      beginJoin();\n      heap_caps_malloc_extmem_enable(kWifiMallocInternalMaxB);\n")
    p = run({"src/helpers/esp32/WifiLink.cpp": link})
    expect(has(p, "before the malloc limit is lowered"), "a start that joins before it is set up fails")

    link = LINK.replace("    case WifiAction::Start:\n", "    case WifiAction::Connected:\n")
    p = run({"src/helpers/esp32/WifiLink.cpp": link})
    expect(has(p, "no `case WifiAction::Start:`"), "a WifiLink with no Start case fails")

    lower = "      heap_caps_malloc_extmem_enable(kWifiMallocInternalMaxB);\n"
    p = run({"src/helpers/esp32/WifiLink.cpp": LINK.replace(lower, "")})
    expect(has(p, "before the malloc limit is lowered"), "a start without the malloc limit lowered fails")

    link = LINK.replace(lower, "").replace("      WiFi.mode(WIFI_STA);\n", "      WiFi.mode(WIFI_STA);\n" + lower)
    p = run({"src/helpers/esp32/WifiLink.cpp": link})
    expect(has(p, "before the malloc limit is lowered"), "lowering the malloc limit after the start fails")

    link = LINK.replace("      heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);\n", "")
    p = run({"src/helpers/esp32/WifiLink.cpp": link})
    expect(has(p, "doesn't put the malloc limit back"), "a shutdown that leaves the malloc limit lowered fails")

    p = run({"src/helpers/esp32/WifiLink.cpp": LINK.replace("      esp_wifi_scan_stop();\n", "")})
    expect(has(p, "doesn't stop a running scan"), "a teardown that leaves a scan running fails")

    joining = "      wifiStationLogJoining();\n"
    p = run({"src/helpers/esp32/WifiLink.cpp": LINK.replace(joining, "")})
    expect(has(p, "before wifiStationLogJoining"), "a start that never tells the event log fails")

    link = LINK.replace(joining, "").replace("      WiFi.mode(WIFI_STA);\n", "      WiFi.mode(WIFI_STA);\n" + joining)
    p = run({"src/helpers/esp32/WifiLink.cpp": link})
    expect(has(p, "before wifiStationLogJoining"), "telling the event log after the start fails")

    coex = "      if (esp_coex_preference_set(ESP_COEX_PREFER_BALANCE) != ESP_OK) log(\"coex-balance-failed\", -1);\n"
    p = run({"src/helpers/esp32/WifiLink.cpp": LINK.replace(coex, "")})
    expect(has(p, "before radio sharing"), "a start that never sets balanced radio sharing fails")

    link = LINK.replace(coex, "").replace("      WiFi.mode(WIFI_STA);\n", "      WiFi.mode(WIFI_STA);\n" + coex)
    p = run({"src/helpers/esp32/WifiLink.cpp": link})
    expect(has(p, "before radio sharing"), "setting radio sharing after the start fails")

    p = run({"src/helpers/esp32/WifiLink.cpp": LINK.replace("PREFER_BALANCE", "PREFER_WIFI")})
    expect(has(p, "before radio sharing"), "a start that favors Wi-Fi over Bluetooth fails")

    p = run({"src/helpers/esp32/WifiLink.cpp": LINK.replace("  wifiStationLogDrain();\n", "")})
    expect(has(p, "never calls wifiStationLogDrain"), "a tick that never drains the event log fails")

    life = LIFECYCLE.replace("wifiStartHasMemory(in.internal_free, in.internal_largest)", "true")
    p = run({"src/helpers/WifiLifecycle.h": life})
    expect(has(p, "never calls wifiStartHasMemory"), "a lifecycle that skips the rule fails")

    life = ("inline WifiStep wifiLifecycleTick(const WifiLife& cur, const WifiInputs& in) {\n"
            "  out.action = WifiAction::Start;\n"
            "  if (!wifiStartHasMemory(1, 2)) {}\n}\n")
    p = run({"src/helpers/WifiLifecycle.h": life})
    expect(has(p, "before wifiStartHasMemory"), "choosing Start before asking the rule fails")

    life = LIFECYCLE.replace("out.action = WifiAction::Refuse;", "out.action = WifiAction::Start;")
    p = run({"src/helpers/WifiLifecycle.h": life})
    expect(has(p, "chosen in 2 places"), "a second place that chooses Start fails")

    life = LIFECYCLE.replace("out.action = WifiAction::Refuse;", "out.action = WifiAction::Join;")
    p = run({"src/helpers/WifiLifecycle.h": life})
    expect(has(p, "chosen with the radio off"), "choosing Join with the radio off fails")

    p = run({"src/helpers/WifiLifecycle.h": LIFECYCLE.replace("case WifiState::Off:", "default:")})
    expect(has(p, "no `case WifiState::Off:`"), "a lifecycle with no Off case is a broken check, not a clean one")

    ini = INI + "\n[env:d_gui]\nextends = env:a_gui\nbuild_flags = ${gui.build_flags} -D WIFI_SSID='\"x\"'\n"
    p = run(ini=ini)
    expect(has(p, "env:d_gui defines WIFI_SSID"), "a GUI env defining an exempt flag fails, through extends")

    ini = INI.replace("+<helpers/esp32/*.cpp>", "+<helpers/esp32/*.cpp> +<helpers/wifi_observer/*.cpp>")
    p = run(ini=ini)
    expect(has(p, "builds helpers/wifi_observer"), "a GUI env building an exempt directory fails, through ${}")

    expect(not has(run(), "env:repeater"), "a non-GUI env may define the flags and build the directory")

    p = run({"examples/companion_radio/MyMesh.cpp": "ESPNOWRadio* r;\n"})
    expect(has(p, "MyMesh.cpp names ESPNOWRadio"), "an unreferenced class named from new code fails")

    p = run({"variants/heltec_v4/target.cpp": "ESPNOWRadio radio;\n"})
    expect(has(p, "variants/heltec_v4/target.cpp names ESPNOWRadio"), "an unreferenced class named by another variant fails")

    p = run({"src/helpers/wifi_observer/WifiBootstrap.cpp": "void f() {}\n"})
    expect(has(p, "no longer starts Wi-Fi"), "a stale exemption fails")

    p = run({"examples/companion_radio/main.cpp": "void f() { WiFi.begin(a, b); }\n"})
    expect(has(p, "doesn't name it"), "a flag exemption whose file doesn't name the flag fails")

    p = run({"src/helpers/wifi_observer/WifiBootstrap.cpp": None})
    expect(has(p, "the file is gone"), "an exemption for a missing file fails")

    ini = INI.replace("[env:c_gui]\nextends = gui\nbuild_flags = ${gui.build_flags} -D EXTRA\n", "")
    ini = ini.replace("[env:b_gui]\nextends = gui\n", "")
    p = run(ini=ini)
    expect(has(p, "GUI envs resolved"), "too few GUI envs is a broken check, not a clean one")

    p = run({"src/helpers/esp32/WifiLink.cpp": None})
    expect(has(p, "WifiLink.cpp not found"), "a missing WifiLink.cpp fails")

    # Rule 5: Bluetooth (#2944).
    ble = "src/helpers/esp32/SerialBLEInterface.cpp"
    header = "src/helpers/esp32/SerialBLEInterface.h"

    p = run({"src/helpers/New.cpp": "void h() { NimBLEDevice::init(\"x\"); }\n"})
    expect(has(p, "src/helpers/New.cpp:1: NimBLEDevice::init()"), "Bluetooth started from another file fails")

    p = run({"src/helpers/New.cpp": "// NimBLEDevice::init(name) in a comment\n"})
    expect(p == [], "a comment naming NimBLEDevice::init() is not a start")

    p = run({ble: BLE.replace("  stopStack();\n", "  stopStack();\n  NimBLEDevice::init(\"x\");\n")})
    expect(has(p, "NimBLEDevice::init() outside startStack()"), "a start elsewhere in the Bluetooth class fails")

    p = run({ble: BLE.replace("!restartStack()", "!startStack()")})
    expect(has(p, "startStack() called outside"), "an enable() that skips the memory rule fails")

    p = run({ble: BLE.replace("  if (!offband::bleStartHasMemory(free_before, largest_before)) return false;\n", "")})
    expect(has(p, "never calls bleStartHasMemory"), "a restart that never asks the memory rule fails")

    p = run({ble: BLE.replace("  if (!offband::bleStartHasMemory(", "  startStack();\n  if (!offband::bleStartHasMemory(")})
    expect(has(p, "before bleStartHasMemory"), "a restart that asks the memory rule too late fails")

    p = run({ble: BLE.replace("disable() {\n  stopStack();", "disable() {")})
    expect(has(p, "disable() never calls stopStack()"), "an off that leaves Bluetooth loaded fails")

    p = run({ble: BLE.replace("deinit(true)", "deinit(false)")})
    expect(has(p, "never calls NimBLEDevice::deinit(true)"), "a shutdown that keeps the server's memory fails")

    p = run({ble: BLE.replace("setCallbacks(this, false)", "setCallbacks(this)")})
    expect(has(p, "must call pServer->setCallbacks(this, false)"), "a shutdown that deletes our own object fails")

    p = run({ble: BLE.replace("  if (!pServer) return 0;\n", "")})
    expect(has(p, "doesn't return first while the stack is down"), "a loop that uses Bluetooth while it's down fails")

    p = run({header: "#define OFFBAND_BLE_FULL_OFF_X\n"})
    expect(has(p, "no longer turns on the full shutdown"), "a GUI build without the full shutdown fails")

    p = run({ble: BLE.replace("::restartStack() {", "::restartAll() {")})
    expect(has(p, "restartStack() not found"), "a renamed restart is a broken check, not a clean one")

    p = run({ble: None})
    expect(has(p, "SerialBLEInterface.cpp or its header not found"), "a missing Bluetooth class fails")

    real = chk.check_tree(chk.REPO_ROOT)
    expect(real == [], "the real tree passes (got %r)" % real)

    if FAILURES:
        print("\n%d failure(s)" % len(FAILURES))
        return 1
    print("\nall passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
