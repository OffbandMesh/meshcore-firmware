/**
 * SafeBoot: pre-init power guard for battery/solar nodes.
 * See SafeBoot.h for design rationale.
 *
 * Ported from Meshtastic PR #10391 (commit 4c7e1ee8) into MeshCore.
 * Adaptations from upstream:
 *   - ARCH_ESP32 -> ESP32, ARCH_NRF52 -> NRF52_PLATFORM (MeshCore conventions)
 *   - BATTERY_PIN -> PIN_VBAT_READ, ADC_CTRL -> PIN_ADC_CTRL,
 *     BUTTON_PIN -> PIN_USER_BTN (MeshCore conventions)
 *   - Dropped #include "configuration.h" (MeshCore has no such header)
 *   - Dropped USERPREFS_POWER_SAFE_BOOT_* overrides (MeshCore has no
 *     userPrefs.jsonc)
 *   - nRF52 GPREGRET2 coexistence (Path A): SafeBoot reserves bit 7 as
 *     ownership marker; lower 7 bits pack (stage:3 + attempts:3 + unclean:1).
 *     Coexists with MeshCore's NRF52Board.cpp SHUTDOWN_REASON_* codes
 *     (all of which have bit 7 = 0). Cleanup tracked as #96 F12 / #144.
 */

#include "SafeBoot.h"
#include "MeshLog.h"
#include "helpers/SafeBootWake.h"   // #1687: how the sleep ends, and what the log says
#include "helpers/SafeBootGps.h"    // #2032: the GPS goes off before a hold
#include "helpers/SafeBootPowerHold.h"  // #2649: power enables held off through the sleep
#include "helpers/SafeBootHold.h"   // #2310: the reset that started a hold survives it
#include "helpers/SafeBootVbat.h"   // #2769: counts to millivolts, shared with boards that must agree
#if defined(SAFEBOOT_SSD1306_I2C_ADDR)
  #include <Wire.h>
  #include "helpers/SafeBootDisplay.h"   // #1889: the panel sleeps before SafeBoot decides
#endif
#if defined(SAFEBOOT_EINK_SCREEN)
  #include <new>
  #include <SPI.h>
  #include <GxEPD2_BW.h>
  #include "helpers/SafeBootEinkScreen.h"  // #2648: the e-paper says why the board is dark
#endif
#if defined(SAFEBOOT_GAUGE_BQ27220)
  #include <Wire.h>
  #include "helpers/power/Bq27220.h"       // #2564: the cell voltage from the fuel gauge
  #include "helpers/power/Bq27220Wire.h"
#endif
#if defined(SAFEBOOT_CHARGER_BQ25896)
  #include <Wire.h>
  #include "helpers/power/BatteryChips.h"  // the charger's power-good bit
#endif
// #1691: SOS before a refusing board goes dark.
//
// UNCONDITIONAL, and it must stay that way (#2060). This include used to sit behind
// `#if defined(PIN_STATUS_LED)`, matching the guard on blinkSafeBootSos() below -- which
// reads as correct and is not. PIN_STATUS_LED reaches this file through variant.h, which
// arrives with <Arduino.h> on the NEXT line; SafeBoot.h and MeshLog.h pull only stdint,
// stddef and string.h. So a board that defines PIN_STATUS_LED *only in variant.h* has it
// undefined here and defined by the time the function body is compiled: the header is
// skipped, the body is kept, and every offband::morse* symbol is undeclared. That is
// exactly what broke all four Xiao_nrf52 release envs and blocked the 1.7.0 publish.
// Boards that escaped it did so for unrelated reasons -- they set the macro in build_flags
// (visible here), or never set it (body compiled out).
//
// Including it always costs nothing: MorseBlink.h is #pragma once, depends only on
// <stdint.h>, and is entirely constexpr/inline, so an env that never calls it emits no
// code. Do not re-add a guard here to "match" the one on the function.
#include "helpers/ui/MorseBlink.h"

#include <Arduino.h>
#include <stdint.h>

// #1687: the user button's pressed level. LOW is the convention every UI uses; a board
// whose button is active-high (the T1000-E) sets USER_BTN_PRESSED=HIGH. SafeBoot used to
// assume active-low here and armed the T1000-E's button with a condition that was true at
// idle, which woke it the moment it slept.
#ifndef USER_BTN_PRESSED
#define USER_BTN_PRESSED LOW
#endif

#if defined(NRF52_PLATFORM) && defined(PIN_USER_BTN) && __has_include(<nrf_gpio.h>)
#include <nrf_gpio.h>
#define SAFEBOOT_NRF52_BUTTON 1
#endif

// ---------------------------------------------------------------------------
// Compile-time enablement
// ---------------------------------------------------------------------------
//
// SafeBoot only makes sense on battery-capable MCU platforms with some way
// of measuring Vbat very early. For the first iteration we cover ESP32 and
// nRF52, which is where the upstream issues have been reported. Other
// platforms compile to a no-op.
//
// The user can also force-disable SafeBoot via SAFE_BOOT_DISABLED.
//
// SafeBoot-specific overrides (set in variant platformio.ini) for hardware
// whose battery-read plumbing doesn't match the default MeshCore convention.
// Each cascade falls back to the MeshCore name. Documented at the override
// points further down (SAFEBOOT_ADC_MULTIPLIER, SAFEBOOT_AREF_VOLTAGE,
// SAFEBOOT_VBAT_ENABLE_PIN, SAFEBOOT_VBAT_ENABLE_ACTIVE).
#ifndef SAFEBOOT_PIN_VBAT_READ
# ifdef PIN_VBAT_READ
#  define SAFEBOOT_PIN_VBAT_READ PIN_VBAT_READ
# endif
#endif

// #2564: or the cell voltage from a BQ27220 fuel gauge on the board's I2C bus, for a board
// with no battery divider on an ADC pin (the T-Deck Pro). One source per board.
#if defined(SAFEBOOT_GAUGE_BQ27220) && defined(SAFEBOOT_PIN_VBAT_READ)
#  error "SAFEBOOT_GAUGE_BQ27220 and a Vbat pin are both set: a board has one battery source"
#endif

#if !defined(SAFE_BOOT_DISABLED) && (defined(ESP32) || defined(NRF52_PLATFORM)) && \
    (defined(SAFEBOOT_PIN_VBAT_READ) || defined(SAFEBOOT_GAUGE_BQ27220))
#define SAFE_BOOT_ENABLED 1
#else
#define SAFE_BOOT_ENABLED 0
#endif

// ---------------------------------------------------------------------------
// Defaults (chemistry: LiIon single cell). Per-board overrides come from
// variant platformio.ini build flags (DEFAULT_SAFE_BOOT_*).
//
// Why these numbers (LiIon + AMS1117-style 3.3V LDO):
//   - AMS1117 dropout is ~1.1V at 800 mA. With Vout=3.3V the LDO needs
//     >=~3.4V at the input to keep regulation; below that the 3V3 rail
//     sags during a LoRa TX peak and the SoC browns out.
//   - 3.4V on the LiIon discharge curve is ~5-10% SOC (very depleted),
//     leaving a small but real safety margin for solar recharge.
//   - 3.7V wake leaves enough hysteresis (~300 mV) so a momentary solar
//     surge cannot trick the node into booting again immediately.
//   - 120 s initial recheck balances responsiveness vs. average current.
//   - Backoff cap at 600 s prevents the node disappearing for too long
//     once power has actually returned.
// ---------------------------------------------------------------------------
#ifndef DEFAULT_SAFE_BOOT_WAKE_MV
#define DEFAULT_SAFE_BOOT_WAKE_MV 3700
#endif
#ifndef DEFAULT_SAFE_BOOT_SLEEP_MV
#define DEFAULT_SAFE_BOOT_SLEEP_MV 3400
#endif
#ifndef DEFAULT_SAFE_BOOT_RECHECK_SECS
#define DEFAULT_SAFE_BOOT_RECHECK_SECS 120
#endif
#ifndef DEFAULT_SAFE_BOOT_MAX_RECHECK_SECS
#define DEFAULT_SAFE_BOOT_MAX_RECHECK_SECS 600
#endif
// Number of consecutive Vbat samples that must clear wake threshold to
// consider voltage "stable" and continue boot. ~10 ms apart by default.
#ifndef DEFAULT_SAFE_BOOT_STABLE_SAMPLES
#define DEFAULT_SAFE_BOOT_STABLE_SAMPLES 8
#endif
#ifndef DEFAULT_SAFE_BOOT_SAMPLE_INTERVAL_MS
#define DEFAULT_SAFE_BOOT_SAMPLE_INTERVAL_MS 10
#endif
// After a brownout reset, force at least this much cooldown sleep before
// the next attempt, even if Vbat now reads OK. Anti boot-loop safeguard.
#ifndef DEFAULT_SAFE_BOOT_BROWNOUT_COOLDOWN_SECS
#define DEFAULT_SAFE_BOOT_BROWNOUT_COOLDOWN_SECS 300
#endif

// ---------------------------------------------------------------------------
// Module state (process-local; not persisted)
// ---------------------------------------------------------------------------
namespace
{
bool g_settled = false;
bool g_wokeFromSafeBoot = false;
bool g_lastResetUnclean = false;
uint16_t g_bootBattMv = 0;
int g_heldReason = -1;      // #2310: the reset that started the hold this boot ended
uint16_t g_heldSleeps = 0;
} // namespace

