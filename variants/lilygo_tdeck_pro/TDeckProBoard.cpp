#include <Arduino.h>
#include "TDeckProBoard.h"
#include <MeshLog.h>
#include <helpers/BootBeacon.h>
#include <helpers/LogMirrorUart.h>
#include "esp_system.h"
#include <helpers/sensors/SharedPadGpsPower.h>
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_rom_gpio.h"
#include "hal/uart_ll.h"
#include "rom/gpio.h"
#include "soc/gpio_sig_map.h"
#include "soc/io_mux_reg.h"

// #2312: written only when the gauge's Design Capacity differs, since a write
// throws away what the gauge has learned about the cell. The result is logged
// by name either way, so a boot shows what the gauge was given.
bool TDeckProBoard::setBatteryCapacity(uint16_t mah) {
  const uint32_t t0 = millis();
  const offband::power::GaugeCapResult r = _gauge.setCapacity(mah);
  mesh_log_line(MLOG_BOOT, "[batt] gauge capacity %u mAh: %s (%lu ms)\n", unsigned(mah),
                offband::power::gaugeCapResultName(r), (unsigned long)(millis() - t0));
  _batt_have = false;   // a new capacity changes the state of charge: read it afresh
  return r == offband::power::GaugeCapResult::Written || r == offband::power::GaugeCapResult::Unchanged;
}

void TDeckProBoard::refreshGauge() {
  const uint32_t now = millis();
  if (!offband::power::readDue(_batt_have, _batt_at, now, kBattReadMs)) return;
  _gauge.read(&_batt);   // on failure it leaves mv 0, valid false: "no reading"
  _batt_have = true;     // a failure is cached too, so a dead gauge isn't polled every frame
  _batt_at = now;
}

uint16_t TDeckProBoard::getBattMilliVolts() {
  refreshGauge();
  return _batt.valid ? _batt.mv : 0;
}

int TDeckProBoard::getBattPercent() {
  refreshGauge();
  return _batt.valid ? int(_batt.soc) : -1;
}

// --- #2561 (B1): the charger, read and written on the board Wire ------------

namespace {
// `n` charger registers from `first`, in one transfer.
bool chargerRead(uint8_t first, uint8_t* out, size_t n) {
  using offband::power::kChargerAddr;
  Wire.beginTransmission(kChargerAddr);
  Wire.write(first);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(int(kChargerAddr), int(n)) != int(n)) return false;
  for (size_t i = 0; i < n; i++) out[i] = uint8_t(Wire.read());
  return true;
}

bool chargerWrite(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(offband::power::kChargerAddr);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}
}  // namespace

// Writes the profile, reads REG00..REG07 back into `regs` (kProfileSpan
// bytes), and logs the result by field. Returns what didn't take (0: all did);
// everything when the write or the read-back failed.
uint8_t TDeckProBoard::applyChargerProfile(uint8_t* regs, const char* why) {
  using namespace offband::power;
  uint8_t vals[kProfileRegCount];
  bool ok = encodeChargerProfile(kTDeckProChargerProfile, vals);
  for (size_t i = 0; ok && i < kProfileRegCount; i++) ok = chargerWrite(kProfileRegs[i], vals[i]);
  const bool read_back = ok && chargerRead(0x00, regs, kProfileSpan);
  const uint8_t miss = read_back ? chargerProfileMismatch(kTDeckProChargerProfile, regs, kProfileSpan) : kProfAll;
  _chg_writes++;
  if (!read_back) {
    mesh_log_line(MLOG_BOOT, "[batt] charger profile %s: %s (#%lu)\n", why,
                  !ok ? "write failed" : "read-back failed", (unsigned long)_chg_writes);
    return miss;
  }
  // What the charger holds now, decoded from the read-back, not the profile.
  mesh_log_line(MLOG_BOOT, "[batt] charger profile %s: %s, mismatch=0x%02x ichg=%u ilim=%u vreg=%u sysmin=%u wd=%u (#%lu)\n",
                why, miss ? "NOT HELD" : "held", unsigned(miss), unsigned((regs[0x04] & 0x7F) * 64),
                unsigned(100 + (regs[0x00] & 0x3F) * 50), unsigned(3840 + ((regs[0x06] >> 2) & 0x3F) * 16),
                unsigned(3000 + ((regs[0x03] >> 1) & 0x07) * 100), unsigned((regs[0x07] >> 4) & 0x03),
                (unsigned long)_chg_writes);
  return miss;
}

