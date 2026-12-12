# Every reset leaves a trace that survives it

Feature [#2262](https://github.com/OffbandMesh/meshcore-firmware/issues/2262). First Epic: [#2263](https://github.com/OffbandMesh/meshcore-firmware/issues/2263) (ESP32).
Plan of record. Owner agreed 2026-11-24.

## Why

The R8 GUI bench unit reset eight times on battery on 2026-11-23 and left nothing usable
([#2165](https://github.com/OffbandMesh/meshcore-firmware/issues/2165)): five
interrupt-watchdog resets and three brown-outs. None of them printed a panic, a backtrace or a
reason.

The saved PC was the call from `panicHandler` (IRAM) into `panic_handler`, which this
framework keeps in flash. So the chip could not run any reporting code at the moment of
failure.

The diagnostics that should have covered this exist, but none was wired for it:

| Piece | State on 2026-11-24 |
|---|---|
| Loop-phase word (`loopPhaseSet`) | No caller anywhere. It points into RAM a reset wipes. |
| Sub-loop marks (`subloopMark`) | Ordinary RAM. Printed only on the observer's live heartbeat. |
| Panic record ([#1730](https://github.com/OffbandMesh/meshcore-firmware/issues/1730)) | Enabled on the two T-Deck envs only. It hooks `esp_panic_handler`, which runs after the flash-resident code, so this failure would have stopped before it too. |
| Watchdog | Gives CrashLog nothing when it fires. |
| CrashLog retained ring | Holds CrashLog's own lines and the ESP-IDF log, not the main log. Its tail is the start of the boot. |

## The principle

A record that has to be written at the moment of failure is lost exactly when the failure is
worst: when the flash or PSRAM bus is wedged, or the supply is collapsing. So the trace is
written **continuously, before any failure**. Each step of work updates it as it starts and
ends, so at any instant it already says what each core is doing. The reset only has to leave
it alone.

## What survives which reset (ESP32-S3, measured)

From the 2026-11-23 capture of the R8 GUI board, through the UART0 log mirror
[verified: capture log]:

| Reset | RTC `RTC_NOINIT` memory |
|---|---|
| `TG1WDT_SYS_RST` (interrupt watchdog) | survived, 5 of 5 |
| `BROWNOUT_RST` | survived, 3 of 3 |
| `POWERON` | cleared |

The other chips (classic ESP32, C3, C6) are not measured. The integration Epic measures them.
Until then the report says what it found, never what it assumes.

## Design

### 1. The record (`src/helpers/diagnostics/ResetTrace.{h,cpp}`)

It lives in RTC `RTC_NOINIT` memory on ESP32. On a host build it is plain static storage, so
the tests exercise the same code.

```
struct ResetTraceCore { uint8_t activity; uint8_t depth; uint16_t arg; uint32_t since_ms; };
struct ResetTraceRecord {
  uint32_t magic;        // 'RTRC'
  uint32_t boot;         // CrashLog boot count of the boot that wrote it
  uint32_t check;        // ~magic ^ boot: a header written by this code, not power-up noise
  uint32_t uptime_s;     // refreshed once a second from crashLogStandardTick
  uint16_t vbat_mv;      // refreshed every 30 s from the board
  uint8_t  flags;        // bit 0: task watchdog fired (IDF 5 hook)
  uint8_t  cores;        // number of core slots in use
  ResetTraceCore core[2];
};
```

- **No CRC over the live fields.** They change constantly, so a CRC would be stale whenever the
  failure lands between a store and its CRC update. That is the one moment that matters.
  Validity is the header check word plus a range check on every field. An activity enum out
  of range, or a depth over the limit, marks the record corrupt and the report says so.
- **One slot per core**, indexed by `xPortGetCoreID()`. The interrupt watchdog names a core,
  and the two cores do different work: the loop on core 1, the BLE host on core 0.

### 2. Activity markers

`ResetTraceScope scope(Activity::FlashWrite, FileId::Contacts);` sets the slot on entry and
restores the previous activity on exit. Nesting depth is capped at 4, and an exit without an
entry is harmless.

The cost is a handful of RTC stores, with no lock. Tasks sharing a core can interleave scopes;
the report is still the last thing that core started, which is what's needed.

Sites in Epic #2263:
- the companion and repeater main-loop stages, at the existing `subloopMark` calls
- flash writes: prefs, contacts, channels, the NVS boot counter
- TF-card mount and writes (`GuiSd`)
- LoRa transmit start and end (`RadioLibWrapper`)
- BLE notify

### 3. Watchdogs and panics

- **Interrupt watchdog and brown-out:** nothing runs at the failure. The pre-written record is
  the trace. This is the case #2165 hit.
- **Task watchdog:**
  - On IDF 4.4, which is what ships today, it panics through `esp_panic_handler`. The panic
    record's reason string says "Task watchdog got triggered", and the activity record says
    what the loop was doing.
  - On IDF 5 (after [#2198](https://github.com/OffbandMesh/meshcore-firmware/issues/2198)),
    `esp_task_wdt_isr_user_handler` also sets the record's flag. IDF 4.4 has no such hook
    [verified: absent from its `esp_task_wdt.h`].
- **Panic record on every Xtensa ESP32 env:** `-D OFFBAND_PANIC_RECORD` and
  `-Wl,--wrap=esp_panic_handler` move into `[esp32_base]`, and `panicRecordReport()` moves
  into the shared boot path.
  - RISC-V parts (C3/C6) don't get it. Their `[reset]` line says `panic-record: n/a (riscv)`.
- **Panic code in IRAM** (`CONFIG_ESP_PANIC_HANDLER_IRAM`) would let a backtrace print even
  with the flash bus wedged. It needs a custom sdkconfig, which the prebuilt Arduino framework
  can't take. It belongs to #2198, not this Feature.

### 4. The boot report

This is the first line after `crashLogBegin()`, in every build and every role. It is written
through `crashLogf`, so it reaches the UART mirror, the retained ring, the TF-card boot record
(#2165) and Settings > Debug:

```
[reset] reason=INT_WDT boot=180 prev_boot=179 up=821s vbat=3788mV twdt=0 c0=BLE_NOTIFY(0)+12ms c1=FLASH_WRITE(contacts)+2071ms
[reset] reason=POWERON no record (power was off)
[reset] reason=INT_WDT record from an older boot (prev_boot=176, expected 179)
[reset] reason=SW record corrupt (activity=212 out of range)
```

### 5. Proof

- **Host tests (`test/test_reset_trace`), in CI:**
  - codec round trip
  - header check rejects garbage
  - wrong boot reported as older
  - power-on reports no record
  - every activity name renders
  - nested scopes restore the outer activity
  - unbalanced exit is harmless
  
  Each check has a negative test that fails when the check is removed.
- **Forced-crash sequence (bench only)**, changed from the CLI command first planned. That
  command was planned as `crash intwdt|twdt|panic`. Changed during #2268: a BLE companion
  takes only framed client commands, so a text command would have needed a client change
  just to run the bench proof.

  Instead, `-D OFFBAND_DIAG_FORCED_CRASH`, set on the bench command line for one flash,
  makes the board reset itself once per kind, 20 s after each boot:
  1. an interrupt watchdog, by disabling interrupts and spinning
  2. a task watchdog, by spinning with interrupts on
  3. a panic, by a null write

  Then it prints `[forced] sequence complete`. A step counter in RTC memory carries it across
  the resets, and a power cycle restarts it. Each step runs inside
  `ResetTraceScope(FORCED_CRASH, step)`, so each next boot must name it. Nobody has to touch
  the board, and the rig captures every line.

  Two guards keep it out of shipped images:
  - the source `#error`s without the diag boot beacon
  - `scripts/check_forced_crash_absent.py`, which has positive and negative tests and runs in
    config-lint, fails any `platformio.ini` or workflow that sets it, diag ones included
- **CI check (second Epic):** a `scripts/check_reset_trace.py` invariant fails any ESP32 env
  without the panic-record flags, or any role `main.cpp` without the boot report. It has
  positive and negative tests, and `ci-green` depends on it.

## Epics, in order

1. **#2263 ESP32 reset trace.** Record, markers, panic record everywhere, boot report,
   forced-crash command, host tests. Tasks: #2264 plan, #2265 record + report, #2266 markers,
   #2267 watchdog + panic record, #2268 forced-crash command, #2269 TESTING, #2270
   push/PR/merge.
2. **CI invariant.** Every env carries the crash path.
3. **nRF52 equivalent.** `.noinit` record, the hard-fault handler stamping it, the same
   `[reset]` line.
4. **Integration testing.** A forced-crash bench check per board family:
   - native-USB S3
   - S3 behind a UART bridge
   - classic ESP32
   - C3/C6
   - nRF52

   Plus RTC survival measured per chip.

## Failure modes this plan accepts, stated

- A record written by a boot that died before `ResetTrace` initialized is from an older boot.
  The report says so rather than presenting it as the last boot.
- Two tasks on one core can interleave scopes. The slot holds the most recent start, not a
  stack per task.
- A power-on reset clears everything. That is reported, not hidden.
