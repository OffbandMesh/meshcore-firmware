---
title: Use your Wio Tracker L1 Pro 1W
feature: wio-tracker-l1-1w
---

# Use your Wio Tracker L1 Pro 1W

The Seeed Wio Tracker L1 Pro 1W pairs the Wio Tracker L1's nRF52840 with a Wio-SX1262-1W
radio module: an SX1262 followed by a 1 W amplifier. It needs its own Offband image.
This page covers which image to install, what its TX power setting does, and what to send
back if something looks wrong.

## Applies to

The 1W companion images, Bluetooth and USB (`WioTrackerL1_1W_companion_radio_ble`,
`WioTrackerL1_1W_companion_radio_usb`), from the first Offband release that lists them.
Repeater and room server images for this board are not available yet.

What has been checked, and how:

| Behavior | Checked |
|---|---|
| Radio powers up and transmits | On a tester's unit, with a test build of the same board files: the radio started on every boot and every burst reached the antenna. |
| Output power at each chip setting | On that unit, with a spectrum analyzer through an attenuator: 268 measurements across every setting. |
| Companion images | Built and checked in CI. Not yet run on a unit. |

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

If a request for more than 22 reaches the radio, it saves 22, uses it, and answers the
client with success. Every Offband board works this way now: a request above the board's
own maximum is saved at that maximum, never refused and never applied as asked. Companion
images have no command line. On other boards' repeater and room server images, whose
command line has `set tx <n>`, the reply says so: `OK - capped at <n>`.

### 2. If something looks wrong, send a diagnostic capture

The `_diag` builds of the companion images print a short report over USB serial when the
radio starts, again 15 seconds later, and every 10 minutes after that. It shows whether
the radio was switched on and started, the battery reading at start-up and now, whether
the battery is charging, and the drive the radio applied. Install a `_diag` build only if
you have been asked for a capture.

## Check it worked

- The client connects, and your own advert is heard by a radio nearby.
- On a fresh install, the client's radio settings show a TX power of 22.

## Troubleshooting

| What you see | What to do |
|---|---|
| The radio is silent: nothing hears your adverts | Check the image name contains `1W`. A regular L1 image never switches this board's radio on. |
| You set more than 22 and the client now shows 22 | Expected. 22 is this board's highest setting, and it is what the radio uses. |
| Something else is wrong | Install the matching `_diag` build, capture the USB serial output from power-on for at least 20 seconds, and [report a problem](https://github.com/OffbandMesh/meshcore-firmware/issues/new/choose) with the capture attached. |

## Limits and recovery

- Repeater and room server images for this board come later.
- No trigger tune on this board yet.
- To recover from a wrong image, install the right one over it. The nRF52 bootloader is
  not changed by any image, so double-tapping reset still brings up its USB drive.
