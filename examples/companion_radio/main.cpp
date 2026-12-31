#include <Arduino.h>   // needed for PlatformIO
#include <Mesh.h>
#include <SafeBoot.h>
#include <helpers/diagnostics/StallWatch.h>
#include <helpers/diagnostics/ResetTrace.h>   // #2263: what each loop stage was doing at a reset
#include <helpers/LowBattHandoff.h>
#include <helpers/power/BatteryCapacity.h>   // #2312
#include "MyMesh.h"

// #740: raw-UART0 boot beacon. This translation unit owns the single
// constructor(101) instance; see helpers/BootBeacon.h for why it exists.
#define OFFBAND_BEACON_DEFINE_CTOR
#include "helpers/BootBeacon.h"
#include <helpers/diagnostics/HeapStages.h>   // #2515: internal RAM by boot stage, diag only
#if ENV_INCLUDE_GPS == 1
#include <helpers/GpsPowerMode.h>   // #1554/#1556: Off/On/Power-save with backoff
#endif
#if defined(OFFBAND_GPS_DUTY_PROBE)
#include <helpers/GpsDutyProbe.h>   // #1553 (G0): the GPS power measurement harness
#endif
#if defined(OFFBAND_NAME_FROM_BLE_MAC) && defined(OFFBAND_NAME_MAC_VERIFY)
// #1598: the one-off hardware check that FICR and the advertised address agree. Gated on
// its own flag as well as the feature's, so it ships only on a diag build.
#include <helpers/NodeNameFromMac.h>
#include <helpers/nrf52/BleMacAddress.h>
#ifndef OFFBAND_NAME_FROM_BLE_MAC_CHARS
#define OFFBAND_NAME_FROM_BLE_MAC_CHARS 5
#endif
#endif

#if defined(OFFBAND_BLE_MORSE)
#include <helpers/ui/MorseBlink.h>   // #1597: the advertising pattern
#endif

#if defined(OFFBAND_PAD_BEACON)
  #include "helpers/PadBeacon.h"   // #1210: diag ID line on each spare pad
#endif

#ifdef OFFBAND_OBSERVER
  #include "helpers/wifi_observer/WifiObserver.h"
  #include "helpers/diagnostics/CrashLog.h"
  #include "helpers/wifi_observer/ConfigSchema.h"   // #141: getDisplayAlwaysOn()
  #include "helpers/wifi_observer/ObserverCli.h"     // #141: setDisplayAlwaysOnApplier()
  // CW_PHASE: tracing macro for setup() crash localization. With
  // CrashLog v2's ESP_LOG hook + shutdown handler, the last phase
  // line surviving in the ring buffer pinpoints where setup() died.
  // #740: mirrored to the raw-UART0 beacon as well -- the CrashLog ring rides
  // USB-CDC, which on a native-USB S3 dies with the chip and therefore can
  // never witness a failed boot.
  #define CW_PHASE(name) do { OFFBAND_BEACON(name); OFFBAND_HEAP_STAGE(name); offband::crashLogf("[setup] phase: %s", name); } while (0)
#else
  // #740: non-observer companions have no CrashLog phase tracing. The beacon
  // works everywhere, so the phase markers still reach UART0 when
  // OFFBAND_BOOT_BEACON is set, and compile to nothing when it is not.
  #define CW_PHASE(name) do { OFFBAND_BEACON(name); OFFBAND_HEAP_STAGE(name); } while (0)
#endif

// #472 (was #377, nRF52-only): uniform boot-survival CrashLog for ALL non-observer
// companions (ESP32 + nRF52). The observer path includes CrashLog above; every other
// companion gets it here via the shared helper (which also re-exposes crashLogf).
#if !defined(OFFBAND_OBSERVER)
  #include "helpers/diagnostics/CrashLogStandard.h"
#endif

// Believe it or not, this std C function is busted on some platforms!
static uint32_t _atoi(const char* sp) {
  uint32_t n = 0;
  while (*sp && *sp >= '0' && *sp <= '9') {
    n *= 10;
    n += (*sp++ - '0');
  }
  return n;
}

// interface manager
#include <helpers/MultiSerialInterface.h>
MultiSerialInterface interface_manager;

// include bluetooth interface
#if defined(BLE_PIN_CODE)
  #ifdef ESP32
    // include esp32 bluetooth interface
    #include <helpers/esp32/SerialBLEInterface.h>
    SerialBLEInterface bluetooth_interface;
  #elif defined(NRF52_PLATFORM)
    // include nrf52 bluetooth interface
    #include <helpers/nrf52/SerialBLEInterface.h>
    SerialBLEInterface bluetooth_interface;
  #else
    #error "SerialBLEInterface is not defined for this platform"
  #endif
#endif

// include wifi interface
#ifdef WIFI_SSID
  #ifndef TCP_PORT
    #define TCP_PORT 5000
  #endif
  #ifdef ESP32
    // include esp32 wifi interface
    #include <helpers/esp32/SerialWifiInterface.h>
    SerialWifiInterface wifi_interface;
  #else
    #error "SerialWifiInterface is not defined for this platform"
  #endif
#endif

// #1942: Wi-Fi turned on and off while running, behind the memory rule. Never with
// WIFI_SSID, which starts Wi-Fi at boot without it.
#if defined(OFFBAND_WIFI_LINK) && defined(ESP32)
  #ifdef WIFI_SSID
    #error "OFFBAND_WIFI_LINK and WIFI_SSID each start Wi-Fi; a build has one"
  #endif
  #ifndef TCP_PORT
    #define TCP_PORT 5000
  #endif
  #include <helpers/esp32/SerialWifiInterface.h>
  #include <helpers/esp32/WifiLink.h>
  #include <helpers/esp32/RadioCycle.h>   // empty unless OFFBAND_RADIO_CYCLE
  SerialWifiInterface wifi_interface;
  offband::WifiLink wifi_link(wifi_interface, TCP_PORT);
#endif

// include usb interface
#if defined(ENABLE_USB_INTERFACE)
  #include <helpers/ArduinoSerialInterface.h>
  ArduinoSerialInterface usb_serial_interface;
#endif

// include ethernet interface
#if defined(ETHERNET_ENABLED)
  #include <helpers/ethernet/EthernetInterface.h>
  ETHERNET_CLASS ethernet_interface;
#endif

// include hardware serial interface
#if defined(SERIAL_RX)
  #include <helpers/ArduinoSerialInterface.h>
  ArduinoSerialInterface hardware_serial_interface;
  HardwareSerial companion_serial(1);
#endif

// platform file system
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  #include <InternalFileSystem.h>
  #if defined(QSPIFLASH)
    #include <CustomLFS_QSPIFlash.h>
    DataStore store(InternalFS, QSPIFlash, rtc_clock);
  #else
    #if defined(EXTRAFS)
      #include <CustomLFS.h>
      CustomLFS ExtraFS(0xD4000, 0x19000, 128);
      DataStore store(InternalFS, ExtraFS, rtc_clock);
    #else
      DataStore store(InternalFS, rtc_clock);
    #endif
  #endif
#elif defined(RP2040_PLATFORM)
  #include <LittleFS.h>
  DataStore store(LittleFS, rtc_clock);
#elif defined(ESP32)
  #include <SPIFFS.h>
  DataStore store(SPIFFS, rtc_clock);
#endif

// #668: the legacy per-platform `serial_interface` declarations lived here.
// 1.17.0 replaced them with the interface objects declared above
// (bluetooth_interface / wifi_interface / usb_serial_interface /
// ethernet_interface / hardware_serial_interface) registered into
// interface_manager. The merge added those WITHOUT removing these, so every
// companion build carried a second, fully-allocated interface object -- 4,624
// bytes of dead .bss on ESP32, and on nRF52 a second SerialBLEInterface whose
// begin() was still being called, double-initialising the BLE stack (#668).

/* GLOBAL OBJECTS */
#ifdef DISPLAY_CLASS
  #include "UITask.h"
  UITask ui_task(&board, &interface_manager);
#endif

#if defined(OFFBAND_OBSERVER) && defined(DISPLAY_CLASS)
// #141: applier the observer CLI invokes so `display always on/off` reaches the
// live UITask immediately. Registered in setup() after ui_task.begin().
static void applyDisplayAlwaysOn(bool on) { ui_task.setAlwaysOn(on); }
// #148: applier for `display rotate`/`display flip`.
static void applyDisplayRotation(uint8_t deg) { ui_task.requestRotation(deg); }
// #148: capability query so the observer CLI refuses rotation on displays
// without a verified runtime-rotation override.
static bool displayRotationSupported() { return ui_task.displaySupportsRotation(); }
#endif

StdRNG fast_rng;
SimpleMeshTables tables;
MyMesh the_mesh(radio_driver, fast_rng, rtc_clock, tables, store
   #ifdef DISPLAY_CLASS
      , &ui_task
   #endif
);

#if defined(OFFBAND_OBSERVER) && MAX_NEIGHBOURS
// #1398: discover.neighbors / discover.scopes reach the mesh through these.
static int  nbrCount() { return the_mesh.getNeighbourCount(); }
static offband::DiscoverResult nbrDiscover(int* seconds_left) { return the_mesh.sendNodeDiscoverReq(seconds_left); }
static void nbrSummary(offband::ScopeWalkSummary* out) { the_mesh.scopeWalkSummary(out); }
static bool nbrStartScopes() { return the_mesh.startScopeQueryManual(); }   // #1399: published when done
// #1399: mqtt.neighbors[.interval], saved in NVS and applied to the schedule at once.
static void nbrReadSettings(offband::NeighborsSettings* out) {
  out->enabled = offband::readNeighborsEnabled();
  out->interval_hours = offband::readNeighborsIntervalHours();
}
// Each command changes one setting, so only that key is written: a failure leaves NVS
// and the live schedule as they were, never half a change waiting for the next boot.
static bool nbrSaveSettings(const offband::NeighborsSettings& s) {
  offband::NeighborsSettings was;
  nbrReadSettings(&was);
  if (s.interval_hours != was.interval_hours && !offband::writeNeighborsIntervalHours(s.interval_hours)) return false;
  if (s.enabled != was.enabled && !offband::writeNeighborsEnabled(s.enabled)) return false;
  the_mesh.configureNeighborsSchedule(s.enabled, s.interval_hours);
  return true;
}
static void nbrScheduleStatus(offband::NeighborsScheduleStatus* out) { the_mesh.neighborsScheduleStatus(out); }
static const offband::NeighborsCliHooks kNeighborsCliHooks = {
  nbrCount, nbrDiscover, nbrSummary, nbrStartScopes, nbrReadSettings, nbrSaveSettings, nbrScheduleStatus };
