#pragma once

// The Hynitron cst66xx's I2C transfers, for its driver (B2, #2109). Register
// addresses are 4 bytes and go on the wire big-endian. Our own code: the
// register sequences are the chip's (see ../HynInfo.h).

#include <stddef.h>
#include <stdint.h>

#include <Wire.h>

#include "../HynInfo.h"

// Holds `rst` low for 10 ms, then waits 50 ms for the controller to boot.
// Nothing happens if `rst` is negative.
void hynReset(int rst);

// Writes a register address (and nothing else). `stop` false leaves the bus
// held for a read after a repeated start.
bool hynSendReg(TwoWire& w, uint32_t reg, bool stop = true);

// Writes the register address, then reads `len` bytes after a repeated start.
bool hynReadReg(TwoWire& w, uint32_t reg, uint8_t* buf, size_t len);

// Reads `len` more bytes in a transaction of their own, as the chip expects
// for the rest of a report.
bool hynReadMore(TwoWire& w, uint8_t* buf, size_t len);

// Normal mode: the low-power I2C wake twice, then the mode writes.
void hyn66xxNormalMode(TwoWire& w);

// Puts the chip in normal mode and reads its info block, up to 4 tries. True
// when a block parsed.
bool hyn66xxReadInfo(TwoWire& w, offband::gui::HynInfo* info);
