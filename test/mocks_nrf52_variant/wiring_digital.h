#pragma once
// Host stand-in for the nRF52 core header (#2597). pinMode and digitalWrite
// come from test/mocks/Arduino.h, which records every call.
#include <Arduino.h>
