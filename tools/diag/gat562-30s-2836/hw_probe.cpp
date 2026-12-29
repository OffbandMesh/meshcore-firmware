// Bench probe for the GAT562 30S Mesh Kit's pin map (#2836).
//
// Answers, on a real unit: which display is fitted, which pin powers the GPS, which
// pin sounds the buzzer, whether each button is on the pin variant.h names, and what
// SafeBoot's battery formula reads. Flashed app-only through the bootloader.
//
// It NEVER WRITES flash: no filesystem mount, no settings, no identity. The radio stays
// unpowered (SX126X_POWER_EN held LOW). Buttons are only ever inputs, so the pins the
// firmware's RAK GPS probe would drive (4 and 9) are not driven here.
//
// One command per line over USB serial:
//   S  scan I2C, and read the display controller's status byte
//   G  count GPS bytes with each candidate power pin off and on (about 25 s)
//   B  three short beeps on PIN_BUZZER
//   V  battery reading: SafeBoot's formula and the running firmware's formula
// Button changes print as they happen and show on the display.

#include <Arduino.h>
#include <Adafruit_TinyUSB.h>   // USB CDC Serial; named so the library finder links it
#include <Wire.h>
#define SSD1306_NO_SPLASH
#include <Adafruit_SSD1306.h>
#include <helpers/SafeBootVbat.h>