// ===========================================================================
// SafeBoot real implementation (only on supported platforms)
// ===========================================================================
#if SAFE_BOOT_ENABLED

#if defined(ESP32)
#include "esp_sleep.h"
#include "esp_system.h"
#include "soc/rtc.h"
#include <driver/gpio.h>
#include <driver/rtc_io.h>
#if __has_include("rom/rtc.h")
#include "rom/rtc.h"
#endif
#endif

#if defined(NRF52_PLATFORM)
#include <nrf_power.h>
#if __has_include(<nrf_soc.h>)
#include <nrf_soc.h>
#endif
#if __has_include(<hal/nrf_lpcomp.h>)
#include <hal/nrf_lpcomp.h>
#endif
#if __has_include(<nrf_gpio.h>)
#include <nrf_gpio.h>
#endif
#if __has_include(<nrf_wdt.h>)
#include <nrf_wdt.h>
#endif
#endif

namespace
{

// Magic stored in retention memory to validate the persisted state (ESP32).
constexpr uint32_t SAFE_BOOT_MAGIC = 0x5AFEB007u;

#pragma pack(push, 1)
struct PersistedState {
    uint32_t magic;
    uint16_t backoff_secs; // current sleep interval; grows with each fail
    uint16_t attempts;     // consecutive SafeBoot-induced sleeps
    uint16_t last_vbat_mv; // last lightweight reading
    uint16_t flags;        // bit0 = unclean reset suspected
    uint32_t reserved;     // future use; keep struct 16-byte aligned
};
#pragma pack(pop)
static_assert(sizeof(PersistedState) <= 16, "PersistedState too large");

#if defined(ESP32)
// RTC slow memory survives deep sleep but contents are undefined on a
// cold power-on; we use a magic word to detect that.
RTC_NOINIT_ATTR PersistedState g_persisted;

PersistedState loadPersisted()
{
    if (g_persisted.magic != SAFE_BOOT_MAGIC) {
        PersistedState fresh = {};
        fresh.magic = SAFE_BOOT_MAGIC;
        fresh.backoff_secs = DEFAULT_SAFE_BOOT_RECHECK_SECS;
        fresh.attempts = 0;
        fresh.last_vbat_mv = 0;
        fresh.flags = 0;
        fresh.reserved = 0;
        return fresh;
    }
    return g_persisted;
}

void storePersisted(const PersistedState &s) { g_persisted = s; }

#elif defined(NRF52_PLATFORM)
// nRF52 has only 8-bit GPREGRET / GPREGRET2 (the bootloader uses GPREGRET).
// MeshCore's NRF52Board.cpp also writes to GPREGRET2 (SHUTDOWN_REASON_*
// codes 0x42 / 0x4C / 0x55, all with bit 7 = 0). To coexist, SafeBoot
// reserves BIT 7 as an ownership marker:
//
//   bit  [7]   : "SafeBoot owns this byte" marker (must be 1)
//   bits [3..5]: attempts counter (0..7, saturating)
//   bit  [6]   : "previous reset unclean" sticky flag
//   bits [0..2]: backoff stage (0..7) -> sleep = base * 2^stage, capped
//
// If bit 7 is 0, the byte was written by NRF52Board (or is fresh
// power-on with RESETREAS == 0). SafeBoot treats it as cold-boot.
//
// Note this narrows the attempts counter from upstream's 4 bits (max 15)
// to 3 bits (max 7). Functionally equivalent: attempts >= 4 already
// produces sleep_secs = MAX_RECHECK_SECS (cap = 600s) on default
// thresholds, so attempts 4..7 and 8..15 encode the same backoff.
//
// F12 / #144 will reclaim bit 7 once MeshCore's dormant nRF52
// power-mgmt is reconciled, restoring the upstream encoding.
constexpr uint8_t SAFEBOOT_OWN_BIT   = 0x80;
constexpr uint8_t MASK_STAGE         = 0x07;
constexpr uint8_t SHIFT_ATTEMPTS     = 3;
constexpr uint8_t MASK_ATTEMPTS      = 0x07 << SHIFT_ATTEMPTS; // bits 3..5
constexpr uint8_t FLAG_UNCLEAN       = 0x40;                   // bit 6
constexpr uint8_t SAFEBOOT_ATTEMPTS_MAX = 7;

static inline uint32_t backoffSecsForStage(uint8_t stage)
{
    uint32_t base = DEFAULT_SAFE_BOOT_RECHECK_SECS;
    uint32_t cap = DEFAULT_SAFE_BOOT_MAX_RECHECK_SECS;
    uint32_t secs = base;
    for (uint8_t i = 0; i < stage && secs < cap; i++)
        secs <<= 1;
    if (secs > cap)
        secs = cap;
    return secs;
}

PersistedState loadPersisted()
{
    PersistedState s = {};
    uint8_t reg = (uint8_t)NRF_POWER->GPREGRET2;

    // If the ownership marker is clear, the byte belongs to NRF52Board
    // (a SHUTDOWN_REASON_* code) or is fresh power-on. Return a fresh
    // state so SafeBoot treats this as a cold-boot.
    if ((reg & SAFEBOOT_OWN_BIT) == 0) {
        s.magic = SAFE_BOOT_MAGIC;
        s.backoff_secs = DEFAULT_SAFE_BOOT_RECHECK_SECS;
        s.attempts = 0;
        s.flags = 0;
        s.last_vbat_mv = 0;
        return s;
    }

    s.magic = SAFE_BOOT_MAGIC;
    uint8_t stage = reg & MASK_STAGE;
    s.backoff_secs = (uint16_t)backoffSecsForStage(stage);
    s.attempts = (uint16_t)((reg & MASK_ATTEMPTS) >> SHIFT_ATTEMPTS);
    s.flags = (reg & FLAG_UNCLEAN) ? 1u : 0u;
    s.last_vbat_mv = 0;
    return s;
}

void storePersisted(const PersistedState &s)
{
    uint8_t stage = 0;
    {
        uint32_t secs = s.backoff_secs ? s.backoff_secs : DEFAULT_SAFE_BOOT_RECHECK_SECS;
        uint32_t base = DEFAULT_SAFE_BOOT_RECHECK_SECS;
        while (secs > base && stage < 7) {
            secs >>= 1;
            stage++;
        }
    }
    uint8_t attempts = (s.attempts > SAFEBOOT_ATTEMPTS_MAX) ? SAFEBOOT_ATTEMPTS_MAX : (uint8_t)s.attempts;
    uint8_t reg = SAFEBOOT_OWN_BIT
                  | (uint8_t)(stage & MASK_STAGE)
                  | (uint8_t)((attempts << SHIFT_ATTEMPTS) & MASK_ATTEMPTS)
                  | (uint8_t)((s.flags & 1u) ? FLAG_UNCLEAN : 0);
#if __has_include(<nrf_soc.h>)
    // Try the SoftDevice path first (works once SD is enabled). Fall through
    // to direct register write if SD isn't ready yet (typical at this stage).
    if (sd_power_gpregret_clr(1, 0xFF) != NRF_SUCCESS || sd_power_gpregret_set(1, reg) != NRF_SUCCESS) {
        NRF_POWER->GPREGRET2 = reg;
    }
#else
    NRF_POWER->GPREGRET2 = reg;
#endif
}
#endif // NRF52_PLATFORM

// ---------------------------------------------------------------------------
// Lightweight Vbat measurement.
//
// We deliberately do NOT use the full Power / AnalogBatteryLevel stack here:
//   - it pulls in I2C scans, PMU init, OCV tables, telemetry sensors;
//   - it may enable peripherals that we are explicitly trying to keep off
//     until the guard has decided to continue;
//   - it requires NodeDB / config to be loaded (chicken-and-egg).
// Instead we read PIN_VBAT_READ directly using the board-specific
// ADC_MULTIPLIER from variant.h.
// ---------------------------------------------------------------------------

// ADC multiplier cascade for SafeBoot's Vbat math:
//   1) SAFEBOOT_ADC_MULTIPLIER (per-variant override; for variants whose
//      ADC_MULTIPLIER convention is not a simple divider ratio -- e.g.,
//      rak4631 uses composite (3*1.73*1.187*1000) with /4096 in board code)
//   2) ADC_MULTIPLIER (MeshCore variant convention; heltec_v3/v4: 5.42)
//   3) 2.0f fallback + compile-time warning (Vbat will read inaccurately)
#ifndef SAFEBOOT_ADC_MULTIPLIER
# ifdef ADC_MULTIPLIER
#  define SAFEBOOT_ADC_MULTIPLIER ADC_MULTIPLIER
# else
#  warning "SafeBoot: neither SAFEBOOT_ADC_MULTIPLIER nor ADC_MULTIPLIER defined; falling back to 2.0f -- Vbat readings will be inaccurate. Define ADC_MULTIPLIER in variant.h or SAFEBOOT_ADC_MULTIPLIER in platformio.ini."
#  define SAFEBOOT_ADC_MULTIPLIER 2.0f
# endif
#endif

// nRF52 ADC reference voltage cascade. Variants with non-default AREF
// (e.g., t1000-e: 3.0V instead of BSP default 3.6V) avoid ~20% Vbat error
// by overriding this. Has no effect on ESP32 builds (which use
// analogReadMilliVolts and the eFuse-calibrated internal Vref).
#ifndef SAFEBOOT_AREF_VOLTAGE
# ifdef AREF_VOLTAGE
#  define SAFEBOOT_AREF_VOLTAGE AREF_VOLTAGE
# else
#  define SAFEBOOT_AREF_VOLTAGE 3.6f
# endif
#endif

#ifdef BATTERY_SENSE_RESOLUTION_BITS
constexpr int kBatteryResolutionBits = BATTERY_SENSE_RESOLUTION_BITS;
#else
constexpr int kBatteryResolutionBits = 12;
#endif

#if defined(PIN_ADC_CTRL) && !defined(NRF52_PLATFORM)
// Some boards (e.g. Heltec V3/V4) gate the battery divider with a control
// pin to save uA. Drive it active for the duration of the read, then back.
//
// Polarity handling has two paths:
//   * Static (default): SafeBoot drives PIN_ADC_CTRL to PIN_ADC_CTRL_ENABLED
//     (HIGH unless variant overrides). Works on Heltec V4 and V3 revisions
//     <= 3.2.
//   * Auto-detect (SAFEBOOT_AUTODETECT_PIN_ADC_CTRL=1): SafeBoot reads the
//     pin's idle state as INPUT first, inverts it for the "active" polarity,
//     then drives output. Required for Heltec V3 revisions >3.2 where the
//     polarity was flipped from the earlier convention. Mirrors the runtime
//     detection in HeltecV3Board::begin() but runs earlier in boot. Assumes
//     the board hardware has an external pull resistor establishing the
//     idle state (HeltecV3 has this).
#ifndef PIN_ADC_CTRL_ENABLED
#define PIN_ADC_CTRL_ENABLED HIGH
#endif
#endif

#if defined(SAFEBOOT_GAUGE_BQ27220)
#if !defined(ESP32)
#  error "SAFEBOOT_GAUGE_BQ27220 is written for the ESP32 core's Wire"
#endif
#ifndef SAFEBOOT_GAUGE_SDA
#  define SAFEBOOT_GAUGE_SDA PIN_BOARD_SDA
#endif
#ifndef SAFEBOOT_GAUGE_SCL
#  define SAFEBOOT_GAUGE_SCL PIN_BOARD_SCL
#endif
// #2564: the gauge's voltage, read before board.begin(), or 0 ("no reading") when it
// doesn't answer or isn't ready.
//
// The bus is started for the read and ENDED after it. The ESP32 core keeps the first
// Wire.begin()'s pins and clock and ignores the arguments of any later one, so a bus left
// running here would fix the bus settings for the whole run from SafeBoot's choice.
// Ending it means the board's own begin() starts the bus exactly as it does without
// SafeBoot, whatever pins or clock the board, touch or keyboard code chooses later.
uint16_t readGaugeMillivoltsEarly()
{
    if (!Wire.begin(SAFEBOOT_GAUGE_SDA, SAFEBOOT_GAUGE_SCL))
        return 0;
    offband::power::Bq27220WireBus bus(Wire);
    offband::power::Bq27220 gauge(bus);
    const uint16_t mv = offband::power::gaugeBootMillivolts(gauge, bus, offband::power::kGaugeBootInitWaitMs);
    Wire.end();
    return mv;
}
#endif

#if defined(SAFEBOOT_CHARGER_BQ25896)
// #2730: the BQ25896's status byte, REG0B, whose bit 2 is power-good: USB or another
// input is supplying the board. Returns false when the charger didn't answer. Same
// bus as the gauge, ended afterwards for the same reason.
bool chargerStatusEarly(uint8_t* reg0b)
{
    *reg0b = 0;
    if (!Wire.begin(SAFEBOOT_GAUGE_SDA, SAFEBOOT_GAUGE_SCL))
        return false;
    bool ok = false;
    Wire.beginTransmission(offband::power::kChargerAddr);
    Wire.write(offband::power::kChargerRegStatus);
    if (Wire.endTransmission(false) == 0 && Wire.requestFrom(int(offband::power::kChargerAddr), 1) == 1) {
        *reg0b = (uint8_t)Wire.read();
        ok = true;
    }
    Wire.end();
    return ok;
}
#endif

uint16_t readVbatMillivoltsLight()
{
#if defined(SAFEBOOT_GAUGE_BQ27220)
    return readGaugeMillivoltsEarly();
#elif defined(SAFEBOOT_PIN_VBAT_READ)
#if defined(PIN_ADC_CTRL) && !defined(NRF52_PLATFORM)
#ifdef SAFEBOOT_AUTODETECT_PIN_ADC_CTRL
    // Read idle state (variant has an external pull), invert for active.
    pinMode(PIN_ADC_CTRL, INPUT);
    delay(1);
    const int adc_ctrl_active = !digitalRead(PIN_ADC_CTRL);
    pinMode(PIN_ADC_CTRL, OUTPUT);
    digitalWrite(PIN_ADC_CTRL, adc_ctrl_active);
#else
    pinMode(PIN_ADC_CTRL, OUTPUT);
    digitalWrite(PIN_ADC_CTRL, PIN_ADC_CTRL_ENABLED);
#endif
    delay(2);
#endif

    // Optional VBAT_ENABLE pin (e.g., xiao_nrf52: GPIO 14, drive LOW to
    // enable the on-board battery-divider). Asserted before the read,
    // released after. No-op when SAFEBOOT_VBAT_ENABLE_PIN is undefined.
#ifdef SAFEBOOT_VBAT_ENABLE_PIN
# ifndef SAFEBOOT_VBAT_ENABLE_ACTIVE
#  define SAFEBOOT_VBAT_ENABLE_ACTIVE LOW
# endif
# ifndef SAFEBOOT_VBAT_ENABLE_SETTLE_MS
#  define SAFEBOOT_VBAT_ENABLE_SETTLE_MS 2
# endif
    pinMode(SAFEBOOT_VBAT_ENABLE_PIN, OUTPUT);
    digitalWrite(SAFEBOOT_VBAT_ENABLE_PIN, SAFEBOOT_VBAT_ENABLE_ACTIVE);
    delay(SAFEBOOT_VBAT_ENABLE_SETTLE_MS);
#endif

    pinMode(SAFEBOOT_PIN_VBAT_READ, INPUT);

    uint32_t sum_mv = 0;
    constexpr int kSamples = 4;

#if defined(ESP32)
    // analogReadMilliVolts() applies eFuse calibration internally, which
    // gives us a usable absolute voltage without standing up the full
    // esp_adc_cal characterization machinery.
    for (int i = 0; i < kSamples; i++) {
        sum_mv += analogReadMilliVolts(SAFEBOOT_PIN_VBAT_READ);
    }
    uint32_t adc_mv = sum_mv / kSamples;
    float vbat = (float)adc_mv * (float)SAFEBOOT_ADC_MULTIPLIER;
#elif defined(NRF52_PLATFORM)
#ifdef VBAT_AR_INTERNAL
    analogReference(VBAT_AR_INTERNAL);
#else
    analogReference(AR_INTERNAL); // BSP default; SafeBoot's math uses SAFEBOOT_AREF_VOLTAGE
#endif
#ifdef SAFEBOOT_ADC_SAMPLE_US
    // A high-impedance divider needs a longer SAADC acquisition than the core's 3 us
    // default, or it under-reads. The core silently keeps 3 us for any value it
    // doesn't list, so reject those at compile time.
    static_assert(SAFEBOOT_ADC_SAMPLE_US == 3 || SAFEBOOT_ADC_SAMPLE_US == 5 ||
                  SAFEBOOT_ADC_SAMPLE_US == 10 || SAFEBOOT_ADC_SAMPLE_US == 15 ||
                  SAFEBOOT_ADC_SAMPLE_US == 20 || SAFEBOOT_ADC_SAMPLE_US == 40,
                  "SAFEBOOT_ADC_SAMPLE_US must be 3, 5, 10, 15, 20 or 40");
    analogSampleTime(SAFEBOOT_ADC_SAMPLE_US);
#endif
    analogReadResolution(kBatteryResolutionBits);
    uint32_t raw_sum = 0;
    for (int i = 0; i < kSamples; i++)
        raw_sum += analogRead(SAFEBOOT_PIN_VBAT_READ);
#ifdef SAFEBOOT_ADC_SAMPLE_US
    // SafeBoot runs before any other SAADC user, so the core default is what it found.
    analogSampleTime(3);
#endif
    uint32_t raw = raw_sum / kSamples;
    float vbat = offband::safeBootNrf52Vbat((float)SAFEBOOT_ADC_MULTIPLIER, (float)SAFEBOOT_AREF_VOLTAGE,
                                            kBatteryResolutionBits, raw);  // #2769: shared with boards
#else
    float vbat = 0.0f;
#endif

#if defined(PIN_ADC_CTRL) && !defined(NRF52_PLATFORM)
#ifdef SAFEBOOT_AUTODETECT_PIN_ADC_CTRL
    digitalWrite(PIN_ADC_CTRL, !adc_ctrl_active);
#else
    digitalWrite(PIN_ADC_CTRL, !PIN_ADC_CTRL_ENABLED);
#endif
#endif

#ifdef SAFEBOOT_VBAT_ENABLE_PIN
    digitalWrite(SAFEBOOT_VBAT_ENABLE_PIN, !SAFEBOOT_VBAT_ENABLE_ACTIVE);
#endif

    return offband::safeBootClampMv(vbat);
#else
    return 0; // No SAFEBOOT_PIN_VBAT_READ -- caller should have skipped us
#endif
}

// ---------------------------------------------------------------------------
// Reset reason inspection
// ---------------------------------------------------------------------------
#if defined(NRF52_PLATFORM)
// POWER_RESETREAS_DOG_Msk (bit 1) = watchdog
// POWER_RESETREAS_LOCKUP_Msk (bit 3) = CPU lockup
constexpr uint32_t kUncleanResetMask = (1u << 1) | (1u << 3);
#endif

bool detectUncleanReset()
{
#if defined(ESP32)
    // We're called BEFORE board.begin(), so the chip is in its post-reset
    // state. Check both the modern API and (implicitly) the legacy one to
    // catch C3 / S3 / C6 too.
    esp_reset_reason_t r = esp_reset_reason();
    switch (r) {
    case ESP_RST_BROWNOUT:
    case ESP_RST_WDT:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_PANIC:
        return true;
    default:
        return false;
    }
#elif defined(NRF52_PLATFORM)
    uint32_t why = NRF_POWER->RESETREAS;
    // Brownout on nRF52 typically appears as a fresh power-on (RESETREAS == 0)
    // or via the POF event during operation; we conservatively treat
    // dog/lockup as unclean.
    return (why & kUncleanResetMask) != 0;
#else
    return false;
#endif
}

// ---------------------------------------------------------------------------
// #1687: decide how the sleep will end, BEFORE logging it, so the log says the truth.
// ---------------------------------------------------------------------------
#if defined(SAFEBOOT_NRF52_BUTTON)
// The button's CHIP pin. PIN_USER_BTN is an Arduino pin number; the nRF HAL takes a chip
// pin, and the two differ wherever the variant's pin map is not the identity -- on the QCC
// badge Arduino pin 6 is P1.00 while raw 6 is P0.06, the buzzer gate (#1689).
static uint32_t safeBootButtonChipPin() { return g_ADigitalPinMap[PIN_USER_BTN]; }

// A variant with no button says so as PIN_USER_BTN=-1 (lilygo_t_impulse_plus), and that
// must never reach the pin map: g_ADigitalPinMap[-1] is whatever word precedes the array.
static bool safeBootButtonInMap()
{
    const int p = (int)(PIN_USER_BTN);
#ifdef PINS_COUNT
    return p >= 0 && p < (int)(PINS_COUNT);
#else
#error "SAFEBOOT_NRF52_BUTTON needs PINS_COUNT to bound the pin map lookup"
#endif
}
#endif

// Feed the nRF52 watchdog if anything before SafeBoot started it; reading RUNSTATUS is
// safe while it is idle. Every wait in this file that can outlast a short WDT calls this.
inline void safeBootFeedWatchdog()
{
#if defined(NRF52_PLATFORM) && __has_include(<nrf_wdt.h>)
    if (nrf_wdt_started(NRF_WDT)) {
        for (nrf_wdt_rr_register_t i = NRF_WDT_RR0; i <= NRF_WDT_RR7; i = (nrf_wdt_rr_register_t)(i + 1)) {
            if (nrf_wdt_reload_request_is_enabled(NRF_WDT, i))
                nrf_wdt_reload_request_set(NRF_WDT, i);
        }
    }
#endif
}

offband::ButtonSense g_buttonSense = {false, false, false};

#if defined(ESP32)
// #2647: what ended the last deep sleep, read once at SafeBoot entry, and the raw values
// behind it so a capture never has to infer the source.
offband::Esp32SleepWake g_esp32Wake = offband::Esp32SleepWake::NotFromSleep;
int g_esp32WakeCause = 0;
uint64_t g_esp32WakeExt1 = 0;

// The button can wake the chip only through an RTC pad. A board with no button says
// PIN_USER_BTN=-1 (lilygo_t_impulse_plus); the old `1 << PIN_USER_BTN` was undefined there.
[[maybe_unused]] static bool safeBootButtonCanWake()
{
#if defined(PIN_USER_BTN) && SOC_PM_SUPPORT_EXT_WAKEUP
    const int p = (int)(PIN_USER_BTN);
    return p >= 0 && rtc_gpio_is_valid_gpio((gpio_num_t)p);
#else
    return false;
#endif
}

// The button's bit in an ext1 mask, or 0 for a board with no button. Through a variable,
// so PIN_USER_BTN=-1 never becomes a negative constant shift.
[[maybe_unused]] static uint64_t safeBootButtonMask()
{
#if defined(PIN_USER_BTN)
    const int p = (int)(PIN_USER_BTN);
    return (p >= 0 && p < 64) ? (((uint64_t)1) << p) : 0;
#else
    return 0;
#endif
}

static offband::Esp32SleepWake readEsp32SleepWake()
{
    if (esp_reset_reason() != ESP_RST_DEEPSLEEP)
        return offband::Esp32SleepWake::NotFromSleep;
    const esp_sleep_wakeup_cause_t c = esp_sleep_get_wakeup_cause();
    g_esp32WakeCause = (int)c;
    if (c == ESP_SLEEP_WAKEUP_TIMER)
        return offband::Esp32SleepWake::Timer;
#if SOC_PM_SUPPORT_EXT_WAKEUP
    if (c == ESP_SLEEP_WAKEUP_EXT1) {
        g_esp32WakeExt1 = esp_sleep_get_ext1_wakeup_status();
        // Only a wake on the button's own pad is a button wake. A board whose runtime sleep
        // arms ext1 on another pin (the T-Beam's LoRa DIO1) reports that as "other".
        if ((g_esp32WakeExt1 & safeBootButtonMask()) != 0)
            return offband::Esp32SleepWake::Button;
    }
#endif
    return offband::Esp32SleepWake::Other;
}
#endif

#if defined(NRF52_PLATFORM) && defined(BATTERY_LPCOMP_INPUT)
// Start the comparator and report whether its input is already above the line. Registers
// are set before ENABLE, as the datasheet requires, and SYSTEM_OFF must not be entered with
// a READY event still pending, so this waits for it. Clearing READY first keeps a second
// arm from reading the first arm's event and sampling a comparator that isn't ready yet.
bool armBatteryComparator()
{
#ifdef SAFEBOOT_PIN_VBAT_READ
    // The divider holds this pin mid-rail, inside the undefined band of a connected input
    // buffer, and pin configuration is kept through SYSTEM_OFF. The comparator doesn't use
    // the buffer, so disconnect it. Nothing later reads the pin before the next reset.
    nrf_gpio_cfg_default(g_ADigitalPinMap[SAFEBOOT_PIN_VBAT_READ]);
#endif
    nrf_lpcomp_config_t c = {};
#ifdef BATTERY_LPCOMP_THRESHOLD
    c.reference = BATTERY_LPCOMP_THRESHOLD;
#else
    c.reference = NRF_LPCOMP_REF_SUPPLY_3_8;
#endif
    c.detection = NRF_LPCOMP_DETECT_UP;
    c.hyst = NRF_LPCOMP_HYST_NOHYST;
    nrf_lpcomp_configure(NRF_LPCOMP, &c);
    nrf_lpcomp_input_select(NRF_LPCOMP, BATTERY_LPCOMP_INPUT);
    nrf_lpcomp_event_clear(NRF_LPCOMP, NRF_LPCOMP_EVENT_READY);
    nrf_lpcomp_event_clear(NRF_LPCOMP, NRF_LPCOMP_EVENT_DOWN);
    nrf_lpcomp_event_clear(NRF_LPCOMP, NRF_LPCOMP_EVENT_UP);
    nrf_lpcomp_event_clear(NRF_LPCOMP, NRF_LPCOMP_EVENT_CROSS);
    nrf_lpcomp_enable(NRF_LPCOMP);
    nrf_lpcomp_task_trigger(NRF_LPCOMP, NRF_LPCOMP_TASK_START);
    while (!nrf_lpcomp_event_check(NRF_LPCOMP, NRF_LPCOMP_EVENT_READY))
        ;
    nrf_lpcomp_task_trigger(NRF_LPCOMP, NRF_LPCOMP_TASK_SAMPLE);
    return nrf_lpcomp_result_get(NRF_LPCOMP) != 0;
}
#endif

offband::SafeBootWake planSafeBootWake()
{
#if defined(ESP32)
    // #2647: decide whether the button may wake this sleep, and say so. Arming a wake whose
    // condition is already true, or one that just fired with nobody holding the button,
    // loops: on the T-Deck Pro the sleep ended in 13 ms to 2.3 s instead of 240-600 s.
#if defined(PIN_USER_BTN)
    if (safeBootButtonCanWake()) {
        const int pin = (int)(PIN_USER_BTN);
        const bool pressed_high = (USER_BTN_PRESSED == HIGH);
        pinMode(pin, pressed_high ? INPUT_PULLDOWN : INPUT_PULLUP);
        delay(10);
        const uint32_t t0 = millis();
        const int level = offband::waitForButtonIdle(
            pressed_high, offband::kButtonReleaseWaitMs, [pin]() { return digitalRead(pin); },
            [](uint32_t ms) { delay(ms); });
        g_buttonSense = offband::chooseButtonSense(pressed_high, level);
        g_buttonSense.usable = offband::safeBootEsp32ArmButton(true, g_buttonSense, g_esp32Wake);
        mesh_log_print(MLOG_BOOT, "[SafeBoot] button GPIO%d: level=%d after %u ms, this boot %s -> %s\r\n",
                       pin, level, (unsigned)(millis() - t0), offband::esp32SleepWakeText(g_esp32Wake),
                       g_buttonSense.usable ? "armed" : "NOT armed, timer only");
    }
#endif
    return offband::SafeBootWake::TimedDeepSleep;
#elif defined(NRF52_PLATFORM)
#if defined(SAFEBOOT_NRF52_BUTTON)
    if (safeBootButtonInMap()) {
        // Apply the idle pull, let it settle, and wait for the button to be let go: a
        // button that still reads pressed would fire its SENSE the instant the chip
        // sleeps, so it must not be used. The press that woke the last sleep is usually
        // still down here, so give it human time before calling it stuck.
        // 10 ms covers a ~13 k internal pull into a 100 nF debounce cap several times over.
        const uint32_t pin = safeBootButtonChipPin();
        const bool pressed_high = (USER_BTN_PRESSED == HIGH);
        nrf_gpio_cfg_input(pin, pressed_high ? NRF_GPIO_PIN_PULLDOWN : NRF_GPIO_PIN_PULLUP);
        safeBootFeedWatchdog();
        delay(10);
        // #2039: count what the pin read, so a refusal that leaves the button unarmed says why.
        int first = -1;
        uint32_t reads = 0, pressed_reads = 0;
        const int pressed_level = pressed_high ? 1 : 0;
        const uint32_t t0 = millis();
        const int level = offband::waitForButtonIdle(
            pressed_high, offband::kButtonReleaseWaitMs,
            [pin, pressed_level, &first, &reads, &pressed_reads]() {
                const int v = (int)nrf_gpio_pin_read(pin);
                if (first < 0) first = v;
                reads++;
                if (v == pressed_level) pressed_reads++;
                return v;
            },
            [](uint32_t ms) { safeBootFeedWatchdog(); delay(ms); });
        g_buttonSense = offband::chooseButtonSense(pressed_high, level);
        mesh_log_print(MLOG_BOOT,
                       "[SafeBoot] button P%u.%02u: first=%d last=%d pressed %u/%u reads in %u ms -> %s\r\n",
                       (unsigned)(pin >> 5), (unsigned)(pin & 31u), first, level,
                       (unsigned)pressed_reads, (unsigned)reads, (unsigned)(millis() - t0),
                       g_buttonSense.usable ? "armed" : "NOT armed");
    }
#endif
#if defined(BATTERY_LPCOMP_INPUT)
    const bool has_lpcomp = true;
    const bool above_line = armBatteryComparator();
    // The datasheet requires STOP before disable. enterSafeBootSleep() arms it again.
    nrf_lpcomp_task_trigger(NRF_LPCOMP, NRF_LPCOMP_TASK_STOP);
    nrf_lpcomp_disable(NRF_LPCOMP);
#else
    const bool has_lpcomp = false;
    const bool above_line = false;
#endif
    return offband::chooseNrf52Wake(has_lpcomp, above_line, g_buttonSense.usable);
#else
    return offband::SafeBootWake::TimedRestart;
#endif
}

// #1889: an always-powered SSD1306 still shows the last frame from before the reset, and
// nothing else will touch it if SafeBoot refuses. Put it to sleep first; the display's own
// start-up wakes it if the boot goes ahead. A missing display just NACKs.
#if defined(SAFEBOOT_SSD1306_I2C_ADDR)
static_assert(offband::validI2cAddress(SAFEBOOT_SSD1306_I2C_ADDR),
              "SAFEBOOT_SSD1306_I2C_ADDR must be a 7-bit I2C address");
#if !defined(PIN_WIRE_SDA) || !defined(PIN_WIRE_SCL)
#error "SAFEBOOT_SSD1306_I2C_ADDR needs PIN_WIRE_SDA and PIN_WIRE_SCL to check the bus first"
#endif

// Both lines read under their pull-ups: true only when the bus is idle (SafeBootDisplay.h).
static bool safeBootI2cBusIdle()
{
    pinMode(PIN_WIRE_SDA, INPUT_PULLUP);
    pinMode(PIN_WIRE_SCL, INPUT_PULLUP);
    delayMicroseconds(10);
    const int sda = digitalRead(PIN_WIRE_SDA) == HIGH ? 1 : 0;
    const int scl = digitalRead(PIN_WIRE_SCL) == HIGH ? 1 : 0;
    if (offband::i2cBusIdle(sda, scl)) return true;
    if (!offband::i2cBusRecoverable(sda, scl)) return false;
    for (int i = 0; i < offband::kI2cRecoveryClocks && digitalRead(PIN_WIRE_SDA) == LOW; i++) {
        pinMode(PIN_WIRE_SCL, OUTPUT);
        digitalWrite(PIN_WIRE_SCL, LOW);
        delayMicroseconds(5);
        pinMode(PIN_WIRE_SCL, INPUT_PULLUP);
        delayMicroseconds(5);
    }
    return offband::i2cBusIdle(digitalRead(PIN_WIRE_SDA) == HIGH ? 1 : 0,
                               digitalRead(PIN_WIRE_SCL) == HIGH ? 1 : 0);
}

void safeBootDisplayOff()
{
    if (!safeBootI2cBusIdle()) return;   // a stuck bus would hang endTransmission()
    Wire.begin();
    Wire.beginTransmission((uint8_t)(SAFEBOOT_SSD1306_I2C_ADDR));
    Wire.write(offband::kSsd1306SleepStream, sizeof(offband::kSsd1306SleepStream));
    Wire.endTransmission();
}
#endif

// #2032: switch the GPS off before a hold (SafeBootGps.h). Resolved as MicroNMEALocationProvider.h
// resolves it, so this is the same line at the same polarity the firmware turns on.
#if defined(GPS_EN)
  #define SAFEBOOT_GPS_EN GPS_EN
#elif defined(PIN_GPS_EN)
  #define SAFEBOOT_GPS_EN PIN_GPS_EN
#endif
#if defined(GPS_EN_ACTIVE)
  #define SAFEBOOT_GPS_EN_ACTIVE GPS_EN_ACTIVE
#elif defined(PIN_GPS_EN_ACTIVE)
  #define SAFEBOOT_GPS_EN_ACTIVE PIN_GPS_EN_ACTIVE
#else
  #define SAFEBOOT_GPS_EN_ACTIVE HIGH
#endif

void safeBootGpsOff()
{
#if defined(SAFEBOOT_GPS_EN)
    if (!offband::gpsEnablePinUsable((long)(SAFEBOOT_GPS_EN))) return;
    pinMode(SAFEBOOT_GPS_EN, OUTPUT);
    digitalWrite(SAFEBOOT_GPS_EN, offband::gpsEnableOffLevel(SAFEBOOT_GPS_EN_ACTIVE));
#if defined(ESP32) && defined(SAFEBOOT_HOLD_OFF_PINS)
    // #2649: an ESP32 drops an output level in deep sleep unless the pad is held, so the
    // write above alone does not last through the sleep it is meant for. Released at entry.
    gpio_hold_en((gpio_num_t)(SAFEBOOT_GPS_EN));
#endif
#endif
}

// #2649: the board's active-high power enables, driven off and held through the sleep.
// See SafeBootPowerHold.h for why SafeBoot cannot leave them as the reset left them.
#if defined(ESP32) && defined(SAFEBOOT_HOLD_OFF_PINS)
const int kSafeBootHoldOff[] = {SAFEBOOT_HOLD_OFF_PINS};
constexpr size_t kSafeBootHoldOffCount = sizeof(kSafeBootHoldOff) / sizeof(kSafeBootHoldOff[0]);
int g_holdOffAtEntry[kSafeBootHoldOffCount];

// At entry, every boot: read each pin as the reset (or a SafeBoot hold) left it, drive it
// low, then release any hold, so board.begin() drives it exactly as before. Level first and
// the hold released last, so the pad never drives high on the way.
void safeBootPowerPinsAtEntry()
{
    for (size_t i = 0; i < kSafeBootHoldOffCount; i++) {
        g_holdOffAtEntry[i] = -1;
        if (!offband::safeBootHoldPinUsable(kSafeBootHoldOff[i]))
            continue;
        const gpio_num_t g = (gpio_num_t)kSafeBootHoldOff[i];
        gpio_set_direction(g, GPIO_MODE_INPUT);
        g_holdOffAtEntry[i] = gpio_get_level(g);
        gpio_set_level(g, 0);
        gpio_set_direction(g, GPIO_MODE_OUTPUT);
        gpio_hold_dis(g);
    }
#if defined(SAFEBOOT_GPS_EN)
    // The GPS enable is released, not driven: #2364 reads it as the reset left it, and the
    // board powers the GPS before anything transmits on the shared UART pin (#2359).
    if (offband::gpsEnablePinUsable((long)(SAFEBOOT_GPS_EN)))
        gpio_hold_dis((gpio_num_t)(SAFEBOOT_GPS_EN));
#endif
}

// Before a refusal's sleep: hold every listed pin low (and the GPS enable, held by
// safeBootGpsOff()), keep the holds through deep sleep, and log what the reset had left.
void safeBootHoldPowerOff()
{
    for (size_t i = 0; i < kSafeBootHoldOffCount; i++) {
        if (!offband::safeBootHoldPinUsable(kSafeBootHoldOff[i]))
            continue;
        const gpio_num_t g = (gpio_num_t)kSafeBootHoldOff[i];
        gpio_set_level(g, 0);
        gpio_set_direction(g, GPIO_MODE_OUTPUT);
        gpio_hold_en(g);
    }
#if !SOC_GPIO_SUPPORT_HOLD_SINGLE_IO_IN_DSLP
    gpio_deep_sleep_hold_en();
#endif
    char pins[160];
    mesh_log_print(MLOG_BOOT, "[SafeBoot] power enables held off; at entry %s\r\n",
                   offband::formatHoldPins(pins, sizeof pins, kSafeBootHoldOff, g_holdOffAtEntry,
                                           kSafeBootHoldOffCount));
}
#else
[[maybe_unused]] void safeBootPowerPinsAtEntry() {}
void safeBootHoldPowerOff() {}
#endif

// #2648: e-paper keeps its last frame with no power, so a board SafeBoot refuses still shows
// the home screen from before the reset and looks awake. Draw why it is dark, once per hold
// (SafeBootEinkScreen.h). Only on a refused boot: a boot that goes ahead never gets here.
// Nothing else has touched the SPI bus yet, and the deep sleep that follows ends in a reset,
// so the bus is brought up and released here and board init never sees this state.
#if defined(SAFEBOOT_EINK_SCREEN)
#if !defined(EINK_DISPLAY_MODEL) || !defined(PIN_DISPLAY_CS) || !defined(PIN_DISPLAY_DC) || \
    !defined(PIN_DISPLAY_RST) || !defined(PIN_DISPLAY_BUSY) || !defined(PIN_DISPLAY_SCLK) || \
    !defined(PIN_DISPLAY_MOSI) || !defined(PIN_DISPLAY_MISO)
#error "SAFEBOOT_EINK_SCREEN needs EINK_DISPLAY_MODEL and the panel's PIN_DISPLAY_* pins"
#endif
#if defined(SAFEBOOT_EINK_DESELECT_PINS)
// The other chips on the panel's bus, held deselected while it is driven: the same lines,
// driven high in the same order, as board init does before it powers the radio.
const int kSafeBootEinkDeselect[] = {SAFEBOOT_EINK_DESELECT_PINS};
#endif

void safeBootPaintScreen(uint16_t mv, uint16_t attempts_before)
{
    if (!offband::safeBootShouldPaintScreen(attempts_before, mv, DEFAULT_SAFE_BOOT_WAKE_MV)) {
        mesh_log_print(MLOG_BOOT, "[SafeBoot] e-paper: not redrawn (attempt %u, %u mV)\r\n",
                       (unsigned)attempts_before + 1u, (unsigned)mv);
        return;
    }
    const uint32_t t0 = millis();
#if defined(SAFEBOOT_EINK_DESELECT_PINS)
    for (int pin : kSafeBootEinkDeselect) {
        pinMode(pin, OUTPUT);
        digitalWrite(pin, HIGH);
    }
#endif
    // A paged buffer from the heap: an eighth of the full frame's 9.6 KB, and nothing held
    // in RAM by a boot that goes ahead.
    using Panel = GxEPD2_BW<EINK_DISPLAY_MODEL, EINK_DISPLAY_MODEL::HEIGHT / 8>;
    Panel* epd = new (std::nothrow)
        Panel(EINK_DISPLAY_MODEL(PIN_DISPLAY_CS, PIN_DISPLAY_DC, PIN_DISPLAY_RST, PIN_DISPLAY_BUSY));
    if (epd == nullptr) {
        mesh_log_print(MLOG_BOOT, "[SafeBoot] e-paper: no memory for the screen\r\n");
        return;
    }
    SPIClass spi(FSPI);
    epd->epd2.selectSPI(spi, SPISettings(4000000, MSBFIRST, SPI_MODE0));
    spi.begin(PIN_DISPLAY_SCLK, PIN_DISPLAY_MISO, PIN_DISPLAY_MOSI, PIN_DISPLAY_CS);
    epd->init(0, true, 2, false);   // as GuiPanel::begin(): no Serial diag, a first init
    epd->setRotation(0);
    epd->setFullWindow();

    char volts[12];
    offband::safeBootScreenVolts(volts, sizeof volts, mv);
    offband::SafeBootScreenLine lines[8];
    const size_t count = offband::safeBootScreenLines(volts, lines, sizeof lines / sizeof lines[0]);
    epd->firstPage();
    do {
        epd->fillScreen(GxEPD_WHITE);
        epd->setTextColor(GxEPD_BLACK);
        epd->setTextWrap(false);
        for (size_t i = 0; i < count; i++) {
            epd->setTextSize(lines[i].size);
            epd->setCursor(offband::safeBootLineX(lines[i], (int16_t)epd->width()), lines[i].y);
            epd->print(lines[i].text);
        }
    } while (epd->nextPage());
    epd->hibernate();   // the controller off; the glass keeps the frame
    spi.end();
    delete epd;
    mesh_log_print(MLOG_BOOT, "[SafeBoot] e-paper: low-battery screen drawn (%u mV) in %lu ms\r\n",
                   (unsigned)mv, (unsigned long)(millis() - t0));
}
#else
void safeBootPaintScreen(uint16_t, uint16_t) {}
#endif

// #1691: SOS in Morse on the status LED before a refusing board goes dark. SafeBoot runs
// before the display exists, so the LED is the only thing that can tell the person holding
// it that the battery is the problem -- a dark, silent board otherwise reads as broken.
// Twice through, then off. A few mA for a few seconds is nothing against a sleep that
// saves the cell.
//
// Only where the variant states its LED polarity. Guessing active-high on an active-low
// LED would run the pattern inverted and leave the LED LIT afterwards -- and nRF52 keeps
// output state through SYSTEM_OFF, so it would drain the cell SafeBoot is protecting.
void blinkSafeBootSos()
{
#if defined(PIN_STATUS_LED) && defined(LED_STATE_ON)
    static const char kSos[] = "SOS";
    const uint32_t total_ms =
        offband::morseTotalUnits(kSos) * offband::kMorseUnitMs * 2u + offband::kMorseWordGap *
        offband::kMorseUnitMs;
    pinMode(PIN_STATUS_LED, OUTPUT);
    const uint32_t start = millis();
    for (uint32_t t = 0; t < total_ms; t = millis() - start) {
        digitalWrite(PIN_STATUS_LED,
                     offband::morseLitAt(kSos, t) ? LED_STATE_ON : !LED_STATE_ON);
        safeBootFeedWatchdog();
        delay(10);
    }
    digitalWrite(PIN_STATUS_LED, !LED_STATE_ON);
#endif
}

// ---------------------------------------------------------------------------
// Deep sleep entry (used while in SafeBoot, before normal board init).
// We deliberately bypass any MeshCore sleep helper here because they touch
// NodeDB, screen, BLE and others that we have not initialised yet.
// ---------------------------------------------------------------------------
[[noreturn]] void enterSafeBootSleep(uint32_t secs, offband::SafeBootWake wake)
{
    if (secs == 0)
        secs = DEFAULT_SAFE_BOOT_RECHECK_SECS;
    (void)secs; // may be unused on SYSTEM_OFF paths (nRF52 LPCOMP/button)
    (void)wake; // the ESP32 path has one way to sleep

#if defined(ESP32)
    // Timer wake.
    esp_sleep_enable_timer_wakeup((uint64_t)secs * 1000000ULL);

#if defined(PIN_USER_BTN) && SOC_PM_SUPPORT_EXT_WAKEUP
    // A press may also end the sleep, but only where planSafeBootWake() found the button
    // idle and not the cause of this very boot (#2647). The digital pull does not survive
    // deep sleep, so hold the idle level with the RTC pad's own pull, and keep the RTC
    // peripheral domain powered so that pull stays on. Without it a floating line reads
    // as a press and wakes the chip at once, which the T-Deck Pro did on 2026-12-26.
    if (g_buttonSense.usable) {
        const gpio_num_t pin = (gpio_num_t)(PIN_USER_BTN);
        rtc_gpio_init(pin);
        rtc_gpio_set_direction(pin, RTC_GPIO_MODE_INPUT_ONLY);
        if (g_buttonSense.pull_down) {
            rtc_gpio_pullup_dis(pin);
            rtc_gpio_pulldown_en(pin);
        } else {
            rtc_gpio_pulldown_dis(pin);
            rtc_gpio_pullup_en(pin);
        }
#if SOC_PM_SUPPORT_RTC_PERIPH_PD
        esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
#endif
        const uint64_t mask = safeBootButtonMask();
        if (g_buttonSense.sense_high) {
            esp_sleep_enable_ext1_wakeup(mask, ESP_EXT1_WAKEUP_ANY_HIGH);
        } else {
#ifdef CONFIG_IDF_TARGET_ESP32
            esp_sleep_enable_ext1_wakeup(mask, ESP_EXT1_WAKEUP_ALL_LOW);
#else
            esp_sleep_enable_ext1_wakeup(mask, ESP_EXT1_WAKEUP_ANY_LOW);
#endif
        }
    }
#endif

    Serial.flush();
    esp_deep_sleep_start();

#elif defined(NRF52_PLATFORM)
    // nRF52 SYSTEM_OFF cannot be timed directly: it requires a wake source
    // (LPCOMP, GPIO SENSE, NFC field, or reset). planSafeBootWake() has already
    // chosen, and the log line already said so (#1687, SafeBootWake.h):
    //
    //   1) BatteryRise   -> SYSTEM_OFF + LPCOMP wake on Vbat rise (~1-3 uA), plus
    //                       the button if it is usable.
    //   2) ButtonOnly    -> SYSTEM_OFF + GPIO SENSE on the button. Same current,
    //                       but only a press wakes it.
    //   3) TimedRestart  -> System ON __WFE() loop with watchdog feeding, then a
    //                       reset after `secs`. ~1.5-3 mA, but never a loop.
    //
    // A button is armed ONLY when it is usable: a SENSE whose condition is already
    // true wakes the chip the moment it sleeps, which is the 128 ms boot-loop #1687
    // measured on the QCC badge. Variants on solar deployments SHOULD define
    // BATTERY_LPCOMP_INPUT.

#ifdef BATTERY_LPCOMP_INPUT
    // The SOS and the button wait put seconds between the plan and this point. A cell that
    // crossed the line meanwhile has no crossing left to wake on, so recheck it now.
    if (wake == offband::SafeBootWake::BatteryRise && armBatteryComparator()) {
        mesh_log_print(MLOG_BOOT, "[SafeBoot] cell above the wake line at sleep time: restarting\r\n");
        meshLogDrainUart();   // #2039: say so before the reset cuts the mirror off
        Serial.flush();
        NVIC_SystemReset();
    }
#endif

#if defined(SAFEBOOT_NRF52_BUTTON)
    if (g_buttonSense.usable) {
        // Manual wake via button SENSE, on the button's CHIP pin, at its own polarity.
        // Cheap to arm, and complements LPCOMP: a press retries without waiting for
        // the cell. A latch left from earlier would wake it at once, so clear it.
        const uint32_t pin = safeBootButtonChipPin();
        nrf_gpio_cfg_sense_input(pin,
                                 g_buttonSense.pull_down ? NRF_GPIO_PIN_PULLDOWN : NRF_GPIO_PIN_PULLUP,
                                 g_buttonSense.sense_high ? NRF_GPIO_PIN_SENSE_HIGH : NRF_GPIO_PIN_SENSE_LOW);
        // Clear AFTER arming: configuring SENSE can itself set the latch.
#if defined(NRF_GPIO_LATCH_PRESENT)
        nrf_gpio_pin_latch_clear(pin);
#endif
    }
#endif

    if (wake != offband::SafeBootWake::TimedRestart) {
        // We have at least one SYSTEM_OFF wake source: enter ultra-low-power.
        // Try the SoftDevice path first (handles EasyDMA quiesce), then fall
        // back to the bare register write.
        // #2039: the last line before SYSTEM_OFF, so a capture can tell a hold's current
        // from whatever ran before it.
        mesh_log_print(MLOG_BOOT, "[SafeBoot] entering SYSTEM_OFF (button %s)\r\n",
                       g_buttonSense.usable ? "armed" : "not armed");
        meshLogDrainUart();
        Serial.flush();
#if __has_include(<nrf_soc.h>)
        if (sd_power_system_off() != NRF_SUCCESS) {
            NRF_POWER->SYSTEMOFF = 1;
        }
#else
        NRF_POWER->SYSTEMOFF = 1;
#endif
        while (1) {
            __WFE();
        }
    }

    // TimedRestart: System ON sleep with WFE + WDT feed, then a reset.
    // Taken when there is no LPCOMP and no usable button -- including a button that
    // reads pressed at sleep time. Honest tradeoff: current ~1.5-3 mA instead of
    // ~3 uA, but the board rechecks once per `secs` instead of looping.
    Serial.flush();
    const uint32_t start = millis();
    const uint32_t deadline_ms = secs * 1000u;
    while ((millis() - start) < deadline_ms) {
        // A watchdog started by the bootloader or earlier init must be kept happy.
        safeBootFeedWatchdog();
        __WFE();
        __SEV();
        __WFE();
        // Cap idle granularity so we revisit the WDT feed every ~100 ms
        // even if no event arrives. delay() yields and is RTC-driven.
        delay(100);
    }
    NVIC_SystemReset();
    while (1)
        ;
#else
    while (1)
        ;
#endif
}

// Pick the next backoff interval (capped).
uint32_t bumpBackoff(uint32_t prev_secs)
{
    uint32_t next = prev_secs * 2u;
    if (next < DEFAULT_SAFE_BOOT_RECHECK_SECS)
        next = DEFAULT_SAFE_BOOT_RECHECK_SECS;
    if (next > DEFAULT_SAFE_BOOT_MAX_RECHECK_SECS)
        next = DEFAULT_SAFE_BOOT_MAX_RECHECK_SECS;
    return next;
}

} // namespace

