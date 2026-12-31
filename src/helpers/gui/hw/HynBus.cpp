#include "HynBus.h"

#include <Arduino.h>

using namespace offband::gui;

void hynReset(int rst) {
  if (rst < 0) return;
  pinMode(rst, OUTPUT);
  digitalWrite(rst, LOW);
  delay(10);
  digitalWrite(rst, HIGH);
  delay(50);
}

bool hynSendReg(TwoWire& w, uint32_t reg, bool stop) {
  w.beginTransmission(kHynAddr);
  for (int shift = 24; shift >= 0; shift -= 8) w.write(uint8_t(reg >> shift));
  return w.endTransmission(stop) == 0;
}

bool hynReadMore(TwoWire& w, uint8_t* buf, size_t len) {
  if (w.requestFrom(uint16_t(kHynAddr), len, true) != len) return false;
  for (size_t i = 0; i < len; i++) buf[i] = uint8_t(w.read());
  return true;
}

bool hynReadReg(TwoWire& w, uint32_t reg, uint8_t* buf, size_t len) {
  if (!hynSendReg(w, reg, false)) return false;
  return hynReadMore(w, buf, len);
}

void hyn66xxNormalMode(TwoWire& w) {
  hynSendReg(w, 0xD0000400);
  delay(1);
  hynSendReg(w, 0xD0000400);
  hynSendReg(w, 0xD0000000);
  hynSendReg(w, 0xD0000C00);
  hynSendReg(w, 0xD0000100);
}

bool hyn66xxReadInfo(TwoWire& w, HynInfo* info) {
  hyn66xxNormalMode(w);
  uint8_t buf[kCst66xxInfoLen];
  for (uint8_t attempt = 0; attempt < 4; attempt++) {
    if (hynReadReg(w, 0xD0030000, buf, sizeof buf) && parseCst66xxInfo(buf, sizeof buf, info)) return true;
    delay(1);
    hynSendReg(w, 0xD0000400);
  }
  return false;
}
