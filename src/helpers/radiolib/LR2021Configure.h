#pragma once

#include <math.h>
#include <stdint.h>

// #2775: how the LR2021 takes new radio settings, as a template over the radio so a native
// test can drive it with a fake that rejects configuration outside standby.
//
// The LR2021 accepts RF and modulation commands only in standby. In continuous receive it
// rejects them, and RadioLib returns RADIOLIB_ERR_SPI_CMD_INVALID (-706). The wrapper used to
// call the four setters straight from receive and ignore what they returned, so a frequency
// change from the app was refused by the chip, nothing said so, and it took effect only
// after a reboot re-ran begin() (upstream b0bacf8a, PR #3692).
//
// So: standby first, then each setter, every failure reported through `report` (the wrapper
// logs it in every build, not only debug ones), and every step attempted even after one fails,
// so one bad value doesn't leave the others stale. The caller restarts receive afterwards.
namespace offband {

// The LR2021 steps in the order they run; `report` gets one of these and the status.
constexpr const char* kLr2021StepStandby = "standby";
constexpr const char* kLr2021StepFrequency = "setFrequency";
constexpr const char* kLr2021StepSf = "setSpreadingFactor";
constexpr const char* kLr2021StepBw = "setBandwidth";
constexpr const char* kLr2021StepCr = "setCodingRate";

// True when every step succeeded. `ok_status` is RADIOLIB_ERR_NONE (0) on a real radio.
template <class Radio, class Report>
bool lr2021ApplyParams(Radio& r, float freq, float bw, uint8_t sf, uint8_t cr, Report report,
                       int16_t ok_status = 0) {
  bool ok = true;
  auto step = [&](const char* name, int16_t status) {
    if (status != ok_status) {
      ok = false;
      report(name, status);
    }
  };
  step(kLr2021StepStandby, r.standby());
  step(kLr2021StepFrequency, r.setFrequency(freq));
  step(kLr2021StepSf, r.setSpreadingFactor(sf));
  step(kLr2021StepBw, r.setBandwidth(bw));
  step(kLr2021StepCr, r.setCodingRate(cr));
  return ok;
}

// The read-back. RadioLib's LR2021 records a frequency only after the chip accepts the
// command, so the recorded value differing from the one asked for means the chip refused it.
// The tolerance is well under one LoRa channel step and well over float rounding.
inline bool lr2021FrequencyTook(float wanted_mhz, float recorded_mhz) {
  return fabsf(wanted_mhz - recorded_mhz) < 0.001f;   // 1 kHz
}

}  // namespace offband