#if (defined(SAFEBOOT_WAIT_FOR_USB_MS) || defined(SAFEBOOT_LOG_RESET_REASON)) && defined(NRF52_PLATFORM)
// The core's init() clears RESETREAS before setup() runs, so the register reads 0 by the time
// SafeBoot logs it. NRF52Board keeps an early copy only under NRF52_POWER_MANAGEMENT, which
// not every board sets. Priority 101 runs before main() and so before init().
// #2039: GPREGRET too. The UF2 bootloader clears its own DFU magics before it starts the app,
// so a value here is one it did not recognize; RESETREAS is what shows a pin or double reset.
static uint32_t s_early_resetreas = 0;
static uint8_t s_early_gpregret = 0;
static uint8_t s_early_gpregret2 = 0;
static void __attribute__((constructor(101))) safeBootEarlyCapture()
{
    s_early_resetreas = NRF_POWER->RESETREAS;
    s_early_gpregret = (uint8_t)NRF_POWER->GPREGRET;
    s_early_gpregret2 = (uint8_t)NRF_POWER->GPREGRET2;
}
#endif

void SafeBoot::checkAndMaybeSleep()
{
#if defined(SAFEBOOT_SSD1306_I2C_ADDR)
    safeBootDisplayOff();
#endif
#if defined(SAFEBOOT_WAIT_FOR_USB_MS) && defined(NRF52_PLATFORM)
    // #1966, diagnostic builds only: on a native-USB board nothing is listening this early,
    // so SafeBoot's own lines are lost. Wait for a host to open the port, up to this long,
    // so a capture sees why a boot was refused. After the display goes dark, not before.
    for (const uint32_t t0 = millis(); !Serial && millis() - t0 < (uint32_t)(SAFEBOOT_WAIT_FOR_USB_MS);)
        delay(10);
#endif
#if (defined(SAFEBOOT_WAIT_FOR_USB_MS) || defined(SAFEBOOT_LOG_RESET_REASON)) && defined(NRF52_PLATFORM)
    mesh_log_print(MLOG_BOOT, "[SafeBoot] RESETREAS=0x%08lx GPREGRET=0x%02x GPREGRET2=0x%02x\r\n",
                   (unsigned long)s_early_resetreas, (unsigned)s_early_gpregret,
                   (unsigned)s_early_gpregret2);
#endif
#if defined(ESP32)
    // #2647: name what ended the last deep sleep before anything else, so every wake leaves
    // its source in the capture. A sleep armed with the button left its pad on the RTC mux;
    // hand it back to the digital side before the button is read again.
    g_esp32Wake = readEsp32SleepWake();
    safeBootPowerPinsAtEntry();  // #2649
#if defined(PIN_USER_BTN)
    if (safeBootButtonCanWake())
        rtc_gpio_deinit((gpio_num_t)(PIN_USER_BTN));
#endif
    if (g_esp32Wake != offband::Esp32SleepWake::NotFromSleep)
        mesh_log_print(MLOG_BOOT, "[SafeBoot] woke from deep sleep: %s (cause=%d ext1=0x%llx)\r\n",
                       offband::esp32SleepWakeText(g_esp32Wake), g_esp32WakeCause,
                       (unsigned long long)g_esp32WakeExt1);
#endif
    g_lastResetUnclean = detectUncleanReset();

    PersistedState st = loadPersisted();
    g_wokeFromSafeBoot = (st.attempts > 0);

    // If we've been here before AND the last reset looked unclean (most
    // likely a brownout we caused by attempting to boot too eagerly),
    // force at least one extra cooldown cycle even if Vbat now reads OK.
    bool forceCooldown = g_lastResetUnclean && (g_wokeFromSafeBoot || st.flags != 0);

    // Lightweight Vbat read (with a few samples to ride out coupling noise).
    uint16_t mv = 0;
    int stable = 0;
    for (int i = 0; i < DEFAULT_SAFE_BOOT_STABLE_SAMPLES; i++) {
        uint16_t s = readVbatMillivoltsLight();
        if (!offband::safeBootReadingIsPlausible(s)) {
            // Sensor not ready / no battery rail -- bail out and continue
            // boot. Powered-from-USB nodes hit this path.
            g_settled = true;
            mesh_log_print(MLOG_BOOT, "[SafeBoot] Vbat read %u mV, below 1000 so taken as no reading -- continuing boot\r\n",
                           (unsigned)s);
            return;
        }
        if (s >= DEFAULT_SAFE_BOOT_WAKE_MV)
            stable++;
        else
            stable = 0;
        mv = s;
        delay(DEFAULT_SAFE_BOOT_SAMPLE_INTERVAL_MS);
    }

#if defined(SAFEBOOT_LOG_VDD) && defined(NRF52_PLATFORM)
    // LPCOMP's line is a fraction of VDD, so its real voltage depends on this reading. The
    // Vbat read above left the ADC on SAFEBOOT_AREF_VOLTAGE full scale.
    mesh_log_print(MLOG_BOOT, "[SafeBoot] VDD=%u mV\r\n",
                   (unsigned)((1000.0f * (float)SAFEBOOT_AREF_VOLTAGE * (float)analogReadVDD()) /
                              (float)(1 << kBatteryResolutionBits)));
#endif

    // Decision matrix:
    //   - Vbat below sleep threshold       -> sleep with current backoff
    //   - Vbat above wake threshold (stable) and no forced cooldown -> proceed
    //   - Otherwise (between sleep & wake, or forced cooldown)      -> sleep
    //   (#2564: the matrix is offband::safeBootShouldProceed(), host-tested.)
    bool proceed = offband::safeBootShouldProceed(
        mv, stable, DEFAULT_SAFE_BOOT_STABLE_SAMPLES, DEFAULT_SAFE_BOOT_WAKE_MV,
        DEFAULT_SAFE_BOOT_SLEEP_MV, forceCooldown, g_wokeFromSafeBoot, g_lastResetUnclean);
#if defined(SAFEBOOT_CHARGER_BQ25896)
    // #2730: on external power, boot (see safeBootBootsToCharge()). The charger is
    // read only when the boot would otherwise be refused.
    if (!proceed && !forceCooldown) {
        uint8_t reg0b = 0;
        const bool chg_ok = chargerStatusEarly(&reg0b);
        if (offband::safeBootBootsToCharge(true, forceCooldown, chg_ok, offband::power::chargerPowerGood(reg0b))) {
            mesh_log_print(MLOG_BOOT, "[SafeBoot] Vbat=%u mV is low, but the charger reports external power: booting\r\n",
                           (unsigned)mv);
            proceed = true;
        } else {
            mesh_log_print(MLOG_BOOT, "[SafeBoot] charger %s (reg0b=0x%02x): no external power, the low-cell hold stands\r\n",
                           chg_ok ? "read" : "did NOT answer", (unsigned)reg0b);
        }
    }
#endif

    if (proceed) {
        // #2310: read the reason the hold started with before the state is cleared.
        // This boot's own reason is only SafeBoot's last sleep.
        g_heldReason = offband::safeBootHeldReason(st.reserved, st.attempts);
        g_heldSleeps = (g_heldReason >= 0) ? st.attempts : 0;
        // Reset persisted state: we made it through.
        PersistedState clear = {};
        clear.magic = SAFE_BOOT_MAGIC;
        clear.backoff_secs = DEFAULT_SAFE_BOOT_RECHECK_SECS;
        clear.attempts = 0;
        clear.last_vbat_mv = mv;
        clear.flags = 0;
        storePersisted(clear);
        g_settled = true;
        g_bootBattMv = mv;
        // Through MeshLog, so the reading also reaches the raw UART log mirror a
        // bench rig reads. On a native-USB board nothing is listening on USB
        // this early in boot (#1211).
        mesh_log_print(MLOG_BOOT, "[SafeBoot] Vbat=%u mV stable -- continuing boot (attempts=%u, unclean=%d)\r\n",
                       (unsigned)mv, (unsigned)st.attempts, (int)g_lastResetUnclean);
        return;
    }

    // We're going back to sleep. Record state, log, then bypass everything.
    uint32_t sleep_secs;
    if (forceCooldown && st.attempts == 0) {
        sleep_secs = DEFAULT_SAFE_BOOT_BROWNOUT_COOLDOWN_SECS;
    } else if (st.backoff_secs == 0) {
        sleep_secs = DEFAULT_SAFE_BOOT_RECHECK_SECS;
    } else {
        sleep_secs = bumpBackoff(st.backoff_secs);
    }

    PersistedState next = st;
    next.magic = SAFE_BOOT_MAGIC;
    next.backoff_secs = (uint16_t)sleep_secs;
    next.attempts = (uint16_t)((st.attempts >= 0xFFFE) ? st.attempts : (st.attempts + 1));
    next.last_vbat_mv = mv;
    next.flags = (uint16_t)(g_lastResetUnclean ? 1u : 0u);
#if defined(ESP32)
    // #2310: the first sleep of a hold records why the board reset; later sleeps keep it.
    // nRF52's state packs into 8 bits and drops this word, so it stays out of scope there.
    next.reserved = offband::safeBootHoldOnSleep(st.reserved, st.attempts, (uint32_t)esp_reset_reason());
#endif
    storePersisted(next);

#if defined(NRF52_PLATFORM)
    // #1688: RESETREAS is cumulative, and neither a soft reset nor a wake from SYSTEM_OFF
    // clears it. board.begin() does, but a refused boot never gets there, so one watchdog
    // reset would read as unclean on every wake and force a cooldown each time: the board
    // would never boot again until it lost power. `next.flags` has recorded it.
    NRF_POWER->RESETREAS = kUncleanResetMask;
#endif

    // #1687/#1690: decide how the sleep ends first, so the line says what this board
    // will actually do. "Sleep 600s" was printed on nRF52 boards that cannot time a
    // sleep at all -- and on the QCC badge, one that was about to wake in 128 ms.
    const offband::SafeBootWake wake = planSafeBootWake();
    if (offband::safeBootWakeIsTimed(wake)) {
        mesh_log_print(MLOG_BOOT,
                       "[SafeBoot] Vbat=%u mV below safe threshold (wake=%u sleep=%u): %s %us. "
                       "Attempt #%u, unclean=%d.\r\n",
                       (unsigned)mv, (unsigned)DEFAULT_SAFE_BOOT_WAKE_MV, (unsigned)DEFAULT_SAFE_BOOT_SLEEP_MV,
                       offband::safeBootWakeText(wake, g_buttonSense.usable), (unsigned)sleep_secs,
                       (unsigned)next.attempts, (int)g_lastResetUnclean);
    } else {
        mesh_log_print(MLOG_BOOT,
                       "[SafeBoot] Vbat=%u mV below safe threshold (wake=%u sleep=%u): %s. "
                       "Attempt #%u, unclean=%d.\r\n",
                       (unsigned)mv, (unsigned)DEFAULT_SAFE_BOOT_WAKE_MV, (unsigned)DEFAULT_SAFE_BOOT_SLEEP_MV,
                       offband::safeBootWakeText(wake, g_buttonSense.usable),
                       (unsigned)next.attempts, (int)g_lastResetUnclean);
    }
    Serial.flush();
    meshLogDrainUart();   // the sleep would cut the mirror's copy off mid-line

    safeBootPaintScreen(mv, st.attempts);  // #2648: before the loads go off, once per hold
    meshLogDrainUart();
    safeBootGpsOff();     // #2032: a held GPS drew 52-77 mA from the cell on the QCC badge
    safeBootHoldPowerOff();  // #2649: and nothing else the board powers comes on in the sleep
    meshLogDrainUart();
    blinkSafeBootSos();   // #1691: the only signal a board can give before its display exists
    enterSafeBootSleep(sleep_secs, wake);
}

