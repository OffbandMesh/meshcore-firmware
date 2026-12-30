// Fails: the #2819 shape. STATUS_LED_RGB says nothing about NRF52_PLATFORM.
#ifdef STATUS_LED_RGB
static void statusLedWrite(uint8_t r, uint8_t g, uint8_t b) {
  analogWrite(PIN_STATUS_LED_R, r);
  analogWrite(PIN_STATUS_LED_G, g);
  analogWrite(PIN_STATUS_LED_B, b);
}
#endif
