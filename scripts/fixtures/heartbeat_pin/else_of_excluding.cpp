// Fails: the #if excludes NRF52, so its #else is exactly the NRF52 branch.
#if !defined(NRF52_PLATFORM)
  digitalWrite(PIN_STATUS_LED, 1);
#else
  pinMode(PIN_STATUS_LED, OUTPUT);
#endif
