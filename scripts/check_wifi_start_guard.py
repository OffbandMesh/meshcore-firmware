#!/usr/bin/env python
"""Offband #1942, #2944 (Epic W #1891): a GUI build starts Wi-Fi, and starts Bluetooth
again, only through their memory rules.

Why this exists
---------------
On a GUI board, a Wi-Fi start that runs out of internal RAM fails and keeps about 4 KB
until reboot (#1924). So every start on those builds goes through
`wifiStartHasMemory()` (src/helpers/WifiStartGuard.h), and is refused, not attempted,
when memory is short. The one place that does it is the W4 lifecycle:
helpers/WifiLifecycle.h decides, helpers/esp32/WifiLink.cpp acts. A second start path
on a GUI build, added later by anyone, would skip the rule without failing anything.
This check is what fails.

What counts as a start
----------------------
`WiFi.mode(` with anything but `WIFI_OFF`, `WiFi.begin(`, `WiFi.softAP(`,
`WiFi.reconnect(`, `WiFi.scanNetworks(` (it switches station mode on if Wi-Fi is off),
`WiFi.enableSTA(` and `WiFi.enableAP(` with anything but `false`, `esp_wifi_init(` and
`esp_wifi_start(`. Only the literal off values are let through, so a mode passed in a
variable still counts.
Comments and string literals are stripped first: the tree discusses these calls by name.

The rules
---------
1. In src/, examples/ and lib/, a start is allowed only in WifiLink.cpp, or in a file listed in
   EXEMPT with the reason it can't run on a GUI build. Each reason is checked, not
   trusted:
     flag  The file is compiled out unless a flag is defined. The file must name the
           flag, and no GUI env may define it.
     src   The file's directory is not in a GUI build. No GUI env's build_src_filter may
           name it.
     unref The file is compiled into GUI builds but nothing calls it. No source outside
           the file itself and the variants that use it may name the class.
   An exemption whose file no longer starts Wi-Fi fails as stale.
2. In WifiLink.cpp, every start is inside `case WifiAction::Start:`, with two exceptions
   that need the radio on already (#2117). The scan must be inside WifiLink::scanTick(),
   behind its "only when up or ready" return. WiFi.begin() may be inside
   WifiLink::beginJoin(), which returns unless the machine chose to join, calls
   wifiStationLogJoining() first, and is called only from `case WifiAction::Start:`, after
   everything a start needs, and `case WifiAction::Join:`.
   `case WifiAction::Start:` lowers the malloc limit before its first start call, and
   `case WifiAction::Shutdown:` puts it back. The start limits were measured with it
   lowered, and a session takes about 25 KB more internal RAM without it (#2925).
   `case WifiAction::BeginDrain:` stops a running scan, so none is left when the radio is
   turned off.
   Every start also calls wifiStationLogJoining() first, and tick() calls
   wifiStationLogDrain(), so a join that fails logs the driver's reason (#1981).
   Every start sets balanced radio sharing with Bluetooth first, as the observer does.
3. In WifiLifecycle.h, `WifiAction::Start` is chosen in exactly one place, and after the
   call to wifiStartHasMemory(). `WifiAction::Join`, which skips that rule because the
   radio is on, is never chosen in `case WifiState::Off:`.
4. At least three GUI envs must resolve, or the ini reading is broken and the check is
   checking nothing.
5. Bluetooth (#2944). On a GUI build, off shuts the whole stack down, and the library
   waits forever for a start that ran out of memory. So `NimBLEDevice::init(` is called
   only in SerialBLEInterface::startStack(); startStack() is called only from begin(), at
   boot, and from restartStack(), after bleStartHasMemory() has been asked. The header
   turns the full shutdown on wherever OFFBAND_GUI is defined, disable() calls
   stopStack(), stopStack() calls `NimBLEDevice::deinit(true)`, and checkRecvFrame(),
   which runs on every pass of the main loop, returns first while the stack is down.
   startStack() passes `false` to the server's setCallbacks(), or the shutdown deletes
   the interface object itself.

GUI envs are the ones whose resolved build_flags define OFFBAND_GUI. The ini files are
resolved here, `extends` and `${section.key}` both, because a GUI env's flags and
filter are almost entirely inherited.

Run:  python scripts/check_wifi_start_guard.py [--verbose]
Exit: 0 clean, 1 on any violation. Negative tests: scripts/test_check_wifi_start_guard.py.
"""

