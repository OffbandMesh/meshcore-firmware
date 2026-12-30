---
title: Choose, install and update firmware
feature: firmware-install
---

# Choose, install and update firmware

Choose an image for your radio and intended role before choosing a flashing tool.
An image for a different board can have the wrong display, pins or flash layout.

## Applies to

This guide covers the ESP32-S3 release-file conventions used by Heltec V3,
Heltec V4 and XIAO S3 WIO images. The conventions and example image families were
checked against the published `offband-v1.6.0-beta1` prerelease and current source.
This is not a hardware flashing trial or a recommendation to install a beta.
Use the instructions accompanying your selected release if its format differs.
Other chips and bootloaders need their own flashing procedure. The XIAO
ESP32-C3, XIAO ESP32-C6, MeshSmith Photon C6, Station G2 and Station G3 have one
extra step, in the sections after the next one.

## Before you start

Record the exact board model/revision, current firmware version, role, node
identity and settings you need to keep. Use your app's supported backup/export
facility where available and keep the result private. A saved node name alone
is not a backup of its identity. Have a reliable USB data cable and power source.

Use [Offband releases](https://github.com/OffbandMesh/meshcore-firmware/releases).
The [firmware website](https://offband.org/firmware/) is another entry to downloads;
the selected release's asset names and notes determine what you install.
A version tag does not by itself mean that a tested downloadable release exists.
Read the release's known issues and the applicability section of the feature
guide you intend to use.

## XIAO ESP32-C3, XIAO ESP32-C6 and MeshSmith Photon C6: one USB flash that erases the node

These three 4 MB boards move to a new flash layout in builds after
`offband-v1.7.1`. It gives the firmware room to grow and the C6 room for its full
350-contact list, where the old layout held about 107. An over-the-air update
can't change the layout, so the move takes **one USB flash of the full
`-merged.bin` image with full erase turned on**. This is the one update where
step 4's advice to leave full erase off doesn't apply: the new layout puts the
node's storage where the old layout kept other data, and full erase makes sure
that storage starts empty. The flash
**erases everything the node stores**:

- its identity: other nodes see it as a new node, and anyone who had it as a
  contact has to add it again;
- its contacts, channels and their keys;
- its access list and admin password, on a repeater or room server;
- every setting you changed from the default;
- its Bluetooth pairings and saved Wi-Fi credentials: pair your phone again, and
  re-enter Wi-Fi on an observer.

Before you flash, write down the node name, each channel's name and key, the
admin password, the Wi-Fi network, every setting you changed, and the contacts
you want to add again. Nothing is backed up for you.

Until you do the USB flash, a unit updated over the air keeps working on its old
layout, with its old limits. It says so: a repeater, room server or sensor
answers `safety table` with `old partition table: a USB flash is needed, which
erases this node's identity and contacts`, and every board prints the same line
on its USB serial console every minute. A USB companion can't print it, because
its serial port carries the app's connection; it records the line only while log
capture is on. A repeater or room
server also refuses, before writing anything, an over-the-air image too big for
its old layout, and keeps running the one it has.

## Station G2 and Station G3: one USB flash that erases the node

These boards have 16 MB of flash, and builds up to `offband-v1.7.1` used only 4 MB
of it, with a 1.25 MB space for the firmware. Builds after `offband-v1.7.1` use
the whole chip: 6.25 MB for the firmware and 3.4 MB for the node's storage. That
is also what lets Offband release the repeater and room server for these boards,
which didn't fit before.

The move is the same as the one above, for the same reason: **one USB flash of
the full `-merged.bin` image with full erase turned on**, and it erases
everything the node stores, in the list above. Write those things down first.

Until you do it, a unit updated over the air keeps working on its old layout and
prints the same `old partition table` line on its USB serial console every
minute. A USB companion can't print it, as above.

## Steps

### 1. Choose a channel and role

- **Stable:** a release intended for normal use; check its release notes and
  hardware coverage. The GitHub Latest release normally selects this channel.
- **Beta or release candidate:** a release marked Pre-release for testing.
  A guide checked against a beta does not establish availability in stable.
- **Development:** a CI artifact, with no implied hardware validation.

A **companion** connects a user app to the radio. A **companion-observer with
WiFi** adds the observer uplink described in this manual. A **repeater** is a
different role; its configuration and command surfaces are not interchangeable
with the observer's. Do not choose a role merely because its filename contains
your board name.

### 2. Match the complete image name

Examples of observer environments are `Heltec_v3_companion_observer_wifi`,
`heltec_v4_companion_observer_wifi`, `heltec_v4_tft_companion_observer_wifi`,
and `Xiao_S3_WIO_companion_observer_wifi`. The V4 TFT and OLED images differ.
Match case, hardware and role to an asset actually present in the chosen release.
If there is no matching asset, stop rather than choose a similar-looking board.

### 3. Distinguish first installation from an update

| ESP32 asset | Purpose |
|---|---|
| `...-merged.bin` | Bootloader, partition table and application together. Used for a blank device or an explicitly approved full recovery. |
| `....bin` without `-merged` | Application-only update for an existing compatible installation. |

The checked release convention writes a merged image at `0x0` and an app-only
image at `0x10000`. Those are not universal offsets for arbitrary firmware.
Never put an app-only file at `0x0`. Do not use a merged/erase procedure as a
routine update: a full erase removes identity and configuration.

### 4. Flash using the release's supported procedure

Use the [Offband web flasher](https://offband.org/flash/) in a Chromium browser
(Chrome, Edge) with Web Serial. Choose your exact board, then the role and the
release; turn on **Show pre-releases** to see betas and release candidates. The
page picks the matching asset from that release, so you don't download a file
first.

On ESP32, **Full erase** is off by default, which updates the app and keeps
identity and settings. Turning it on writes the merged image and wipes the whole
chip. For an ordinary update, leave full erase off; the one exception is the move
to the new layout on the three 4 MB boards and the two Station boards above. For
first installation, turn it on and understand that erase is destructive.

If you already have the file, **Custom Firmware** on the same page takes it
straight off your disk: the `.bin` for ESP32, the DFU `.zip` for nRF52. Choosing
a `-merged.bin` file there shows a warning and turns **Full erase** on. Custom
Firmware on the [MeshCore web flasher](https://flasher.meshcore.io/) remains a
fallback. Either way, review the selected file and erase setting before starting.

Keep the device connected until the tool reports completion.

### 5. Or update a repeater, room server or sensor over Wi-Fi

A repeater, room server or sensor on any ESP32 chip, the C6 included, can take an
app-only update over Wi-Fi. A companion can't yet: update it over USB. Run these
commands on the node's serial console, or as admin from the app.

1. Send `start ota`. The node replies `Started: http://192.168.4.1/update` and
   opens its own Wi-Fi network, `MeshCore-OTA`. **That network is open, with no
   password**, so close it when you're done.
2. Join `MeshCore-OTA` from a phone or computer and open
   `http://192.168.4.1/update`. A phone may keep using mobile data because the
   network has no internet; turn mobile data off until you're done.
3. Upload the `....bin` without `-merged` for this board and role. Never upload a
   `-merged.bin` here. On a node still on an old flash layout, an image too big
   for it is refused before anything is written, and the node keeps running.
4. After a successful upload the node restarts on the new image and the network
   closes. To close it without updating, send `ota end`, which replies
   `ok - OTA stopped`. `ota status` shows whether it's open.

## Check it worked

A radio with a supported display shows an Offband boot screen when it restarts:
the Offband lockup, then three lines of text. It is held for about three seconds
on a companion image and four on a repeater, so read it promptly or power-cycle
the radio to see it again.

| Line | What it says |
|---|---|
| 1 | The Offband version, such as `v1.6.0-beta1`. A `+` and a number means that many commits after that tag, and a trailing `*` an unclean build tree; either marks a development build rather than a release. |
| 2 | `on MeshCore <version>` — the upstream version this image is built on. |
| 3 | The role, written as `< Repeater >`, on a role that states one; the build date on a companion. |

Compare line 1 with the release you downloaded. Line 2 agreeing with an expected
MeshCore version does not establish that you installed the intended Offband
image. On a repeater, line 3 is the role check step 1 asks for; a companion
states no role here, so confirm its role from the app.

The lockup is drawn in color on a color panel and in a single color on a
monochrome OLED. Both are correct for the display fitted, and neither is a sign
of a wrong image. A panel too small for the full lockup shows the mark and the
version line alone.

Without a display, or if it is unreadable, read the same version from the app's
device information or the boot banner on the serial console. Then reconnect the
app and check the identity and configuration you intended to preserve. For an
observer, continue with [WiFi setup](observer-wifi.md).

## Troubleshooting

| Problem | Next check |
|---|---|
| No port appears | Check the data cable, OS permissions and the board's documented bootloader procedure. |
| Flash succeeds but the radio will not boot | Recheck board, image type and flashing method. Do not repeatedly erase it. |
| App cannot reconnect | Confirm the image's role, reconnect Bluetooth and check its device information. |
| Version or display differs | Recheck the complete downloaded asset name, including OLED/TFT and role. |
| Boot screen shows no Offband version on line 1 | The image is not an Offband build, or not the one you downloaded. Recheck the asset and reflash from the release. |
| Boot screen is blank, or unreadable on a color panel | Recheck the board revision against the image: a TFT image on an OLED board, or the reverse, drives the wrong panel. |

## Limits and recovery

An update can still change defaults or require a migration; preserving flash
partitions is not a guarantee of configuration compatibility. Read the notes
before changing roles or channels. Automatic OTA rollback is not a general undo
for a USB erase. If recovery is needed, preserve the image/version details and
use [power and recovery guidance](power-and-recovery.md) before a destructive step.

[Back to the manual](../index.md).
