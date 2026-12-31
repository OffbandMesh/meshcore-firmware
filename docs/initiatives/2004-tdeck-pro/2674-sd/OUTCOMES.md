# T-Deck Pro SD card on one shared SPI bus: outcomes

Feature [#2674](https://github.com/OffbandMesh/meshcore-firmware/issues/2674). Plan of record: [PLAN.md](PLAN.md).

## In short

The T-Deck Pro's touchscreen build now uses its micro-SD card. The e-paper panel, the radio and the card share one SPI bus under ESP-IDF's bus lock, the model the color T-Deck uses, and the panel runs on our own driver. A screen refresh no longer stops the main loop, so the radio is read while the glass changes.

Before this Feature the card was held off the bus, and every refresh stopped the loop for 0.7 to 1.2 seconds. In the baseline run, 4 of 201 timed packets were lost and 31 waited more than 100 ms.

**One goal was not met.** The plan's bar for the soak was no packet lost. With all three devices busy for two hours, 4 of 742 timed packets were lost. Three of them line up with saves to internal flash, which hold the loop and were there before this Feature. The owner decided on 2026-12-31 that this is fixed after this Feature's PR, on [#1503](https://github.com/OffbandMesh/meshcore-firmware/issues/1503).

## What shipped

| Epic | What | Landed |
|---|---|---|
| **A** [#2698](https://github.com/OffbandMesh/meshcore-firmware/issues/2698), baseline | The "before" numbers, and the bus rule as a check | PR [#2719](https://github.com/OffbandMesh/meshcore-firmware/pull/2719), `9fee19b6`, 2026-12-27 |
| **B** [#2699](https://github.com/OffbandMesh/meshcore-firmware/issues/2699), one bus | `Uc8253.h`, our own driver for the panel's controller, on ESP-IDF's `spi_master`. The radio uses `EspSharedSpiHal`, as on the color T-Deck. | In the PR that adds this record |
| **C** [#2700](https://github.com/OffbandMesh/meshcore-firmware/issues/2700), the card | `PIN_SD_CS=48` in the touchscreen build, through the existing `GuiSd` and `SdCard` code. The bus rule is now a check in `ci-green`. | Same PR |
| **D** [#2701](https://github.com/OffbandMesh/meshcore-firmware/issues/2701), refresh off the loop | A refresh is a set of short steps. Taps, keys and buttons made during one are kept and act after it, in order. | Same PR |
| **E** [#2702](https://github.com/OffbandMesh/meshcore-firmware/issues/2702), integration | `BenchSoak.h`, a bench-only test the board runs by itself, and this record | Same PR |

The duplicate-code audit of 2026-12-30 (plan §12) is in the same PR. Its card fixes reach the color T-Deck and the V4-R8 too: a card with nothing to copy no longer costs two reads of the whole message store on every loop pass, and the SD card page redraws only when something on it changes.

## Before and after

All on `tdeck-pro-1`, with a second radio sending one timed packet every 10 s.

| | Before (A1, 2026-12-27) | Busy screen, 40 min | Screen, card and radio busy, 2 h 5 min |
|---|---|---|---|
| Timed packets lost | 4 of 201 | 0 of 239 | 4 of 742 |
| Packet waits over 100 ms | 31 of 201 timed packets | 2 of all 501 packets | 28 of all 1,857 packets |
| Longest wait | 1,017 ms | 426 ms | 693 ms |
| Partial refresh, median | 702 ms | 734 ms | 748 ms |
| Of that, the panel's own time | 690 ms | 677 ms | 706 ms |
| Main loop during a refresh, median | stopped | 1,784 passes | 52 passes |

- **A refresh isn't faster.** Most of it is the panel's own waveform, which no driver can shorten. Both test runs also redrew the whole screen every time, so more of their refreshes sent a full image. The gain is that the loop runs meanwhile.
- **Screen, card and radio busy (E1, [#2932](https://github.com/OffbandMesh/meshcore-firmware/issues/2932), 2026-12-31).** The board wrote 484,644 blocks of 4 KB to the card, reading back and checking each later block: none wrong, no card error. There was no SPI error and no reset. All 746 replies were queued to send, and the repeater's count rose by 750.
- **The card (C2, [#2919](https://github.com/OffbandMesh/meshcore-firmware/issues/2919), 2026-12-30).** A card that wouldn't mount was formatted from the screen, and the 1,000 messages in flash were copied to it. It mounts at boot. Pulled while running, it was noticed with no packet lost; put back, it caught up 23 messages.

## Owner's bench result

2026-12-31, on `tdeck-pro-1`: "Yes, all looks good," when asked whether it looks right, takes taps and typing, and sends a message. The unit's log covers the screens and the taps. It doesn't show a letter typed or a message sent from the screen on this version: the only keys logged since the flash are Alt, Sym and Backspace. The radio itself sends, as the soak's replies show. The owner still finds it slow and suspected redraws that had never been dealt with. The log from that session supports it: see "What's left".

## What we learned on the way

- **A save to internal flash is now the longest regular thing that holds the loop.** With the board idle, one slice of a contacts save took 1,641 ms, and a packet waited 1,541 ms.
- **Damaged packets come and go, and the cause isn't known.** There were none in 1,600 packets from 12 to 3 AM on 2026-12-31, then 10% in one hour with the card and screen idle, when the bench repeater had 4%. The build from before this work had an hour of 10.5%, so this Feature's code isn't the cause.
- **Formatting a card holds the main loop for about 17 seconds.** That is the shared card code, which formats on the main loop.

## What's left

- **The lost packets,** [#1503](https://github.com/OffbandMesh/meshcore-firmware/issues/1503), next after this Feature's PR.
- **The screen redraws itself too often,** [#2952](https://github.com/OffbandMesh/meshcore-firmware/issues/2952). Left alone, Home was redrawn 29 times in 106 seconds, and a tap that lands during a redraw waits for it. It was there before this Feature.
- **The battery gauge's driver,** ours or LilyGo's library: the owner's decision on [#2930](https://github.com/OffbandMesh/meshcore-firmware/issues/2930).
- **Duplicates that reach other boards,** [#2931](https://github.com/OffbandMesh/meshcore-firmware/issues/2931).
- **Offline maps on this board,** [#2685](https://github.com/OffbandMesh/meshcore-firmware/issues/2685), can start once this merges.
- **Release builds.** Both T-Deck Pro images are still diagnostic builds, in no release.