import configparser
import glob
import os
import re
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCAN_DIRS = ("src", "examples", "lib")
SCAN_EXT = (".h", ".hpp", ".cpp", ".cc", ".c", ".ino")

LINK_FILE = "src/helpers/esp32/WifiLink.cpp"
LIFECYCLE_FILE = "src/helpers/WifiLifecycle.h"
BLE_FILE = "src/helpers/esp32/SerialBLEInterface.cpp"
BLE_HEADER = "src/helpers/esp32/SerialBLEInterface.h"
BLE_INIT_RE = re.compile(r"\bNimBLEDevice\s*::\s*init\s*\(")

# Any argument but the literal off value counts, so a mode held in a variable can't slip by.
START_RE = re.compile(
    r"\bWiFi\s*\.\s*(?:"
    r"mode\s*\((?!\s*WIFI_(?:OFF|MODE_NULL)\s*\))"
    r"|begin\s*\("
    r"|softAP\s*\("
    r"|reconnect\s*\("
    r"|scanNetworks\s*\("
    r"|enableSTA\s*\((?!\s*false\s*\))"
    r"|enableAP\s*\((?!\s*false\s*\))"
    r")"
    r"|\besp_wifi_(?:init|start)\s*\(")

EXEMPT = {
    "examples/companion_radio/main.cpp":
        ("flag", "WIFI_SSID", "the boot-time Wi-Fi of the plain Wi-Fi companion"),
    "src/helpers/ESP32Board.cpp":
        ("flag", "ADMIN_PASSWORD", "the OTA access point, repeater and room server only"),
    "src/helpers/bridges/ESPNowBridge.cpp":
        ("flag", "WITH_ESPNOW_BRIDGE", "the ESP-NOW bridge"),
    "src/helpers/wifi_telemetry/WifiMqttTransport.cpp":
        ("flag", "ENABLE_WIFI_TELEMETRY", "the telemetry repeater's MQTT link"),
    "src/helpers/wifi_observer/WifiBootstrap.cpp":
        ("src", "helpers/wifi_observer", "the observer's Wi-Fi"),
    "src/helpers/esp32/ESPNOWRadio.cpp":
        ("unref", "ESPNOWRadio", "the ESP-NOW radio class, used only by the two ESP-NOW variants"),
}
# Where `unref` names may appear besides the file itself and its header: variants with
# no GUI env.
UNREF_ALLOWED_DIRS = ("variants/generic_espnow/", "variants/sensecap_indicator-espnow/")


