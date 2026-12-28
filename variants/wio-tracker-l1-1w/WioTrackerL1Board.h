#pragma once

#include <MeshCore.h>
#include <Arduino.h>
#include <helpers/NRF52Board.h>

class WioTrackerL1Board : public NRF52BoardDCDC {
protected:
  uint8_t btn_prev_state;

public:
  WioTrackerL1Board() : NRF52Board("WioTrackerL1-1W OTA") {}
  void begin();

#if defined(P_LORA_TX_LED)
  void onBeforeTransmit() override {
    if (_led_enabled) digitalWrite(P_LORA_TX_LED, HIGH);   // turn TX LED on (#2075: operator can switch it off)
  }
  void onAfterTransmit() override {
    digitalWrite(P_LORA_TX_LED, LOW);   // turn TX LED off
  }
#endif

  uint16_t getBattMilliVolts() override {
    int adcvalue = 0;
    analogReadResolution(12);
    analogReference(AR_INTERNAL);
    delay(10);
    adcvalue = analogRead(PIN_VBAT_READ);
    return (adcvalue * ADC_MULTIPLIER * AREF_VOLTAGE) / 4.096;
  }

  const char* getManufacturerName() const override {
    return "Seeed Wio Tracker L1 Pro 1W";
  }

#ifdef WIO_1W_DIAG
  // Diag builds: the main loop feeds the watchdog on every pass, so the boot
  // report's 15 s and periodic repeats ride on it (A3, #2599).
  void feedWatchdog() override;
#endif
  void powerOff() override {
    digitalWrite(LORA_PWR_EN, LOW);   // radio + 1 W amplifier regulator off (#2734)
    NRF52Board::powerOff();
  }
};
