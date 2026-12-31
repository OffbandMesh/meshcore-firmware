#pragma once

#include "sim_rtos.h"
#include "common_func.h"

// flash_nrf5x.c reads flash through a plain pointer. These send those reads to the
// simulated flash without editing the framework's file.
#define memcpy(dst, src, len) sim_memcpy((dst), (src), (len))
#define memcmp(a, b, len) sim_memcmp((a), (b), (len))

// The framework declares `extern uint32_t __flash_arduino_start[]` and uses only its
// address. Expanding it to a call lets that address be the board's 0x26000.
#define __flash_arduino_start (*sim_flash_arduino_start())