def strip_code(text):
    """Comments and string literals blanked, newlines kept so line numbers hold."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            out.append(c + " " * max(0, min(j, n) - i - 1) + (c if j < n else ""))
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def find_starts(code):
    return [(code.count("\n", 0, m.start()) + 1, m.start(), m.group(0)) for m in START_RE.finditer(code)]


def block_after(code, start):
    """The brace-delimited body that opens after `start`, as (open, close) offsets."""
    open_i = code.find("{", start)
    if open_i < 0:
        return None
    depth = 0
    for i in range(open_i, len(code)):
        if code[i] == "{":
            depth += 1
        elif code[i] == "}":
            depth -= 1
            if depth == 0:
                return open_i, i
    return None


# --- ini resolution ---------------------------------------------------------------

def load_ini(paths):
    cp = configparser.ConfigParser(interpolation=None, strict=False)
    for p in paths:
        try:
            with open(p, encoding="utf-8") as f:
                cp.read_string(f.read(), source=p)
        except (OSError, configparser.Error):
            continue
    return cp


_REF_RE = re.compile(r"\$\{([^}.]+)\.([^}]+)\}")


def resolve(cp, section, key, depth=0):
    if depth > 30 or not cp.has_section(section):
        return ""
    if cp.has_option(section, key):
        raw = cp.get(section, key)
    elif cp.has_option(section, "extends"):
        return "\n".join(resolve(cp, s.strip(), key, depth + 1)
                         for s in cp.get(section, "extends").split(","))
    else:
        return ""
    return _REF_RE.sub(lambda m: resolve(cp, m.group(1), m.group(2), depth + 1), raw)


def defines(flags, name):
    return re.search(r"-D\s*%s\b" % re.escape(name), flags) is not None


def gui_envs(cp):
    envs = {}
    for s in cp.sections():
        if not s.startswith("env:"):
            continue
        flags = resolve(cp, s, "build_flags")
        if defines(flags, "OFFBAND_GUI"):
            envs[s] = (flags, resolve(cp, s, "build_src_filter"))
    return envs


# --- the checks -------------------------------------------------------------------

def check_link(code, problems):
    cases = [m.start() for m in re.finditer(r"\bcase\s+WifiAction::\w+\s*:", code)]
    start_case = re.search(r"\bcase\s+WifiAction::Start\s*:", code)
    if not start_case:
        problems.append("%s: no `case WifiAction::Start:`, so nothing here is behind the rule" % LINK_FILE)
        return
    later = [c for c in cases if c > start_case.start()]
    span = (start_case.start(), later[0] if later else len(code))
    lowered = code.find("heap_caps_malloc_extmem_enable(kWifiMallocInternalMaxB)", span[0], span[1])
    join_calls = [m.start() for m in re.finditer(r"(?<!::)\bbeginJoin\s*\(", code)]
    in_case = sorted([off for _, off, _ in find_starts(code) if span[0] <= off < span[1]] +
                     [off for off in join_calls if span[0] <= off < span[1]])
    if lowered < 0 or (in_case and in_case[0] < lowered):
        problems.append("%s: Wi-Fi starts before the malloc limit is lowered to kWifiMallocInternalMaxB" % LINK_FILE)
    joining = code.find("wifiStationLogJoining()", span[0], span[1])
    if joining < 0 or (in_case and in_case[0] < joining):
        problems.append("%s: Wi-Fi starts before wifiStationLogJoining(), so a failed join has no reason in the log" % LINK_FILE)
    coex = code.find("esp_coex_preference_set(ESP_COEX_PREFER_BALANCE)", span[0], span[1])
    if coex < 0 or (in_case and in_case[0] < coex):
        problems.append("%s: Wi-Fi starts before radio sharing with Bluetooth is set to balanced" % LINK_FILE)
    tick_fn = re.search(r"\bWifiLink::tick\s*\(", code)
    tick_body = block_after(code, tick_fn.end()) if tick_fn else None
    if not tick_body or code.find("wifiStationLogDrain()", tick_body[0], tick_body[1]) < 0:
        problems.append("%s: tick() never calls wifiStationLogDrain(), so Wi-Fi events are never logged" % LINK_FILE)
    off_case = re.search(r"\bcase\s+WifiAction::Shutdown\s*:", code)
    off_end = min([c for c in cases if off_case and c > off_case.start()] or [len(code)])
    if not off_case or code.find("heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL)",
                                 off_case.start(), off_end) < 0:
        problems.append("%s: `case WifiAction::Shutdown:` doesn't put the malloc limit back" % LINK_FILE)
    drain_case = re.search(r"\bcase\s+WifiAction::BeginDrain\s*:", code)
    drain_end = min([c for c in cases if drain_case and c > drain_case.start()] or [len(code)])
    if not drain_case or code.find("esp_wifi_scan_stop()", drain_case.start(), drain_end) < 0:
        problems.append("%s: `case WifiAction::BeginDrain:` doesn't stop a running scan" % LINK_FILE)
    scan_fn = re.search(r"\bWifiLink::scanTick\s*\(", code)
    scan_body = block_after(code, scan_fn.end()) if scan_fn else None
    scan_guarded = bool(scan_body) and re.match(
        r"\{\s*if\s*\(\s*_life\.state\s*!=\s*WifiState::Up\s*&&\s*_life\.state\s*!=\s*WifiState::Ready\s*\)\s*return\s*;",
        code[scan_body[0]:scan_body[1]]) is not None

    join_fn = re.search(r"\bWifiLink::beginJoin\s*\(", code)
    join_body = block_after(code, join_fn.end()) if join_fn else None
    if join_body:
        text = code[join_body[0]:join_body[1]]
        if not re.match(r"\{\s*if\s*\(\s*_life\.state\s*!=\s*WifiState::Associating\s*\)\s*return\s*;", text):
            problems.append("%s: beginJoin() doesn't return first when the machine hasn't chosen to join" % LINK_FILE)
        joins = [off for _, off, _ in find_starts(text)]
        logged = text.find("wifiStationLogJoining()")
        if joins and (logged < 0 or joins[0] < logged):
            problems.append("%s: beginJoin() joins before wifiStationLogJoining(), so a refusal could be an earlier "
                            "join's" % LINK_FILE)
    allowed = [span]
    join_case = re.search(r"\bcase\s+WifiAction::Join\s*:", code)
    if join_case:
        allowed.append((join_case.start(), min([c for c in cases if c > join_case.start()] or [len(code)])))
    for off in join_calls:
        if not any(a <= off < b for a, b in allowed):
            problems.append("%s:%d: beginJoin() called outside `case WifiAction::Start:` and `case WifiAction::Join:`"
                            % (LINK_FILE, code.count("\n", 0, off) + 1))

    for line, off, call in find_starts(code):
        if span[0] <= off < span[1]:
            continue
        if "scanNetworks" in call and scan_body and scan_body[0] < off < scan_body[1]:
            if not scan_guarded:
                problems.append("%s:%d: the scan is not behind scanTick()'s \"only when up or ready\" return"
                                % (LINK_FILE, line))
            continue
        if re.search(r"\bbegin\s*\(", call) and join_body and join_body[0] < off < join_body[1]:
            continue
        problems.append("%s:%d: `%s` outside `case WifiAction::Start:`" % (LINK_FILE, line, call))


def check_lifecycle(code, problems):
    fn = re.search(r"\bwifiLifecycleTick\s*\(", code)
    body = block_after(code, fn.end()) if fn else None
    if not body:
        problems.append("%s: wifiLifecycleTick() not found" % LIFECYCLE_FILE)
        return
    text = code[body[0]:body[1]]
    starts = [m.start() for m in re.finditer(r"WifiAction::Start\b", text)]
    guard = text.find("wifiStartHasMemory(")
    if len(starts) != 1:
        problems.append("%s: WifiAction::Start is chosen in %d places, expected 1" % (LIFECYCLE_FILE, len(starts)))
    if guard < 0:
        problems.append("%s: wifiLifecycleTick() never calls wifiStartHasMemory()" % LIFECYCLE_FILE)
    elif starts and starts[0] < guard:
        problems.append("%s: WifiAction::Start is chosen before wifiStartHasMemory() is asked" % LIFECYCLE_FILE)
    off_case = re.search(r"\bcase\s+WifiState::Off\s*:", text)
    if not off_case:
        problems.append("%s: no `case WifiState::Off:`, so what runs with the radio off can't be checked" % LIFECYCLE_FILE)
        return
    off_end = re.search(r"\bcase\s+WifiState::", text[off_case.end():])
    off_text = text[off_case.end():off_case.end() + off_end.start() if off_end else len(text)]
    if re.search(r"WifiAction::Join\b", off_text):
        problems.append("%s: WifiAction::Join is chosen with the radio off, which skips the memory rule" % LIFECYCLE_FILE)


def check_ble(sources, problems):
    """Rule 5: Bluetooth's start, restart and full shutdown on the GUI builds."""
    for rel, (_, code) in sorted(sources.items()):
        if rel == BLE_FILE:
            continue
        for m in BLE_INIT_RE.finditer(code):
            problems.append("%s:%d: NimBLEDevice::init() outside SerialBLEInterface::startStack(), so a GUI build "
                            "could skip the memory rule" % (rel, code.count("\n", 0, m.start()) + 1))
    if BLE_FILE not in sources or BLE_HEADER not in sources:
        problems.append("%s or its header not found" % BLE_FILE)
        return
    code = sources[BLE_FILE][1]

    def body(name):
        fn = re.search(r"\bSerialBLEInterface\s*::\s*%s\s*\(" % name, code)
        span = block_after(code, fn.end()) if fn else None
        if not span:
            problems.append("%s: %s() not found" % (BLE_FILE, name))
        return span

    start, begin, restart = body("startStack"), body("begin"), body("restartStack")
    stop, disable, recv = body("stopStack"), body("disable"), body("checkRecvFrame")
    if not all((start, begin, restart, stop, disable, recv)):
        return

    def inside(off, span):
        return span[0] < off < span[1]

    inits = [m.start() for m in BLE_INIT_RE.finditer(code)]
    if not inits:
        problems.append("%s: startStack() never calls NimBLEDevice::init()" % BLE_FILE)
    for off in inits:
        if not inside(off, start):
            problems.append("%s:%d: NimBLEDevice::init() outside startStack()" % (BLE_FILE, code.count("\n", 0, off) + 1))

    asked = code.find("bleStartHasMemory(", restart[0], restart[1])
    if asked < 0:
        problems.append("%s: restartStack() never calls bleStartHasMemory()" % BLE_FILE)
    for m in re.finditer(r"(?<!::)\bstartStack\s*\(", code):
        if inside(m.start(), restart):
            if 0 <= asked and m.start() < asked:
                problems.append("%s: restartStack() starts Bluetooth before bleStartHasMemory() is asked" % BLE_FILE)
        elif not inside(m.start(), begin):
            problems.append("%s:%d: startStack() called outside begin() and restartStack()"
                            % (BLE_FILE, code.count("\n", 0, m.start()) + 1))

    if not re.search(r"\bstopStack\s*\(", code[disable[0]:disable[1]]):
        problems.append("%s: disable() never calls stopStack(), so off gives no memory back" % BLE_FILE)
    if not re.search(r"\bNimBLEDevice\s*::\s*deinit\s*\(\s*true\s*\)", code[stop[0]:stop[1]]):
        problems.append("%s: stopStack() never calls NimBLEDevice::deinit(true)" % BLE_FILE)
    # The server deletes its callbacks object with itself unless told not to, and ours is
    # a global: the first full shutdown on a radio crashed on exactly this.
    if not re.search(r"\bpServer\s*->\s*setCallbacks\s*\(\s*this\s*,\s*false\s*\)", code[start[0]:start[1]]):
        problems.append("%s: startStack() must call pServer->setCallbacks(this, false), or the shutdown deletes this "
                        "object" % BLE_FILE)
    if not re.match(r"\{\s*if\s*\(\s*!\s*pServer\s*\)\s*return\s+0\s*;", code[recv[0]:recv[1]]):
        problems.append("%s: checkRecvFrame() doesn't return first while the stack is down" % BLE_FILE)
    if not re.search(r"#\s*ifdef\s+OFFBAND_GUI\s+#\s*define\s+OFFBAND_BLE_FULL_OFF\b", sources[BLE_HEADER][1]):
        problems.append("%s: OFFBAND_GUI no longer turns on the full shutdown" % BLE_HEADER)


