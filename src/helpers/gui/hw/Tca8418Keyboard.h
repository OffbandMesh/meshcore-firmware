#pragma once

// The T-Deck Pro keyboard (Epic C #2098, C1 #2149): a TI TCA8418 at 0x34 on
// the board I2C bus, scanning the 4x10 key matrix, with its interrupt line
// on PIN_KEYBOARD_INT and the key backlight on PIN_KEYBOARD_LED. Our own
// code, from the datasheet (TI SCPS215G); what the keys type is in the pure
// layer, ../TdeckProKeys.h.
//
// The same shape as TDeckKeyboard, so the GUI's key path takes either.

#include <stdint.h>

#include <Wire.h>

#include "../../ui/I2cPresence.h"
#include "../TdeckProKeys.h"

class Tca8418Keyboard {
public:
  // int_pin and led_pin may be -1 for none. Without an interrupt line the
  // chip is polled every kSafetyPollMs.
  Tca8418Keyboard(TwoWire& wire, int int_pin, int led_pin) : _wire(wire), _int_pin(int_pin), _led_pin(led_pin) {}

  // Finds the chip, puts the 4x10 matrix in key-scan mode, empties its FIFO.
  bool begin();
  bool present() const { return _presence.present(); }
  // While absent: begin() again, every 2 s. True when it answered.
  bool retry(uint32_t now) { return _presence.due(now) && begin(); }

  // Takes what the chip's FIFO holds into a queue. Cheap when the interrupt
  // line is idle, so it can be called on every pass of an e-paper refresh.
  void service();

  // Whether a key event waits to be read, and when the oldest was taken.
  bool waiting(uint32_t* at) const { return present() && _queue.front(nullptr, at); }

  // The next key byte, or 0 when none is waiting. *repeat says it is a held
  // Backspace's repeat rather than a press; *tapped_shift that a tapped
  // Shift applied to it (ProKeyOut).
  uint8_t read(bool* repeat = nullptr, bool* tapped_shift = nullptr);
  // For the byte read() last returned: the character it replaces (a held
  // key's symbol standing in for the letter its press typed), or 0.
  uint8_t replaces() const { return _replaces; }

  // The Display › Keyboard settings (#2860). Either takes effect at once; the
  // chip always reports its matrix, so there is no mode to change.
  void configure(bool sticky, bool hold_symbols) {
    _state.setSticky(sticky);
    _state.setHoldSymbols(hold_symbols);
  }
  // The modifiers waiting for the next key, as latchBits() has them.
  uint8_t latched() const { return _state.latched(); }

  // The keys' backlight: lit for any duty above 0. The LED is on a plain
  // GPIO, so there's no brightness.
  bool setBacklight(uint8_t duty);

  struct Stats {
    uint32_t events;       // FIFO bytes taken
    uint32_t overflows;    // the chip's FIFO filled and lost an event
    uint32_t dropped;      // our own queue was full
    uint32_t bus_errors;
    uint32_t int_missed;   // the safety poll found events with INT idle
  };
  Stats takeStats();

  // The safety poll, for an interrupt line that never goes low.
  static constexpr uint32_t kSafetyPollMs = 100;

private:
  bool readReg(uint8_t reg, uint8_t* v);
  bool writeReg(uint8_t reg, uint8_t v);
  bool setUp();   // begin(), once the chip has answered
  void busError();

  TwoWire& _wire;
  int _int_pin, _led_pin;
  I2cPresence _presence{offband::gui::kTca8418Addr};
  bool _overflow_pending = false;
  uint8_t _bus_fail_run = 0;
  uint8_t _replaces = 0;
  uint32_t _last_poll = 0;
  uint32_t _quiet_at = 0;   // when the chip last had nothing waiting (ProKeyQueue)
  offband::gui::ProKeyQueue _queue;
  offband::gui::ProKeyState _state;
  Stats _stats = {};
  uint32_t _dropped_seen = 0;
};