namespace {

constexpr uint8_t kOledAddr = 0x3C;
constexpr uint32_t kGpsSettleMs = 2000;
constexpr uint32_t kGpsCountMs = 4000;

struct Button { uint8_t pin; const char* name; };
const Button kButtons[] = {
  {PIN_BUTTON1, "MENU"}, {JOYSTICK_UP, "UP"},       {JOYSTICK_DOWN, "DOWN"},
  {JOYSTICK_LEFT, "LEFT"}, {JOYSTICK_RIGHT, "RIGHT"}, {JOYSTICK_PRESS, "PRESS"},
};
constexpr size_t kButtonCount = sizeof(kButtons) / sizeof(kButtons[0]);
constexpr uint32_t kDebounceMs = 20;

bool g_down[kButtonCount] = {};
uint32_t g_changed[kButtonCount] = {};

Adafruit_SSD1306 g_oled(128, 64, &Wire, -1);
bool g_oled_up = false;

bool acks(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

// A one-pixel border on the outermost rows and columns: a panel with a different
// controller or size shows it shifted, clipped or scrambled.
void show(const char* text) {
  if (!g_oled_up) return;
  g_oled.clearDisplay();
  g_oled.drawRect(0, 0, 128, 64, SSD1306_WHITE);
  g_oled.setTextColor(SSD1306_WHITE);
  g_oled.setTextSize(1);
  g_oled.setCursor(6, 6);
  g_oled.print("30S hardware probe");
  g_oled.setTextSize(3);
  g_oled.setCursor(6, 28);
  g_oled.print(text);
  g_oled.display();
}

void scanI2c() {
  int n = 0;
  for (uint8_t a = 0x08; a < 0x78; a++) {
    if (!acks(a)) continue;
    n++;
    Serial.printf("I2C 0x%02X\n", a);
  }
  Serial.printf("I2C total=%d sda=%d scl=%d\n", n, PIN_WIRE_SDA, PIN_WIRE_SCL);
  if (Wire.requestFrom(kOledAddr, (uint8_t)1) == 1) {
    Serial.printf("OLED status=0x%02X init=%d\n", Wire.read(), (int)g_oled_up);
  } else {
    Serial.println("OLED status: no reply");
  }
}

uint32_t countGpsBytes(uint32_t* sentences) {
  while (Serial1.available()) Serial1.read();
  uint32_t bytes = 0;
  *sentences = 0;
  const uint32_t t0 = millis();
  while (millis() - t0 < kGpsCountMs) {
    while (Serial1.available()) {
      bytes++;
      if (Serial1.read() == '$') (*sentences)++;
    }
  }
  return bytes;
}

void gpsCase(const char* label, int io2, int pin33) {
  if (io2 < 0) {
    pinMode(WB_IO2, INPUT);
  } else {
    pinMode(WB_IO2, OUTPUT);
    digitalWrite(WB_IO2, io2);
  }
  digitalWrite(PIN_BUZZER, pin33);
  delay(kGpsSettleMs);
  uint32_t sentences = 0;
  const uint32_t bytes = countGpsBytes(&sentences);
  Serial.printf("GPS %s bytes=%lu sentences=%lu\n", label, (unsigned long)bytes, (unsigned long)sentences);
}

void gpsTest() {
  gpsCase("io2=float p33=low", -1, LOW);
  gpsCase("io2=low p33=low", LOW, LOW);
  gpsCase("io2=low p33=HIGH", LOW, HIGH);
  gpsCase("io2=HIGH p33=low", HIGH, LOW);
  digitalWrite(PIN_BUZZER, LOW);
  pinMode(WB_IO2, INPUT);
  Serial.println("GPS done");
}

void beep() {
  for (int i = 0; i < 3; i++) {
    tone(PIN_BUZZER, 2700, 200);
    delay(400);
  }
  noTone(PIN_BUZZER);
  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);
  Serial.printf("BEEP pin=%d done\n", PIN_BUZZER);
}

void battery() {
  analogReference(AR_INTERNAL);
  analogReadResolution(12);
  uint32_t sum = 0;
  for (int i = 0; i < 4; i++) sum += analogRead(PIN_VBAT_READ);   // SafeBoot takes 4
  const uint32_t raw = sum / 4;
  const uint16_t safeboot = offband::safeBootClampMv(
      offband::safeBootNrf52Vbat((float)SAFEBOOT_ADC_MULTIPLIER, (float)SAFEBOOT_AREF_VOLTAGE, 12, raw));
  const uint16_t runtime = (uint16_t)((ADC_MULTIPLIER * raw) / 4096);
  Serial.printf("VBAT raw=%lu safeboot_mv=%u runtime_mv=%u\n", (unsigned long)raw, safeboot, runtime);
}

void pollButtons() {
  const uint32_t now = millis();
  for (size_t i = 0; i < kButtonCount; i++) {
    const bool down = digitalRead(kButtons[i].pin) == LOW;
    if (down == g_down[i] || now - g_changed[i] < kDebounceMs) continue;
    g_down[i] = down;
    g_changed[i] = now;
    Serial.printf("BTN %lu pin=%u %s %s\n", (unsigned long)now, kButtons[i].pin, kButtons[i].name,
                  down ? "down" : "up");
    if (down) show(kButtons[i].name);
  }
}

}  // namespace

void setup() {
  pinMode(SX126X_POWER_EN, OUTPUT);
  digitalWrite(SX126X_POWER_EN, LOW);
  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);
  for (const Button& b : kButtons) pinMode(b.pin, INPUT_PULLUP);

  Serial.begin(115200);
  Serial1.setPins(PIN_GPS_TX, PIN_GPS_RX);
  Serial1.begin(GPS_BAUD_RATE);
  Wire.setPins(PIN_WIRE_SDA, PIN_WIRE_SCL);
  Wire.begin();
  if (acks(kOledAddr)) g_oled_up = g_oled.begin(SSD1306_SWITCHCAPVCC, kOledAddr, true, false);
  show("READY");
}

void loop() {
  digitalWrite(LED_BUILTIN, (millis() / 1000) & 1);   // slow blink: the probe is running
  pollButtons();
  while (Serial.available()) {
    switch (Serial.read()) {
      case 'S': scanI2c(); break;
      case 'G': gpsTest(); break;
      case 'B': beep(); break;
      case 'V': battery(); break;
      default: break;   // line endings, and anything unknown
    }
  }
}