#endif

/* END GLOBAL OBJECTS */

void halt() {
  while (1) ;
}

/* WIFI RECONNECT TRACKERS */
#if defined(ESP32) && defined(WIFI_SSID)
  bool wifi_needs_reconnect = false;
  unsigned long last_wifi_reconnect_attempt = 0;
#endif

// "-7.3" from -7.25 without %f: printf float support is not guaranteed on
// every core this file builds for. NaN, inf and anything no radio could
// report print "?" -- lroundf() of a non-finite or out-of-range value is
// undefined, and the bound also keeps the negation below overflow-free.
static void fmtTenths(char* out, size_t cap, float v) {
  if (!isfinite(v) || fabsf(v) > 10000.0f) {
    snprintf(out, cap, "?");
    return;
  }
  long t = lroundf(v * 10.0f);
  const char* sign = (t < 0) ? "-" : "";
  if (t < 0) t = -t;
  snprintf(out, cap, "%s%ld.%ld", sign, t / 10, t % 10);
}

// #1073: what is this board actually running, in two lines a tester capture
// always contains. The build stamp alone could not answer it: nothing printed
// the RUNNING radio config, so saved prefs overriding the build flags were
// invisible. Emitted at the end of setup() -- after prefs load, the_mesh.begin()
// and every interface start -- through crashLogf(), so it lands in the CrashLog
// ring and on the UART0 mirror, and never on a USB companion's protocol line
// (#1087). Reaching this point also means radio_init() succeeded: its failure
// halts setup() before here, and the setup phase beacon shows where.
//
// Two lines, not one: a 31-char node name plus a long version string could
// overrun crashLogf()'s 240-byte line and silently truncate the tail.
static void emitBootSummary() {
  const NodePrefs* p = the_mesh.getNodePrefs();

  const char* ifaces =
  #if defined(BLE_PIN_CODE)
    "ble"
  #endif
  #if defined(WIFI_SSID)
    " wifi"
  #endif
  #if defined(OFFBAND_WIFI_LINK)
    " wifi-link"
  #endif
  #if defined(ENABLE_USB_INTERFACE)
    " usb"
  #endif
  #if defined(ETHERNET_ENABLED)
    " eth"
  #endif
  #if defined(SERIAL_RX)
    " uart"
  #endif
    "";
  while (*ifaces == ' ') ifaces++;   // drop the separator of a missing first entry

  offband::crashLogf("[boot] id build=%s sha=%s role=companion if=%s caplog=%s/%s mirror=%d",
                     OFFBAND_VERSION,
  #if defined(OFFBAND_GIT_SHA)
                     OFFBAND_GIT_SHA,
  #else
                     "?",
  #endif
                     *ifaces ? ifaces : "none",
                     meshLogIsEnabled() ? "on" : "off", meshLogLevelName(meshLogGetLevel()),
                     (int)meshLogMirrorEnabled());

  // Prefs come from flash and may be corrupt; this line exists precisely to
  // show a board whose prefs are wrong, so nothing below trusts them.
  //
  // freq to the kHz without %f: 910.525 MHz -> 910525 kHz -> "910.525". A
  // non-finite or out-of-band value prints "?" (lroundf of NaN is undefined,
  // and a negative value would print as "-915.-123").
  char freq[16];
  if (isfinite(p->freq) && p->freq > 0.0f && p->freq < 10000.0f) {
    long khz = lroundf(p->freq * 1000.0f);
    snprintf(freq, sizeof(freq), "%ld.%03ld", khz / 1000, khz % 1000);
  } else {
    snprintf(freq, sizeof(freq), "?");
  }
  char bw[12];
  fmtTenths(bw, sizeof(bw), p->bw);
  // node_name: bounded copy (the stored buffer may lack its NUL) with control
  // characters replaced, so a name holding '\n' cannot forge a log line.
  char name[sizeof(p->node_name)];
  size_t n = 0;
  for (; n < sizeof(name) - 1 && p->node_name[n]; n++) {
    unsigned char c = (unsigned char)p->node_name[n];
    name[n] = (c < 0x20 || c == 0x7F) ? '?' : (char)c;
  }
  name[n] = '\0';
  char pk[9];
  snprintf(pk, sizeof(pk), "%02X%02X%02X%02X", the_mesh.self_id.pub_key[0],
           the_mesh.self_id.pub_key[1], the_mesh.self_id.pub_key[2], the_mesh.self_id.pub_key[3]);
  offband::crashLogf("[boot] radio freq=%s bw=%s sf=%u cr=%u tx=%d name=%s pk=%s "
                     "mv=%u shutdown_mv=%d ext=%d",
                     freq, bw, (unsigned)p->sf, (unsigned)p->cr,
                     (int)p->tx_power_dbm, name, pk,
                     (unsigned)board.getBattMilliVolts(),
  #if defined(AUTO_SHUTDOWN_MILLIVOLTS)
                     (int)AUTO_SHUTDOWN_MILLIVOLTS,
  #else
                     -1,   // no auto-shutdown on this build
  #endif
                     (int)board.isExternalPowered());

  // #2665: where each big table landed. "internal" on a PSRAM board means PSRAM
  // couldn't serve it, and the internal RAM the GUI and BLE need went to it.
  char tables[128];
  size_t used = 0;
  const offband::TableRecord* rec = nullptr;
  const int nrec = offband::tableRecords(&rec);
  for (int i = 0; i < nrec && used < sizeof(tables); i++) {
    int w = snprintf(tables + used, sizeof(tables) - used, "%s%s=%lu:%s", i ? " " : "", rec[i].name,
                     (unsigned long)rec[i].bytes, offband::tablePlaceName(rec[i].place));
    if (w < 0) break;
    used += (size_t)w;
  }
  offband::crashLogf("[boot] tables %s", nrec ? tables : "none");
}

