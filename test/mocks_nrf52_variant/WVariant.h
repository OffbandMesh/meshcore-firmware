#pragma once
// Host stand-in for the Adafruit nRF52 core's WVariant.h, so a variant's
// variant.h / variant.cpp pin map compiles in a native test (#2597). It only
// declares what the pin map file needs; behavior comes from test/mocks/Arduino.h.
#include <stdint.h>
#include <Arduino.h>

#ifdef __cplusplus
extern "C" {
#endif
extern const uint32_t g_ADigitalPinMap[];
void initVariant(void);
#ifdef __cplusplus
}
#endif
