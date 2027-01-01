# nRF52 storage: stop corruption, stop silent loss (#2063)

Status: approved by the owner 2026-12-31.

## Purpose

An nRF52 board can corrupt its own settings storage while it runs, and the next boot then erases the node identity, settings and pairings without a word. This was captured on a GAT562 30S on 2026-12-31: [evidence](https://github.com/OffbandMesh/meshcore-firmware/issues/2063#issuecomment-8257703530). It blocks the 30S battery run (#2936).

## What we know

- **Measured:** one Bluetooth pairing, made while the board was already writing to flash, ended with LittleFS marking blocks bad and its superblock unwritable. All 64 flash operations in that capture reported success.
- **Read in the code:** `InternalFS` (identity, settings, pairings) and `ExtraFS` (contacts, channels) each have their own lock. Both write through one 4 KB page buffer and one completion signal in the framework's `flash_nrf5x.c`, which has no lock. Pairing keys are saved from the Bluetooth callback task; contacts and settings are saved from the main loop.
- **Read in the code:** `flash_cache_flush()` ignores a failed erase or write and discards the data.
- **Read in the code:** `InternalFS.begin()` and `ExtraFS.begin()` erase their whole region when a mount fails.
- **Hypothesis:** the missing lock causes the corruption. Task 1 has to show it before the fix goes in.
- **Unknown:** which code was writing before the pairing began, and whether the missing lock also caused the November loss on the T096.

## Approach

Every flash access from both filesystems goes through four framework functions: read, write, flush and erase. The linker's `--wrap` option can redirect them, plus the completion callback, to a driver in our own source. That covers every nRF52 role and board and leaves the pinned framework and CustomLFS untouched.

Rejected:
- **Locking in our own code around saves.** It can't cover pairing keys, which the framework saves itself.
- **Another fork of the framework.** It works, but adds a second repository to maintain for one file.

## Tasks

### 1. A test that shows the fault

A PC-side test runs the framework's current driver logic with simulated flash. It pauses one writer partway through a page and lets the other writer in, at each point where the real driver waits. It then checks that both writers' data is intact.

- [x] The test fails on the current logic, and the failure is recorded
- [x] A single writer passes on the current logic, so the test isn't failing for another reason

Result, 2026-12-31: a pairing was tried at each of the 15 points where the contacts save waits. 9 of them left the settings storage unmountable with its first page blank, which is the state the 30S was found in. In 3 of them the firmware was told a save had worked when the data was gone. One writer alone lost nothing.

If two writers can't break the current logic, the hypothesis is wrong. Work stops there and comes back to the owner.

### 2. The locked driver

One lock covers each whole read, write, flush and erase, including the wait for the flash to finish. Any leftover completion signal is cleared before an operation starts.

- [x] The test from Task 1 passes
- [x] A build check fails if an nRF52 image still links the old functions
- [x] RAM and flash use compared before and after
- [x] Page erases counted with two writers active, so the lock doesn't add needless flash wear

Result, 2026-12-31: nothing is lost at any of the 15 arrival times, and no two flash operations overlap. Page erases go from 5 with one writer to at most 6 with two. The 30S Bluetooth companion grows by 152 bytes of RAM and 192 bytes of flash. `check_symbol_presence.py` accepts the new image and rejects one built without the change.

### 3. Failed writes are reported

A failed flush keeps the data in memory, retries on the next write or flush, and records the failure. `savePrefs()` returns false when its data didn't reach flash, and the set-PIN command answers with an error instead of OK.

- [x] Tests cover a failed erase, a failed write, a busy flash, and recovery after each
- [x] The failure appears in the log
- [x] A successful save still answers OK (set PIN on the 30S, Task 5)

Result, 2026-12-31: all 7 fault tests pass. A failed page stays in memory and is retried at most every 5 seconds, so dead flash can't hold the main loop until the watchdog resets the board.

### 4. Unreadable storage is not erased silently

- Completely blank storage is a new board. It is formatted as today.
- Storage that holds data but won't mount is left untouched. The board starts with a temporary identity, saves nothing, and says so on its screen and in the log.
- Only a deliberate command erases it.

- [x] Tests cover blank, healthy, and damaged storage
- [x] The 30S case is one of them: first page blank, other pages full
- [x] Both filesystems follow the same rule, in every nRF52 role (tests pass for both, and for the external chip some boards use; companion, repeater, room server, sensor, terminal chat and KISS modem all build)

Result, 2026-12-31: all 6 storage tests pass. The rule sits on the LittleFS calls themselves, so it also covers the Bluetooth library's own start of the settings storage.

### 5. Hardware check on the 30S

- [x] Back up the kit first
- [x] Repeated pairings while contacts are being saved, with no storage errors
- [x] The pairing and the PIN both survive a restart
- [x] A forced mount failure leaves the storage untouched
- [x] The same pairing check on one other nRF52 board (SenseCAP T1000-E)

Result so far, 2026-12-31: 10 of 10 pairings worked, each timed to finish near a contacts save (1.31 s before to 0.52 s after). No storage error was logged, and the pairing, PIN, node name and last contact change survived a restart. The firmware doesn't log when a save starts, so the overlap is inferred from the timing.

On the T1000-E, 20 of 20 pairings worked, and all 350 contacts survived both restarts. One save of 350 contacts holds the main loop for 5.6 to 5.8 s with the fix and 5.8 to 6.0 s without it, so the fix doesn't slow it down. Once, during a pairing, a heartbeat came about 11 s late; the cause isn't known. Shortening contacts saves is separate work (#2323).

Forced failure on the 30S, 2026-12-31 and 2027-01-01: the first page of the settings storage was erased, which leaves it unmountable with data in a later page. The fix then started the board with a temporary identity, showed the error on the screen and logged it. Each restart gave a new temporary identity. A new PIN was refused with an error. After several restarts, one pairing and that refused save, the settings storage (0xED000 to 0xF4000) and the contacts storage (0xD4000 to 0xED000) were byte for byte the same as right after the damage.

Found in that test: while the settings storage is unreadable, a computer that paired could not reconnect once the first connection ended. The likely reason is that the board can't save the pairing key.

`erase` in CLI Rescue then cleared it. The board kept refusing saves until it was restarted, and came up with no storage error and a new identity. A new pairing, a saved PIN and that identity all survived another restart. Between the erase and the restart, the log still said the storage was "left as found". That was corrected after this run: it now says the storage was erased and asks for a restart. A PC-side test covers the new line; it hasn't been seen on a board.

## Not covered

- **Power loss between erasing a page and writing it back.** Both superblock copies share the first page, so this can still lose the storage. Task 4 stops the data that is left from being erased. Low-voltage writes are #591.
- **Repairing storage that is already damaged.** Restoring from a backup is separate work.
- **Companion settings that answer with a value instead of OK.** Offband's own frames (0xC5 device settings and the receive amplifier switch) reply with the value now in use, so a failed save isn't reported to the client. It still shows in the log. Reporting it needs a new error code that the client understands.

## Delivery

One Epic, one branch, one PR. Tasks 1 and 2 are separate commits. Tasks 3 and 4 share one, because they change the same functions and were built and tested together. Each flash of a board is its own approval.

## Owner decisions

- **2026-12-31:** a board whose storage holds data it can't read starts with a temporary identity and saves nothing. The alternative, keeping the radio off, was not chosen: it would take a remote repeater off the air until someone visits it.
- **2027-01-01:** the same rule covers data left by other firmware. The board refuses to save over it until someone erases it. Some boards moving to Offband will need that erase first.
- **2027-01-01:** the wording is approved: the node name `Storage error` plus four characters, and the startup screen's `STORAGE ERROR`, `Temporary identity` or `Contacts unreadable`, and `Changes not saved`.