void setup() {
  // #740: first statement in setup(), ahead of Serial.begin() -- the beacon does
  // not depend on the Arduino core, so this lands even if Serial.begin() stalls.
  OFFBAND_BEACON("setup:ENTRY -- before Serial.begin");
  OFFBAND_HEAP_STAGE("setup:ENTRY");   // #2515: what the framework and constructors left

#if defined(OFFBAND_POWER_TELEMETRY_SWEEP)
  // #766: BOOT-TIME ADC sweep -- runs HERE, as the second statement in setup(),
  // and this placement is the whole point of it.
  //
  // The first sweep ran from loop(), which was useless: by then our own firmware
  // has claimed most of these pins as outputs (PIN_TFT_EN=6, PIN_TFT_RST=4,
  // PIN_TFT_BL=5, PIN_TFT_DC=16, PIN_TFT_SCL=17, SENSOR_RST_PIN=2). Reading an
  // output we are actively driving tells you what WE put there, not what the
  // board wired. GPIO6 read a saturated 3189 mV on both ADC_CTRL states for
  // exactly that reason -- we hold it high as TFT_EN.
  //
  // That matters because the RC32 carrier schematic (RC32_V1.0-schematic.pdf)
  // does carry `Battery_ADC`, `ADC_IN` and `ADC_Ctrl` nets -- so a sense path
  // EXISTS, contrary to my earlier reading of the datasheet, which documents
  // VBAT only as a power input. Row-pairing in the schematic places `ADC_IN`
  // adjacent to GPIO6, the same pin we drive as TFT_EN.
  //
  // Here, nothing has been initialised: no board.begin(), no display, no radio.
  // Every pin is still in its power-on state, so what we read is the HARDWARE,
  // which is the only thing worth measuring. Sweeping the full ADC1+ADC2 range
  // (GPIO1..20) rather than a curated subset -- the last sweep's blind spot was
  // a subset chosen before I had checked our own pin assignments.
  //
  // Raw beacon output, not mesh_log_line(): MeshLog is not up this early.
  {
    char b[96];
    analogReadResolution(12);
    analogSetAttenuation(ADC_11db);
    for (int pin = 1; pin <= 20; pin++) {
      int mv = analogReadMilliVolts(pin);
      snprintf(b, sizeof(b), "BOOTADC %2d = %4d mV", pin, mv);
      offband_beacon_line(b);
    }
    // Then again with ADC_CTRL asserted, so a gated divider shows up as a change.
#if defined(PIN_ADC_CTRL)
    pinMode(PIN_ADC_CTRL, OUTPUT);
    digitalWrite(PIN_ADC_CTRL, HIGH);
    delay(20);
    for (int pin = 1; pin <= 20; pin++) {
      int mv = analogReadMilliVolts(pin);
      snprintf(b, sizeof(b), "BOOTADC-CTRLHI %2d = %4d mV", pin, mv);
      offband_beacon_line(b);
    }
    pinMode(PIN_ADC_CTRL, INPUT);   // release; do not fight whatever owns it
#endif
  }
#endif

  // Serial.begin() software-resets the UART and flushes its FIFO, which would
  // truncate the line above mid-transmission. Drain first. (Gemini review.)
  OFFBAND_BEACON_FLUSH();
  Serial.begin(115200);
  // #149: never let serial logging block the main loop. On the S3's USB-Serial-JTAG
  // (HWCDC) a write stalls when the port is plugged in but not being drained fast
  // enough; under BLE_DEBUG_LOGGING's per-frame flood (e.g. an app reconnect + full
  // sync) that stall starves BLE servicing until the send/recv queues overflow and
  // BLE jams. Timeout 0 = drop log bytes instead of blocking; output still flows
  // normally whenever a serial monitor is attached and draining the port.
  // #216/CI: setTxTimeoutMs is a USB-CDC (HWCDC) method, present only when Serial is
  // the native USB CDC (ARDUINO_USB_CDC_ON_BOOT=1, e.g. Heltec V4). On boards where
  // Serial is a UART HardwareSerial (e.g. Heltec V3 = esp32-s3-devkitc-1) it doesn't
  // exist -- and isn't needed there (no HWCDC head-of-line blocking). Guarding on plain
  // ESP32 broke the V3 observer build.
  // ⚠ #741/#756: THIS MUST NOT BE ZERO. Zero is what caused the bug it was
  // meant to prevent.
  //
  // HWCDC::write (framework-arduinoespressif32/cores/esp32/HWCDC.cpp:440-470):
  //
  //     uint32_t tries = tx_timeout_ms;
  //     while (connected && to_send) {
  //         if (last_toSend == to_send) { tries--; delay(1); }
  //         if (tries == 0) { connected = false; }   // the escape hatch
  //     }
  //
  // With tx_timeout_ms == 0, `tries--` UNDERFLOWS 0 -> 4,294,967,295 and the
  // escape can never fire: ~50 days of 1 ms iterations. Observed on
  // rc32-bench-1 blocking 49.9 minutes inside crashLogBegin(), resuming only
  // when a host opened the port (#702).
  //
  // 1 ms preserves the original #149/#216 intent -- do not stall the main loop
  // on serial -- while leaving `tries` able to reach zero and bail out.
  // DO NOT "optimise" this back to 0.
#if defined(ESP32) && defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(1);
#endif

#if defined(ENABLE_USB_INTERFACE)
  // #1087: FAIL SAFE BEFORE THE FIRST LINE OF OUTPUT. This must stay the first
  // statement in setup() that can affect logging -- everything below it, the
  // build stamp included, depends on the guard already being in place.
  //
  // The authoritative test is isConsoleSharedWithProtocol(), but it compares the
  // interface's bound stream against Serial and so cannot be asked until
  // usb_serial_interface.begin(Serial) has run -- roughly 250 lines below, after
  // crashLogStandardInit() has already emitted the boot banner and replayed any
  // previous-boot ring. Gemini review found that window: a guard set after the
  // damage is not a guard.
  //
  // ENABLE_USB_INTERFACE is decidable here and is sufficient, because begin() is
  // called with Serial unconditionally on this path -- so on these builds the
  // console IS the protocol, always. Start closed and let the authoritative
  // check below re-affirm it, rather than starting open and hoping nothing
  // speaks first.
  meshLogSetMirror(false);
#endif

  // #149: stamp the running build on the serial console at boot. Every test build
  // looks identical otherwise, so there's no way to confirm what's actually flashed.
  // #1087: raw Serial.print, so it bypasses both loggers -- route it through
  // crashLogf() where the console carries the framed protocol. The stamp still
  // reaches the UART0 mirror and the retained ring, so nothing is lost on a diag
  // build; it simply stops being injected into the client's frame decoder.
#ifdef OFFBAND_VERSION
  if (meshLogMirrorEnabled()) {
    Serial.print("\n=== Offband build: "); Serial.print(OFFBAND_VERSION);
    #ifdef OFFBAND_GIT_SHA
    Serial.print(" sha "); Serial.print(OFFBAND_GIT_SHA);
    #endif
    Serial.println(" ===");
  } else {
    #ifdef OFFBAND_GIT_SHA
    offband::crashLogf("=== Offband build: %s sha %s ===", OFFBAND_VERSION, OFFBAND_GIT_SHA);
    #else
    offband::crashLogf("=== Offband build: %s ===", OFFBAND_VERSION);
    #endif
  }
#endif

  // SafeBoot: pre-init power guard. See src/SafeBoot.h.

  // #740: bracketed -- SafeBoot can deep-sleep here, which looks identical to a
  // hang from outside. A "before" with no "post" names it unambiguously.
  OFFBAND_BEACON("setup:before SafeBoot::checkAndMaybeSleep");
  SafeBoot::checkAndMaybeSleep();
  OFFBAND_BEACON("setup:post SafeBoot::checkAndMaybeSleep");
#ifdef OFFBAND_OBSERVER
  offband::wifiObserverBegin();
#endif
  CW_PHASE("post:wifiObserverBegin");

  // #740: board.begin() is the established boundary -- nvs_count increments
  // after it, and on a failed RST it never incremented (#702). Bracket it so we
  // can tell "never reached" from "entered and did not return".
  OFFBAND_BEACON("setup:before board.begin");
  board.begin();
  CW_PHASE("post:board.begin");

#if defined(NRF52_PLATFORM) && defined(NRF52_POWER_MANAGEMENT)
  // #257: surface the last reset cause on the boot banner (unconditional, NOT
  // MESH_DEBUG-gated) so a Watchdog / CPU-Lockup recovery is visible the moment
  // the unit is pulled to USB. RESETREAS was captured pre-SystemInit in initPowerMgr().
  {
    char rr[64];
    snprintf(rr, sizeof(rr), "[boot] last reset: %s (RESETREAS=0x%lX)",
             board.getResetReasonString(board.getResetReason()),
             (unsigned long)board.getResetReason());
    // #1087: not on a console that carries the framed protocol. This is a raw
    // Serial.println, so it bypasses both loggers' guards and would land in the
    // client's frame decoder as text. crashLogf() reaches the UART0 mirror and
    // the retained ring, so a diag build loses nothing by routing it there.
    if (meshLogMirrorEnabled()) {
      Serial.println(rr);
    } else {
      offband::crashLogf("%s", rr);
    }
  }
#endif

#if !defined(OFFBAND_OBSERVER)
  // #472 (was #377, nRF52-only): uniform boot-survival CrashLog for ALL non-observer
  // companions (ESP32 + nRF52). Wires the board reset-reason into CrashLog, dumps a
  // ring that survived the previous reset, records a boot breadcrumb. The observer
  // path wires CrashLog via wifiObserverBegin() above.
  // #740: bracketed. The first instrumented boot stopped between
  // post:board.begin and display.begin()'s spiAttachMISO log, which leaves
  // exactly this call and the early part of display.begin() as candidates.
  // This split names which.
  OFFBAND_BEACON("setup:before crashLogStandardInit");
  offband::crashLogStandardInit(board, "companion");
  OFFBAND_BEACON("setup:post crashLogStandardInit");
#endif

#ifdef HAS_EXTERNAL_WATCHDOG
  external_watchdog.begin();
#endif

#ifdef DISPLAY_CLASS
  DisplayDriver* disp = NULL;
  OFFBAND_BEACON("setup:before display.begin");   // #740: split from crashLogStandardInit
  bool display_begin_ok = display.begin();
  CW_PHASE(display_begin_ok ? "post:display.begin(OK)" : "post:display.begin(FAILED)");
#ifdef OFFBAND_OBSERVER
  // I2C bus scan: report ALL addresses that ACK on the bus that
  // display.begin() initialized. If OLED at expected DISPLAY_ADDRESS
  // (0x3C) doesn't appear, our pin/address assumptions are wrong for
  // this V3 sub-variant. Run AFTER display.begin() so bus is alive.
  offband::i2cScan(-1, -1, "board-bus-default-pins");
#endif
  if (display_begin_ok) {
    disp = &display;
    disp->startFrame();
  #ifdef ST7789
    disp->setTextSize(2);
  #endif
    disp->drawTextCentered(disp->width() / 2, 28, "Loading...");
#ifdef OFFBAND_OBSERVER
    // Boot counter on top-left corner. User can directly observe whether
    // it increments without any interaction = positive proof of (or
    // against) chip rebooting. Persists via RTC_NOINIT across soft
    // resets; resets only on power-on / esptool reset.
    char bootbuf[16];
    snprintf(bootbuf, sizeof(bootbuf), "B#%u", (unsigned)offband::bootCounterValue());
    disp->setTextSize(1);
    disp->drawTextLeftAlign(0, 0, bootbuf);
#endif
    disp->endFrame();
  }
#endif

  if (!radio_init()) { halt(); }
  CW_PHASE("post:radio_init");

  fast_rng.begin(radio_driver.getRngSeed());
  CW_PHASE("post:fast_rng.begin");

#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  InternalFS.begin();
  #if defined(QSPIFLASH)
    if (!QSPIFlash.begin()) {
      // debug output might not be available at this point, might be too early. maybe should fall back to InternalFS here?
      MESH_DEBUG_PRINTLN("CustomLFS_QSPIFlash: failed to initialize");
    } else {
      MESH_DEBUG_PRINTLN("CustomLFS_QSPIFlash: initialized successfully");
    }
  #else
  #if defined(EXTRAFS)
      ExtraFS.begin();
  #endif
  #endif
  #ifdef DISPLAY_CLASS
  if (disp != NULL && offband::storageUnreadable()) {   // #2949
    disp->startFrame();
    disp->setTextSize(1);
    disp->drawTextCentered(disp->width() / 2, 8, "STORAGE ERROR");
    disp->drawTextCentered(disp->width() / 2, 24, offband::identityStorageUnreadable()
                                                      ? "Temporary identity" : "Contacts unreadable");
    disp->drawTextCentered(disp->width() / 2, 40, "Changes not saved");
    disp->endFrame();
    delay(5000);
  }
  #endif
  store.begin();
  the_mesh.begin(
    #ifdef DISPLAY_CLASS
        disp != NULL
    #else
        false
    #endif
  );

  // #668: interface bring-up for EVERY platform now happens once, below, via
  // interface_manager. The legacy single-serial_interface block that used to sit
  // here was NOT removed when 1.17.0's MultiSerialInterface was ported -- only the
  // ESP32 branch got ported -- so on nRF52 SerialBLEInterface::begin() ran TWICE
  // (once here, once at the common block) and the second full BLE bring-up
  // crash-looped the board. USB companions survived it only because a duplicated
  // ArduinoSerialInterface::begin(Serial) just re-binds a stream.
#elif defined(RP2040_PLATFORM)
  LittleFS.begin();
  store.begin();
  the_mesh.begin(
    #ifdef DISPLAY_CLASS
        disp != NULL
    #else
        false
    #endif
  );

  //#ifdef WIFI_SSID
  //  WiFi.begin(WIFI_SSID, WIFI_PWD);
  //  serial_interface.begin(TCP_PORT);
  // #elif defined(BLE_PIN_CODE)
  //   char dev_name[32+16];
  //   sprintf(dev_name, "%s%s", BLE_NAME_PREFIX, the_mesh.getNodeName());
  //   serial_interface.begin(dev_name, the_mesh.getBLEPin());
  // #668: same as the nRF52 branch above -- interface bring-up is owned by
  // interface_manager below. RP2040's duplication was never fatal because its BLE
  // path is commented out, so it only ever double-bound an ArduinoSerialInterface,
  // but it is the same defect and is removed with it.
#elif defined(ESP32)
  CW_PHASE("ESP32:before SPIFFS.begin");
  SPIFFS.begin(true);
  CW_PHASE("ESP32:post SPIFFS.begin");
  store.begin();
  CW_PHASE("ESP32:post store.begin");
  the_mesh.begin(
    #ifdef DISPLAY_CLASS
        disp != NULL
    #else
        false
    #endif
  );
  CW_PHASE("ESP32:post the_mesh.begin");
#else
  #error "need to define filesystem"
#endif

// add bluetooth interface
#if defined(BLE_PIN_CODE)
  bluetooth_interface.begin(BLE_NAME_PREFIX, the_mesh.getNodePrefs()->node_name, the_mesh.getBLEPin());
  interface_manager.addInterface(InterfaceType::Bluetooth, &bluetooth_interface);
#endif

// add wifi interface
#ifdef WIFI_SSID
  board.setInhibitSleep(true);   // prevent sleep when WiFi is active
  WiFi.setAutoReconnect(true);

  WiFi.onEvent([](WiFiEvent_t event, WiFiEventInfo_t info){
      if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
          WIFI_DEBUG_PRINTLN("WiFi disconnected. Flagging for reconnect...");
          wifi_needs_reconnect = true;
      } else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
          WIFI_DEBUG_PRINTLN("WiFi connected successfully!");
          wifi_needs_reconnect = false;
      }
  });

  WiFi.begin(WIFI_SSID, WIFI_PWD);
  // PORTED to upstream's MultiSerialInterface (1.17.0): the ESP32 branch used to
  // select ONE serial_interface here and call the_mesh.startInterface() on it.
  // interface_manager now owns registration (BLE/WiFi/USB/Ethernet/HardwareSerial
  // are registered around this block) and is started once below, so keeping the
  // old selection would start the mesh interface twice. Offband observer wiring
  // moved to just after startInterface(interface_manager) -- it needs self_id.
  CW_PHASE("ESP32:before wifi_interface.begin");
  wifi_interface.begin(TCP_PORT);
  interface_manager.addInterface(InterfaceType::WiFi, &wifi_interface);
  CW_PHASE("ESP32:post wifi_interface.begin");
