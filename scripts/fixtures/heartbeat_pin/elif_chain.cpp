// An #elif is judged by its own condition and every earlier branch.
#if defined(STATUS_LED_RGB)
  int rgb_branch = 0;
#elif defined(PIN_STATUS_LED) && !defined(NRF52_PLATFORM)
  digitalWrite(PIN_STATUS_LED, 1);   // passes: this branch excludes NRF52
#elif defined(PIN_STATUS_LED)
  digitalWrite(PIN_STATUS_LED, 0);   // fails: reachable on NRF52
#endif