// The charger is read every kBattReadMs: REG00..REG0B in one transfer. REG0B's
// power-good bit is the external-power answer (#2313). REG00..REG07 are held to
// the profile: if the charger has dropped any of it (a reset of the chip puts
// its defaults back), it is written again here. Enforcing what the registers
// hold, rather than guessing when they were lost, covers every cause.
// #2731: the same read feeds the charge-block detector, so a charger that has power
// but won't charge is noticed on every build, logged once when it starts and once
// when it clears.
bool TDeckProBoard::isExternalPowered() {
  refreshCharger();
  return _ext;
}

bool TDeckProBoard::isChargeBlocked() {
  refreshCharger();
  return _chg_block.blocked;
}

void TDeckProBoard::logChargeBlock(bool started, uint8_t reg0b) {
  using namespace offband::power;
  if (!started) {
    mesh_log_line(MLOG_BOOT, "[batt] charging no longer blocked: pg=%d chrg=%s reg0b=0x%02x\n",
                  int(chargerPowerGood(reg0b)), chargerChrgName((reg0b >> 3) & 0x03), unsigned(reg0b));
    return;
  }
  // REG0C latches, so it is read twice: the first read is what latched, the second
  // what holds now. REG0C..REG10 in one transfer each time.
  uint8_t a[kChargerRegTs - kChargerRegFault + 1] = {};
  uint8_t b[sizeof a] = {};
  const bool ok = chargerRead(kChargerRegFault, a, sizeof a) && chargerRead(kChargerRegFault, b, sizeof b);
  const uint8_t ts = b[kChargerRegTs - kChargerRegFault];
  const uint16_t ts_pm = chargerTsPermille(ts);
  mesh_log_line(MLOG_BOOT,
                "[batt] NOT CHARGING: external power and charging enabled, but the charger has been idle "
                "for %lu s. reg0b=0x%02x fault=0x%02x/0x%02x chrg_fault=%s ntc=%s bat_fault=%d ts=0x%02x "
                "(%u.%u%% of REGN)%s\n",
                (unsigned long)(kChargeBlockSustainMs / 1000), unsigned(reg0b), unsigned(a[0]), unsigned(b[0]),
                chargerChrgFaultName(b[0]), chargerNtcName(b[0]), int((b[0] >> 3) & 1), unsigned(ts),
                unsigned(ts_pm / 10), unsigned(ts_pm % 10), ok ? "" : " (fault/TS read FAILED)");
}

void TDeckProBoard::refreshCharger() {
  using namespace offband::power;
  const uint32_t now = millis();
  if (readDue(_ext_have, _ext_at, now, kBattReadMs)) {
    uint8_t r[kChargerRegStatus + 1];
    const bool ok = chargerRead(0x00, r, sizeof r);
    // A failed read keeps the last answer for a few reads, then reads as "on
    // battery", so a charger that stops answering can't switch the cutoff off.
    _ext = externalAfterRead(ok, ok ? r[kChargerRegStatus] : 0, _ext, _ext_fails);
    if (ok) {
      // A profile that didn't take is tried again at most once a minute, so a
      // charger that refuses it can't turn every read into a write and a log line.
      if (chargerProfileMismatch(kTDeckProChargerProfile, r, kProfileSpan) &&
          readDue(_chg_failed, _chg_failed_at, now, kChargerRetryMs)) {
        _chg_failed = applyChargerProfile(r, "restored") != 0;
        _chg_failed_at = now;
      }
    }
    // #2731: a failed read leaves the detector as it was, but once the charger has
    // stopped answering for long enough to read as "on battery", a warning that rests
    // on its old answers is dropped too, and the log says why.
    const ChargeBlockEvent ev =
        chargeBlockFeed(_chg_block, ok, ok && chargerIdleWithPower(r[0x00], r[0x03], r[kChargerRegStatus]), now);
    if (ev != ChargeBlockEvent::None) {
      logChargeBlock(ev == ChargeBlockEvent::Started, r[kChargerRegStatus]);
    } else if (!ok && _ext_fails >= kChargerStaleReads && (_chg_block.blocked || _chg_block.idle)) {
      if (_chg_block.blocked)
        mesh_log_line(MLOG_BOOT, "[batt] charging-blocked warning dropped: the charger stopped answering\n");
      _chg_block = ChargeBlockState();
    }
    _ext_have = true;
    _ext_at = now;
  }
}

