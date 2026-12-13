#pragma once

// Where a crash happened, carried across the reset into the log (#1730).
//
// A tester with no serial console can only hand over what reaches the SD card,
// and a panic prints its registers and backtrace to the console alone. So the
// panic handler is wrapped (-Wl,--wrap=esp_panic_handler): before ESP-IDF's
// own handler runs, the faulting PC, the exception cause and address, and up
// to 16 backtrace frames go to RTC memory, which survives the panic reset.
// On the next boot panicRecordReport() writes them as one "[panic]" line,
// which the diag build copies to the card. Decode it against the exact image:
//
//   xtensa-esp32s3-elf-addr2line -pfiaC -e firmware.elf 0x4200abcd 0x...
//
// Every ESP32 build since #2267: [esp32_base] sets OFFBAND_PANIC_RECORD and
// the linker wrap. It was the two T-Deck envs only, so the R8 that reset on
// 2026-11-23 had none. Xtensa parts record the PC and backtrace; RISC-V parts
// (C3) only mark the reset trace that the panic path ran. Elsewhere both
// calls compile to nothing.

#include <stdint.h>

namespace offband {

// Writes the record left by the last panic through crashLogf, once, then
// clears it. Called from the shared boot path (crashLogStandardInit and the
// observer's begin), right after the [reset] line (#2267).
void panicRecordReport();

// The [panic] line this boot printed, "" if none. The GUI re-logs it into
// MeshLog once capture is on, so the SD diag log keeps it.
const char* panicRecordLine();

// True where the record walks frames (Xtensa with OFFBAND_PANIC_RECORD).
bool panicRecordWalks();

// True where a panic leaves a record at all (Xtensa with OFFBAND_PANIC_RECORD,
// on either Arduino core); RISC-V marks only that the panic path ran.
bool panicRecordKept();

// What panicRecordReport() reported this boot: false if there was no
// plausible record. For the forced-crash bench check (#2268, #2355).
bool panicRecordReported(uint32_t* pc, bool* corrupt, bool* has_reason);

// Bench builds only (OFFBAND_DIAG_FORCED_CRASH), a no-op otherwise: the next
// panic's walk is handed the bad stack pointer the WR8 crashed with instead
// of the frame's own. mode 1 keeps the sanity test, mode 2 bypasses it so the
// walk faults inside the handler (#2355). The frame itself is not touched,
// so ESP-IDF's own printout stays real.
void panicRecordInjectBadSp(uint8_t mode);

}  // namespace offband
