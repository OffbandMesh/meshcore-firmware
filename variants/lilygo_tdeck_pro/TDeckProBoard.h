#pragma once

#include <Arduino.h>
#include <Wire.h>
#include "helpers/ESP32Board.h"
#include <helpers/RefCountedDigitalPin.h>
#include "helpers/power/Bq27220.h"
#include "helpers/power/Bq25896Profile.h"
#include "helpers/power/PowerChipWire.h"

// #2359: the MIA-M10Q's power, as the GPS provider's power object.
//
// The module's RX is GPIO43, which is also U0TXD (the boot ROM's and the log
// mirror's TX), and its TX reaches GPIO44, UART1's RX. In hardware backup the
// module's pins must not be driven, so this does not just write GPS_EN: it runs the
// sequence in helpers/sensors/SharedPadGpsPower.h (plan §3.2), which detaches and
// holds both pads low before it cuts the supply, and brings the supply up before it
// gives the pads back.
//
// The provider claims it in begin() and releases it in stop(), the same hook every
// board's peripheral power uses. This one feeds nothing else, so it is on or off by
// the last call rather than by a count: a second start then one stop is off.
class TDeckProGpsPower : public RefCountedDigitalPin {
  bool _powered = false;
  unsigned long _dark_since_ms = 0;
  void run(bool on);
public:
  TDeckProGpsPower() : RefCountedDigitalPin(PIN_GPS_EN) {}
  // board.begin() powers the module with both pads attached, as LilyGo's firmware
  // does, so the boot ROM's output on GPIO43 never meets an unpowered module.
  void powerAtBoot();
  void claim() override { if (!_powered) run(true); }
  void release() override { if (_powered) run(false); }
  bool isOn() const override { return _powered; }
};

// The cell LilyGo fits, in mAh: the value its factory firmware gives the
// gauge (examples/factory2/factory.ino:35, branch HD-V2-250915).
#ifndef BATT_STOCK_CAPACITY_MAH
  #define BATT_STOCK_CAPACITY_MAH 1400
#endif

// LilyGo T-Deck Pro V1.1 (e-paper). Pins from LilyGo's V1.1 schematic and
// examples/factory2/utilities.h, branch HD-V2-250915 (#2015).
class TDeckProBoard : public ESP32Board {
public:
  TDeckProBoard()
      : _gauge_bus(Wire, offband::power::kGaugeAddr), _gauge(_gauge_bus),
        _charger(Wire, offband::power::kChargerAddr) {}

  TDeckProGpsPower gps_power;

  void begin();

  const char* getManufacturerName() const override {
    return "LilyGo T-Deck Pro";
  }

  // #2312: the BQ27220 takes the fitted cell's capacity from the setting.
  uint16_t getStockBatteryCapacity() const override { return BATT_STOCK_CAPACITY_MAH; }
  bool setBatteryCapacity(uint16_t mah) override;

  // #2313: the battery from the gauge, external power from the charger. Each
  // is read at most every kBattReadMs and kept between, since the screens
  // ask every frame. A failed or implausible gauge read is 0 mV and -1 %,
  // "no reading"; a failed charger read keeps the last answer ("not external"
  // until the first good one).
  static constexpr uint32_t kBattReadMs = 5000;
  uint16_t getBattMilliVolts() override;
  int getBattPercent() override;
  bool isExternalPowered() override;
  // #2731: from the same charger read, on every build.
  bool isChargeBlocked() override;

private:
  // On the board Wire (SDA 13, SCL 14), shared with touch and the keyboard,
  // and only ever used from the loop task (plan row 3).
  offband::power::PowerChipWire _gauge_bus;
  offband::power::Bq27220 _gauge;
  offband::power::PowerChipWire _charger;

  offband::power::GaugeReading _batt = {};
  bool _batt_have = false;
  uint32_t _batt_at = 0;
  bool _ext = false;
  bool _ext_have = false;
  uint32_t _ext_at = 0;
  uint8_t _ext_fails = 0;   // charger reads failed in a row (#2563)
  // #2561: the charge profile. A write that didn't take is retried at most
  // every kChargerRetryMs; _chg_writes counts writes since boot, for the log.
  static constexpr uint32_t kChargerRetryMs = 60000;
  bool _chg_failed = false;
  uint32_t _chg_failed_at = 0;
  uint32_t _chg_writes = 0;
  offband::power::ChargeBlockState _chg_block;   // #2731

  void refreshGauge();
  void refreshCharger();
  void logChargeBlock(bool started, uint8_t reg0b);
  uint8_t applyChargerProfile(uint8_t* regs, const char* why);
};
