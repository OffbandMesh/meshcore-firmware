// A directive continued with a backslash is judged whole.
#if defined(PIN_STATUS_LED) && \
    !defined(NRF52_PLATFORM)
  digitalWrite(PIN_STATUS_LED, 1);   // passes: the joined condition excludes NRF52
#endif
#if defined(PIN_STATUS_LED) || \
    defined(OTHER)
  digitalWrite(PIN_STATUS_LED, 0);   // fails: reachable on NRF52
#endif
