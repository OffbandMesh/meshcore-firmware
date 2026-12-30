# Epic PLAN: a DMs tab, on a tab bar that scrolls, with message requests

| | |
|---|---|
| **Epic** | [#2633](https://github.com/OffbandMesh/meshcore-firmware/issues/2633) · Citadel `Crosswire-w2q` |
| **Serves** | Feature #1313, the on-device companion GUI ([its plan](../PLAN.md)), under Initiative #1312 |
| **Builds on** | Epic F, message-request alerts ([#2490](https://github.com/OffbandMesh/meshcore-firmware/issues/2490), PR [#2717](https://github.com/OffbandMesh/meshcore-firmware/pull/2717), merged `4edba8e8`), and single-key DM introductions ([#2327](https://github.com/OffbandMesh/meshcore-firmware/issues/2327)) |
| **Status** | Mockups approved and §8 ruled by the owner, 2026-12-27. The plan is approved when the Epic PR merges |
| **Mockups** | [epic-z-dms-mockups.html](epic-z-dms-mockups.html), approved 2026-12-27 |
| **Owner** | @Strycher |
| **Last updated** | 2026-12-30 |

## At a glance

- **What:**
  - A sixth tab, DMs, for person-to-person messages. Chat keeps channels only.
  - The tab bar scrolls, so tabs keep their size and later tabs cost no width.
  - Message requests (introductions) reach the GUI with the same functionality the Offband client has: start one by sending a DM, see pending requests, accept or decline them, and see on your own message whether it is waiting or was not accepted, and why.
- **Why:** the owner asked for a DMs tab on 2026-12-25. On 2026-12-27 he asked that introductions be reachable from a GUI device: *"What I want is to have parity with the functionality we put into client to initiate an introduction by sending a DM. So interface wise, I should be able to initiate contact from a GUI device. When I receive an incoming, I should have a place to see the pending invitations and then accept or decline them. Just like client. It doesn't have to look identical since we're talking differences between phone and device, but it needs to be full parity."*
- **Where:** every GUI board: Heltec V4 TFT, Heltec V4 R8 TFT, LilyGo T-Deck and LilyGo T-Deck Pro.
- **Done when:** on all four boards every tab is reachable by touch and by buttons or keys, DMs and Chat each list and count only their own threads, and an introduction completes in both directions between a GUI radio and a second radio, with the client's texts and states.

## 1. Diagnosis

Tags: [read] means read in source at `firmware-base` `9fee19b6`.

| # | Finding | Evidence |
|---|---|---|
| 1 | The tab bar is built for exactly five tabs. Each tab is `_lay.w / 5` wide in portrait and `rail_h / 5` tall on the landscape rail, so a sixth tab doesn't fit without a layout change. | [read] `ui-gui/Screens.cpp` `GuiShell::buildTabs`; `Screens.h:31` `enum class Tab { Home, Chat, Nodes, Map, Setup, Count }` |
| 2 | On the landscape rail (layout class B) the tabs run top to bottom, so "scrolls" means up and down there and sideways in portrait. | [read] `buildTabs`, `LV_FLEX_FLOW_COLUMN` when `landscape()` |
| 3 | Chat lists every thread kind: channels, DMs and rooms (`ThreadKind { Channel, Direct, Room }`). | [read] `GuiShell::buildChats`; `src/helpers/gui/MsgStore.h:36` |
| 4 | A DM started from a node's detail opens under Chat (`_tab = Tab::Chat`). | [read] `GuiShell::actPressed`, `NodeAct::Count` |
| 5 | **Starting an introduction already works from the GUI.** The GUI sends a DM through the same `sendDm` path as the client, and that path sends the introduction (DMK1) when the recipient may not know this radio. No new send path is needed; a test pins it. | [read] `MyMesh.cpp` `sendDm` / `introEligible`; the GUI's `cmdSendDirect` |
| 6 | **Sender side, partly there.** When the far radio declines, revokes or expires a request, the GUI marks the message Failed (the generic red mark), and the reason is dropped. When the far radio holds the request, the GUI marks nothing, so the message keeps showing "sending". The client shows "waiting for them to accept" and five reason texts. | [read] `MyMesh::handleIntroReceipt` (`_gui_ack_seq` → `Delivery::Failed` on revoke; nothing on held); `MsgStore.h:37` `Delivery { None, Sending, Delivered, Failed }` |
| 7 | **Receiving side, absent.** The GUI refers to introductions nowhere. Held requests (`_held_intros`), pending senders (`_pending_intros`), accept (`releaseHeldIntros`) and decline (the 0x22 path) are all private to `MyMesh`. | [read] `MyMesh.h:689-718`; `MyMesh.cpp` 0x22 handler at the `OFFBAND_UI_INTRO_DECLINE` branch |
| 8 | Epic F added what the GUI needs to read and announce requests: `HeldIntros::kSlots`, `senderAt(i)`, `countFrom(sender)`; `PendingSenders::kSlots`, `senderAt(i)`; and `AbstractUITask::notifyIntro(name, held)`, fired once per sender when their held count goes from 0 to 1. The ui-gui `UITask` doesn't override it yet. | [read] `src/helpers/IntroHold.h`; `AbstractUITask.h:161`; `MyMesh.cpp` `introAlertDue` |
| 9 | The client's DMs screen lists people only. Repeaters, room servers and sensors are excluded by type. | [read] client `lib/screens/dms_screen.dart:83-94` (OffbandMesh/meshcore-client `3a2460b3`) |
| 10 | No GUI board overrides `OFFBAND_INTRO_HELD`, so `HeldIntros` has its full 32 slots on all four. The only zero-slot build is the Heltec V2, which has no GUI, but the new accessors must still compile and return empty there. | [read] `IntroHold.h`; `variants/heltec_v2/platformio.ini:228` is the only override; #2557 |

## 2. Client parity

The bar is the Offband client 1.9.0+74. "GUI today" is `firmware-base` before this Epic.

| Client behavior | GUI today | This Epic |
|---|---|---|
| Start an introduction by sending an ordinary DM | Works (finding 5), but the conversation opens under Chat | Opens under DMs. A test pins that a GUI DM to a stranger sends the introduction |
| Own message held: **"Waiting for them to accept your message request."**, waiting icon | Stays on "sending" | New state, Waiting, with that text and a waiting mark |
| Own message not accepted, with a reason: | Red Failed mark, reason lost | New state, Not accepted, with the reason's text and a not-accepted mark: |
| · no reason or unknown | | "Not accepted. They may not have seen the request." |
| · 1, the far radio was full | | "Their radio could not take the request right now." |
| · 2, expired | | "The request expired before anyone answered." |
| · 3, declined | | "They declined your message request." |
| · 4, blocked | | "You are blocked on their radio." |
| · 5, requests off | | "They do not accept message requests." |
| Waiting ends after 24 h with no answer, as "not accepted" with no reason | — | The same, resolved when the thread is drawn against the message's own time, so it survives a reboot |
| Requests at the top of DMs: "{name} wants to message you", "Key {12 hex}", "1 message waiting" / "{n} messages waiting" | Absent | A Requests section at the top of DMs with the same three lines |
| Accept: the sender becomes a contact and the held messages are delivered into their thread | Absent | Accept, through the radio's existing accept path |
| Decline: the request is dropped and the sender gets "declined" | Absent | Decline, through the same path the client's decline (0x22) takes |
| DMs badge counts unread DMs plus requests | No DMs tab | The same |
| One notification per sender: title the name, body "wants to message you"; opening it goes to DMs | Absent: the GUI has no on-screen notification of any kind | The new banner (§3), raised through `notifyIntro`. Opening it goes to DMs with Requests in view (this also covers #2498) |
| No block button, no preview of the held text, no expiry shown, no settings | — | The same. Nothing beyond the client is added |

What the client shows with an Offband radio and what the GUI shows stay in step: an accept or decline on either one updates the other, because the GUI calls `_intro_inbound.changed(sender)` exactly as the client's commands do.

## 3. Design

### The tab bar

- **Fixed tab size, scrolling bar.** Tabs keep today's size: one fifth of the portrait width, and the rail's one fifth of its height. The bar holds `Tab::Count` of them and scrolls when they don't fit. Nothing in the layout names a count, so a seventh tab needs no layout change (a host test holds this).
- **The selected tab is always in view.** Opening a tab, or reaching it with next/previous, scrolls the bar the least distance that shows the whole tab. Six tabs at today's size are exactly one tab wider than the portrait screen, so no tab is ever cut part-way at the edge. Instead, a fade and a small arrow at the edge where tabs are hidden show there are more.
- **Input:** touch swipes the bar and taps a tab. Buttons, the trackball and keys move through all six with the bar following. On the T-Deck Pro, the keys that move between tabs today reach all six (owner, 2026-12-27).
- **Order:** Home, Chat, DMs, Nodes, Map, Setup (ruling 3).
- **Icons:** DMs is a person with a speech bubble; Chat keeps its speech bubble (ruling 4). Both are drawn for the one-color glyph font and as Noto color icons, as Epic Look did for the rest.
- **Badges:** a number on Chat and on DMs, each counting only its own threads (ruling 5). DMs adds pending requests to its number, as the client does.

### DMs and Chat

- **DMs** lists direct threads and room-server threads (each with its type tile), newest first, with the Requests section above them when any are pending. There is no "+": a message to a node starts from Nodes, as it does from the client's Contacts. Closing a thread is not in this Epic (§8).
- **The banner.** A new on-screen notification: a bar across the top of the screen, under the status strip, for about 4 seconds, showing the sender and the first line of the message. For a request it reads "{name} wants to message you". Tapping it, or Open on buttons, goes to the conversation under DMs, or to Requests. It shows nothing on the lock screen, which stays free of message content (#2218). Which messages raise it: §8 choice 4.
- **A request's sheet.** Tapping a request opens a sheet with its name, key and "N messages waiting", then Accept and Decline (§8 ruling 3). Focus starts on Accept. Back closes the sheet and changes nothing.
- **Chat** lists channels only (ruling 1). Its "+" still adds a channel, and its empty state drops "people who message you".
- **A DM from a node's detail** opens its conversation under DMs, with Compose up as today.
- **A DM notification** opens that conversation under DMs with the DMs tab selected (ruling 6).

### Message requests

- **Model.** `ShellModel` gains a request list and two actions. `UITask` implements them over new `MyMesh` methods:
  - `introRequestCount()` and `introRequestAt(i, out)`: name, key, held count. A request is a distinct sender with at least one message held, the same set the client's 0x23 sweep lists. It is built from `HeldIntros::senderAt` and `countFrom`, with the name from `PendingSenders`, or `intro-XXYYZZ` when that entry is gone. It returns empty when holding is compiled out.
  - `acceptIntro(key)`: adds the contact the way the client's add does (`AddIntent::Introduction`), which runs `releaseHeldIntros`. It reuses the add path, not a copy of it.
  - `declineIntro(key)`: the body of today's 0x22 handler, moved into a method that the 0x22 handler and the GUI both call: `_pending_intros.forget`, `_held_intros.drop` with `revokeHeld(..., Declined)`. Then `_intro_inbound.changed(key)`.
- **Delivery states.** `Delivery` gains `Waiting` and `NotAccepted`, appended so stored values keep their meaning. For a DM, the record's `echoes` byte (used only by channel sends) holds the not-accepted reason. `handleIntroReceipt` writes `Waiting` on held, and `NotAccepted` with the reason on revoke, in place of today's `Failed`. The texts live in one table next to the client's strings, with a test that pins all six.
- **Notification.** `UITask::notifyIntro` raises the GUI's notification with the sender's name and "wants to message you", and plays the DM sound. Opening it shows DMs scrolled to Requests.
- **Wire:** none. No new frame, sub-code or capability. The 0x22 handler's behavior is unchanged; only its body moves into a shared method.

## 4. Tasks

| Task | Content | Pts |
|---|---|---|
| **Z0** [#2722](https://github.com/OffbandMesh/meshcore-firmware/issues/2722) | Failing host tests first. **Tab bar:** order; next/previous over six tabs, including wraparound; the scroll offset that keeps the selected tab in view at each layout width and on the rail; a seventh tab in a test build needs no layout change. **Lists:** which threads each tab shows, and each badge's count, including requests. **Requests:** the request list from held and pending senders; empty at zero slots; accept releases the held messages; decline sends Declined and clears the request, identically from the GUI and from 0x22. **Sender states:** held → Waiting; revoked → Not accepted with each reason; the six texts; the 24 h read-time resolve; an unknown reason reads as no reason. Negative cases for each. | 3 |
| **Z1** [#2723](https://github.com/OffbandMesh/meshcore-firmware/issues/2723) | Mockups (approved 2026-12-27): the tab bar in portrait (240 px) and on the rail (320 px landscape), DMs with Requests, a request's Accept and Decline, Waiting and Not accepted in a conversation, the notification, and the T-Deck Pro's e-paper. Owner's yes before Z2. | 1 |
| **Z2** [#2724](https://github.com/OffbandMesh/meshcore-firmware/issues/2724) | The scrollable tab bar, six tabs, the DMs icon, both badges, and the T-Deck Pro's tab keys | 3 |
| **Z3** [#2725](https://github.com/OffbandMesh/meshcore-firmware/issues/2725) | The DMs tab (DMs and rooms) and Chat narrowed to channels. The banner, new. A node's DM and a tapped banner open under DMs | 3 |
| **Z4** [#2726](https://github.com/OffbandMesh/meshcore-firmware/issues/2726) | Requests on the GUI: the `MyMesh` methods (the 0x22 body moved into `declineIntro`), the Requests section, the Waiting and Not accepted states, and `notifyIntro` | 3 |
| **Z5** [#2727](https://github.com/OffbandMesh/meshcore-firmware/issues/2727) | Epic verification on the V4 TFT, the R8, the T-Deck and the T-Deck Pro, with the owner. Every tab reachable by touch and by buttons or keys. An introduction both ways between a GUI radio and a second radio: request shown, accepted, messages delivered; and declined, the sender seeing "They declined your message request." The client connected to the same radio stays in step. Heltec V2 builds with unchanged RAM | 2 |
| **Z5a** [#2870](https://github.com/OffbandMesh/meshcore-firmware/issues/2870) | The radio-side duplicates the audit found (section 9): one add-and-release, one sender name, one hold time | 1 |
| **Z5b** [#2871](https://github.com/OffbandMesh/meshcore-firmware/issues/2871) | The GUI shell duplicates the audit found (section 9): the banner line from `lockText`, one banner-blocked check, one tile frame, one count badge that follows Look, one FNV-1a. `nextTab` and `prevTab` removed | 2 |
| **Z5c** [#2872](https://github.com/OffbandMesh/meshcore-firmware/issues/2872) | Shared sheet buttons and list rows across every screen (section 9, G6 and G7), after Z5a and Z5b | 2 |
| **Z5d** [#2891](https://github.com/OffbandMesh/meshcore-firmware/issues/2891) | Three display bugs Z5c's screenshots showed (section 9): the number pads' keys, the cursor on a filled button, characters the fonts lack | 1 |
| **Z6** [#2728](https://github.com/OffbandMesh/meshcore-firmware/issues/2728) | Push, the Epic PR, and merge | — |

**Stops:** the mockups' yes before Z2, and the bench at Z5. Merge: one PR, approved by the owner's merge token.

## 5. Grants and authorization

| Term | Proposed |
|---|---|
| **What approving this plan authorizes** | Building Z0–Z5 as written, in order |
| **Merges** | 1: the Epic PR at Z6 |
| **Verification** | Owner: the PR, and his bench of the Z5 image |
| **Flash** | Not in the grant: one go per flash, naming the device |

```grant-terms
{
  "epic_chain": [2633],
  "chain": false,
  "verification": { "mode": "owner" },
  "merge": { "budget": 1, "basis": "one merge for Epic Z (#2633)" },
  "flash": null,
  "reset": null,
  "expires_after_hours": 168
}
```

## 6. Can't-tell branches

| Where | Can't tell what | Does |
|---|---|---|
| Request list (Z4) | A held sender has no pending entry, so no name | **stop** guessing a name: the row uses `intro-XXYYZZ` from the key (`MyMesh::introContactFor`), the same name the client is given in 0x23 |
| Accept (Z4) | The contact table is full | **stop**: the request stays, and the row says the contact list is full. Nothing is dropped |
| Receipt (Z4) | A revoke reason outside 1–5 | **stop**: shown as "not accepted" with no reason, as the client does |
| Stored state (Z4) | An older firmware reads `Waiting` or `NotAccepted` after a downgrade | Checked in Z0 [read]: today's `deliveryMeta` draws an unknown value as no status (`default: blank`), and the conversation view tests only for `Failed` and `Sending`. A downgraded radio shows those messages with no mark, which is harmless. No change needed |

## 7. Verification

- `pio test -e native` (Z0's suites, failing first), `pio run` on each GUI env and on `Heltec_v2_companion_radio_ble`, and the CI matrix (`ci-green`).
- The owner's bench at Z5, on all four boards, with captures streamed to disk.

## 8. Your choices

**Ruled by the owner, 2026-12-27:** *"Rooms in DMs, leave close out, sheet for accept/decline"*

| # | Question | Ruling |
|---|---|---|
| 1 | Room servers are in Chat today. With Chat channels only, where do they go? | **DMs**, with the room's tile |
| 2 | The client's DMs lets you close a thread, with an undo. That isn't an introduction feature. | **Left out** of this Epic |
| 3 | Accepting or declining | **A sheet**: tapping a request opens it, with Accept and Decline |

**Ruled by the owner, 2026-12-27, with the mockups' approval:** *"Mockups approved, b"*

| # | Question | Ruling |
|---|---|---|
| 4 | The GUI has no on-screen notification today, only the sound and the unread counts (`UITask::newMsg` stores the count and nothing more). Ruling 6 and request parity both need one, so this Epic adds a banner. Do channel messages raise it too? | **B: channels too**, when the channel's notification mode is All, or Mentions and the message mentions you. Muted channels (Off) raise nothing. Tapping a channel's banner opens the channel under Chat |

## 9. Duplicate-code audit (2026-12-29)

After the Z5 bench the owner asked whether Epic Z had rewritten anything the codebase already had. Two read-only reviews swept every file Epic Z touches, one on the radio side and one on the GUI side. Each finding below was checked by hand against the source before an issue was filed. Fixed before Z6, in the order below.

**Radio side, Z5a ([#2870](https://github.com/OffbandMesh/meshcore-firmware/issues/2870)):**

| # | Found | Fix |
|---|---|---|
| R1 | The `dm.intro auto` path repeated `addContactAndRelease` step by step | It calls `addContactAndRelease`. The order moved to `intro_dm::addAndRelease` in `IntroHold.h`, so it is host-tested |
| R2 | `intro-XXYYZZ` was built in `introRequestName` and again in `MyMesh`'s `introContactFor` | Both take `intro_dm::introSenderName` |
| R3 | `kIntroWaitSecs` repeated the 24 h of `intro_dm::kDefaultHoldSecs` | The constant moved to `IntroHoldSecs.h`, which has no mesh headers, and `kIntroWaitSecs` is defined from it |

**GUI shell, Z5b ([#2871](https://github.com/OffbandMesh/meshcore-firmware/issues/2871)):**

| # | Found | Fix |
|---|---|---|
| G1 | The banner built "sender: text" by hand instead of calling `lockText` | It calls `lockText`, which now stops at the first line for every caller. A DM's line no longer names its sender, as the lock screen's never did |
| G2 | The banner-blocked test was written four times | `GuiShell::bannerBlocked()` |
| G3 | The request "?" tile and the banner's "#" tile repeated `typeTile`'s frame | `tileFrame()` and `glyphTile()`; `typeTile` uses `tileFrame` |
| G4 | The tab badge was a third copy of the count badge, with a fixed radius that ignored Look | `countBadge()` for all three; the tab badge is square under Classic, as the others are |
| G5 | FNV-1a was hand-coded three times | `helpers/gui/Fnv1a.h` |
| — | `nextTab` and `prevTab` had no caller but their tests | Removed |

**Shared widgets, Z5c ([#2872](https://github.com/OffbandMesh/meshcore-firmware/issues/2872)):** these reach screens that were on `firmware-base` before Epic Z, so they come after Z5a and Z5b and are bench-checked on the V4 TFT and the T-Deck Pro.

| # | Found | Fix |
|---|---|---|
| G6 | The backdrop close, the button row and each button's press wiring, repeated in the request sheet, `offerZone`, `openLeaveSheet` and `openSheet`; and, found while fixing it, in Settings' `openSetSheet` | `sheetBackdrop(close)`, `sheetButtonRow()`, `sheetButton()`, `sheetItem()` and `sheetButtons()`. Settings keeps its own cursor, so it shares how a button looks and not what a press does |
| G7 | The list-row frame and its text column, repeated in the chat and DM rows, the request row, `nodeRow` and the channel screens; and, found while fixing it, in `setRow` and the Classic Settings list | `listRow()`, `rowText()` and `rowLine()` |

One thing looks different: `rowLine()` passes every line through `userText()`, so the Frequency and TX power hints on the Radio page show "-" where the fonts' missing en dash drew an empty box. `OFFBAND_GUI_SHOTS` writes every sheet and list for a before-and-after comparison.

**Display bugs, Z5d ([#2891](https://github.com/OffbandMesh/meshcore-firmware/issues/2891)):** Z5c's screenshots showed three bugs that were there before it. The owner asked on 2026-12-30 for them to be fixed in this Epic.

| Bug | Cause | Fix |
|---|---|---|
| The Frequency and PIN pads put two keys across, not three; the Position pad lost its fourth in landscape | LVGL takes the sheet's 1 px top border off both sides, so each row was 2 px too wide for the pad | The pad's width allows for the border |
| The cursor can't be seen on Accept, "Use <zone>" or, in Mono HC, a filled Settings button | It is drawn in the fill's color | `sheetCursor()`, for both kinds of sheet: on a filled button the cursor takes the button's text color |
| An empty box for the en dash in the number sheets' ranges and the arrow in "Discard changes?" | The fonts have neither, and `label()` set its text as given | `label()` goes through `userText()`, and the arrow gets the stand-in "->" |

**Reused correctly, no change:** the 0x22 decline and the GUI's Decline run one `declineIntro`; `bannerBar` is shared by both banners; `TabStrip` duplicates nothing.

## 10. Bench and review, before the PR (2026-12-30)

**Bench (Z5, [#2727](https://github.com/OffbandMesh/meshcore-firmware/issues/2727)).** An introduction was accepted in each direction between the R8 and a T1000-E, and the owner looked at all four boards and passed them. The decline check was skipped by the owner: *"I'm skipping the decline test, I've tested sufficiently."* Host tests cover it; no decline has gone over the air between two radios.

**Review (Gemini 3.8 Flash, [#2728](https://github.com/OffbandMesh/meshcore-firmware/issues/2728)).** Nine findings. One led to a real bug, fixed here, after the bench image:

| Bug | Fix |
|---|---|
| A request answered on the client while another request's sheet was open left its row in DMs once the sheet closed, and tapping that row opened the other sender's request | The list is redrawn whenever it differs from what is drawn, and a press opens the request that was pressed, by key, or nothing |

The other eight don't hold: each is answered in the PR.
