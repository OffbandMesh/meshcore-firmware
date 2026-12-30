#pragma once

#include <MeshCore.h>
#include <Arduino.h>
#include <helpers/NRF52Board.h>
#include "X1Battery.h"

// #2769: SafeBoot reads the battery with variant.h's ADC_MULTIPLIER and AREF_VOLTAGE at the
// VBAT_AR_INTERNAL reference; the board reads through X1Battery.h. Same numbers, or the two
// disagree at the cutoff, so hold them together here.
static_assert(ADC_MULTIPLIER == x1::kDividerRatio, "variant.h ADC_MULTIPLIER must match X1Battery.h");
static_assert(AREF_VOLTAGE == x1::kArefVolts, "variant.h AREF_VOLTAGE must match X1Battery.h");
#if !defined(VBAT_AR_INTERNAL)
  #error "the X1 reads at AR_INTERNAL_3_0; without VBAT_AR_INTERNAL SafeBoot reads at 3.6 V full scale, 17% low"
#endif

class MeshTrackerX1Board : public NRF52BoardDCDC {
protected:
  uint8_t btn_prev_state;

public:
  MeshTrackerX1Board() : NRF52Board("X1_OTA") {}
  void begin();

  uint16_t getBattMilliVolts() override {
  #ifdef BATTERY_PIN
   #ifdef PIN_BAT_ADC_EN
    digitalWrite(PIN_BAT_ADC_EN, HIGH);
   #endif
    analogReference(VBAT_AR_INTERNAL);   // AR_INTERNAL_3_0, the reference SafeBoot uses too
    analogReadResolution(x1::kAdcBits);
    delay(10);
    const uint32_t raw = analogRead(BATTERY_PIN);

    analogReference(AR_DEFAULT);  // put back to default
    analogReadResolution(10);

    return x1::battMilliVolts(raw);   // #2769: SafeBoot's own conversion
  #else
    return 0;
  #endif
  }

  const char* getManufacturerName() const override {
    return "Seeed SenseCAP MeshTracker X1";
  }

  int buttonStateChanged() {
  #ifdef BUTTON_PIN
    uint8_t v = digitalRead(BUTTON_PIN);
    if (v != btn_prev_state) {
      btn_prev_state = v;
      return (v == USER_BTN_PRESSED) ? 1 : -1;
    }
  #endif
    return 0;
  }

  void powerOff() override {
    // #2874: the status LED's pins come off PWM first. Then the hold light below, a digitalWrite,
    // actually reaches P0.24, and the LED is dark on GPIO when SYSTEM_OFF freezes the pins.
    // Terminal: the wait for the button below never returns to the loop.
    releaseStatusLed();

    #ifdef HAS_GPS
        digitalWrite(GPS_VRTC_EN, LOW);
        digitalWrite(GPS_RESET, LOW);
        digitalWrite(GPS_SLEEP_INT, LOW);
        digitalWrite(GPS_RTC_INT, LOW);
        digitalWrite(GPS_EN, LOW);
    #endif

    #ifdef PIN_DRV_EN
        digitalWrite(PIN_DRV_EN, LOW);
    #endif

    #ifdef PIN_BAT_ADC_EN
        digitalWrite(PIN_BAT_ADC_EN, LOW);
    #endif

    #ifdef PIN_3V3_EN
        digitalWrite(PIN_3V3_EN, LOW);
    #endif

    // set led on and wait for button release before poweroff
    #ifdef LED_PIN
    digitalWrite(LED_PIN, HIGH);
    #endif
    #ifdef BUTTON_PIN
    while(digitalRead(BUTTON_PIN));
    #endif
    #ifdef LED_PIN
    digitalWrite(LED_PIN, LOW);
    #endif

    #ifdef BUTTON_PIN
    nrf_gpio_cfg_sense_input(BUTTON_PIN, NRF_GPIO_PIN_PULLDOWN, NRF_GPIO_PIN_SENSE_HIGH);
    #endif

    sd_power_system_off();
  }
};
