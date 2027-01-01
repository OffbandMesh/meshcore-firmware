# Offband — Hardware

Public hardware reference for Offband (`OffbandMesh/meshcore-firmware`): which boards the
firmware targets, what is known about each, and where the per-host bench details live.

> **This file is committed and public.**
> It must never contain MAC addresses, LAN IPs, SSIDs, PSKs, BLE PINs, admin passwords,
> GPS coordinates, or per-unit serial numbers. Those live in **`HARDWARE.local.md`**, which
> is per-host and gitignored.

## The two hardware files

| File | Committed? | Contents |
|---|---|---|
| `HARDWARE.md` (this file) | **yes, public** | Supported boards, variant names, public specs, known-issue pointers |
| `HARDWARE.local.md` | **no — gitignored** | Per-host bench inventory: device identities, MACs, LAN IPs, BLE PINs, GPS, per-unit config |

**Both files belong to this repository.** Neither may live outside it, and neither may be a
symlink — see the blocked warning in `CLAUDE.md`. A symlink to an external path previously
caused two months of Offband hardware documentation to be written into an unrelated
repository (#735).

## Per-host state lives outside every checkout

Since **#1012**, the device registry, flash history and flash backups are **one set per
host, outside all clones and worktrees** — normally `C:\Dev\.offband\` on Windows,
`~/.offband` elsewhere, resolved by `scripts/offband_state.py`:

| Asset | Purpose |
|---|---|
| `hardware-devices.yaml` | device registry — seeded from the tracked `hardware-devices.example.yaml` |
| `flash-backups/` | pre-flash images, including irreplaceable beta-hardware backups |
| `flash-history.jsonl` | flash audit trail |

A `hardware-devices.yaml` inside a checkout is **not** read. The registry holds LAN IPs and
MACs: never commit it or paste its contents.

## Board families

### Heltec RadioCore (beta)

`RC32` is a carrier **family**, not one board — it accepts different radio core modules, and
each combination has its own schematic. Always cite the sub-variant.

| Variant | MCU | Radio | Firmware variant |
|---|---|---|---|
| **RC32-L62** | ESP32-S3 | HT-RA62A (LoRa, SX1262) | `variants/heltec_rc32` |
| RC32-68 | ESP32-S3 | HT-HC01_V2 (Wi-Fi HaLow, MM6108) | not supported |
| RCC6 | ESP32-C6 | HT-RA62A | `variants/heltec_rcc6` |
| RC52 | nRF52840 | HT-RA62A | `variants/heltec_rc52` |

Vendor documents (datasheets, schematics, pinouts) are mirrored under
`docs/radiocore/vendor/` — **gitignored, not redistributable**.
Source tree: `https://resource.heltec.cn/download/RadioCore/`

**RC32 header (Heltec datasheet Table 2.1.2, 20 pins):**
1/3/20 GND · 2 VBAT · 4 5V · **5 GPIO0 (USER btn)** · 6 GPIO17 · 7 GPIO16 · 8 GPIO6 ·
9 GPIO5 · 10 GPIO4 · **11 U0RXD/GPIO44** · **12 U0TXD/GPIO43** · 13 GPIO42 · 14 GPIO41 ·
15 GPIO40 · 16 GPIO39 · 17 GPIO38 · **18 RST btn** · 19 3V3

Headers are female on **both** sides and the LCD occupies the top, so there is no exposed
male pin to clip onto — tap from the bottom with a male-to-female jumper.

**ESP32-S3 strapping pins are GPIO0, GPIO3, GPIO45, GPIO46.** Check every new peripheral
against that list before assigning it. Offband has hit this defect class repeatedly:
- #211 — RAK3401: GPS probe floated WB_IO2, the radio power-enable
- #704 — heltec_rc32: `PIN_GPS_EN` is GPIO45, the VDD_SPI voltage strap
- #719 — heltec_rc32: `SENSOR_POWER_CTRL_PIN` is GPIO46, a boot strap (closed as refuted
  for the RST symptom, but the hygiene point stands)

### Radio hardware — Seeed MeshTracker X1 and T1000-E (#2976)

Both are sealed nRF52840 trackers with internal antennas, so neither can take the cabled transmit
test in [`docs/rf-bench-measurement.md`](docs/rf-bench-measurement.md). These facts come from the
firmware, the radio library and the regulatory filings instead. **Neither board's output has been
measured by us.**

