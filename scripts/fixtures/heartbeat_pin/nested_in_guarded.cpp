// Passes: the write is in a nested #if inside a region that already excludes NRF52.
#ifndef NRF52_PLATFORM
  #ifdef PIN_STATUS_LED
    #if LED_STATE_ON
      digitalWrite(PIN_STATUS_LED, 1);
    #else
      digitalWrite(PIN_STATUS_LED, 0);
    #endif
  #endif
#endif