#if defined(ESP32)
void SafeBoot::restartIntoSleep()
{
    // #2648: as nRF52's below. A software reset keeps RTC_NOINIT, so the next boot reads
    // attempts > 0 as a wake from SafeBoot's own sleep: below the wake line it sleeps on
    // the timer, and boots once the cell is charged. D1 (#2568) measured why this matters:
    // after the cutoff at 3993 mV the cell rested back to 4008, between the lines, and a
    // fresh boot there went ahead and ran until the cutoff tripped again. The hold records
    // the software reset as what started it (#2310); the cutoff's own record names the cause.
    PersistedState next = {};
    next.magic = SAFE_BOOT_MAGIC;
    next.backoff_secs = DEFAULT_SAFE_BOOT_RECHECK_SECS;
    next.attempts = 1;
    next.reserved = offband::safeBootHoldOnSleep(0, 0, (uint32_t)ESP_RST_SW);
    storePersisted(next);
    mesh_log_print(MLOG_BOOT, "[SafeBoot] restarting into SafeBoot's sleep\r\n");
    Serial.flush();
    meshLogDrainUart();
    esp_restart();
}
#endif

#if defined(NRF52_PLATFORM)
void SafeBoot::restartIntoSleep()
{
    // attempts > 0 is what checkAndMaybeSleep() reads as a wake from its own sleep, and
    // GPREGRET2 survives the reset. A cell bounces back at rest once the load is gone, so
    // without this the next boot could land between the two lines, count as a clean fresh
    // boot, and run until the cutoff tripped again.
    PersistedState next = {};
    next.magic = SAFE_BOOT_MAGIC;
    next.backoff_secs = DEFAULT_SAFE_BOOT_RECHECK_SECS;
    next.attempts = 1;
    storePersisted(next);
    Serial.flush();
    meshLogDrainUart();
    NVIC_SystemReset();
    while (1)
        ;
}
#endif

#else // !SAFE_BOOT_ENABLED

void SafeBoot::checkAndMaybeSleep()
{
    g_settled = true;
}

#endif // SAFE_BOOT_ENABLED

bool SafeBoot::isSettled()
{
    return g_settled;
}

bool SafeBoot::wokeFromSafeBoot()
{
    return g_wokeFromSafeBoot;
}

bool SafeBoot::lastResetWasUnclean()
{
    return g_lastResetUnclean;
}

uint16_t SafeBoot::bootBattMilliVolts()
{
    return g_bootBattMv;
}

int SafeBoot::heldResetReason()
{
    return g_heldReason;
}

uint16_t SafeBoot::heldSleeps()
{
    return g_heldSleeps;
}