void TDeckProBoard::begin() {
  ESP32Board::begin();

  // The radio, the e-paper panel and the micro-SD share one SPI bus. Every
  // chip-select is driven high before anything talks on it, so a device whose
  // CS floats can't answer while another one is being read.
  for (int cs : {P_LORA_NSS, PIN_DISPLAY_CS, TDECK_PRO_SD_CS}) {
    pinMode(cs, OUTPUT);
    digitalWrite(cs, HIGH);
  }

  // The SX1262 runs from its own regulator (RT9080, schematic sheet 1), which
  // stays off until LORA_EN is high.
  pinMode(P_LORA_EN, OUTPUT);
  digitalWrite(P_LORA_EN, HIGH);

  // UART0 TX (GPIO43) also feeds the GPS's RX, and the boot ROM and the log
  // mirror both transmit on it. The GPS starts powered, as LilyGo's own
  // firmware does, so that pin never drives an unpowered module. Turning it off
  // later goes through gps_power's sequence (#2359).
  gps_power.powerAtBoot();

  // Off from boot: the 4G modem, the panel's front-light and the keyboard
  // backlight. The GUI build takes the front-light over once it starts.
  for (int off : {PIN_MODEM_EN, PIN_DISPLAY_FRONTLIGHT, PIN_KEYBOARD_LED}) {
    pinMode(off, OUTPUT);
    digitalWrite(off, LOW);
  }

  // #2561 (B1): the charge profile, written once the board Wire is up
  // (ESP32Board::begin() starts it on SDA 13 / SCL 14).
  // What the charger held before, logged so a capture shows what was replaced.
  uint8_t r[offband::power::kProfileSpan] = {};
  if (chargerRead(0x00, r, sizeof r)) {
    mesh_log_line(MLOG_BOOT, "[batt] charger before profile: mismatch=0x%02x ichg=%u wd=%u\n",
                  unsigned(offband::power::chargerProfileMismatch(offband::power::kTDeckProChargerProfile, r, sizeof r)),
                  unsigned((r[0x04] & 0x7F) * 64), unsigned((r[0x07] >> 4) & 0x03));
  }
  _chg_failed = applyChargerProfile(r, "boot") != 0;
  _chg_failed_at = millis();
}

// --- #2359: the GPS's power, sequenced (plan §3.2) ---------------------------

namespace {
constexpr gpio_num_t kLogTxPad = GPIO_NUM_43;   // U0TXD, and the module's RX
constexpr gpio_num_t kGpsRxPad = GPIO_NUM_44;   // UART1 RX, from the module's TX
constexpr uint32_t kSettleMs = 200;             // the #2341 probe's delay, clean on this board

// UART0's transmitter fully idle: FIFO empty AND the shift register done with its
// last byte, read from the hardware (the #2350 probe's check). Bounded; a stuck
// transmitter must not hang the loop.
void waitLogTxIdle() {
  for (uint32_t guard = 4000000; guard; guard--)
    if (uart_ll_is_tx_idle(UART_LL_GET_HW(0))) return;
}

void holdLow(gpio_num_t pad) {
  gpio_pullup_dis(pad);
  gpio_pulldown_dis(pad);
  gpio_set_level(pad, 0);                       // level first, so the pad never drives high
  gpio_set_direction(pad, GPIO_MODE_OUTPUT);
}
}  // namespace