#endif

#if defined(OFFBAND_WIFI_LINK) && defined(ESP32)
  // Registered now, started by wifi_link when Wi-Fi comes up.
  interface_manager.addInterface(InterfaceType::WiFi, &wifi_interface);
  #if defined(OFFBAND_WIFI_LINK_SSID) && defined(OFFBAND_WIFI_LINK_PASS)
  if (!wifi_link.loadStored()) wifi_link.setCredentials(OFFBAND_WIFI_LINK_SSID, OFFBAND_WIFI_LINK_PASS);   // bench images
  #else
  wifi_link.loadStored();
  #endif
#endif

// add usb interface
#if defined(ENABLE_USB_INTERFACE)
  usb_serial_interface.begin(Serial);
  interface_manager.addInterface(InterfaceType::USB, &usb_serial_interface);
#endif

// add ethernet interface
#if defined(ETHERNET_ENABLED)
  ethernet_interface.begin();
  interface_manager.addInterface(InterfaceType::Ethernet, &ethernet_interface);
#endif

// add hardware serial interface
#if defined(SERIAL_RX)
  companion_serial.setPins(SERIAL_RX, SERIAL_TX);
  companion_serial.begin(115200);
  hardware_serial_interface.begin(companion_serial);
  interface_manager.addInterface(InterfaceType::HardwareSerial, &hardware_serial_interface);
#endif

  the_mesh.startInterface(interface_manager);
  CW_PHASE("ESP32:post the_mesh.startInterface");
  // #411: mirror captured serial-log lines to the live console EXCEPT where the
  // framed protocol runs on Serial itself (USB-serial companion) -- there it stays
  // capture-only so nothing raw corrupts the protocol line.
  // PORTED: isConsoleSharedWithProtocol() is a BaseSerialInterface virtual that
  // only ArduinoSerialInterface overrides true; MultiSerialInterface does NOT
  // override it, so asking the manager would always answer false and wrongly
  // enable mirroring on a USB companion. Ask the interface that owns Serial.
#if defined(ENABLE_USB_INTERFACE)
  meshLogSetMirror(!usb_serial_interface.isConsoleSharedWithProtocol());
#else
  meshLogSetMirror(true);
#endif

#if defined(OFFBAND_NAME_FROM_BLE_MAC) && defined(OFFBAND_NAME_MAC_VERIFY)
  // #1598: the equivalence check, run on hardware rather than argued.
  //
  // The node name is built from FICR because the SoftDevice is not up when the name is
  // chosen. The claim that FICR's low bytes equal the advertised address's low bytes is a
  // derivation from how static random addresses are formed, and the issue requires it be
  // measured. BLE is up by this point, so read it the normal way and compare.
  //
  // last5= is the part that actually matters -- the top byte may legitimately differ, the
  // characters the name is made of may not.
  //
  // ⚠ This prints the device's BLE address. Do not paste the output into a GitHub issue,
  // PR or chat; this repo is public. Record the VERDICT, not the address.
  {
    uint8_t ficr[offband::kBleMacBytes] = {0}, sd[offband::kBleMacBytes] = {0};
    const bool have_ficr = offband::bleMacFromFicr(ficr);
    char fname[16], sname[16];
    const bool have_sd = offband::bleMacFromSoftDevice(sd);
    const bool fok = have_ficr && offband::formatNodeNameFromMac(
        fname, sizeof(fname), ficr, sizeof(ficr),
        OFFBAND_NAME_FROM_BLE_MAC, OFFBAND_NAME_FROM_BLE_MAC_CHARS);
    const bool sok = have_sd && offband::formatNodeNameFromMac(
        sname, sizeof(sname), sd, sizeof(sd),
        OFFBAND_NAME_FROM_BLE_MAC, OFFBAND_NAME_FROM_BLE_MAC_CHARS);
    mesh_log_line(MLOG_BOOT,
                  "[name] ficr=%s/%02X%02X%02X%02X%02X%02X sd=%s"
                  " full=%s last5=%s name=%s\n",
                  have_ficr ? "ok" : "BLANK",
                  ficr[0], ficr[1], ficr[2], ficr[3], ficr[4], ficr[5],
                  have_sd ? "up" : "UNAVAIL",
                  (have_ficr && have_sd && memcmp(ficr, sd, sizeof(ficr)) == 0) ? "MATCH"
                                                                                : "differ",
                  (fok && sok && strcmp(fname, sname) == 0) ? "MATCH" : "DIFFER",
                  fok ? fname : "(fallback)");
    if (have_sd) {
      mesh_log_line(MLOG_BOOT, "[name] sdaddr=%02X%02X%02X%02X%02X%02X\n",
                    sd[0], sd[1], sd[2], sd[3], sd[4], sd[5]);
    }
  }
#endif

#ifdef OFFBAND_OBSERVER
  // Plan 2 v2 Task 12: wire observer mesh context AFTER the_mesh.begin()
  // populates self_id. Strings cached as borrowed pointers in WifiObserver;
  // backing storage here must outlive the observer (static buffer +
  // macro-defined strings = effectively process-lifetime).
  //
  // #2383: FIRMWARE_VERSION is the composed Offband-first string
  // ("1.7.1-1.17.0"), so what CoreScope stores for this observer now matches
  // what the CLI and the companion device-info field report. Until #2383 this
  // macro was the MeshCore base plus a commit hash, and the whole observer
  // fleet published "v1.17.0" -- indistinguishable from stock (#1311).
  //
  // Deliberately the raw macro and NOT a helper: the observer keeps these as
  // BORROWED pointers for process lifetime, so it cannot hold the result of a
  // function returning a shared static buffer. That constraint is why this
  // surface was the one left behind, and composing at build time removes it.
  //
  // client_version carries the same value: the CLIENT_VERSION macro was
  // vendored from EastMesh and is no longer defined post-MqttUplink
  // retirement. A project-specific one is still a follow-up.
  static char observer_device_id[65];
  offband::bytesToHexUpper(the_mesh.self_id.pub_key, PUB_KEY_SIZE,
                             observer_device_id, sizeof(observer_device_id));
  offband::wifiObserverSetMeshContext(
      the_mesh.self_id,
      observer_device_id,
      the_mesh.getNodeName(),
      FIRMWARE_VERSION,            // client_version (TODO: distinguish)
      FIRMWARE_VERSION,            // firmware_version
      board.getManufacturerName());
  CW_PHASE("ESP32:post wifiObserverSetMeshContext");
