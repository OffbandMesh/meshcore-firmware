# Offband web flasher: outcomes

Feature [#331](https://github.com/OffbandMesh/meshcore-firmware/issues/331). Plan of record: [PLAN.md](PLAN.md).

## In short

Offband now has its own web flasher at **https://offband.org/flash/**. `flash.offband.org` redirects there. A user picks a board, a role and a release, and flashes it over USB from Chrome or Edge. The page reads its board list from this repo, and the releases straight from GitHub.

Every firmware file the page fetches comes from GitHub through our own download path. GitHub counts it in the release asset's `download_count`, and our path caches nothing. In every completed download we measured through that path, the count went up by exactly one: 21 of 21.

The count measures **download attempts**, not flashes. The page fetches the file on every **Flash** click, before it asks for the port. So a click that is canceled at the port picker, or retried after an error, counts too. That ordering is being fixed on the site. Two real flashes from the live page on test units, one ESP32 and one nRF52, worked and booted the release they were given.

## What shipped

| Where | What | Landed |
|---|---|---|
| `meshcore-firmware` | **Epic B** [#2574](https://github.com/OffbandMesh/meshcore-firmware/issues/2574): the device map (`.github/flasher-devices.yml`), the catalog generator (`scripts/gen_flasher_catalog.py`) and the generated catalog (`.github/flasher-config.json`), held in step with the release set by a config-lint check | PR [#2619](https://github.com/OffbandMesh/meshcore-firmware/pull/2619), `cf3a8478` |
| `meshcore-firmware` | **Epic E** [#2577](https://github.com/OffbandMesh/meshcore-firmware/issues/2577): README, the release footer, the install guide and the FAQ lead with offband.org/flash | PR [#2707](https://github.com/OffbandMesh/meshcore-firmware/pull/2707), `fa962fe0` |
| `meshcore-firmware` | **Epic F** [#2578](https://github.com/OffbandMesh/meshcore-firmware/issues/2578): the flash tests below, and this record | this PR |
| `offband-site` | **Epics A, C, D** ([#92](https://github.com/OffbandMesh/offband-site/issues/92), [#93](https://github.com/OffbandMesh/offband-site/issues/93), [#94](https://github.com/OffbandMesh/offband-site/issues/94)): the download pass-through, the releases list and the flasher page, live since 2026-12-27 | offband-site PR [#116](https://github.com/OffbandMesh/offband-site/pull/116), `7f51c5a` |

**Not offered yet:**
- **No files:** 15 catalog roles have no published file in any release, so the page hides them. Most are Sensor roles; OKIMesh Solar has none at all (offband-site [#114](https://github.com/OffbandMesh/offband-site/issues/114)).
- **nRF52 erase:** waits on an erase image in a release ([#2692](https://github.com/OffbandMesh/meshcore-firmware/issues/2692)).

## Flash tests on real boards (Epic F)

Both flashes were done by the owner on the live page. The port picker needs a person.

| Test | Board | Image | Result |
|---|---|---|---|
| **F1** [#2709](https://github.com/OffbandMesh/meshcore-firmware/issues/2709), 2026-12-27 ~06:42Z | Heltec WiFi LoRa 32 V3 test unit | Observer Wi-Fi, `offband-v1.7.1`, Full erase off | Flashed. The boot log on the device reads `=== Offband build: offband-v1.7.1 sha ca8bbf4 ===`. Settings were kept: it rejoined its saved Wi-Fi. |
| **F2** [#2710](https://github.com/OffbandMesh/meshcore-firmware/issues/2710), 2026-12-27 ~07:13Z | Seeed SenseCAP T1000-E test unit | Companion Bluetooth, `offband-v1.7.1`, serial DFU | Flashed and rebooted. The app's device info shows build date `10-Nov-2026`, the release build; the dev build it replaced carried the default `9 Aug 2026`. |

Both test units ran unreleased development builds before, so both flashes were downgrades to the newest published release.

## What the download count measures

### How a download reaches GitHub

The page asks our own address, `/flash/releases/download/<tag>/<asset>`. A Cloudflare Function behind it looks the release up by tag. It then asks GitHub's API for that asset with a read-only token and streams the file back with `Cache-Control: no-store`. The token never reaches the asset host.

This replaced the tokenless `github.com/.../releases/download/` URL on 2026-12-26 (offband-site [#115](https://github.com/OffbandMesh/offband-site/issues/115); see the note in [PLAN.md](PLAN.md) under Epic A).

### The measurements

Every row has an untouched control asset from the same release, read at the same times. Every control stayed flat.

| Run | Requests | Count change | Source |
|---|---|---|---|
| Tokenless `github.com` URL, direct, one address | 5 full GETs in 25 s | **+1** | [#2367](https://github.com/OffbandMesh/meshcore-firmware/issues/2367#issuecomment-7985420827), 2026-12-23 |
| Tokenless URL through the pass-through | 20, interleaved over two runs | **+2**, and 10 refused with HTTP 429 | offband-site [#105](https://github.com/OffbandMesh/offband-site/issues/105) |
| Token path through the pass-through | 20, interleaved with the row above | **+20**, none refused, SHA-256 matched every time | offband-site [#105](https://github.com/OffbandMesh/offband-site/issues/105) |
| The page's own `downloadFirmware()` in Chrome on offband.org, one call | 1 GET in the browser's network log | **+1** | Epic F, 2026-12-27 07:44:59Z, `offband-v0.17.0-rc1` |
| F1 flash, HV3 update `.bin` | 2 Flash clicks, the first canceled at the port picker | **+2** (13 → 15) | Epic F |
| F2 flash, T1000-E `.zip` | Several Flash clicks during a port clash, by the owner's account "a couple" before the one that took; the exact number was not recorded | **+5** (10 → 15) | Epic F |

Counts were read at the baseline, +15 and +30 minutes only. In every run the +15 and +30 readings were identical.

### What it does count

- **Each completed download through the page's path, as measured.** 20 token-path downloads (offband-site #105) and one browser download from the page's own code all counted one each. GitHub sees these as coming from Cloudflare's address, not the user's, so the collapse of repeats from one address that the tokenless URL showed did not happen here. The tests covered up to 20 downloads in a session. They did not cover sustained volume over days.
- **Firmware downloads through the Download menu** use the same path, so they count the same way. The exception is the nRF52 bootloader files in that menu, which the site serves itself; they are not GitHub release assets and add nothing to any count.

### What it does not tell you

- **Flashes.** The page downloads before it asks for the port, so canceled and retried clicks count. F2's five counts for one flash show how far apart the two can be. Fetching only after a port is chosen is reported to offband-site and not yet shipped. The count also misses the other direction: a file saved from the Download menu, or picked through Custom Firmware, can be flashed onto any number of boards with no further count. So it is neither an upper nor a lower bound on flashes; it counts download attempts.
- **Successful flashes.** A download that is followed by a failed write still counts.
- **People.** One person flashing three boards is three counts. Three people sharing one downloaded file is one.
- **Downloads that bypass the page.** A click on the asset on GitHub's release page, or a script on `browser_download_url`, is counted however GitHub counts that URL. The one test of it, 5 full downloads from one address in 25 seconds on 2026-12-23, raised the count by 1. Whether that is a per-address rule, a time window, or something else was not tested. Those counts are in the same total and cannot be told apart from the page's.
- **Comparisons with counts from before 2026-12-27.** Earlier counts came only through GitHub's own links, where repeats from one address collapsed in that test.
- **Partial, aborted, ranged or HEAD requests.** Every measurement above is a completed full download. Epic A's plan (A3) also called for HEAD, ranged and aborted requests. Those were never run on either path: Epic A's finding (offband-site [#92](https://github.com/OffbandMesh/offband-site/issues/92)) rests on the #2367 probe, with no separate probe. Whether a download cut off part-way counts is unknown.

## Still open

- **Fetch after the port is chosen:** sent to offband-site on 2026-12-27, for both Flash and nRF52 Erase. It brings the count much closer to flashes.
- **Flash a file from disk on the board's own screen:** today Custom Firmware is only on the first screen, and it drops the chosen board. Sent to offband-site on 2026-12-27.
- **nRF52 erase images:** [#2692](https://github.com/OffbandMesh/meshcore-firmware/issues/2692).
- **A tester's Edge report:** offband-site [#112](https://github.com/OffbandMesh/offband-site/issues/112).
