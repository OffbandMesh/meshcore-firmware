---
title: Understand low-power boot and recovery
feature: safeboot
---

# Understand low-power boot and recovery

A quiet radio is not always a failed flash. SafeBoot can deliberately delay
startup when power is too low. Update rollback is a different mechanism and
must not be treated as an undo button for every flashing problem.

## Applies to

This bounded guide covers SafeBoot and ESP32 boot-safety source paths used by
Heltec V3/V4 companion-observer and repeater images. Source was checked in
`offband-v1.6.0-beta1` and current firmware. SafeBoot is conditional on platform,
battery sensing and build flags; it is not a universal board-support declaration.
One board is named below because it has SafeBoot turned off: the LilyGo T-Beam 1W.
No low-voltage, OTA failure or recovery trial was performed for this guide.

## Before you start

Identify the image, version, hardware revision, power source and recent action
(normal restart, USB update, OTA update or erase). Preserve the node identity
and settings if accessible. Do not intentionally flatten a battery or repeatedly
force startup to test this page. Use the board and battery manufacturer's supported
power/charging arrangements; firmware does not make an unsuitable supply safe.

## Steps

### 1. Check the power situation first

If a battery-powered node repeatedly tries to start, becomes quiet after a power
loss, or fails after poor solar conditions, restore a suitable power source and
allow it time to recover. Repeated manual resets can obscure the cause.

SafeBoot runs early, before normal high-current initialization. With a supported
battery measurement it can return to sleep instead of completing startup. It uses
thresholds, hysteresis, retry backoff and a cooldown after unclean resets. Build
defaults are not a measurement or guarantee for your particular battery/board.

**The LilyGo T-Beam 1W has SafeBoot turned off.** Its battery thresholds have not
been checked against a meter on a real unit, so its images ship without SafeBoot
and with no firmware low-voltage cutoff. A T-Beam 1W keeps running until its
battery or its battery protection stops it. If you leave one on battery
unattended, use a pack with its own protection circuit.

### 2. Look for evidence rather than assuming corruption

If your build exposes the relevant boot log, look for `[SafeBoot]` entries
describing a stable voltage and continuation, or a below-threshold reading and
sleep interval. See [support logs](support-logs.md). This early output may not
reach USB on a native-USB board; absence of a visible line does not prove SafeBoot
was disabled or that the board is dead.

If an nRF52 board restarted without losing power, its next boot reprints the
previous boot's log. See [after an unexpected restart](support-logs.md#after-an-unexpected-restart-nrf52-boards).
Capture that before you reset it again.

A zero/unavailable battery reading can cause the implementation to continue
boot rather than sleep. In builds after `offband-v1.6.0-beta1` this covers any
reading below 1000 mV, on every board: no cell that low can be running the radio,
so such a reading means the measurement is missing, not that the battery is flat,
and the log says `below 1000 so taken as no reading -- continuing boot`. Do not use
that behavior to infer battery health. SafeBoot behavior on USB power can differ
from battery-only operation.

### 3. Separate power guard from update rollback

ESP32 boot-safety code can validate a running OTA image and restore a previous
partition after certain unvalidated boots, where a compatible bootloader and
partition layout support it. It is not a backup of all identity/configuration,
does not guarantee recovery from an erased device, and does not prove radio,
broker or every application function is healthy.

On an ESP32 **repeater**, in builds after `offband-v1.7.1`, a new image installed
by OTA counts as unconfirmed until it has run for 60 seconds. If it crashes, hangs,
is reset or loses power before then, the bootloader starts the previous image at the
next boot. Earlier builds confirmed every image as soon as it started, so the
bootloader never rolled one back. Room server and sensor builds still confirm a new
image at startup, and a USB flash is never rolled back.

If the radio seems to return to an older version after an OTA update, record the
before/after versions and `[SAFETY]` evidence before trying again. Do not assume
repeated resets or a full erase are the correct next step. This guide does not
provide a universal recovery command or button for all image/bootloader combinations.

### 4. If an nRF52 radio is named "Storage error"

This applies to nRF52 boards, in builds after `offband-v1.7.1`. Earlier builds erased
storage they couldn't read and started as a new node without saying so.

A node named `Storage error` followed by four characters found data in its settings
storage that it couldn't read. It left that data alone and is running on a temporary
identity with default settings. **Nothing you change is saved.** Most commands that save a
setting answer with an error, but Offband's own companion settings, such as the display mode
and tunes, don't yet say so. A companion with a screen also shows `STORAGE ERROR` at
startup, for at least five seconds. Bluetooth pairings aren't saved either, so you may
have to remove the radio from your phone and pair again each time you connect.

This can also happen when you first install Offband over other firmware, if that firmware
left data Offband can't read. Erase it only if you don't need it.

If the startup screen says `Contacts unreadable`, the identity and settings are fine.
Only contacts and channels are affected, and changes to them aren't saved.

- To try to recover the old identity or settings, don't erase anything. Ask for support
  first and say what the radio was doing before it happened.
- To start over, connect over USB, send the `erase` command and restart the radio. On a
  companion the command is in CLI Rescue. To open it on a companion with a joystick, press
  reset, push the joystick in when `STORAGE ERROR` appears, and hold it until the screen
  says `Rescue mode: USB`. Erasing deletes the identity, settings, contacts, channels and
  Bluetooth pairings, and others will see a new node.

## Check it worked

After power is restored, verify normal boot and the expected version, then check
the intended role's actual operation: app connectivity for a companion, WiFi and
broker state for an observer, or expected repeater behavior. A lit display or a
boot-validation log alone does not establish a complete functional recovery.

## Troubleshooting

| Observation | What to preserve/check |
|---|---|
| Low-power sleep repeats | Supply, battery condition and build-specific sensing; include the reported thresholds/readings if available. |
| No USB boot output | Correct USB interface and logging availability; very early logs may be inaccessible there. |
| Version reverted after OTA | Both image versions and safety/boot evidence, including the exact update method. |
| No boot after USB flash | Correct board, merged/app-only file and release-specific procedure. |

## Limits and recovery

SafeBoot policy is built into the image; this guide does not prescribe changing
voltage thresholds to force a weak node to run. Wake behavior and sensing differ
by board, so apart from unreadable storage (step 4), nRF52 recovery is outside this
ESP32-focused guide.

Before a destructive recovery, request support with the collected evidence and
confirm the exact image and procedure. A full erase can destroy identity and
configuration and cannot be undone by OTA rollback. If a reflash is advised,
follow [installation versus update](install-update.md), not an assumed universal
offset or erase command.

[Back to the manual](../index.md).
