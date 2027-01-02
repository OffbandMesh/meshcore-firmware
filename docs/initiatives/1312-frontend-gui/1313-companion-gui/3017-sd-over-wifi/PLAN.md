# Epic PLAN: read the SD card's files over Wi-Fi

| | |
|---|---|
| **Epic** | [#3017](https://github.com/OffbandMesh/meshcore-firmware/issues/3017) · Citadel `Crosswire-oyv` |
| **Serves** | Feature #1313, the on-device companion GUI ([its plan](../PLAN.md)), under Initiative #1312 |
| **Plan task** | [#3018](https://github.com/OffbandMesh/meshcore-firmware/issues/3018) · Citadel `Crosswire-351` (this plan; outside the grant chain) |
| **Build chain** | F0 → F1 → F2 → F3 → F4 → F5. Task issues are filed when this plan merges. |
| **Status** | All five choices are in and the mockups are approved (2027-01-02). Approval by merge. |
| **Owner** | @Strycher |
| **Last updated** | 2027-01-02 |

## At a glance

- **What:** with Wi-Fi on, a browser or `curl` on the same network can list the SD card's folders and copy its files, after giving the radio's PIN. It is read only.
- **Why now:** the card holds the diagnostic log, the saved messages and the maps. Today the only way to read any of them is to pull the card out.
- **How:** a small web server of our own. It uses the Wi-Fi connection that is already up and runs in the main loop, so it adds no second Wi-Fi stack, no task and no library. One switch in Settings turns it on.
- **Done when:** the log is copied off a running radio, byte for byte, while the phone stays connected and messages still arrive, and the memory it uses is measured and recorded.

**Requirements (owner, 2027-01-02):** the device PIN at a minimum. No TLS needed. No memory spent on a separate Wi-Fi stack; only access point mode could justify one.

## 1. Diagnosis

Tags: [read] means read in source; [verified] means observed on hardware; [unverified] means not yet established.

| # | Finding | Evidence |
|---|---|---|
| 1 | With Wi-Fi and Bluetooth both on, the V4 R8 TFT had about 39 KB of internal memory free, 31 KB at the lowest, and a largest block of 29,684 B. No phone was connected at the end of that run. | [verified] WR8, build `69108e6`, 2027-01-02 |
| 2 | `ESPAsyncWebServer` runs on a task of its own, with a 16 KB stack by default and a queue of 64 events. Finding 1 leaves no room for that by default. | [read] `AsyncTCP.h` (`CONFIG_ASYNC_TCP_STACK_SIZE 8192 * 2`, `CONFIG_ASYNC_TCP_QUEUE_SIZE 64`) |
| 3 | The framework's own `esp_http_server` also runs on its own task: a 4 KB stack from internal memory, and up to 7 connections by default. | [read] `esp_http_server.h` (`HTTPD_DEFAULT_CONFIG`) |
| 4 | Every use of the card today runs in the main loop: the message archive, the diagnostic log, mounting and formatting. A server on another task would read the card while the loop deletes, renames or unmounts. FatFs locks single calls (`FF_FS_REENTRANT 1`), but not a file against being deleted while it is open (`CONFIG_FATFS_FS_LOCK=0`). | [read] `GuiSd.cpp`, `SdDiagLog.cpp`, `ffconf.h`, `sdkconfig` |
| 5 | `WifiLink::serveApps()` opens the app's port when Wi-Fi is up with the switch on, and closes it before the network goes. A file server can open and close at the same two points. | [read] `WifiLink.cpp` |
| 6 | Sending without blocking already exists, with host tests: `TcpSendCursor` and `tcpSendAdvance()`, which drop a client that takes nothing for 10 s. | [read] `WifiLifecycle.h`, `SerialWifiInterface.cpp` |
| 7 | The card is mounted with at most 4 files open at once. On `firmware-base` the archive holds 2 and the log takes 1, so one copy fits, with nothing to spare. On the maps branch the map holds up to 4 more and a download 1, which is already over the limit. | [read] `SdCard.cpp` (`max_files = 4`), `GuiSd.cpp`; `epic/1700-offline-maps` at `d3d7a43d`. Reported to that branch's agent 2027-01-02. |
| 8 | Each slot holds a buffer of up to 4 KB inside the file record, whether or not a file is open. The framework prefers PSRAM for it. | [read] `ff.h` (`FIL`), `sdkconfig`; [unverified] what one more slot costs on a radio |
| 9 | At 4 MB the diagnostic log deletes its old file and renames the current one. If a copy has either open, the reader would get wrong data. | [read] `SdDiagLog.cpp` |
| 10 | `MyMesh::getBLEPin()` is the PIN in use, including the random one made at boot when none is set. Settings › Connectivity shows it. A PIN has 6 digits, from 100000 to 999999. | [read] `MyMesh.cpp`, `BlePin.h` |
| 11 | Three boards have a card slot and Wi-Fi in a touchscreen build: the V4 R8 TFT, the T-Deck and T-Deck Plus, and the T-Deck Pro. The V4 TFT has no slot. | [read] the variant inis (`PIN_SD_CS`) |
| 12 | After an unclean restart with Wi-Fi on, Wi-Fi comes back off (Epic W, ruling 3). The log of a crash can then be read only once someone turns Wi-Fi on again on the radio. | [read] the Feature plan, Epic W |
| 13 | How fast a copy runs, and what it does to the phone's link, LoRa receive and the screen, is not known. The card shares its bus with the screen, and on the T-Decks with the radio. | [unverified]; F4 measures it |

## 2. Scope

**In:** F0–F5 below, on every touchscreen companion build with a card slot (finding 11), normal and `_diag`.

**Out:**
- writing, renaming or deleting over Wi-Fi
- access point mode. The radio joins a network; it doesn't make one. Reading the card where there is no network would be its own Epic.
- TLS, as ruled. The PIN and the files cross the network unencrypted.
- serving while only a map download has Wi-Fi up. Apps can't connect then either.
- a file page in the Offband client
- radios without a screen

## 3. Design

- **One small server, in the main loop.** It listens on port 80 and ticks beside `WifiLink`. Each pass does at most one short step: take a connection, read part of a request, or read one block of a file and send what the socket will take. Nothing waits.
- **One copy at a time.** Browsers open spare connections that never send anything, so one that has sent no request gives way to a newer one. A request not complete after 10 s is dropped. Every reply says `Connection: close` and closes. At most two clients are held: the one being served and one waiting.
- **Requests:** `GET` and `HEAD` only. Anything else gets 405. A request over 1 KB gets 431. Header names are matched in any case, as HTTP requires.
- **The PIN** is sent the standard way (HTTP Basic). A browser shows its own box, and `curl -u :PIN` works. The user name is ignored. Nothing is sent before the PIN is right, not even whether a file exists. Replies say `no-store`, so a browser keeps no copy.
- **Wrong PINs:** after 5 in a row, every request is refused for 60 seconds, the right PIN included. Trying all 900,000 PINs would take at least 125 days. A request with no PIN, which is how every browser starts, isn't counted. The count is for the whole radio, because one person can use many addresses. So someone on the network can keep it refusing, but learns nothing by it. Turning the switch off and on clears the wait.
- **Paths** are decoded once and checked before the card is touched. A part that is empty or only dots and spaces, a `\`, or a control character is refused. `/sd` is then put in front, so a path can't name anything else on the radio.
- **A folder** is a plain page: names, sizes and links, in the order the card gives them. It is sent as the folder is read, so a large one needs no large buffer. Names are escaped.
- **A file** is sent at the size it had when the copy started, so a log that is still growing ends cleanly. A copy can be resumed (one `Range`), which matters for maps. A file over 2 GB is listed but not sent, because the card's file calls take a signed 32-bit offset.
- **A file being changed.** The log's rotation waits while a copy has either log open. Before a saved map is deleted or replaced, its copy is ended. A copy that ends early is shorter than announced, so a browser and `curl` both report it as failed.
- **The card going away.** `GuiSd::closeArchive()` already runs before every unmount, format and card error. The server's file is closed there.
- **Memory:** nothing while the switch is off. While serving: one request buffer, one file buffer, and the sockets. F4 measures it against a limit of 8 KB of internal memory.
- **Log:** one line per request with the result, bytes and time, and one when it starts, stops or can't listen. Never the PIN or an address.

**Why not a ready-made server:** each needs its own task, and its stack from the memory finding 1 shows is short. Each would also read the card from outside the main loop (finding 4). What we need is small, and the sending part exists (finding 6).

## 4. Tasks

| Task | Content | Diagnosis |
|---|---|---|
| **F0** | **Room for one more open file.** Count what each build can have open, set the limit from that count, and put the count beside it. Check on a radio whether listing a folder takes a place too. Agreed with the maps branch first, which needs the same line changed. Memory at mount is logged before and after. The log reports the first time it can't open its file, where today it stops silently. | 7, 8 |
| **F1** | **The parts that need no radio**, in one header with host tests: reading a request, checking a path, checking the PIN and counting wrong ones, a `Range`, and writing a folder's page. The tests include requests arriving a byte at a time, oversized and broken ones, every way out of `/sd`, header names in any case, names with quotes and `<`, sizes around 2 GB, and the clock passing its 49.7-day limit during the wait. | 10 |
| **F2** | **The server**, opened and closed with the app's port, with its log lines. Log rotation waits for a copy. The card's close path ends one. | 4, 5, 6, 9 |
| **F3** | **The switch**, to the approved [mockups](mockups.html), stored beside the Wi-Fi switch. The user guide for each board and the `docs/changes` record. | 10, 12 |
| **F4** | **Epic verification** on the V4 R8 TFT, T-Deck Plus and T-Deck Pro (§7). This is the TEST task. | 1, 13 |
| **F5** | **Push, the Epic PR, and merge.** | — |

Each build task leaves host tests in CI and gets a Gemini review, recorded on its issue, before it closes.

**Order:** F0 → F1 → F2 → F3 → F4 → F5. F1 touches nothing that exists and can go first. F0 and F2 change `SdCard.cpp`, `GuiSd` and `SdDiagLog`, which the maps branch also changes, so they start from `firmware-base` after Epic O merges, or earlier if its agent agrees.

**rc1:** this Epic runs beside other work. Starting it doesn't wait for rc1, and rc1 doesn't wait for it (ruling 5). Files are reserved and announced on Agent Mail before each edit.

## 5. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Running F0–F5 as written, in order, without a go per task | The autonomous chain after agreement |
| **Merges** | 1: the Epic PR (F5) | One branch, one PR. This plan's own PR merges as the approval and uses no budget. |
| **Epic verification** | The owner: the bench result in F4 | Hardware is his |
| **Stops** | The bench, at F4. The mockups' yes is given (2027-01-02). | Everything else runs back to back |
| **Flash** | Not in the grant: one go per flash, naming the device | Three boards, and a flash budget covers one |

```grant-terms
{
  "epic_chain": [3017],
  "chain": true,
  "verification": { "mode": "owner" },
  "merge": { "budget": 1, "basis": "One PR for Epic #3017, carrying F0-F4 and closed out by F5. This plan's own PR merges as the approval and uses no budget." },
  "flash": null,
  "reset": null,
  "expires_after_hours": 168
}
```

## 6. Can't-tell branches

| Where | Can't tell what | Does |
|---|---|---|
| No PIN is in use | Whether the card should be open to anyone | Doesn't serve, and the log says why. Files are never served without a PIN. |
| A read fails mid-copy | Whether the card is bad or was pulled | Ends the copy and reports a card error, as a failed archive write does. |
| The port won't open | Why | Logs it once and tries again at the app port's interval. Settings says it couldn't start. |
| F0, a build's count of open files | Whether a path was missed | Stop. The limit isn't guessed upward. |
| F4, memory use is over 8 KB, or the phone drops during a copy | Whether slower copying is enough | Stop and report the readings. The limit isn't loosened. |

## 7. Verification

- **Host tests (CI):** F1's list, and F2's rules for when rotation waits and when a copy ends.
- **Builds (CI):** the full `ci-green` matrix on the Epic PR.
- **On each board, run from the PC:**
  1. With no PIN and with a wrong one, nothing is listed or sent. The sixth wrong PIN in a row is refused, and the right one works a minute later.
  2. The log and one large file copy twice with the same checksum, and a copy cut halfway resumes to the same checksum.
  3. Free memory is recorded before, during and after a copy. After 50 copies and 100 quick page loads it is back where it started, and the app's port still takes a connection.
  4. Copy speed is recorded. The longest main loop pass, the screen's redraw time and the packets received are compared with the same length of time without a copy, with the phone connected.
- **With the owner, on one board:** the switch and its wording, a browser on his phone or PC, and the card pulled during a copy, which must not restart the radio.

## 8. Done when

- [ ] A browser and `curl` list the card's folders and copy its files after the PIN, on all three boards.
- [ ] Without the right PIN, nothing about the card is given out.
- [ ] A copied file matches the one on the card.
- [ ] The phone stays connected and messages arrive during a copy, and its effect on the main loop, the screen and packets received is measured and recorded.
- [ ] Internal memory use stays within 8 KB while serving, and is zero with the switch off.
- [ ] Nothing is written to the card by a request.
- [ ] The Epic PR is merged.

## 9. Your choices

| # | Choice | A | B | Recommended | Owner |
|---|---|---|---|---|---|
| 1 | Which server | **Our own small one**, in the main loop | A ready-made one, with its own task and stack | ⭐ A | **A** (2027-01-02) |
| 2 | What it shows | **Everything on the card**, which includes saved messages | Only logs and maps | ⭐ A. The PIN guards it, and you asked to stop pulling the card. | **A** (2027-01-02) |
| 3 | The switch | **Its own, off until turned on**, then remembered | On whenever Wi-Fi is on | ⭐ A | **A** (2027-01-02) |
| 4 | Where the switch goes | **Settings › SD card** | Settings › Connectivity | ⭐ A. It's about the card, and Connectivity is already long. | **A** (2027-01-02) |
| 5 | When | After rc1 | In rc1 | ⭐ A. It changes card code the maps branch is also changing, and it needs a bench on three boards. | **Neither gates the other** (2027-01-02). It can be worked on beside other work now, and rc1 doesn't wait for it. |

## 10. Review

Gemini (`gemini-3.8-flash`, 2027-01-02, $0.0556) reviewed this plan against `WifiLink.cpp`, `SerialWifiInterface.cpp`, `WifiLifecycle.h`, `GuiSd.cpp`, `SdCard.cpp`, `SdDiagLog.cpp` and `BlePin.h`. Disposition:

| Finding | Disposition |
|---|---|
| Someone on the network can keep the wrong-PIN wait going and lock the owner out | **Accepted as a limit, and now stated.** Letting the right PIN through during the wait would remove the limit on guessing, and a count per address is avoided by changing address. The switch clears the wait. |
| Log rotation can delete a file being copied | **Already in the plan** (finding 9, F2): rotation waits. |
| Blocking `..` isn't enough to keep a path on the card | **Accepted in part.** Parts made only of dots and spaces are now refused. Refusing every `.` is **not adopted**: it would refuse `offband-diag.log`. |
| Closed connections linger and use up the sockets | **Accepted in part.** The plan now limits the clients held, drops unfinished requests and tests 100 quick page loads. Closing with a zero linger is **not adopted**, because it can cut off the end of a reply. |
| A folder listing may also take one of the open-file places | **Accepted as unproven.** F0 checks it on a radio before setting the limit. |
| Files over 2 GB overflow the offset | **Accepted.** They are listed but not sent, and the sizes around the limit are tested. |
| The server must close when Wi-Fi drops | **Already so.** `leaveNetwork()` calls `serveApps(false)` on every way off a network, and F2 closes there. |
| Header names in another case would count as wrong PINs | **Accepted,** with a test. |
| Nothing checks the screen or the radio during a copy | **Accepted.** §7 and §8 now name both. "Zero missed packets" is **not adopted** as the test, since packets are missed without a copy too. It is compared with the same time without one. |
