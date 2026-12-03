# Feature PLAN: Single-key DM introduction

| | |
|---|---|
| **Feature** | [#2327](https://github.com/OffbandMesh/meshcore-firmware/issues/2327) · Citadel `Crosswire-bkb` |
| **Serves** | Initiative [#1650](https://github.com/OffbandMesh/meshcore-firmware/issues/1650), Operating without fixed infrastructure: a group with no shared contacts can still reach each other privately. |
| **Status** | Approved 2026-11-28 (PR #2342). **Revised 2026-12-02 to the owner's option (b) ruling** (#2431); the revision is approved when its PR merges. |
| **Owner** | @Strycher |
| **Last updated** | 2026-12-02 |

> **Revision, 2026-12-02.** The first version delivered a held introduction with no word back to the sender until the recipient accepted, which can take hours. The client gives up on a message after about 90 seconds, so a delivered message would show as **failed**. That's the defect #1223 and #316 just removed. The owner ruled **option (b)**: the sender sees a new state, **awaiting acceptance**, on Offband firmware, while non-Offband radios keep today's behavior. This revision adds the over-the-air receipt and the client contract that state needs (section 3a), and drops the plain retries to a recipient that can't decrypt them.

## At a glance

- **What:** a companion can DM a node that doesn't hold its public key yet. The recipient sees who it is, accepts or ignores it, and only then reads the message.
- **Why now:** today that DM is dropped without a trace. The recipient can't decrypt it, the sender gets no ACK, and nobody is told why (diagnosis D6). Strangers at an event, a contact added one way from a QR code, or someone who deleted you all hit this, and the only fix is a flood advert.
- **How:** carry the first DM inside MeshCore's existing anonymous-request packet, which already holds the sender's full key. An Offband recipient holds it, sends back a small **held** receipt, and the sender's client shows **awaiting acceptance** instead of retrying. Accepting sends the ordinary ACK, and the message shows delivered. Refusing it or dropping it sends a **revoked** receipt, and it shows not accepted. If no held receipt comes back, the recipient isn't Offband, so retries go out as normal DMs, as today. Four Epics: diagnostics and tests, receive, send, then integration testing.
- **Done when:** on two radios, a DM from a sender the recipient never heard shows awaiting acceptance, then delivered after accept or not accepted after refuse. It never shows failed while it's being held. A stock-firmware recipient and a stock client still work, also on hardware.

## 1. Diagnosis

Recorded in full, with `file:line` evidence, on [#2327](https://github.com/OffbandMesh/meshcore-firmware/issues/2327#issuecomment-7235913026). Everything below is from reading `firmware-base` at `25486222`, not from running it.

| # | Finding | Evidence | Effect |
|---|---|---|---|
| D1–D3 | A DM is `TXT_MSG`: 1-byte dest hash, 1-byte src hash, encrypted with the pair's shared secret. The expected ACK is `sha256(plaintext, sender key)[0..3]`. | `BaseChatMesh.cpp:470-504` | Both sides need the other's key. |
| D5–D6 | The receiver tries only contacts whose 1-byte hash matches. With no match, the packet is dropped with a debug-only log. | `Mesh.cpp:147-191` | The failure this Feature fixes. It's silent today. |
| D7 | The ACK is encrypted with the shared secret. | `BaseChatMesh.cpp:286-300` | The recipient can't ACK until it holds the sender. |
| D8–D9 | `ANON_REQ` (0x07) carries the sender's long-term 32-byte key, and its MAC is keyed by `ECDH(sender, recipient)`. | `Mesh.cpp:197-223, 512-538` | An introduction needs no new packet type, and the MAC already authenticates the sender at the same strength as a normal DM. |
| D10 | `createAnonDatagram` takes at most 136 bytes of plaintext (`136 + 1 + 32 + 15 = 184`). After the 4-byte timestamp, the sub-type and the flags byte, **130 characters** fit. A normal DM holds 160. | `Mesh.cpp:514`, `MeshCore.h:21`, `BaseChatMesh.h:8` | Longer texts can't ride in the introduction. |
| D11–D12 | A stock companion decrypts an `ANON_REQ` and then discards it in the base no-op, without counting or logging it. | `Mesh.cpp:197-222`, `Mesh.h:130` | A plain-DM fallback is still needed for a recipient that isn't Offband. It's also a second silent drop, which Epic A counts (A5). |
| D17 | An ACK carried in a path return is matched against the sender's expected-ACK table. A value with no match is ignored. | `MyMesh.cpp:1094-1112` | A held or revoked receipt encoded as a distinct ACK value can't confuse a stock sender. [hypothesis: untested] that no stock path mishandles an unmatched ACK; A3 tests it. |
| D13 | Every stock non-chat role reads an `ANON_REQ` as a login. A repeater or sensor treats a 5th byte of 0 or ≥ `' '` as a password. A room server reads a password at byte 8, and with read-only access allowed it **adds the sender to its ACL as a guest**. | `simple_repeater/MyMesh.cpp:905-917`, `simple_sensor/SensorMesh.cpp:454-467`, `simple_room_server/MyMesh.cpp:325-52` | Introduce only to chat-type contacts. Sending one to a room would sign the sender in. |
| D15–D16 | `PUSH_CODE_NEW_ADVERT` (0x8A) already offers a not-yet-added contact to the client. | `companion_radio/MyMesh.cpp:316, 1015-1027` | A stock client can accept an introduced sender with its existing add-contact flow. |

## 2. Scope

**In:**
- The **introduced DM**: the first attempt of a DM to a chat contact we have no proof holds our key, sent as an `ANON_REQ` with a new sub-type, when the text fits.
- On the receiving companion: verify, hold the message in RAM, send a **held** receipt, offer the sender to the client as a new contact, and deliver the held message and the ordinary ACK when the user adds the contact. A **revoked** receipt goes back on every path where the hold ends without delivery.
- On the sending companion: turn held and revoked receipts into the client signals in section 3a, and stop retrying while a message is held.
- Retries go out as normal `TXT_MSG` **only when no held receipt came back**, which means the recipient isn't Offband, so a stock recipient that holds us still gets the DM.
- A setting, `dm.intro`: `off`, `ask` (the default) or `auto`.
- Both silent drops get counted: `recv matches no peers` (A1) and the discarded `ANON_REQ` (A5).

**Out:**
- Repeaters, room servers and sensors. They neither send nor accept introductions (D13).
- The client's **awaiting acceptance** state: the new `MessageStatus` value, its storage, the status icon, translations, and retry suppression. That's built in the client repo against section 3a. This plan owns the firmware side and the contract.
- On-device accept UI for GUI and badge builds. It belongs with #1770 (see and add discovered contacts on the GUI); this plan only exposes the held introduction to it.
- A DM longer than an introduction holds. It's sent normally, and the user is told why it may not arrive (section 9, choice 3).
- Fixing #1492 or #999. The plan depends on them where noted and doesn't absorb them.

## 3. Epics

Each Epic gets one PR and ends with a verification task. Points are per task.

### Epic A: Make today's failure visible, and pin the format in tests

| Task | Pts |
|---|---|
| **A1 · Visible drop:** a MeshLog line and a `dm_unknown_sender` counter at `Mesh.cpp:189-191`, so a capture shows a DM from an unknown sender being dropped. Checked by a native test and one rig capture. | 2 |
| **A2 · Pure codec `src/helpers/IntroDm.h`:** encode and decode the introduced-DM plaintext (`timestamp · sub-type · flags · text`), the 130-character limit, and the ACK hash. The hash is computed over `timestamp · flags · text`, the same bytes a plain DM of that attempt would hash, so the recipient's normal ACK code produces it. The sub-type is a `static_assert`ed constant in `0x04–0x1F`: below `' '`, not 0, and clear of the repeater's anonymous types 1–3 (D13). Unit tests: positive (round-trip, the ACK matches the plain-DM formula for the same attempt) and negative (oversize, wrong sub-type, truncated, a sub-type a repeater would read as a login). | 3 |
| **A3 · Mesh harness, then before-state tests:** the native env compiles neither `Mesh.cpp` nor `Dispatcher.cpp`, and it links no-op crypto (`platformio.ini:274-300`), so no test can reach the receive path today. Build a dedicated native env that links the real `Mesh`, `Dispatcher` and `Identity` against `test/mocks_realcrypto`, following the `native_mac_align` pattern. Then add tests that reproduce D6 (an unknown-sender DM is dropped and counted, A1) and D11 (an `ANON_REQ` decrypted and discarded, A5), each with a negative twin. They're marked as the before-state and flip when B lands. Grown from 3 points (#2335). | 5 |
| **A5 · Count the discarded `ANON_REQ`:** a counter and a debug-level line where a companion decrypts an `ANON_REQ` and the base no-op discards it (D11). Its test lands with A3's harness. | 1 |
| **A4 · Epic verification** | 1 |

### Epic B: Receive and hold

| Task | Pts |
|---|---|
| **B1 · `onAnonDataRecv` in the companion:** accept only the intro sub-type and only on a chat node. Drop it if the sender is already a contact (send their normal ACK instead), blocked, or replayed (a timestamp no newer than the last one held for that key). | 3 |
| **B2 · Held queue:** `OFFBAND_INTRO_HELD` entries in RAM, sized for a conference: 32 on every board (owner, 2026-12-02: a 4-entry queue chokes at QCC). That costs the T1000-E build 5.8 KB of RAM, 70.4% to 72.9%. When it's full, the newest introduction **replaces the oldest**, and that sender gets a revoked receipt (reason: full). So a new stranger is never turned away. **At most 2 held per sender**, so one sender can't fill it. Each entry expires after the hold time (choice 7). Unit tests. | 3 |
| **B3 · Offer and deliver:** push `PUSH_CODE_NEW_ADVERT` with a contact frame that is **not** added. When the client adds that key, the held messages go into the normal message queue and the **ordinary ACK for that attempt** goes back by path return, so the sender's existing matching resolves it to delivered. A held message whose sender, timestamp and text already reached the store is dropped rather than shown twice. With `auto`, verified senders are added without asking. | 3 |
| **B6 · Held and revoked receipts:** on holding, send a path return carrying `ack ⊕ kHeldMask`. Every exit that doesn't deliver sends `ack ⊕ kRevokedMask` plus a reason byte: refused because the queue is full or the per-sender cap is reached, `dm.intro off`, expired, the user declined, or blocked. Both are built from the secret and the sender's identity that `onAnonDataRecv` is given, with no contact needed. A reboot loses the queue and can't send a revoke, so the sender's own hold timer covers that case (section 3a). | 3 |
| **B4 · Accept-path safety:** adding a held sender never uses overwrite-oldest while an ACK is in flight. If the table is full, refuse with `PUSH_CODE_CONTACTS_FULL` and keep holding the message (#1492, #2242). | 2 |
| **B5 · Epic verification:** two Offband radios. The recipient has never heard the sender. A held receipt reaches the sender within one ACK window. Then the client accepts, the message appears, and the sender sees it delivered. A second run declines it, and the sender gets a revoked receipt. | 2 |

### Epic C: Send, with stock fallback

| Task | Pts |
|---|---|
| **C1 · "Proven" set:** a RAM set of contacts we have received anything decryptable from (a DM, an ACK, a response, a path return). Any of those means they hold our key. It's lost on reboot, which only costs one extra introduction. | 2 |
| **C2 · Attempt mapping in `cmdSendDirect`:** attempt 0 to an unproven chat contact, with a text that fits and `dm.intro` not `off`, goes as an introduced DM. Later attempts go as plain `TXT_MSG` **only if no held receipt has arrived**. Once one arrives, the Offband client stops retrying on its own. The radio does **not** refuse a held message's retry: a bare `[0xC5][0x7F]` names no sub-code, so the client would pin it on whatever settings write was outstanding (reconciled with the client on #2327, `meshcore_connector.dart:576-588`). Each attempt keeps its own expected-ACK slot, as today (`MyMesh.cpp:5607-5610`). A held message's slot is **pinned**, so later sends can't evict it before the accept ACK arrives (#999). | 3 |
| **C3 · Receipt handling:** match `ack ⊕ kHeldMask` and `ack ⊕ kRevokedMask` against the expected-ACK table, and push the section 3a frames. The reason byte is read in the path-return handler (`onContactPathRecv`), which has `extra_len`, and **never inside `processAck()`**: that takes a bare pointer, and the plain-ACK path hands it a 4-byte stack value, so reading a fifth byte there would overread (Gemini review, 2026-12-02). The held message's slot stays pinned until a delivery ACK, a revoke, or the sender's hold timer ends it. | 3 |
| **C4 · Epic verification:** Offband to Offband without a key (held, then delivered on accept, and held, then revoked on decline), Offband to stock firmware with a key (no held receipt, so it arrives on the first plain retry), and a stock client on the sending radio (sees today's states only). | 2 |

### Epic D: Integration Testing (the Feature's final Epic)

| Task | Pts |
|---|---|
| **D1 · Hardware matrix:** two Offband companions (ESP32 and nRF52), one stock companion, one stock repeater in path, with stock Android and Offband clients. Every acceptance criterion on #2327, with captures. | 3 |
| **D2 · Airtime and edge cases:** the size and airtime of an introduced DM against a plain one, the held queue full, a reboot with messages held, and a refusal. | 2 |
| **D3 · User docs** for `dm.intro` and what the recipient sees. | 2 |
| **D4 · OUTCOMES.md** beside this plan. | 1 |

## 3a. The over-the-air receipts and the client contract (option (b))

**On the air**, both receipts are ordinary path returns carrying an ACK, so every repeater forwards them like any other ACK:

| Receipt | ACK value carried | Sent when |
|---|---|---|
| Held | `ack ⊕ kHeldMask` | The recipient queues the introduction |
| Delivered | `ack` (the ordinary one) | The user accepts, or `auto` adds the sender |
| Revoked | `ack ⊕ kRevokedMask`, then a reason byte | Every hold that ends without delivery (B6) |

`kHeldMask` and `kRevokedMask` are fixed, distinct, non-zero constants in `IntroDm.h`. A stock sender finds no match for either and ignores it (D17).

**To the client** (Offband client only). The values are reserved in `OffbandConfigProtocol.h` by #2432 (PR #2433), and the frame layouts there are authoritative. This contract was reconciled with the client (meshcore-client#1267) on #2327:

| Value | Frame | Direction | Use |
|---|---|---|---|
| tag `0x09` | `OFFBAND_INFO_TAG_DM_INTRO`, len 0 | in the 0xC5 0x1C advert | This radio sends and accepts introductions. The client gates the feature on it |
| `0x1E` | `[0xC5][0x1E]` → `[0xC5][0x1E][mode][signal]` | client → radio | Read `dm.intro` (0 off, 1 ask, 2 auto) and the opt-in |
| `0x1F` | `[0xC5][0x1F][mode][signal]` → echo | client → radio | Set them. `signal` resets to 0 on every new connection |
| `0x20` | `[0xC5][0x20][ack:4 LE]` | radio → client, unsolicited | **INTRO_HELD**: show awaiting acceptance, stop the retry timer and failure marking |
| `0x21` | `[0xC5][0x21][ack:4 LE][reason]` | radio → client, unsolicited | **INTRO_REVOKED**: show not accepted. Reason 1 full or per-sender cap, 2 expired, 3 declined, 4 blocked, 5 recipient has introductions off |
| `0x22` | `[0xC5][0x22][pubkey:32]` → echo | client → radio (recipient) | **INTRO_DECLINE**: drop that sender's held messages and send a revoke |

`ack` is the same 4-byte expected ACK `RESP_CODE_SENT` carries, so the client looks it up in the maps it already keeps. Delivery needs no new frame: the ordinary `PUSH_CODE_SEND_CONFIRMED` for that `ack` resolves it. A recipient-side "list held introductions" request was considered and left out: the existing `PUSH_CODE_NEW_ADVERT` already tells the client who is waiting.

**Opt-in, so a stock client is never surprised:** the radio sends `0x20`/`0x21` only after the connected client sets `signal=1` with `0x1F`. The client does that after connecting, only when the advert carries tag `0x09`. With a stock client connected, the radio behaves as today: no new frames, plain retries allowed, and a held message may show failed. That's today's behavior, not a new defect.

**Hold timer on the sender:** the client's awaiting-acceptance state ends after the same hold time the recipient uses (choice 7), as **not accepted (expired)**. This covers the one case where no revoke can be sent: the recipient rebooted and lost its queue.

## 4. Order and dependencies

A, then B, then C, then D. B needs A's codec and tests. C needs B, because there's no point introducing before anything can receive one. Every Epic touches `examples/companion_radio/MyMesh.cpp`, so they run in sequence, never side by side. B4 lands after #1491 if that Epic has a fix by then; if not, B4's refusal path alone keeps the exposure closed.

## 5. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Building Epics A–D on `feat/2327-*` branches, opening their PRs stacked in order, and the flashes listed below. | The whole Feature, end to end. |
| **Merges** | 4 | One per Epic, A to D. |
| **Epic verification** | Owner | Each Epic's proof is on hardware; you approve each PR. |
| **Owner steps during the run** | None until D1, where you confirm the stock Android app's behavior. | The firmware and rig steps are mine. |
| **Stops** | Any failed verification, any stock-interop surprise, any change to a wire format already shipped. | These are the Feature's two hard constraints. |
| **Flash** | None in the grant | A plan grant's flash budget can name only one device (`grant.py` requires `flash.device`), and this Feature needs two bench companions, ESP32 and nRF52, plus one stock companion. Each flash is approved by you for that device with `dw-approve flash`, as every other plan here does. Expect about 8 for the two companions across B5, C4, D1 and D2, and 1 for the stock companion. |

The Epics are #2329 (A), #2330 (B), #2331 (C) and #2332 (D). Epic A's tasks are #2333–#2336. Epics B–D get their tasks filed when each starts.

```grant-terms
{
  "epic_chain": [2329, 2330, 2331, 2332],
  "chain": true,
  "verification": { "mode": "owner" },
  "merge": { "budget": 4, "basis": "one merge per Epic, A through D (section 3)" },
  "flash": null,
  "reset": null,
  "expires_after_hours": 168
}
```

## 6. Can't-tell branches

| Where | Can't tell what | Does |
|---|---|---|
| B1: an `ANON_REQ` arrives | The MAC fails | **stop**: drop it, which is what happens today |
| B1 | The sub-type is unknown, or the length is wrong | **stop**: drop and count |
| B1 | The timestamp is no newer than one already held for that key (possible replay) | **stop**: drop and count |
| B1 | The node isn't a chat node (a repeater, room or sensor build) | **stop**: never handled, per D13 |
| B2 | The per-sender cap is reached | **stop**: refuse, log, and **send a revoked receipt** (reason: full) |
| B2 | The held queue is full | replace the oldest entry and **send its sender a revoked receipt** (reason: full); hold the new one |
| B2 | A held entry reaches its hold time | **stop**: drop it and **send a revoked receipt** (reason: expired) |
| B3 | The client adds a key that isn't in the queue | Normal add; nothing to deliver |
| B4 | The contact table is full at accept | **stop**: refuse, push `CONTACTS_FULL`, keep holding (the sender still shows awaiting acceptance, which is true) |
| B6 | `dm.intro off`, a blocked sender, or the user declines | **stop**: drop and **send a revoked receipt** with that reason |
| B6 | The recipient reboots with entries held | Nothing can be sent. The **sender's hold timer** ends the state as not accepted (expired), per section 3a |
| B6 | A receipt is lost on the air | Held lost: the sender's ordinary ACK window runs out and the plain retries go out, as today. Revoked lost: the sender's hold timer ends it. Neither leaves a permanent awaiting acceptance |
| C2 | We can't tell whether the recipient holds our key | **Introduce on attempt 0.** Plain retries go out only if no held receipt arrives. Both are real sends that fail closed at the recipient |
| C2 | The contact type is unknown or not chat | **stop**: plain DM only |
| C3 | A held or revoked value matches no expected ACK | **stop**: ignore it, as for any unmatched ACK |
| 3a | The connected client hasn't enabled the held-state signal | Today's behavior: no new frames, no refusal of retries |

There are no fail-open branches. Every way a hold can end reaches the sender as delivered, revoked, or expired.

## 7. Verification

- **Named command:** `pio test -e native` (the native suite, including the new `test_intro_dm`) and `pio run` for every env in the CI matrix. Every Epic PR shows both outputs.
- **Acceptance bar:** A3's before-state tests flip to pass. The D1 captures show each acceptance criterion on #2327. No existing native test changes behavior.

## 8. Done when

- A DM from a sender the recipient never heard is delivered after accept and dropped after ignore, on two radios.
- Nothing from an unaccepted sender reaches the message store, the client or a screen.
- A stock-firmware recipient that holds the sender still gets the DM, on the first retry.
- A stock client sends, and accepts an introduced sender, with no change.
- A DM dropped because the sender is unknown is visible in a capture.

## 9. Your choices

You said "Proceed with the plan" without picking, so each row below takes the recommended option. Any of them can be reversed before the Epic it affects starts.

| # | Question | Option A | Option B | Rec. | Your choice |
|---|---|---|---|---|---|
| 1 | Sign the introduction (64 extra bytes, about 74 characters of text left) or rely on the ECDH MAC (D9)? | MAC only: same strength as every DM today, and room for text | Add an Ed25519 signature | ⭐ A | A (default) |
| 2 | When the recipient ignores or refuses an introduction, tell the sender? | Silent: it leaks nothing, and the sender's retries just go unconfirmed | Send a refusal the sender's client can show | ⭐ A | **B, by the option (b) ruling, 2026-12-02.** A hold that ends without delivery must reach the sender, or "awaiting acceptance" never resolves. See B6 and section 3a. |
| 7 | How long a recipient holds an introduction | 24 hours | Until reboot only | ⭐ A | (open: 24 h assumed until you say otherwise) |
| 8 | Acknowledging a held introduction | (a′) the ordinary ACK on hold | (b) a new client state, **awaiting acceptance**, on Offband firmware only | — | **B**, owner ruling 2026-12-02 (*"I ruled B."*) |
| 3 | A first DM too long for an introduction (more than 130 characters)? | Send it plain, and mark it "may not arrive: recipient may not have you" | Send an introduction without the text, then the full DM | ⭐ A | A (default) |
| 4 | Default for `dm.intro` | `ask` | `auto` | ⭐ A | A (default) |
| 5 | Initiative | #1650, as filed | Standalone, like #2246 | ⭐ A | A (default) |
| 6 | #470 | Close it as superseded by #2327 | Keep it open as a child note | ⭐ A | A, but **closing is yours**: #470 gets a pointer to #2327 and stays open until you close it |

## 10. Carried-in work

| Item | Goes to |
|---|---|
| #470: the same capability, body lost | Absorbed; closing is choice 6 |
| #1492 / #1493: stale ACK pointer | Epic B4 stays clear of it; the fix stays in #1491 |
| #993 / #971 / #999: delivery confirmation and ACK-table wrap | Unchanged by C2. D2 measures a late ACK after accept |
| #1770: GUI discovered contacts | Gets the held-introduction hook from B3 |
| The `@-` bodies on #470, #993, #996 and #971 | A separate defect; not fixed here |

## Review

Gemini 2.5 Pro reviewed this plan and the cited source on 2026-11-28: $0.0587, with 36,978 tokens in and 2,499 out. The audit log is local, at `docs/llm-consultations/2026-11-28-2327-single-key-dm-plan-gemini-gemini-2.5-pro.log` in the primary clone, and isn't committed. The findings and their dispositions are on #2327.

| # | Finding | Disposition |
|---|---|---|
| 1 | Retries change the ACK hash, so attempt 0's ACK is never matched | **Partly right.** The hash does differ per attempt, and the earlier "same ACK" wording was wrong. But each attempt takes its own table slot rather than overwriting, so the real risk is table wrap (#999). Fixed in C2. Its proposed fix was rejected; see alternatives. |
| 2 | The sub-type could collide with a stock login | **Accepted.** Pinned to `0x04–0x1F` with a `static_assert` (A2). |
| 3 | Held-queue RAM not stated | **Accepted.** About 0.9 KB at 4 entries, a build-time size, and a per-env report (B2). |
| 4 | The text limit is 128, not 138 | **Accepted that 138 was wrong.** Recomputed from `Mesh.cpp:514` as 130 (D10). |
| 5 | Accepting after a plain retry already landed shows the message twice | **Accepted.** Dedupe on sender, timestamp and text (B3). |

**Revision review, 2026-12-02:** Gemini 2.5 Pro, $0.0165 (10,615 tokens in, 640 out). **The response stopped short**, so it is not a full review. Its one finding was accepted: the reason byte must not be read inside `processAck()` (C3). A full adversarial pass on the receipt design is part of Epic B's PLAN step.

The first review confirmed that MAC-only authentication matches the existing DM's strength, that stock companions ignore the packet, and that `PUSH_CODE_NEW_ADVERT` works as a no-client-change accept path.

## Alternatives considered but not chosen

- **(a′) The ordinary ACK on hold.** It's firmware-only, but it shows the sender "delivered" for a message the recipient may never accept, and nothing ever corrects it. A false success prompts nothing, while a false failure at least prompts a resend. The owner ruled (b) on 2026-12-02.
- **(a) A separate "held" ACK with no client state.** This revision adopts its over-the-air half as the held receipt. Without the client state it can only render as delivered or nothing, so on its own it's (a′) again.

- **A new packet type for introductions.** Stock repeaters would still forward it, but nothing else in MeshCore understands it. `ANON_REQ` already carries the key and is ignored cleanly by stock companions (D11).
- **A separate introduction packet, then the normal DM.** That's two packets on every first DM, and the recipient has to hold ciphertext it can't yet attribute. One introduced DM is no extra packets when the text fits.
- **Introducing on every attempt** (Gemini's suggested fix for the ACK concern). It would keep one packet format per message, but it loses the DM on every stock recipient, which ignores `ANON_REQ` (D12). The late-ACK risk it was meant to fix is handled in C2 and measured in D2.
- **Persisting the proven set and the held queue to flash.** It's a storage-format change for a cost of one extra introduction after a reboot.