def check_tree(root, exempt=None, ini_paths=None, verbose=False):
    exempt = EXEMPT if exempt is None else exempt
    problems = []
    if ini_paths is None:
        ini_paths = [os.path.join(root, "platformio.ini")] + sorted(
            glob.glob(os.path.join(root, "variants", "*", "platformio.ini")))
    envs = gui_envs(load_ini(ini_paths))
    if len(envs) < 3:
        problems.append("only %d GUI envs resolved; the ini reading is broken" % len(envs))

    sources = {}
    for d in SCAN_DIRS:
        for dirpath, _, files in os.walk(os.path.join(root, d)):
            for f in files:
                if f.endswith(SCAN_EXT):
                    p = os.path.join(dirpath, f)
                    rel = os.path.relpath(p, root).replace(os.sep, "/")
                    with open(p, encoding="utf-8", errors="replace") as fh:
                        sources[rel] = (fh.read(), None)
    for rel, (raw, _) in list(sources.items()):
        sources[rel] = (raw, strip_code(raw))

    for rel, (raw, code) in sorted(sources.items()):
        starts = find_starts(code)
        if rel == LINK_FILE:
            check_link(code, problems)
            continue
        if rel in exempt:
            if not starts:
                problems.append("%s: exempt, but no longer starts Wi-Fi; remove the entry" % rel)
            continue
        for line, _, call in starts:
            problems.append("%s:%d: `%s` starts Wi-Fi outside the W4 lifecycle, so a GUI build could "
                            "skip the memory rule" % (rel, line, call))

    if LINK_FILE not in sources:
        problems.append("%s not found" % LINK_FILE)
    if LIFECYCLE_FILE in sources:
        check_lifecycle(sources[LIFECYCLE_FILE][1], problems)
    else:
        problems.append("%s not found" % LIFECYCLE_FILE)
    check_ble(sources, problems)

    for rel, (kind, what, why) in sorted(exempt.items()):
        if rel not in sources:
            problems.append("%s: exempt, but the file is gone; remove the entry" % rel)
            continue
        raw = sources[rel][0]
        if kind == "flag":
            if what not in raw:
                problems.append("%s: exempt behind %s, but the file doesn't name it" % (rel, what))
            for env, (flags, _) in sorted(envs.items()):
                if defines(flags, what):
                    problems.append("%s defines %s, so %s (%s) starts Wi-Fi without the rule" % (env, what, rel, why))
        elif kind == "src":
            for env, (_, src) in sorted(envs.items()):
                if what in src:
                    problems.append("%s builds %s, so %s (%s) starts Wi-Fi without the rule" % (env, what, rel, why))
        elif kind == "unref":
            stem = os.path.splitext(rel)[0]
            for other, (_, code) in sorted(sources.items()):
                if os.path.splitext(other)[0] == stem:
                    continue
                if re.search(r"\b%s\b" % re.escape(what), code):
                    problems.append("%s names %s, so %s (%s) may now run on a GUI build" % (other, what, rel, why))
            for p in glob.glob(os.path.join(root, "variants", "**", "*"), recursive=True):
                relp = os.path.relpath(p, root).replace(os.sep, "/")
                if not relp.endswith(SCAN_EXT) or relp.startswith(UNREF_ALLOWED_DIRS):
                    continue
                with open(p, encoding="utf-8", errors="replace") as fh:
                    if re.search(r"\b%s\b" % re.escape(what), strip_code(fh.read())):
                        problems.append("%s names %s, so %s (%s) may now run on a GUI build" % (relp, what, rel, why))
        else:
            problems.append("%s: unknown exemption kind %r" % (rel, kind))

    if verbose:
        print("GUI envs: %s" % ", ".join(sorted(e[4:] for e in envs)))
    return problems


def main():
    verbose = "--verbose" in sys.argv
    problems = check_tree(REPO_ROOT, verbose=verbose)
    if problems:
        print("Wi-Fi and Bluetooth start guard: %d problem(s)" % len(problems))
        for p in problems:
            print("  " + p)
        return 1
    print("Wi-Fi and Bluetooth start guard: OK (every GUI-build start goes through its memory rule; "
          "%d exemptions checked)"
          % len(EXEMPT))
    return 0


if __name__ == "__main__":
    sys.exit(main())