void TDeckProGpsPower::powerAtBoot() {
  // #2364: GPS_EN as the reset left it, before anything this boot drives it. Off and
  // Power save hold it low, and a chip reset then stops driving it while the boot ROM
  // transmits on GPIO43 into the module's RX. Two readings: the pad exactly as the reset
  // left it (gpio_get_level reads the input register and changes nothing), then with
  // the ESP32's own pulls off, the #2324 probe's method, which shows the board's pull.
  const gpio_num_t en = (gpio_num_t)PIN_GPS_EN;
  const int as_left = gpio_get_level(en);
  gpio_set_direction(en, GPIO_MODE_INPUT);
  gpio_pullup_dis(en);
  gpio_pulldown_dis(en);
  delayMicroseconds(500);
  const int pulls_off = gpio_get_level(en);

  pinMode(PIN_GPS_EN, OUTPUT);
  digitalWrite(PIN_GPS_EN, HIGH);
  _powered = true;

  // To the rig through the beacon's raw UART0 path, which is up before anything else,
  // and to the caplog. The module is powered again by now, so GPIO43 is safe to use.
  char line[96];
  snprintf(line, sizeof line, "[gps] GPS_EN after reset: as_left=%d pulls_off=%d reset_reason=%d",
           as_left, pulls_off, (int)esp_reset_reason());
  OFFBAND_BEACON(line);
  mesh_log_line(MLOG_DEBUG, "%s\n", line);
}

void TDeckProGpsPower::run(bool on) {
  size_t n = 0;
  const offband::PadStep* steps = on ? offband::sharedPadOnSteps(n) : offband::sharedPadOffSteps(n);
  for (size_t i = 0; i < n; i++) {
    switch (steps[i]) {
      case offband::PadStep::LogDarkLine:
        mesh_log_line(MLOG_DEBUG, "[gps] power off: P6 log dark until GPS is on again\n");
        break;
      case offband::PadStep::DrainLog:
#if defined(OFFBAND_LOG_MIRROR_ACTIVE)
        offband_log_mirror_flush();
#endif
        waitLogTxIdle();
        break;
      case offband::PadStep::DetachLogTx:
        // Off the IO mux's U0TXD function. The UART keeps shifting bytes to nowhere,
        // which is why the window's lines are dropped, by design (plan §3.2).
        gpio_reset_pin(kLogTxPad);
        break;
      case offband::PadStep::DetachGpsRx:
        // What the core's own pin detach does (esp32-hal-uart.c, _uartDetachPins):
        // UART1 RX is fed a constant idle high, so it sees no break.
        esp_rom_gpio_connect_in_signal(GPIO_FUNC_IN_HIGH, U1RXD_IN_IDX, false);
        gpio_reset_pin(kGpsRxPad);
        break;
      case offband::PadStep::HoldPadsLow:
        holdLow(kLogTxPad);
        holdLow(kGpsRxPad);
        break;
      case offband::PadStep::PowerOff:
        digitalWrite(PIN_GPS_EN, LOW);
        _powered = false;
        _dark_since_ms = millis();
        break;
      case offband::PadStep::PowerOn:
        digitalWrite(PIN_GPS_EN, HIGH);
        _powered = true;
        break;
      case offband::PadStep::Settle:
        delay(kSettleMs);
        break;
      case offband::PadStep::AttachGpsRx:
        // What the core's own pin attach does (_uartAttachPins). The core still
        // records GPIO44 as UART1's RX, so its view stays true.
        gpio_set_direction(kGpsRxPad, GPIO_MODE_INPUT);
        uart_set_pin(UART_NUM_1, UART_PIN_NO_CHANGE, kGpsRxPad, UART_PIN_NO_CHANGE,
                     UART_PIN_NO_CHANGE);
        break;
      case offband::PadStep::AttachLogTx:
        // Straight through the IO mux, as the boot ROM leaves it (the #2341 probe's
        // restore, clean on this board).
        gpio_set_direction(kLogTxPad, GPIO_MODE_INPUT_OUTPUT);
        PIN_FUNC_SELECT(IO_MUX_GPIO43_REG, FUNC_U0TXD_U0TXD);
        PIN_INPUT_ENABLE(IO_MUX_GPIO43_REG);
        break;
      case offband::PadStep::LogBackLine:
        mesh_log_line(MLOG_DEBUG, "[gps] power on: P6 log was dark %lu ms\n",
                      (unsigned long)(millis() - _dark_since_ms));
        break;
    }
  }
}
