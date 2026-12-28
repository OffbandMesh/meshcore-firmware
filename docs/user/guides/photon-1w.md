---
title: Use your MeshSmith Photon-1W
feature: photon-1w
---

# Use your MeshSmith Photon-1W

The MeshSmith Photon-1W is a 1-watt MeshCore radio: a Seeed XIAO board (ESP32-C6,
nRF52840 or ESP32-S3) on a carrier with an EBYTE E22-900M30S radio module, a GPS receiver and a
battery fuel gauge. It is built to be a repeater on a mast or a roof, and it also runs
as a companion or a room server.

This page covers what is specific to this board on Offband: how its transmit power
setting works, what output to expect, how to wire its power, and what does not work
yet.

## Applies to

| Version | Images |
|---|---|
| **Photon-1W, ESP32-C6** | Companion (Bluetooth and USB), repeater, room server (`meshsmith_photon_esp32c6_e22p_30dbm_*`) |
| **Photon-1W, nRF52840** | Companion (Bluetooth and USB), repeater, room server (`meshsmith_photon_nrf52_e22p_30dbm_*`) |
| **Photon-1W, ESP32-S3** | **No Offband image yet.** The XIAO ESP32-S3 fits the carrier, but its pins map to different chip GPIOs, so it needs its own image. The ESP32-C6 image does not run on it. |

Every version carries the same radio module, so every Offband Photon-1W image uses the
same transmit power table. It needs firmware newer than `offband-v1.7.1`.

Choose the image for your Photon's XIAO board in the flasher: **MeshSmith Photon C6
(E22P, 30 dBm)** or **MeshSmith Photon nRF52 (E22P, 30 dBm)**.

What has been checked, and how:

| Behavior | Checked |
|---|---|
| The power the radio puts out at each raw drive setting | Measured at the antenna port on one ESP32-C6 Photon-1W: four runs on two days in December 2026, conducted into a spectrum analyzer through an attenuator. |
| The transmit power table never gives less power for a higher setting | Checked automatically, on every firmware change, against those four runs. |
| The table is applied at start-up and on a `tx` change | On one ESP32-C6 Photon-1W running as a repeater: its log reads `tx 20 -> raw 10 (map)` after start-up. On the nRF52840, built and checked against source only. |
| The output at each `tx` setting with the table in place | **Not measured yet.** The numbers below are the measured output at the raw drive each setting selects. |
| The nRF52840 version, and every other Photon-1W | **Not measured.** Every number on this page comes from one ESP32-C6 unit. The table belongs to the radio module, which every version shares, but yours may differ. |

## Before you start

- Install Offband for your XIAO board, as in [Choose, install and update
  firmware](install-update.md). On the ESP32-C6, the first install of a build newer than
  `offband-v1.7.1` changes the flash layout and erases the node; that guide explains it.
- **Attach an antenna to the radio's antenna connector before the radio transmits.** A
  1-watt amplifier with nothing attached can damage itself. The GPS has its own antenna
  connector; don't swap them.
- A companion is set up from the Offband client. A repeater or room server is set up
  from its serial command line, or remotely from a client's admin screen.

## Steps

### 1. Set the transmit power with `tx`, from 0 to 22

The Photon-1W takes the same `tx` setting as every other MeshCore radio, from 0 to 22.
It's the same on every surface: the Offband client, the stock MeshCore apps, and the
command line (`set tx 22`). You don't need to know anything about the board to use it.

**On the Photon-1W, `tx` is a step on a table, not a number sent straight to the radio
chip.** The E22-900M30S feeds the chip into a fixed amplifier that is already
saturated at the chip's drive 16, so sending 10 to 22 straight to the chip changes the
output by only about 1 dB. Almost all the useful range is below drive 10. Offband
translates each `tx` setting into a measured drive, so the whole 0 to 22 range does
something:

| `tx` | Output, dBm | Output, mW |
|---:|---:|---:|
| 0 | +11.3 | 13 |
| 1 | +11.8 | 15 |
| 2, 3 | +13.3 | 21 |
| 4 | +14.8 | 30 |
| 5, 6 | +15.3 | 34 |
| 7, 8, 9 | +18.3 | 68 |
| 10 | +19.3 | 85 |
| 11, 12 | +20.3 | 107 |
| 13, 14 | +22.3 | 170 |
| 15, 16 | +24.3 | 269 |
| 17, 18 | +25.3 | 339 |
| 19 | +26.8 | 479 |
| 20, 21 | +28.3 | 676 |
| **22** | **+29.3** | **851** |

