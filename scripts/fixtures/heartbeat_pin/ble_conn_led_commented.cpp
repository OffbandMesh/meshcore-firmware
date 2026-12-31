// Fixture (#2889): the shape the file had before the fix, the call commented out. Rule 3 fails.
void SerialBLEInterface::begin() {
  // If we want to control BLE LED ourselves, uncomment this:
  // Bluefruit.autoConnLed(false);
  /* Bluefruit.autoConnLed(false); */
  const char* note = "Bluefruit.autoConnLed(false)";
  Bluefruit.autoConnLed(true);
  Bluefruit.begin();
}
