# Feature PLAN: joystick on-screen keyboard for the Wio Tracker L1 Pro and L1 Pro 1W

| | |
|---|---|
| **Feature** | [#2838](https://github.com/OffbandMesh/meshcore-firmware/issues/2838) · Citadel `Crosswire-hli` |
| **Serves** | Standalone. Requested by users of both boards. |
| **Status** | Draft. §9 choices ruled by the owner 2026-12-29. Approved when this PR merges. |
| **Owner** | Strycher |
| **Last updated** | 2026-12-29 |

## At a glance

- **What:** type and send a DM or channel message on a Wio Tracker L1 Pro or L1 Pro 1W itself, with its 5-way joystick and an on-screen keyboard, no phone needed.
- **Why now:** users of both boards asked for it. Today the boards can show an incoming message but can't send one.
- **How:** one Epic. It turns on the Offband screen set the QCC badge already runs (inbox, conversations, compose) for both boards' companion images, reads the joystick's up and down, and adds an on-screen keyboard that types into the existing compose line.
- **Done when:** on the owner's L1 Pro and the bench L1 Pro 1W, a message typed on the device goes out as a DM and as a channel message and arrives on a stock client, and both boards' user guides describe it.

## 1. Diagnosis

| # | Finding | Evidence | Effect |
|---|---|---|---|
| 1 | Both boards have a 5-way joystick: up 25, down 26, left 27, right 28 and press 29, plus a Menu button on 13. | [verified] `variants/wio-tracker-l1/variant.h:29-40`; the same lines in `variants/wio-tracker-l1-1w/variant.h` | All the input a grid keyboard needs is on the board. |
| 2 | The companion UI reads only press, left, right and the Menu button's triple click. Up and down are never read. `target.cpp` creates no button object for them. | [verified] `examples/companion_radio/ui-new/UITask.cpp`, `loop()`, the `UI_HAS_JOYSTICK` branch; the `DISPLAY_CLASS` block in `variants/wio-tracker-l1/target.cpp` and `variants/wio-tracker-l1-1w/target.cpp` | Up and down must be wired before anything can move vertically (A2). |
| 3 | The inbox, conversation and compose screens already exist in `ui-new`, behind `OFFBAND_SCREEN_UI`. Only the QCC badge turns that on. | [verified] `ui-new/UITask.cpp:872-898` allocates `InboxScreen`, `ThreadScreen`, `ContactsScreen` and the rest under `OFFBAND_SCREEN_UI`; only `variants/qcc_badge/platformio.ini:210` sets it | The messaging screens are built and shipping. The boards need them turned on, not written (A3). |
| 4 | The screen set was split from the badge's keyboard on purpose. `OFFBAND_SCREEN_UI` "needs a display and nothing on a keyboard"; `UI_HAS_CARDKB` is the keyboard alone. | [verified] the comment at `ui-new/UITask.h:33-37` (#1788) | Turning on the screen set without the CardKB is a supported configuration. |
| 5 | The badge is the same MCU with the same size of screen: nRF52840 with a 128x64 SSD1306. Both L1 boards are nRF52840 with a 128x64 SH1106. | [verified] `variants/qcc_badge/platformio.ini:7,202`; `variants/wio-tracker-l1/platformio.ini` (`DISPLAY_CLASS=SH1106Display`) | The screens were laid out for this size, and the badge's message store already runs on this platform. [hypothesis] flash and RAM fit on the L1 images; A3 measures it. |
| 6 | The conversation screen types only keys that come from a keyboard. A key from a button makes it leave instead, so a stray press can't send a half-typed message. Without the CardKB build switch, `inputFromKeyboard()` is a constant `false`, so today no key on an L1 could ever type. | [verified] `ThreadScreen::handleInput`, `ui-new/BadgeScreens.cpp:766-812`; `ui-new/UITask.h:343-352` (`inputFromKeyboard()` returns `false` when `UI_HAS_CARDKB` is off) | The input source has to be known per key, outside the CardKB switch: the on-screen keyboard's keys count as keyboard input, and a joystick press doesn't (A2, A4). |
| 7 | The compose line accepts printable ASCII, 0x20 to 0x7E, plus Backspace and Tab, up to a budget set by the message type. | [verified] `src/helpers/ui/LineEdit.h:26-33`; `compose::budget()` in `src/helpers/ui/MsgCompose.h` | The keyboard offers ASCII only, and the room-left count the compose line already shows still applies. |
| 8 | A one-button letter wheel already exists, written for the touch GUI's search: A-Z and 0-9 in one strip, plus space, Backspace and Done. | [verified] `LetterWheel` in `src/helpers/gui/NodeViews.h`; host tests in `test/test_node_views/` | It was option B of choice 2, not chosen. It walks one character at a time, so a word costs many more presses than on a grid. |
| 9 | There is no user guide for the plain Wio Tracker L1 Pro. The 1W has one. | [verified] `docs/user/guides/` lists only `wio-tracker-l1-1w.md` | A5 writes the L1 Pro guide and updates the 1W guide. |
| 10 | The owner points to Meshtastic's joystick keyboard as similar. Meshtastic is GPL-3.0, and this repo is MIT. | Owner, 2026-12-29 | A reference for behavior only. No code or layout data is copied from it. |
| 11 | The screen set knows two input modes. With a keyboard, the arrow keys move a list's highlight. With the button alone, `keynav::listTap()` reads only button gestures (`KEY_NEXT`, `KEY_PREV`, Enter) and drops arrow keys. The mode is chosen by `inputFromKeyboard()` and `hasKeyboard()`. | [verified] `InboxScreen::handleInput`, `ui-new/BadgeScreens.cpp:345-370`; `src/helpers/ui/KeyNav.h`, `listTap()` | On an L1, joystick arrows would be dropped on every list. The joystick needs to be a third source that navigates like a keyboard's arrows but never types (A2). |
| 12 | In the joystick branch, the Menu button acts only on a triple click. A single click does nothing. | [verified] `ui-new/UITask.cpp`, `loop()`, `back_btn.check()` under `UI_HAS_JOYSTICK` | A single click as Back is new behavior that A2 adds. The triple click keeps its current job. |

## 2. Scope

**In:**
- The Offband screen set on the L1 Pro and L1 Pro 1W companion images, both BLE and USB: `WioTrackerL1_companion_radio_ble`, `WioTrackerL1_companion_radio_usb`, `WioTrackerL1_1W_companion_radio_ble` and `WioTrackerL1_1W_companion_radio_usb`, plus the 1W's `_diag` twins, which inherit it.
- Reading joystick up and down on both boards.
- An on-screen keyboard that types into a conversation's compose line, for a DM or a channel.
- Starting a new DM from Contacts, as the badge does today.
- Host tests, CI builds, user guides, and a bench check on both units.

**Out:**
- The Wio Tracker L1 E-ink (`variants/wio-tracker-l1-eink`). It has the joystick too, but it is a different screen and wasn't asked for. Say so if you want it added.
- Repeater, room server and sensor images. They have no messaging UI.
- Any protocol or client change. Messages leave through the same send path the badge uses, so stock clients see ordinary messages.
- Non-ASCII characters. The compose line takes ASCII only (finding 7).

## 3. Epics

Each Epic ends with a verification task and gets one PR. There is one Epic, so one PR and one bench session.

### Epic A: joystick keyboard on both boards ([#2843](https://github.com/OffbandMesh/meshcore-firmware/issues/2843))

Tasks: A1 #2844, A2 #2845, A3 #2846, A4 #2847, A5 #2848, A6 #2849.

| Task | Pts |
|---|---|
| **A1 · Failing tests:** host tests for the joystick-to-key mapping (finding 2), for the input source (a joystick key moves a list's highlight and never types; a key with no source counts as a button press), and for the keyboard model: moving across the grid and wrapping at its edges, Shift and the symbol page, Backspace, the budget stop, and that a press with an empty line never sends. Each fails before A2 and A4. | 3 |
| **A2 · Joystick as an input source:** button objects for up and down on both boards. The `UI_HAS_JOYSTICK` input map: up/down to `KEY_UP`/`KEY_DOWN`, press to Enter, left/right unchanged, and a new single click of the Menu button as Back (finding 12). The UI records each key's source (button, joystick or keyboard) instead of the CardKB-only `inputFromKeyboard()` flag (findings 6, 11). Lists treat joystick keys as a keyboard's arrows, so they move the highlight directly, and joystick keys never type. A1's mapping tests pass. | 4 |
| **A3 · Screen set on:** `OFFBAND_SCREEN_UI=1` on the four companion envs. Audit the screen set for anything badge-only and gate it on the badge, without changing the badge. Record flash and RAM for every changed env against the current build; a stop if either doesn't fit (§5). | 3 |
| **A4 · On-screen keyboard:** a pure keyboard model (layout, cursor, pages) with its renderer. In a conversation, from the joystick: up/down select a message, a press resends a selected failed DM (as on the badge) and otherwise opens the keyboard, and Back leaves; left/right keep their tune and notify jobs. On the keyboard, a typed key reaches the compose line with the keyboard as its source, so finding 6's guard still holds for button and joystick presses. Send and Back live on the keyboard; Back closes it and keeps the draft. A1's keyboard tests pass. | 4 |
| **A5 · Docs:** a user guide for the L1 Pro, the 1W guide updated, the docs-impact record, and `features.yml`. | 2 |
| **A6 · Epic verification:** both units flashed after a full backup each. On each: up/down/left/right/press and Menu reach the UI; a DM and a channel message typed on the device arrive on a stock client; a press on an empty line sends nothing; the inbox and the tools pages still work. Results posted on the issue. | 3 |

## 4. Order and dependencies

- A1 first. A2 and A3 can run in either order. A4 needs A2 and A3. A5 runs alongside A4. A6 needs everything.
- A2 and A3 touch `variants/wio-tracker-l1/` and `variants/wio-tracker-l1-1w/`. FoggyCreek's SP0 (#2800) also edits `variants/*/platformio.ini`, adding a sound switch beside `PIN_BUZZER`. Both boards' companion envs set `PIN_BUZZER=12`. Reserve on Agent Mail before editing; whichever lands second rebases.
- A3 and A4 touch `examples/companion_radio/ui-new/`, which the badge also builds. Build every badge env in A3 and A4, and confirm the badge's binary behavior is unchanged except where a gate names it.

## 5. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Epic A: build, test, open its PR, and flash the two bench units for A6. | One Epic covers the Feature. |
| **Merges** | 1: Epic A's PR, after owner approval. | One PR per Epic, one Epic. |
| **Epic verification** | Owner. The owner approves Epic A's PR after the A6 results are posted. | The pass/fail evidence is on-device typing and a stock client receiving it, which no command the merge hook runs can check. |
| **Owner steps during the run** | One: put the L1 Pro on USB for A6. | The L1 Pro is the owner's own unit. |
| **Stops** | Flash or RAM over the env's limit after A3. Any badge env that fails to build, or changes behavior without a named gate. A plain button press that sends a message. Any A6 step that fails. | Each means the plan's assumption is wrong. Report and wait. |
| **Flash** | The two bench units, the L1 Pro and the L1 Pro 1W, each after a full backup, on the owner's one go for the A6 session. | The grant format allows one device per flash budget, so `flash` is `null` and the A6 flashes run on that one go. |

```grant-terms
{
  "epic_chain": [2843],
  "chain": false,
  "verification": { "mode": "owner" },
  "merge": { "budget": 1, "basis": "One Epic (A), one PR" },
  "flash": null,
  "reset": null,
  "expires_after_hours": 168
}
```

`expires_after_hours` is 168 because A6 waits on the owner's own unit being on the bench.

## 6. Can't-tell branches

| Where | Can't tell what | Does |
|---|---|---|
| A3, the size check | Whether the screen set fits an env's flash or RAM | **stop**: report the numbers, change nothing to make it fit |
| A2 and A4, every key | Which source a key came from | **stop at the source**: the source is set where the key is read (button, joystick, or the on-screen keyboard). A key with no source set counts as a button press, which never types or sends a new message (finding 6). |
| A4, a press in a conversation | Whether the press should resend or open the keyboard | **decided by the selection**: a resend only when a failed DM is selected, which is the badge's existing rule. Otherwise the keyboard opens, and nothing is sent. |
| A4, Send | A send with an empty line, or with no conversation open | **stop**: nothing is sent, and the keyboard stays open |
| A6, the stock client | Whether a stock client shows the message correctly | **ask**: post what the client showed, and the owner rules |

No branch proceeds on an unconfirmed condition, so no fail-open grant is needed.

## 7. Verification

- **Named command:** `pio test -e native` (the native suite), plus a build of every changed env and every badge env. Epic A's PR shows both outputs.
- **Acceptance bar:** A1's tests pass, positive and negative. The A6 bench results are posted on the issue.

## 8. Done when

- Joystick up, down, left, right and press, and the Menu button, all reach the UI on both boards.
- A message typed on each board goes out as a DM and as a channel message and arrives on a stock client.
- A button or joystick press never types and never sends a new message. The one send it can make is the badge's existing resend of a failed DM the user has selected.
- The four companion envs and every badge env build in CI, and the native suite passes.
- The L1 Pro has a user guide, and the 1W guide is updated.

## 9. Your choices

| # | Question | Option A | Option B | Rec. | Your choice |
|---|---|---|---|---|---|
| 1 | Which screens the L1 boards run | **The badge's screen set.** Home becomes the message inbox. Conversations, Contacts and Settings come with it, and today's pages (clock, radio, GPS, battery and so on) move under Tools, so everything you have now stays reachable. Typing reuses the badge's compose line and send path. | **Keep today's screens and add a compose screen.** Home stays as it is. New code to pick a destination and type, separate from the badge's. No inbox or conversation history on the device. | A | **A (owner, 2026-12-29).** |
| 2 | The keyboard | **A grid.** Letters in rows on screen; the joystick moves a highlight and press types the key. A bottom row holds Shift/123, space, Backspace and Send. Fewest presses per word. New code. | **The letter wheel.** Up and down step through one strip of A-Z, 0-9 and space; press types. Reuses the existing `LetterWheel` and its tests. Many more presses per word. | A | **A (owner, 2026-12-29).** |

## 10. Carried-in work

| Item | Goes to |
|---|---|
| Joystick up and down never read on the L1 boards (finding 2) | A2 |
| No user guide for the L1 Pro (finding 9) | A5 |
| SP0 (#2800) edits the same variant files | §4: reserve and rebase |

Epic A and its tasks are already filed (#2843-#2849), each with a Citadel task.

Agent: FuchsiaPuma (session 470679d4)
