---
title: Use your Wio Tracker L1 Pro 1W
feature: wio-tracker-l1-1w
---

# Use your Wio Tracker L1 Pro 1W

The Seeed Wio Tracker L1 Pro 1W pairs the Wio Tracker L1's nRF52840 with a Wio-SX1262-1W
radio module: an SX1262 followed by a 1 W amplifier. It needs its own Offband image.
This page covers which image to install, what its TX power setting does, how to read and
type on the device with the joystick, and what to send back if something looks wrong.

## Applies to

The 1W companion images, Bluetooth and USB (`WioTrackerL1_1W_companion_radio_ble`,
`WioTrackerL1_1W_companion_radio_usb`), and the repeater, room server and sensor images
(`WioTrackerL1_1W_repeater`, `WioTrackerL1_1W_room_server`, `WioTrackerL1_1W_sensor`),
each from the first Offband release that lists it.

What has been checked, and how:

| Behavior | Checked |
|---|---|
| Radio powers up and transmits | On one unit, with a test build of the same board files: the radio started on every boot and every burst reached the antenna. |
| Output power at each chip setting | On that unit, with a spectrum analyzer through an attenuator: 268 measurements across every setting. |
| TX power table | Built from those measurements and checked against them in CI. The table running on a unit has not been measured yet. |
| Companion images | The Bluetooth image ran on that unit and transmitted at setting 22. The USB image is built and checked in CI only. |
| Screens and joystick keyboard | On that unit, with the Bluetooth image: every joystick direction, the press and Menu reached the screens; a direct message and a channel message typed on the device arrived on a stock client; `OK` on an empty line sent nothing; and the other screens still worked. The USB image is built and checked in CI only. |
| Repeater, room server and sensor images | Each ran on that unit: it boots, `set tx 30` saves 22 and answers `OK - capped at 22`, and it sends its advert. On the repeater's diagnostic build, setting 22 applied raw drive 10, and another repeater on the bench listed it as a neighbor. |

## Before you start

- **Never install a regular Wio Tracker L1 image on this board.** It doesn't switch on the
  1W's radio, so the radio never starts, and it asks for the chip's full drive, which is
  far more than the 1 W amplifier should be given. Nothing in the image can tell which of
  the two boards it is running on. Check that the file name contains `1W` before you flash.
- Attach the antenna before you power the board. A 1 W transmitter with no antenna can
  damage its own amplifier.
- [Install the image](install-update.md) the same way as on any nRF52 board.

## Steps

### 1. Set the TX power

Set it in the client's radio settings. The highest setting on this board is 22, which is
also where it starts, and the radio tells the client so when it connects.

The number you set is not sent to the chip as is. The 1W's amplifier adds a lot of gain,
so the radio looks up each setting in a table measured on this board, and the whole
0 to 22 range covers the amplifier's real output, about 4 mW to about 780 mW. The client
shows the number you set. The output it gives, measured at the antenna connector on one
unit:

| Setting | Output | Setting | Output | Setting | Output |
|---|---|---|---|---|---|
| 0 | +6.4 dBm | 8 | +14.4 dBm | 16 | +23.4 dBm |
| 1 | +7.4 dBm | 9 | +17.2 dBm | 17 | +24.4 dBm |
| 2 | +7.4 dBm | 10 | +17.4 dBm | 18 | +25.4 dBm |
| 3 | +10.4 dBm | 11 | +18.4 dBm | 19 | +25.9 dBm |
| 4 | +10.4 dBm | 12 | +18.4 dBm | 20 | +26.4 dBm |
| 5 | +12.4 dBm | 13 | +20.4 dBm | 21 | +26.4 dBm |
| 6 | +12.7 dBm | 14 | +20.4 dBm | 22 | +28.9 dBm |
| 7 | +14.4 dBm | 15 | +22.4 dBm | | |

Some neighboring settings give the same output: the amplifier moves in steps, and the
table never gives less for a higher setting. Your unit may read a dB or so differently.

If a request for more than 22 reaches the radio, it saves 22, uses it, and answers the
client with success. Every Offband board works this way now: a request above the board's
own maximum is saved at that maximum, never refused and never applied as asked. Companion
images have no command line. The repeater, room server and sensor images do, and their
`set tx <n>` reply says so: `OK - capped at 22`.

### 2. Get around and type

The companion images show **Messages**, **Contacts**, **Nearby** and **Status** on the
screen, and the joystick types through an on-screen keyboard. They work exactly as on the
regular L1 Pro, so [its guide](wio-tracker-l1.md#1-get-around) has the full detail. In
short:

| Where | Key | What it does |
|---|---|---|
| The screens | Up / down | Move the highlight |
| | Left / right | Change screen |
| | Press | Open, select or send. On Status, open Settings. |
| | Menu | Back |
| | Menu, three times quickly | Back. On Messages it turns the buzzer on or off instead. |
| A conversation | Up / down | Select an older or newer message |
| | Press | Open the keyboard, or send a failed direct message of yours again |
| | Menu | Drop the selection, then leave |
| | Left / right | In a channel: its notifications, and its tune |
| The keyboard | Joystick | Move. Every edge wraps. |
| | Press | Type the lit key |
| | `^` / `#1` | Shift for one capital; numbers and symbols |
| | `space` / `<-` | A space; delete the last character |
| | `OK` | Send, then back to the conversation |
| | `x` or Menu | Close, keeping what you typed |

### 3. If something looks wrong, send a diagnostic capture

The `_diag` builds of the companion images print a short report over USB serial when the
radio starts, again 15 seconds later, and every 10 minutes after that. It shows whether
the radio was switched on and started, the battery reading at start-up and now, whether
the battery is charging, and the drive the radio applied. Install a `_diag` build only if
you have been asked for a capture.

## Check it worked

- The client connects, and your own advert is heard by a radio nearby.
- On a fresh install, the client's radio settings show a TX power of 22.
- In a conversation on the device, a press opens the keyboard, and a message you type and
  send shows in the conversation.

## Troubleshooting

| What you see | What to do |
|---|---|
| The radio is silent: nothing hears your adverts | Check the image name contains `1W`. A regular L1 image never switches this board's radio on. |
| You set more than 22 and the client now shows 22 | Expected. 22 is this board's highest setting, and it is what the radio uses. |
| Two settings give the same output | Expected for the pairs shown in the table above. |
| `OK` on the keyboard does nothing | The message is empty. |
| Something else is wrong | Install the matching `_diag` build, capture the USB serial output from power-on for at least 20 seconds, and [report a problem](https://github.com/OffbandMesh/meshcore-firmware/issues/new/choose) with the capture attached. |

## Limits and recovery

- No trigger tune on this board yet.
- The keyboard types plain text only: no accented letters or emoji.
- To recover from a wrong image, install the right one over it. The nRF52 bootloader is
  not changed by any image, so double-tapping reset still brings up its USB drive.
