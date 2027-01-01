---
title: Collect useful support evidence
feature: diagnostic-logs
---

# Collect useful support evidence

Start with the exact image and symptom. A short reproducible report with the
right status is often more useful than a large unreviewed log.

## Applies to

Heltec V3/V4 observer and repeater reporting paths, source-checked against
`offband-v1.6.0-beta1` and current source. Command availability and USB logging
depend on image and build options. The `[WIFI]` lines were checked in a serial
capture from a Heltec V4 Wi-Fi telemetry repeater. The rest of this guide was
checked against the source only. Use controls present in your installed image;
other diagnostic surfaces may require a different build.

## Before you start

Record board/revision, complete image name, Offband version/channel, app version,
power source and approximate time of the problem. Describe what you expected,
what happened and the smallest steps that reproduce it. Record whether there was
a recent update or configuration change.

Logs can contain credentials, network names, coordinates, public keys and device
identifiers. Automated redaction catches known forms; it cannot guarantee that
arbitrary output is safe to publish. Plan to review the file yourself.

## Steps

### 1. Collect the right status surface

For a WiFi observer, send these one at a time in its reserved `_sys @ <8hex>`
channel, then redact identifying values from the replies:

```text
wifi status
mqtt status
```

Use `mqtt view <slot>` only for a slot relevant to the problem. Its password
display is redacted, but other fields can still identify you. On observer builds
with capture-log support, this additional status is available:

```text
caplog status
```

An unknown reply is evidence about the image's capabilities, not a reason to
try filesystem or reset commands. Repeater serial/admin commands are a different
surface. Do not paste them into an observer channel. Do not run commands that
return passwords or secrets while capturing.

### 2. Capture serial output only when that surface is available

Use the source archive matching your firmware, or a maintainer-supplied matching
copy of the capture tools. Keep both `scripts/_cap_serial.py` and
`scripts/log_redact.py` in the same directory; the capture script imports the
redaction helper. Downloading `_cap_serial.py` alone is not sufficient.

Install Python 3 and the capture tool's `pyserial` dependency in a local virtual
environment if needed. From the source directory, with only the intended radio
selected, run:

```text
python scripts/_cap_serial.py --port <serial-port>
```

Replace `<serial-port>` with the device's actual OS port. Close other programs
holding that port. The default rate is 115200; use a different rate only when
the image's instructions require it. Reproduce the problem once and press Ctrl-C.
The tool prints the resulting timestamped log filename. It reads output; it is
not the observer's WiFi/MQTT text-management console.

Opening serial can affect USB/reset behavior on some boards. If that would
disrupt a deployment, agree on the capture method with support first. Do not
enable `--no-redact`, add secret-returning commands, or wire a raw UART mirror
as a routine workaround. Some native-USB early boot output is unavailable after
the port opens.

#### Wi-Fi lines on a Wi-Fi telemetry repeater

A Heltec V4 repeater built with Wi-Fi telemetry prints one `[WIFI]` line for every
station Wi-Fi event. It does this on every such image, with nothing to turn on.
Include these lines when a report involves Wi-Fi, dropped telemetry or a restart.

The lines appear on the USB console. While capture is on (`caplog start`), they
are also saved in the capture log, so they are in a `caplog` download and are sent
by `caplog forward`. A line is logged on the repeater's main loop, usually within
a few milliseconds of its event. If it was held back for longer than 50 ms, it
ends with `(queued <ms>ms)`, meaning the event happened that long before the
line's timestamp.

| Line | Meaning |
|---|---|
| `[WIFI] begin` / `[WIFI] end` | The repeater started or ended a Wi-Fi session. `from=` is a code address a maintainer can match to the image. |
| `[WIFI] assoc rssi=-60` | Joined the access point, at that signal strength in dBm. |
| `[WIFI] got_ip` / `lost_ip` | The network address was assigned or released. |
| `[WIFI] disconnected reason=8(ASSOC_LEAVE)` | The station left the access point, with the standard reason code and its name. |

Each line also carries elapsed times (`since_begin=`, `since_end=`, `since_assoc=`)
and two counts: `joins=` sessions so far and `short=` sessions shorter than 2 s.

How to read them:

