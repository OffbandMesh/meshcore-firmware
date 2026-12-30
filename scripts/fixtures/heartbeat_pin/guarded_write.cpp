// Passes: the single-LED write is in a region that excludes NRF52_PLATFORM.
void userLedHandler() {
#if defined(PIN_STATUS_LED) && !defined(NRF52_PLATFORM)
  digitalWrite(PIN_STATUS_LED, 1);
#endif
}
