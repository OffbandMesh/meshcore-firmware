// Fails anywhere outside the driver, guarded or not: PWM on the heartbeat pin is the defect.
void lightIt() {
  analogWrite(PIN_STATUS_LED_G, 128);
}