#endif
  sensors.begin();
  CW_PHASE("post:sensors.begin");

#if ENV_INCLUDE_GPS == 1
  the_mesh.applyGpsPrefs();
  CW_PHASE("post:applyGpsPrefs");
#endif

  // #2312: a board whose fuel gauge needs the cell's capacity gets the setting,
  // or its stock cell when the setting is unset. Here, before the UI loop runs,
  // so nothing else is on the board bus; the board writes only on a change.
  if (const uint16_t stock = board.getStockBatteryCapacity()) {
    board.setBatteryCapacity(
        offband::power::batteryCapacityTarget(the_mesh.getNodePrefs()->batt_capacity_mah, stock));
    CW_PHASE("post:setBatteryCapacity");
  }

#ifdef DISPLAY_CLASS
  ui_task.begin(disp, &sensors, the_mesh.getNodePrefs());  // still want to pass this in as dependency, as prefs might be moved
  CW_PHASE("post:ui_task.begin");
#if defined(OFFBAND_OBSERVER)
  // #141/#148: register the live-apply hooks + apply persisted display prefs.
  offband::setDisplayAlwaysOnApplier(&applyDisplayAlwaysOn);
  ui_task.setAlwaysOn(offband::getDisplayAlwaysOn());
  offband::setDisplayRotationApplier(&applyDisplayRotation);
  offband::setDisplayRotationSupportedQuery(&displayRotationSupported);
  // Only restore a persisted rotation on displays that actually support it (#148).
  if (ui_task.displaySupportsRotation()) ui_task.requestRotation(offband::getDisplayRotation());
  CW_PHASE("post:display.prefs");
#else
  // #1990: a plain companion restores rotation from NodePrefs, which is where the
  // 0xC5 0x19 handler persists it. The observer branch above keeps using
  // DisplayConfigProvider because its 0xC0 `display.rotation` key is backed by that
  // store; the provider is not reachable here, as its persistence is <Preferences.h>
  // and so ESP32-only while nRF52 companions also have screens.
  //
  // Guarded on driver support for the same reason as the observer branch: restoring a
  // rotation onto a display that cannot rotate would be a silent no-op, and #1992 is
  // what silent no-ops in this area cost.
  if (ui_task.displaySupportsRotation()) {
    ui_task.requestRotation(the_mesh.getNodePrefs()->ui_display_rotation);
    CW_PHASE("post:display.rotation");
  }
#endif
#endif
#if defined(OFFBAND_OBSERVER) && MAX_NEIGHBOURS
  offband::setNeighborsCliHooks(&kNeighborsCliHooks);   // #1398: discover.* CLI
  // #1399: the periodic /neighbors report as last saved (off on a fresh flash).
  the_mesh.configureNeighborsSchedule(offband::readNeighborsEnabled(), offband::readNeighborsIntervalHours());
#endif
  board.onBootComplete();

  // #257/#1083: arm the runtime watchdog AFTER all boot init (incl. flash/contacts
  // load), so a slow boot can't false-trip it. From here, any main-loop hang
  // auto-reboots within the timeout (nRF52 RESETREAS=DOG, ESP32 ESP_RST_TASK_WDT)
  // instead of wedging until a physical power-cycle. Fed at loop top + sleep entry.
  // Armed on every platform with a runtime watchdog.
  board.startWatchdog(WDT_TIMEOUT_SECS);
  offband::stallWatchBegin();   // #1966: diag only; says where a hang is before the reset
#if defined(NRF52_PLATFORM)
  // #275 (P0): start the true, ungated green-LED heartbeat + its ~10 Hz loop-wake
  // timer. The heartbeat is loop-driven (heartbeatTick below), NOT gated by UI /
  // display / connection / traffic / the power-save nap -- it is the liveness signal.
  board.startHeartbeat();
#endif

  emitBootSummary();   // #1073
  CW_PHASE("setup:DONE");
  OFFBAND_HEAP_STAGES_REPORT();   // #2515; repeated from loop() once USB is up
}

// #763: sampling cadence for the battery discharge trace. 30 s -> 120 samples
// per hour, which resolves a multi-hour LiPo curve without flooding the ring or
// the wire. Override per-env if a run needs finer or coarser granularity.
#if defined(OFFBAND_POWER_TELEMETRY) && !defined(OFFBAND_POWER_TELEMETRY_MS)
  #define OFFBAND_POWER_TELEMETRY_MS 30000
#endif

#if defined(OFFBAND_OBSERVER) || defined(OFFBAND_POWER_TELEMETRY)
// #1071: one read of the radio's state and counters, shared by the observer
// /status snapshot and the [radio] telemetry line, so the two can never report
// different numbers for the same moment. Read-only use of RadioLibWrapper, and
// memory reads only: last RSSI/SNR are NOT here because getLastRSSI/SNR() go
// to the SX126x over SPI, and the observer path never paid for that.
struct RadioStatus {
  bool     listening;       // in receive mode at the instant of the read
  int      noise_floor;     // dBm
  uint32_t pkts_recv;
  uint32_t pkts_recv_errors;
  uint32_t pkts_sent;
  uint32_t tx_air_secs;
  uint32_t rx_air_secs;
  uint16_t queue_len;
  uint16_t err_flags;
};

static RadioStatus readRadioStatus() {
  RadioStatus s;
  s.listening        = radio_driver.isInRecvMode();
  s.noise_floor      = radio_driver.getNoiseFloor();
  s.pkts_recv        = radio_driver.getPacketsRecv();
  s.pkts_recv_errors = radio_driver.getPacketsRecvErrors();
  s.pkts_sent        = radio_driver.getPacketsSent();
  s.tx_air_secs      = static_cast<uint32_t>(the_mesh.getTotalAirTime() / 1000UL);
  s.rx_air_secs      = static_cast<uint32_t>(the_mesh.getReceiveAirTime() / 1000UL);
  s.queue_len        = static_cast<uint16_t>(the_mesh.getOutboundQueueLen());
  s.err_flags        = the_mesh.getErrFlags();
  return s;
}
#endif

#if defined(OFFBAND_POWER_TELEMETRY)
// Counter delta that survives a reset: a counter that went backwards was
// zeroed (resetStats() on the repeater/room-server mains), so everything it
// holds now happened since the reset.
static uint32_t counterDelta(uint32_t now, uint32_t prev) {
  return (now >= prev) ? (now - prev) : now;
}

// #1071: is the radio up, is it doing anything, what did it last hear. One
// line per telemetry tick -- never per packet. Deltas against the previous
// line make "any Tx or Rx in the last 30 s" readable at a glance.
static void emitRadioStatusLine() {
  // Zero-initialized, so the first line's deltas are since boot.
  static uint32_t s_prev_rx = 0, s_prev_err = 0, s_prev_tx = 0;

  const RadioStatus s = readRadioStatus();
  // Last packet's RSSI/SNR: an SPI read of the SX126x packet status. Main-loop
  // context, like every other radio command, so nothing races the driver.
  // Before the first packet these read whatever the chip holds -- pkts rx=0
  // on the same line says to ignore them.
  char rssi[12], snr[12];
  fmtTenths(rssi, sizeof(rssi), radio_driver.getLastRSSI());
  fmtTenths(snr, sizeof(snr), radio_driver.getLastSNR());
  mesh_log_line(MLOG_BOOT,
                "[radio] listening=%d nf=%d rssi=%s snr=%s pkts rx=+%lu/%lu err=+%lu/%lu "
                "tx=+%lu/%lu air tx=%lus rx=%lus q=%u err_flags=0x%04X\n",
                (int)s.listening, s.noise_floor, rssi, snr,
                (unsigned long)counterDelta(s.pkts_recv, s_prev_rx), (unsigned long)s.pkts_recv,
                (unsigned long)counterDelta(s.pkts_recv_errors, s_prev_err),
                (unsigned long)s.pkts_recv_errors,
                (unsigned long)counterDelta(s.pkts_sent, s_prev_tx), (unsigned long)s.pkts_sent,
                (unsigned long)s.tx_air_secs, (unsigned long)s.rx_air_secs,
                (unsigned)s.queue_len, (unsigned)s.err_flags);
  s_prev_rx  = s.pkts_recv;
  s_prev_err = s.pkts_recv_errors;
  s_prev_tx  = s.pkts_sent;
}
#endif

#if defined(OFFBAND_MEM_TELEMETRY) && defined(ESP32)
// #1326: memory budget for the on-device GUI. Internal RAM and PSRAM are
// reported separately because ESP.getFreeHeap() folds PSRAM into one figure and
// hides the internal headroom that BLE and LVGL actually draw on. min_* is the
// low-water mark since boot; largest_* bounds the biggest single allocation.
#include <esp_heap_caps.h>
#ifndef OFFBAND_MEM_TELEMETRY_MS
  #define OFFBAND_MEM_TELEMETRY_MS 30000
#endif
#ifdef OFFBAND_GUI
// #1738: LVGL lives in PSRAM; lv_int counts the allocations that fell back to
// internal RAM because PSRAM couldn't serve them.
#include <helpers/gui/LvAlloc.h>
#define MEM_LV_FMT " lv_int=%u"
#define MEM_LV_ARG , offband_lv_fallbacks()
#else
#define MEM_LV_FMT ""
#define MEM_LV_ARG
#endif