| | MeshTracker X1 | T1000-E |
|---|---|---|
| LoRa chip | Semtech LR2021 (`variants/meshtracker_x1`) | Semtech LR1110 (`variants/t1000-e`) |
| Offband power setting | `LORA_TX_POWER=22` | `LORA_TX_POWER=22` |
| Amplifier Offband uses | Sub-GHz amplifier, range −9 to +22 dBm | High-power amplifier: RadioLib picks it for any setting above 14 (range −9 to +22 dBm); the low-power one (−17 to +14 dBm) only at 14 or below |
| 2.4 GHz LoRa | The chip has a separate 2.4 GHz amplifier (−19 to +12 dBm). Seeed markets the board as 863–928 MHz LoRa and describes no 2.4 GHz LoRa path. The FCC filing has two antenna exhibits: one sub-GHz LoRa antenna, and one 2.4 GHz chip antenna listed for 2.4 GHz ISM and Bluetooth. No second 2.4 GHz antenna is filed. Whether the chip's 2.4 GHz output is wired anywhere, including to that chip antenna, is still **unverified** (the schematic, block diagram, parts list and operational description are all confidential) | Not in the chip |
| FCC ID | Z4T-TRACKER-X1 (granted 2026-12-03) | Z4T-T1000-E (granted 2024-09-19) |
| FCC conducted output, 902–928 MHz | 0.0122 W (902.3–914.9 and 902.5–926.5 MHz), 0.012 W (902.2–927.8), 0.0121 W and 0.01 W (903.0–914.2). **10.0 to 10.9 dBm** | 0.12 W (902.5–926.5 MHz), 0.11 W (902.2–927.8). **20.4 to 20.8 dBm** |
| FCC conducted output, 2402–2480 MHz | 0.0015 W (about 1.8 dBm); the grant doesn't name the radio | 0.0047 W (about 6.7 dBm); the grant doesn't name the radio |
| LoRa antenna | Aboosty M04-0106730R0A on-board PCB antenna, 51 × 35 × 0.8 mm, rated 860–930 MHz. Stated peak gain **−0.37 dBi**, max efficiency 54.31 %, max VSWR 2.5:1. The exhibit's test-condition photo shows the opened X1 case with the battery. Its gain chart reads about −0.25 to +0.2 dBi across 902–928 MHz and dips to about −1.6 dBi near 870 MHz. Matching: a 0 Ω resistor and a 5.6 nH inductor (FCC exhibit "ANT Test Report 2") | PCB antenna, max gain **−0.45 dBi** at 920–928 MHz (Seeed's TELEC filing) |
| 2.4 GHz antenna | Walsin RFECA3216060A1T ceramic chip antenna, 3.2 × 1.6 × 0.6 mm, listed for 2.4 GHz ISM and Bluetooth. Gain was not read from the exhibit. FCC exhibit "ANT Test Report 1" is the maker's generic Aug. 2018 approval sheet, not a test of the X1 | Ceramic antenna, max gain **2.09 dBi** (TELEC filing) |
| Seeed's sensitivity claim | "up to −141 dBm" (no SF or bandwidth given) | Not published |
| Battery | 1100 mAh | Not checked |
| Schematic | Confidential in the FCC filing; not published | Confidential in the FCC filing; not published |

The dBm figures are our conversions of the grants' watt figures. Both grants say the power listed
is conducted. The T1000-E's antenna gain comes from its Japanese filing, which covers 920–928 MHz,
the nearest band with a published figure. The X1's antenna exhibit contradicts itself: its table
states a −0.37 dBi peak gain, but its own chart reaches about +0.2 dBi near 910 MHz. The in-band
ranges above are read off that chart by eye, so treat them as approximate.

**What the table does and doesn't settle:**

- **The X1's grant lists about 10 dB less conducted output than the T1000-E's** (10.0–10.9 against
  20.4–20.8 dBm), and about 11 dB below the 22 dBm Offband sets on the X1. The filings don't say
  why. A grant records the output at the settings the lab tested with: the power setting, the
  modulation and bandwidth, and which rule section the test was under. So the gap may be Seeed's
  test setting, a limit in the board's radio circuit, or both. Until the X1 is measured on Offband
  firmware, do not assume it puts out 22 dBm, or that it matches the T1000-E on the air.
- **Both chips' sub-GHz amplifiers are rated to +22 dBm,** so at the same setting, a difference in
  real output between the boards would come from the board around the chip: the amplifier supply,
  the matching circuit and the antenna.
- **The LoRa antennas are in the same range:** the X1's is −0.37 dBi stated peak (about +0.2 dBi
  on its chart), the T1000-E's −0.45 dBi at 920–928 MHz, from different filings and bands. The
  antenna can't explain the ~10 dB gap in the grants: conducted power is measured at the antenna
  port, so the antenna isn't in it. In the EU band the X1's antenna is weaker: its chart reads
  about −0.7 to −1.6 dBi between 863 and 872 MHz, against about −0.25 to +0.2 dBi in the US band.
- **The LR2021 is newer, not better at everything.** It adds 2.4 GHz, FLRC and more modulations; the
  LR1110 has a GNSS and Wi-Fi scanner the LR2021 lacks. For sub-GHz LoRa at 22 dBm, the two chips
  are rated the same.

**Still unknown, and where it would come from:**