- **A normal burst-mode cycle** is one `begin`, one `assoc`, one `end` and one
  `disconnected` every few minutes, with the session lasting several seconds.
- **The repeater ended the session itself** when `disconnected` shows a small
  `since_end=`, a few hundred milliseconds or less. That is the expected way a
  cycle ends.
- **The access point or the radio link ended it** when `disconnected` arrives
  with `since_end=none` or a large `since_end=`. Reason codes such as
  `BEACON_TIMEOUT` or `4WAY_HANDSHAKE_TIMEOUT` are worth reporting.
- **A climbing `short=` count** means sessions keep ending within 2 s of joining.
  Report it with the capture.
- **Lines starting `[mqtt]`, `[broker]` or `[rot]`** come from the extra broker
  connections. They appear only while the repeater is in persistent Wi-Fi mode
  (`wifi persistent`). In burst mode the repeater does not open those
  connections, because a burst session ends before a secure connection can be
  set up. Mesh packets heard in burst mode wait in the repeater's queue and are
  sent once persistent mode is on; if the queue fills first, the oldest are
  dropped.

#### What is on the I2C bus (ESP32 boards)

When a report involves a sensor, battery gauge or clock the radio does not see,
type `i2cscan` at the USB serial console. The reply lists the addresses that
answered, for example `i2cscan: 1 found: 0x36`, or
`i2cscan: no device responded (0x08-0x77)`. It works only at the USB serial
console, not remotely; nRF52 boards reply that it is not available.

#### After an unexpected restart (nRF52 boards)

An nRF52 board keeps the end of its log in memory that survives a restart. This
covers a watchdog reset, a crash, the reset button and a restart command. After
such a restart, the new boot prints the previous boot's record on the USB console,
between these two lines:

```text
=== CRASH LOG FROM PREVIOUS BOOT (retained RAM survived) ===
=== END CRASH LOG ======================================
```

It also prints it once more, marked `deferred re-dump for late serial connect`,
when a capture is connected at least 5 seconds into the boot. So you can plug in
and start a capture after finding a board that restarted, and still get the
record. Include the whole block in your report. The last lines before the
restart are usually the most useful part.

The record does not survive a power loss. After the battery runs flat, the board
is switched off, or the supply is unplugged with no battery, the boot prints
`[CrashLog] fresh boot; no previous-boot log to recover.` instead.

On some boards the `[reset]` line still reads `reason=Not available`. The
`[SafeBoot] RESETREAS=` line printed on the same boot shows the chip's own record
of the cause: `0x00000002` is the watchdog and `0x00000001` is the reset pin.

This needs an image that includes the fix from #378. Earlier nRF52 images
printed the "fresh boot" line after every restart. It was checked with forced
watchdog resets on a Seeed MeshTracker X1. On other nRF52 boards it is
source-checked only.

### 3. Review and share the smallest useful report

Open the saved file before sending it. Remove any remaining credentials, network
details, location and identifying values you do not intend to disclose. Include
the symptom, versions, reproduction steps and relevant redacted status alongside
the log. Share it through the agreed support route rather than assuming a public
issue is an appropriate place for the full capture.

## Check it worked

Confirm the file is nonempty and covers the problem time, includes the relevant
state/error, and has been reviewed for private information. A file containing
only a restart banner may show a capture-induced reset rather than the original
fault. Tell support if the capture changed the symptom.

## Troubleshooting

| Symptom | Next check |
|---|---|
| `log_redact` import fails | Restore the helper beside the capture script from the same source revision. |
| `serial` import fails | Install `pyserial` into the Python environment running the tool. |
| Port busy or wrong device | Close other serial users and identify the correct OS port explicitly. |
| Empty capture | Check cable, interface, build logging and whether opening the port restarted the radio. |
| Problem only occurs unattended | Provide time/power/network context; do not repeatedly reconfigure the node to manufacture a log. |

## Limits and recovery

Collecting evidence does not repair a fault or prove a hardware diagnosis.
Stop capture normally and reconnect the app if needed. Do not erase identity,
change boot flags or perform a factory reset just to obtain logs. If recovery
is needed, preserve this evidence and follow [power and recovery](power-and-recovery.md).

[Back to the manual](../index.md).