static void emitMemStatusLine() {
  mesh_log_line(MLOG_BOOT,
                "[mem] up=%lus batt=%umV link=%d int free=%u min=%u largest=%u "
                "psram free=%u min=%u largest=%u fs used=%luK total=%luK"
                " tbl_psram=%u tbl_int=%u" MEM_LV_FMT "\n",
                (unsigned long)(millis() / 1000UL),
                (unsigned)board.getBattMilliVolts(),   // #2165: the battery just before a power loss
                (int)interface_manager.isConnected(),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
                (unsigned long)store.getStorageUsedKb(),
                (unsigned long)store.getStorageTotalKb(),
                // #2665: table bytes in PSRAM, and on internal RAM because PSRAM couldn't
                (unsigned)offband::tableBytes(offband::TablePlace::Psram),
                (unsigned)offband::tableBytes(offband::TablePlace::Internal) MEM_LV_ARG);
}
#endif

void loop() {
#if !defined(OFFBAND_OBSERVER)
  offband::crashLogStandardTick(millis());  // #472: deferred previous-boot re-dump (all non-observer companions)
#endif

#if defined(OFFBAND_PAD_BEACON)
  offband::padBeaconTick(millis());         // #1210: one ID line per spare pad, once a second
#endif

#if defined(OFFBAND_WIFI_LINK) && defined(ESP32)
  #ifdef OFFBAND_WIFI_LINK_CYCLE
  offband::wifiLinkCycleTick(wifi_link, millis());   // #1942: bench images only
  #endif
  #ifdef OFFBAND_RADIO_CYCLE
  offband::radioCycleTick(interface_manager, wifi_link, millis());   // #2944: bench images only
  #endif
  wifi_link.tick(millis());
#endif

#if defined(OFFBAND_MEM_TELEMETRY) && defined(ESP32)
  {
    static uint32_t s_mem_ms = 0;
    uint32_t now_ms = millis();
    if (s_mem_ms == 0 || now_ms - s_mem_ms >= (uint32_t)OFFBAND_MEM_TELEMETRY_MS) {
      s_mem_ms = now_ms;
      emitMemStatusLine();
    }
  }
#endif

#if defined(OFFBAND_HEAP_STAGES) && defined(ESP32)
  {
    // #2515: the boot's table again at 15 s, and 45 s after that. Lines printed
    // during boot never reach a native-USB host. Timed from the first report,
    // so a slow setup() can't run the two back to back.
    static uint8_t s_reports = 0;
    static uint32_t s_first_ms = 0;
    const uint32_t now_ms = millis();
    if (s_reports == 0 && now_ms >= 15000) {
      s_reports = 1;
      s_first_ms = now_ms;
      OFFBAND_HEAP_STAGES_REPORT();
    } else if (s_reports == 1 && now_ms - s_first_ms >= 45000) {
      s_reports = 2;
      OFFBAND_HEAP_STAGES_REPORT();
    }
  }
#endif

#if defined(OFFBAND_POWER_TELEMETRY)
  // #763: battery discharge telemetry, for the unattended power-characterisation
  // run (Heltec beta Q01 -- runtime on a power bank / LiPo).
  //
  // Emitted through mesh_log_line() rather than Serial so it rides the SAME two
  // channels as every other log producer: the caplog ring (downloadable after the
  // run) and, on a native-USB board built with OFFBAND_LOG_MIRROR_UART, the raw
  // UART0 mirror. The mirror is the one that matters here -- the entire point of
  // this trace is a board running on battery with NO host attached, which is
  // exactly the case where USB-CDC gives us nothing (#702).
  //
  // MLOG_BOOT (level 0) so the line survives whatever caplog level is configured.
  //
  // No need to force caplog on: since #763 the UART0 mirror emits independently
  // of the capture flag, so this reports on a wire whether or not anyone thought
  // to enable recording before walking away. If capture IS on, the same lines
  // also land in the downloadable ring.
  {
    static uint32_t s_pwr_ms = 0;
    uint32_t now_ms = millis();
    if (s_pwr_ms == 0 || now_ms - s_pwr_ms >= (uint32_t)OFFBAND_POWER_TELEMETRY_MS) {
      s_pwr_ms = now_ms;
      const uint16_t pwr_mv = board.getBattMilliVolts();
      offband::resetTraceSetBattery(pwr_mv);   // #2263
      mesh_log_line(MLOG_BOOT, "[pwr] mv=%u up=%us\n", (unsigned)pwr_mv, (unsigned)(now_ms / 1000UL));
      emitRadioStatusLine();   // #1071: same tick, same channels

#if defined(OFFBAND_POWER_TELEMETRY_PROBE) && defined(PIN_VBAT_READ) && defined(PIN_ADC_CTRL)
      // TEMPORARY diagnostic (#766). getBattMilliVolts() returns 0 on the RC32
      // with a LiPo on VBAT. Since it returns `adc_mult * raw` and adc_mult is
      // pinned at 4.9, a zero result means `raw` itself is zero -- the ADC read,
      // not the scaling. This probe separates the three candidates in ONE flash
      // rather than three:
      //
      //   both polarities read 0 counts  -> pin/ADC setup never happened, or the
      //                                     divider is not populated (hardware)
      //   LOW reads, HIGH does not       -> ADC_CTRL_ENABLED polarity is inverted
      //   counts nonzero but mv == 0     -> ADC calibration, not the signal
      //
      // Raw counts AND calibrated mV are both reported because
      // analogReadMilliVolts() applies eFuse calibration and can return 0 while
      // analogRead() is perfectly healthy -- that is a different defect, and
      // reporting only mV would hide it.
      //
      // Costs two 10 ms settling delays per sample (20 ms per 30 s). Acceptable
      // in a diag build, and the reason this sits behind its own flag rather
      // than riding OFFBAND_POWER_TELEMETRY: it must not survive into a real
      // discharge run.
      //
      // Driving ADC_CTRL both ways adds no new risk -- HeltecRC32Board::begin()
      // already drives this pin, so the probe only exercises states the stock
      // firmware already produces.
      {
        pinMode(PIN_ADC_CTRL, OUTPUT);
        analogReadResolution(12);
        analogSetAttenuation(ADC_2_5db);

        digitalWrite(PIN_ADC_CTRL, HIGH);
        delay(10);
        int cnt_hi = analogRead(PIN_VBAT_READ);
        int mv_hi  = analogReadMilliVolts(PIN_VBAT_READ);

        digitalWrite(PIN_ADC_CTRL, LOW);
        delay(10);
        int cnt_lo = analogRead(PIN_VBAT_READ);
        int mv_lo  = analogReadMilliVolts(PIN_VBAT_READ);

        digitalWrite(PIN_ADC_CTRL, !ADC_CTRL_ENABLED);   // restore resting state

        mesh_log_line(MLOG_BOOT,
                      "[pwr:probe] pin=%d ctrl=%d hi{cnt=%d mv=%d} lo{cnt=%d mv=%d}\n",
                      (int)PIN_VBAT_READ, (int)PIN_ADC_CTRL,
                      cnt_hi, mv_hi, cnt_lo, mv_lo);
      }
#endif

#if defined(OFFBAND_POWER_TELEMETRY_SWEEP) && defined(PIN_ADC_CTRL)
      // #766: ADC1 pin sweep. PIN_VBAT_READ=7 has no vendor basis for this board
      // -- the RC32 datasheet documents VBAT only as a power INPUT and never
      // specifies a sense divider, and its §3.2.1 module table lists GPIO7 as the
      // radio's SELECT line. GPIO7 appears to have been inherited from sibling
      // Heltec S3 boards (e213/e290 both use it), not derived from RC32 docs.
      //
      // Candidates are ADC1 (GPIO1..10) minus the three the radio owns -- GPIO1
      // (BUSY), GPIO9 (RESET), GPIO10 (CS). Reconfiguring those would disturb the
      // radio mid-operation. Ordered 4,5,6 first: those are the ADC1 pins Heltec
      // actually breaks out on the header, so they carry the strongest prior.
      //
      // Each pin is read with ADC_CTRL both HIGH and LOW. The signature we want is
      // not "nonzero" -- a floating or rail-tied pin is nonzero too -- it is
      // RESPONDING TO ADC_CTRL, since switching the divider in is that pin's only
      // job. Responders are flagged '*'.
      //
      // The '*' is a reading aid, NOT an identification. Raw values for every pin
      // are always printed so nothing is hidden behind the flag, and the firmware
      // never selects a pin. The real proof is the trend: across a discharge, the
      // divider is the pin that TRACKS the cell downward. Nothing else does. That
      // is an identification that can be defended; a single-sample auto-pick would
      // just be a guess that later readings would inherit silently (cf. #754,
      // where telemetry compared a value against itself and always passed).
      //
      // 11 dB attenuation for near-full-scale range -- a divider output can sit
      // well above the 1.25 V ceiling that 2.5 dB gives, and clipping every
      // candidate to the same saturated value would hide the very difference we
      // are looking for.
      {
        static const uint8_t kSweepPins[] = { 4, 5, 6, 2, 3, 7, 8 };
        const int kN = (int)(sizeof(kSweepPins) / sizeof(kSweepPins[0]));
        int hi[sizeof(kSweepPins)], lo[sizeof(kSweepPins)];

        pinMode(PIN_ADC_CTRL, OUTPUT);
        analogReadResolution(12);
        analogSetAttenuation(ADC_11db);

        digitalWrite(PIN_ADC_CTRL, HIGH);
        delay(10);
        for (int i = 0; i < kN; i++) hi[i] = analogReadMilliVolts(kSweepPins[i]);

        digitalWrite(PIN_ADC_CTRL, LOW);
        delay(10);
        for (int i = 0; i < kN; i++) lo[i] = analogReadMilliVolts(kSweepPins[i]);

        digitalWrite(PIN_ADC_CTRL, !ADC_CTRL_ENABLED);   // restore resting state

        char sline[200];
        int n = 0;
        for (int i = 0; i < kN && n < (int)sizeof(sline) - 24; i++) {
          int d = hi[i] - lo[i];
          if (d < 0) d = -d;
          n += snprintf(sline + n, sizeof(sline) - n, "%u:%d/%d%s ",
                        (unsigned)kSweepPins[i], hi[i], lo[i], (d > 100) ? "*" : "");
        }
        mesh_log_line(MLOG_BOOT, "[pwr:sweep] %s(mv hi/lo, *=responds)\n", sline);
      }
#endif
    }
  }
#endif
  offband::stallWatchFeed();   // #1966
  board.feedWatchdog();  // #257/#1083: feed from the MAIN LOOP only -> a hung loop trips the WDT
  mesh::wdtTestHangTick();  // bench-only (WDT_TEST_HANG_AFTER_MS); compiles to nothing otherwise
#if defined(OFFBAND_LOW_BATT_HANDOFF)
  offband::lowBattHandoffTick(board);  // #1626: the running cutoff, handing off to SafeBoot
#endif
#if defined(NRF52_PLATFORM)
  #if defined(OFFBAND_BLE_MORSE) && defined(PIN_STATUS_LED)
  // #1597: what the badge's three front LEDs say, now that the pin is ours (LED_BLUE = -1
  // stopped the core's advertising blink).
  //
  //   advertising, nobody paired  ->  Morse, repeating
  //   paired                      ->  the #275 heartbeat blip
  //
  // BOTH are driven from this loop, deliberately. A pattern that stops mid-message means
  // the loop is wedged, which is the liveness property #275 exists for -- and it is why
  // the paired state gets the heartbeat rather than going dark. Dark would have been
  // cheaper and would have thrown away liveness for the state the badge spends most of its
  // life in.
  //
  // The two are unmistakable for each other: ~1 Hz blip against a sentence many seconds long.
  // Which pattern currently owns the pin. Outside the branches, because the handover in
  // either direction has to know it is a handover.
  static bool s_morse_owns_led = false;
  // Walked ONCE: the message length never changes. After that the per-iteration work is a
  // divide and a compare -- the pattern is re-derived only when the 80 ms unit actually
  // advances, not the thousands of times the loop runs inside one. Review flagged the naive
  // version as the worst thing in the change and was right; this is a battery badge.
  static const uint32_t s_morse_total = offband::morseTotalUnits(OFFBAND_BLE_MORSE_TEXT);
  static uint32_t s_morse_unit = 0xFFFFFFFFu;
  static bool s_morse_lit = false;

  if (!ui_task.hasConnection()) {
    if (!s_morse_owns_led) {
      // Taking the pin back from the heartbeat: forget the cache so the next unit writes
      // the pin rather than believing it already matches.
      s_morse_owns_led = true;
      s_morse_unit = 0xFFFFFFFFu;
      s_morse_lit = false;
    }
    const uint32_t unit = offband::morseUnitAt(millis(), s_morse_total);
    if (unit != s_morse_unit) {
      s_morse_unit = unit;
      const bool lit = offband::morseAt(OFFBAND_BLE_MORSE_TEXT, unit).lit;
      if (lit != s_morse_lit) {
        s_morse_lit = lit;
        digitalWrite(PIN_STATUS_LED, lit ? LED_STATE_ON : !LED_STATE_ON);
      }
    }
  } else {
    if (s_morse_owns_led) {
      // Handing the pin to the heartbeat: leave it OFF rather than wherever the message
      // happened to stop, so the heartbeat's first beat is a beat and not a continuation.
      s_morse_owns_led = false;
      digitalWrite(PIN_STATUS_LED, !LED_STATE_ON);
    }
    board.heartbeatTick();
  }
  #else
  board.heartbeatTick(); // #275: loop-driven green-LED heartbeat (freezes if the loop hangs)
  #endif
  #if !defined(OFFBAND_OBSERVER)
  {
    // #377: periodic breadcrumb into the retained ring. Low cadence (30 s) so it
    // does not evict real events from the 4 KB ring; records "up=Ns" so the boot
    // after a hang shows how long this boot ran. Also keeps the ring referenced.
    static uint32_t s_cl_last_ms = 0;
    uint32_t now_ms = millis();
    // (deferred re-dump now runs uniformly at loop top via crashLogStandardTick; #472)
    if (s_cl_last_ms == 0 || now_ms - s_cl_last_ms >= 30000u) {
      s_cl_last_ms = now_ms;
      offband::crashLogf("[hb] up=%us", (unsigned)(now_ms / 1000));
      // #2026: how many channel slots actually hold a channel, and what the first
      // non-empty one looks like.
      //
      // ON THE HEARTBEAT RATHER THAN AT BOOT, deliberately. The same facts were logged
      // at boot first and were unreadable: a BLE build's USB serial carries MeshLog but
      // not the companion protocol, the board has no power switch, and the only reset
      // available is the DFU's own -- which re-enumerates USB, so attaching in time to
      // catch a line printed 4.7 s after boot is a race against the OS that cannot be
      // won reliably. A fact you can only read by winning a race is not instrumentation.
      // Every 30 s, anyone can attach whenever and wait.
      {
        uint8_t occupied = 0, erased = 0, first = 0xFF;
        ChannelDetails c;
        for (uint8_t i = 0; i < MAX_GROUP_CHANNELS; i++) {
          if (!the_mesh.getChannel(i, c)) continue;
          const uint8_t n0 = (uint8_t)c.name[0];
          if (n0 == 0xFF) { erased++; }
          else if (n0 != 0x00) { occupied++; if (first == 0xFF) first = i; }
        }
        offband::crashLogf("[chan] live: named=%u erased0xFF=%u first=%d",
                           (unsigned)occupied, (unsigned)erased, (int)(first == 0xFF ? -1 : first));
      }
      // #2026: and what the STORE holds, as distinct from the table. Once, on the first
      // heartbeat: the table can only have got its 0xFF from the loader, so the question
      // is whether the file is full-length-but-erased (flash wiped under a surviving
      // filesystem) or short (a truncating save). Those have different causes and
      // different fixes, and nothing else can tell them apart.
      // Every heartbeat, not once: a "first heartbeat only" guard fires at boot, which is
      // precisely the moment nothing can be attached to read it. That is the same race
      // this instrument exists to avoid, reintroduced by trying to be tidy.
      {
        // The store is NOT on InternalFS when a secondary filesystem exists -- DataStore
        // migrates contacts and channels to it. Probing InternalFS reported ABSENT and
        // that was the probe looking in the wrong place, not the file being gone.
        //
        // THE PRECEDENCE HERE MUST MATCH THE DECLARATION ABOVE, exactly. A board can
        // define BOTH QSPIFLASH and EXTRAFS -- WioTrackerL1 does -- and the declaration
        // picks QSPIFLASH first, so ExtraFS is never created on it. An independent
        // `#if defined(EXTRAFS)` here therefore named an object that does not exist and
        // broke that board's build while every board I had tested kept compiling.
#if defined(QSPIFLASH)
        auto& chanfs = QSPIFlash;
#elif defined(EXTRAFS)
        auto& chanfs = ExtraFS;
#else
        auto& chanfs = InternalFS;
#endif
        File f = chanfs.open("/channels2", FILE_O_READ);
        if (!f) {
          offband::crashLogf("[chan] store: /channels2 ABSENT");
        } else {
          const uint32_t sz = f.size();
          uint8_t head[12] = {0};
          const int got = f.read(head, sizeof(head));
          f.close();
          offband::crashLogf("[chan] store: size=%u recs=%u rem=%u head=%02X%02X%02X%02X%02X%02X%02X%02X (got=%d)",
                             (unsigned)sz, (unsigned)(sz / 68), (unsigned)(sz % 68),
                             head[0], head[1], head[2], head[3],
                             head[4], head[5], head[6], head[7], got);
        }
      }
    }
  }
  #endif
#endif
#ifdef OFFBAND_OBSERVER
  // CrashLog v6: per-sub-loop visit marking + heartbeat. Each sub-loop
  // sets its bit on entry; heartbeat reads + resets every ~1s. Lets us
  // PROVE that each sub-loop actually ran in the past 1s window.
  offband::loopIterTick();
  offband::subloopMark(offband::SUBLOOP_WIFI);
  {
    offband::ResetTraceScope rt(offband::Activity::LoopWifi);   // #2263
    offband::wifiObserverLoop();
  }
  offband::subloopMark(offband::SUBLOOP_MESH);
#endif
  {
    offband::ResetTraceScope rt(offband::Activity::LoopMesh);   // #2263
    the_mesh.loop();
  }

#ifdef OFFBAND_OBSERVER
  offband::subloopMark(offband::SUBLOOP_SENSORS);
#endif
  {
    offband::ResetTraceScope rt(offband::Activity::LoopSerial);   // #2263
    interface_manager.loop();
  }
  {
    offband::ResetTraceScope rt(offband::Activity::LoopSensors);   // #2263
    sensors.loop();
  }

#if defined(OFFBAND_GPS_POWER_SAVE) && ENV_INCLUDE_GPS == 1 &&     !defined(OFFBAND_GPS_DUTY_PROBE)
  // #1556: Power save's duty cycle. It lives on MyMesh rather than as a static here, so
  // the GPS screen can say what it is doing (#1557). Excluded on the #1553 probe build,
  // which drives GPS on its own schedule.
  the_mesh.gpsPowerLoop();
#endif

#if defined(OFFBAND_GPS_DUTY_PROBE) && ENV_INCLUDE_GPS == 1
  // #1553 (G0): the GPS power measurement harness. Flag-gated like OFFBAND_PAD_BEACON, so
  // no shipping env carries it. The sequence lives in helpers/GpsDutyProbe.h and is unit
  // tested; everything here is the part that touches hardware and the log.
  //
  // It drives GPS through setSettingValue("gps", ...), the same lever the app and the CLI
  // use, rather than reaching into the manager -- so what it measures is what the firmware
  // actually does.
  {
    static offband::GpsDutyProbe s_probe;
    static bool s_gps_on = true;
    static bool s_uart_up = true;
    static long s_epoch_at_power_down = 0;

    // A fix the module is merely still HOLDING from before the power cut is not an
    // acquisition. The provider never invalidates its cached fix, so this has to be
    // decided on the GPS epoch rather than on gpsHasFix() -- see gpsProbeFixIsNew(). The
    // first run of this probe reported an 8 ms time-to-fix with zero satellites because
    // this check was not here.
    const offband::GpsSnapshot snap = sensors.gpsSnapshot();
    const bool fresh_fix = offband::gpsProbeFixIsNew(snap.fix, snap.sats, snap.epoch,
                                                     s_epoch_at_power_down);

    const offband::GpsProbeAction a = s_probe.tick(millis(), fresh_fix);

    if (a.gps_on != s_gps_on) {
      s_gps_on = a.gps_on;
      // Remember where the clock stood as power is cut; that is what the next fix has to
      // beat to count as new.
      if (!a.gps_on) s_epoch_at_power_down = snap.epoch;
      sensors.setSettingValue("gps", a.gps_on ? "1" : "0");
    }
    if (a.uart_up != s_uart_up) {
      s_uart_up = a.uart_up;
      if (a.uart_up) {
        #ifdef GPS_BAUD_RATE
        Serial1.begin(GPS_BAUD_RATE);
        #else
        Serial1.begin(9600);
        #endif
      } else {
        // The #1556 candidate, measured before it is proposed. Only ever reached with GPS
        // already powered down, which the probe's tests pin.
        Serial1.end();
      }
    }

    if (a.result != offband::GpsProbeResult::None) {
      mesh_log_line(MLOG_BOOT, "[gpsprobe] %s phase=%s off_s=%u ms=%u sats=%d\n",
                    a.result == offband::GpsProbeResult::Fix ? "fix" : "nofix",
                    offband::gpsProbePhaseName(a.result_phase),
                    (unsigned)a.off_s, (unsigned)a.elapsed_ms, (int)snap.sats);
    }
    if (a.phase_start) {
      // One line per phase, and per sweep leg's power-down and power-up. This is what the
      // rig's current trace is joined against, so it carries the wall clock too.
      mesh_log_line(MLOG_BOOT,
                    "[gpsprobe] mark phase=%s gps=%d uart=%d leg_off_s=%u at_ms=%u\n",
                    offband::gpsProbePhaseName(a.phase), a.gps_on ? 1 : 0,
                    a.uart_up ? 1 : 0, (unsigned)s_probe.legOffS(), (unsigned)millis());
    }
  }
#endif

#if defined(OFFBAND_OBSERVER) && ENV_INCLUDE_GPS == 1
  // #69 Task A: push GPS time-state to observer ~1 Hz so the SNTP arbiter
  // (next task) can see whether GPS currently owns the clock.
  {
    static uint32_t s_gps_state_ms = 0;
    uint32_t _now = millis();
    if (_now - s_gps_state_ms >= 1000) {
      s_gps_state_ms = _now;
      offband::wifiObserverSetGpsTimeState(
          the_mesh.getNodePrefs()->gps_enabled != 0,
          sensors.gpsHasFix());
    }
  }
#endif

#ifdef OFFBAND_OBSERVER
  // #31 Task C: push status snapshot to observer so the pool's
  // publishStatusIfDue() can emit /status.  Throttled to
  // kMinStatusIntervalSec (10 s = min legal status_interval; keeps the
  // pushed snapshot fresh for any configured pool cadence) to avoid
  // snapshot-build cost every iteration.
  //
  // Field sources:
  //   battery_mv     -- board.getBattMilliVolts()
  //   uptime_secs    -- millis() / 1000
  //   error_flags    -- the_mesh.getErrFlags() (Dispatcher::_err_flags)
  //   queue_len      -- the_mesh.getOutboundQueueLen() (_mgr->getOutboundTotal())
  //   noise_floor    -- radio_driver.getNoiseFloor() (RadioLibWrapper)
  //   tx_air_secs    -- the_mesh.getTotalAirTime() / 1000
  //   rx_air_secs    -- the_mesh.getReceiveAirTime() / 1000
  //   recv_errors    -- radio_driver.getPacketsRecvErrors()
  //   radio_freq/bw/sf/cr -- runtime NodePrefs freq/bw/sf/cr (#88)
  //   repeat_enabled -- getNodePrefs()->isRepeatEn()  (1.17.0 moved the flag
  //                     into the repeat sub-object; client_repeat is deprecated)
  {
    static uint32_t s_status_snap_ms = 0;
    uint32_t _now = millis();
    if (_now - s_status_snap_ms >= offband::kMinStatusIntervalSec * 1000U) {
      s_status_snap_ms = _now;
      offband::MqttStatusSnapshot snap = {};
      snap.battery_mv     = static_cast<int>(board.getBattMilliVolts());
      snap.uptime_secs    = static_cast<uint32_t>(_now / 1000UL);
      // #1071: the radio fields come from the same read as the [radio] line.
      const RadioStatus rs = readRadioStatus();
      snap.error_flags    = rs.err_flags;
      snap.queue_len      = rs.queue_len;
      snap.noise_floor    = rs.noise_floor;
      snap.tx_air_secs    = rs.tx_air_secs;
      snap.rx_air_secs    = rs.rx_air_secs;
      snap.recv_errors    = rs.pkts_recv_errors;
      // #88: report the ACTUAL runtime radio config from NodePrefs (set via
      // companion-API CMD_SET_RADIO_PARAMS, surfaced to HA/HACS through
      // SELF_INFO) -- NOT the compile-time LORA_* macros, which hold the root
      // build default and never reflect a runtime re-tune.
      snap.radio_freq     = the_mesh.getNodePrefs()->freq;
      snap.radio_bw       = the_mesh.getNodePrefs()->bw;
      snap.radio_sf       = the_mesh.getNodePrefs()->sf;
      snap.radio_cr       = the_mesh.getNodePrefs()->cr;
      // 1.17.0 moved this into NodePrefs::repeat.disable_fwd behind isRepeatEn();
      // the old client_repeat member is retained upstream but marked DEPRECATED
      // and is no longer the source of truth.
      snap.repeat_enabled = the_mesh.getNodePrefs()->isRepeatEn();
      // #31 Task D: publish position in /status, selected EXACTLY as the
      // companion advert path selects its location, so the MQTT position always
      // agrees with the advert (design D4: reuse the existing advert_loc_policy,
      // no separate MQTT knob).  This firmware's NodePrefs (NodePrefs.h) defines
      // only ADVERT_LOC_NONE and ADVERT_LOC_SHARE -- there is NO ADVERT_LOC_PREFS
      // and NO prefs node_lat/lon here (that 3-policy split lives in the repeater's
      // CommonCLI::buildAdvertData, a different NodePrefs).  Mirror MyMesh::advert()
      // / CMD_SEND_SELF_ADVERT exactly: NONE => no location; otherwise (SHARE) use
      // sensors.node_lat/lon.  sensors.node_lat/lon are doubles already in decimal
      // degrees -- the same units createSelfAdvert/AdvertDataBuilder consume before
      // their internal *1E6 micro-degree scaling -- so they are emitted as-is.
      if (the_mesh.getNodePrefs()->advert_loc_policy == ADVERT_LOC_NONE) {
        snap.loc_valid = false;  // advert carries no location
      } else {                   // ADVERT_LOC_SHARE: publish sensors.node_lat/lon
        // exactly as the advert does -- whether the position came from GPS or was
        // set manually via CMD_SET_ADVERT_LATLON (both write sensors.node_lat/lon).
        // NOT gated on a live GPS fix (the advert isn't), so a manual or last-known
        // position publishes too. Suppress only the 0,0 null-island (our sole, safer
        // divergence from the advert). node_lat/lon are unconditional SensorManager
        // members, so no ENV_INCLUDE_GPS guard is needed -- compiles on no-GPS boards.
        snap.node_lat  = sensors.node_lat;
        snap.node_lon  = sensors.node_lon;
        snap.loc_valid = (sensors.node_lat != 0.0 || sensors.node_lon != 0.0);
      }
      offband::wifiObserverSetStatusSnapshot(snap);
    }
  }
#endif

#ifdef DISPLAY_CLASS
#ifdef OFFBAND_OBSERVER
  offband::subloopMark(offband::SUBLOOP_UI);
#endif
  {
    offband::ResetTraceScope rt(offband::Activity::LoopUi);   // #2263
    ui_task.loop();
  }
#endif

#ifdef OFFBAND_OBSERVER
  // Emit heartbeat if 1s elapsed since last. Cheap timestamp check.
  offband::heartbeatTick(millis());
#endif
  rtc_clock.tick();
#ifdef HAS_EXTERNAL_WATCHDOG
  external_watchdog.loop();
#endif

  if (!the_mesh.hasPendingWork()) {
#if defined(NRF52_PLATFORM)
    board.sleep(0); // nrf ignores seconds param, sleeps whenever possible
#endif
  }

#if defined(ESP32) && defined(WIFI_SSID)
  // Safely attempt to reconnect every 10 seconds if flagged
  if (wifi_needs_reconnect && (millis() - last_wifi_reconnect_attempt > 10000)) {
    WIFI_DEBUG_PRINTLN("Attempting manual WiFi reconnect...");
    WiFi.disconnect();
    WiFi.reconnect();
    last_wifi_reconnect_attempt = millis();
  }
#endif
}