- The setting behind each grant's power figure: the FCC test reports.
- Over-the-air output of each board: a side-by-side radiated comparison on the bench, same
  position and distance for both. That gives a relative figure, not absolute output.
- Whether the LR2021's 2.4 GHz pins are wired on the X1: the schematic, block diagram, parts list
  and operational description that could show it are all confidential.

Sources: [FCC Z4T-TRACKER-X1](https://fccid.io/Z4T-TRACKER-X1) ·
[X1 ANT Test Report 1](https://fccid.io/Z4T-TRACKER-X1/Test-Report/ANT-Test-Report-1-9867639) ·
[X1 ANT Test Report 2](https://fccid.io/Z4T-TRACKER-X1/Test-Report/ANT-Test-Report-2-9867645) ·
[FCC Z4T-T1000-E](https://fccid.io/Z4T-T1000-E) ·
[T1000-E TELEC filing](https://files.seeedstudio.com/Seeed_Certificate/documents_certificate/114993369-TELEC.pdf) ·
[X1 wiki](https://wiki.seeedstudio.com/meshtracker_x1_intro/) ·
[T1000-E wiki](https://wiki.seeedstudio.com/t1000_e_intro/) ·
[Semtech LR2021](https://www.semtech.com/products/wireless-rf/lora-plus/LR2021) ·
RadioLib `LR2021::checkOutputPower` and `LR1110::setOutputPower`.

## Reading an ESP32-S3 ROM boot banner

A reset emits a banner on UART0 before any firmware exists. Reading it correctly matters —
two of these fields were misread during #702 and cost real time.

```
ESP-ROM:esp32s3-20210327
rst:0x1 (POWERON),boot:0x8 (SPI_FAST_FLASH_BOOT)
load:0x3fce3808  load:0x403c9700  load:0x403cc700
entry 0x403c98d0
```

⚠ **`entry 0x…` is the SECOND-STAGE BOOTLOADER's entry point, not the application's.**
Confirmed by `readelf` on `bootloader_qio_80m.elf`. That bootloader is built
`LOG_LEVEL_NONE`, so **silence after `entry` is what a healthy boot looks like** — it is not
evidence that the application was reached. Treating `entry` as the app's start puts the
analysis a whole stage too early.

⚠ **`boot:0x8` reports the GPIO0/GPIO46 boot mode ONLY.** It does **not** speak to
GPIO45/VDD_SPI, which is a separate strap that never appears in that field. Do not cite
`boot:0x8` as refuting a VDD_SPI theory.

## Known open issue — RC32 companion dark after RST (#702)

**Root cause: the companion hangs inside `offband::crashLogStandardInit()`.** Confirmed by
A/B on hardware — with `-D OFFBAND_CRASHLOG_DISABLED` and nothing else changed, the same
board boots clean through to `setup:DONE`. Credit: BlueElk.

⚠ **This is not RC32-specific.** `crashLogStandardInit` is enabled **fleet-wide for all
non-observer companions** (#472). `crashLogBegin()` reads and dumps the **RTC_NOINIT** ring
retained from the previous reset. RTC_NOINIT survives an RST (CHIP_PU) and a *fast* replug,
and drains on a *slow* one — which is exactly why this failure defeated every
firmware-level theory. **If a board goes dead after RST but recovers on a slow power cycle,
suspect this before anything else.**

⚠ **`nvs_count` is CrashLog's own counter.** It does not increment on a failing RST because
the hang is *inside the function that increments it*. A flat counter here means "hung before
the tick", **not** "the application never ran".

Workaround: power-cycle instead of pressing RST.

## Two debugging traps on these boards — read before diagnosing anything

**1. The console is SPLIT.** ESP-IDF log output (`[E][esp32-hal-...]`) goes to **UART0**,
while MeshLog/`MESH_DEBUG_PRINTLN` and the retained crash-log ring go to **USB-CDC**.
**Neither channel alone ever shows a whole boot.** Watch both, or you will conclude a stage
never ran when it simply logged somewhere you were not looking.

**2. The ESP32-S3 ROM auto-selects its console.** With USB enumerated it routes boot
messages to USB-Serial-JTAG and **UART0 stays silent**. During an RST the USB link drops, so
the ROM falls back to UART0 — which is why a reset is the only condition where an external
sniffer sees the ROM banner. To force UART0 output, power the board **without USB** (VBAT
pin 2 or 5V pin 4).

**Corollary that invalidates naive debugging:** these boards' consoles are generated by the
chip itself, so **they disappear when the chip fails to boot** — and attaching to one
power-cycles the board. Every log captured that way is necessarily from a boot that
*succeeded*. To observe a failure you need a separate USB device as an external UART reader.

## Flash discipline

Flashing goes through `scripts/pio-flash.py` — never raw `esptool` or `pio run -t upload`.
The wrapper enforces identity matching against the per-host `hardware-devices.yaml` and a
two-stage preview/confirm requiring explicit owner approval naming the device.
