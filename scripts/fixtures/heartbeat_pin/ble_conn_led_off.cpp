// Fixture (#2889): the BLE setup switches Bluefruit's connection LED off in code. Rule 3 passes.
void SerialBLEInterface::begin() {
#if defined(PIN_STATUS_LED_R) && defined(PIN_STATUS_LED_G) && defined(PIN_STATUS_LED_B) && defined(LED_BLUE)
  if (LED_BLUE == PIN_STATUS_LED_B) {
    Bluefruit.autoConnLed(false);
  }
#endif
  Bluefruit.begin();
}