- **22 is the most this board puts out.** There is no setting above it, and nothing is
  gained by asking for more: anything above 22 typed at the command line is treated as 22.
- **0 is the bottom of the table, about 13 mW**, not the chip's lowest setting.
- **Some neighboring settings give the same power.** The amplifier only offers certain
  steps, so two or three settings can share one. A higher setting never gives less.
- **A new node starts at `tx 20`**, about 676 mW.
- **Output is measured at the antenna port.** Antenna gain is on top of it; cable and
  connector loss come off it.

The setting applies straight away; the radio doesn't restart.

### 2. Know what changes if you are updating an older Photon

- **Your setting is kept.** `get tx`, and the client, read back the number you set.
- **The output at that number may change.** On earlier firmware, `tx 20` put out about
  +29.3 dBm; now it is about +28.3 dBm. For the board's full output, set `tx 22`.
- **A companion can now be set to 21 and 22.** Earlier firmware refused anything above
  20 from the app on this board.

### 3. Wire the power

The carrier has three connectors, all with pin 1 as ground:

| Connector | What it is | Connector type |
|---|---|---|
| **CN1** | I²C (Qwiic / STEMMA QT): ground, 3.3 V, SDA, SCL | JST SH, 1.0 mm, 4 pin |
| **CN2** | "5V IN": the board's power input | JST PH, 2.0 mm, 2 pin |
| **CN3** | "Batt Sense": the fuel gauge's lead to the battery | JST SH, 1.0 mm, 2 pin |

With a solar charge controller:

- Run the controller's regulated 5 V output to **CN2**.
- Run **CN3** to the battery terminals: pin 2 to battery +, pin 1 to battery −. It only
  measures the battery; it carries no charging current.
- Check polarity before you connect anything.

**Never power the board from CN2 and the XIAO's USB port at the same time.** The XIAO's
5 V line and CN2 are joined with no diode between them, so the two supplies would be
connected directly together. Disconnect CN2 before plugging in USB for a flash or a
serial session, or update over Wi-Fi instead (ESP32-C6; see step 5).

### 4. Use GPS

The Photon-1W's GPS works like other Offband GPS radios: turn it on from the client
(companion) or with `gps on` (repeater). It needs a view of the sky and its own antenna.

### 5. Update it where it is mounted (ESP32-C6)

A mounted ESP32-C6 Photon running as a repeater or room server can take an update over
Wi-Fi instead of USB: `start ota` opens its own update network. Step 5 of [Choose,
install and update firmware](install-update.md) gives the steps. A companion can't yet,
and the one-time flash-layout move described in that guide still needs USB.

## Check it worked

- `get tx` reads back the number you set.
- Other nodes hear the Photon at a strength that changes as you change `tx`. Compare
  over several packets: one reading moves by several dB on its own.
- To measure the output itself, you need a spectrum analyzer or a power meter and a
  suitable attenuator. Never connect the antenna port directly to an instrument.

## Troubleshooting

| What you see | What to check |
|---|---|
| The battery reads 0 % or 0 V | The fuel gauge is powered from **CN3** alone. If CN3 isn't wired to the battery, it reads nothing (step 3). |
| An I²C sensor on CN1 is not detected | Offband does not yet start I²C sensors on the ESP32-C6 Photon: its start-up sensor scan is turned off. See "Limits and recovery". |
| The app refuses `tx` 21 or 22 | The board is on firmware older than this change. Update it (step 2). |
| Going from 20 to 21, or 20 to 22, changes little | Expected: 20 and 21 share a step, and 22 is only about 1 dB more than 20 (step 1). |

## Limits and recovery

- **One unit was measured.** If your board's output matters to you, measure it.
- **The table is for this board's radio module.** Other boards, including ones with other
  1-watt modules, are unchanged unless their own page says otherwise.
- **I²C sensors** on the ESP32-C6 Photon need a firmware change before they work: its
  start-up sensor scan is turned off, a workaround for an older problem.
- **To go back to the old behavior,** install a firmware from before this change. The
  `tx` number you saved carries over either way.
