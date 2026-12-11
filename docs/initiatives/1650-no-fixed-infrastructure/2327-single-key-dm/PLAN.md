# Feature PLAN: Single-key DM introduction

| | |
|---|---|
| **Feature** | [#2327](https://github.com/OffbandMesh/meshcore-firmware/issues/2327) · Citadel `Crosswire-bkb` |
| **Serves** | Initiative [#1650](https://github.com/OffbandMesh/meshcore-firmware/issues/1650), Operating without fixed infrastructure: a group with no shared contacts can still reach each other privately. |
| **Status** | Approved 2026-11-28 (PR #2342). Revised 2026-12-02 to the owner's option (b) ruling (#2431). **Revised 2026-12-07 to Keymind Cascade's `DMK1` format** (#2482). **Revised 2026-12-10 to alert the recipient** (#2491, section 3c); this revision is approved when its PR merges. |
| **Owner** | @Strycher |
| **Last updated** | 2026-12-10 |

> **Revision, 2026-12-10: alert the recipient.** Nothing tells the person holding a message that one is waiting: the radio is silent, and the client gets only a node in Discovered Contacts. The radio's offer after every contacts sync also spins the Offband client into a sync once a second (OffbandMesh/meshcore-client#1399). **Section 3c adds Epic F:**
- re-offer a held sender after every full contacts sync and after the first sync of each connection, never after a later since-filtered one;
- a new `INTRO_INBOUND` frame for the Offband client;
- an alert on the radio itself. Nothing changes on the air.

> **Revision, 2026-12-07: compatible with Keymind Cascade.** This Feature took its idea from Keymind Cascade's one-key DM introduction, then specified a format Keymind radios can't read. The owner ruled that Offband adds features and never breaks compatibility, so an Offband radio and a Keymind radio must introduce themselves to each other in both directions. Our format also cost the sender's name, a signature and 30 characters of the first message, and the plan never weighed any of them. It has not shipped in a release (`git tag --contains ca42d118` is empty). **Section 3b replaces the wire format with Keymind's `DMK1` and adds Epic E to rebuild on it.** What Offband adds on top stays: the per-message held and revoked receipts, the client contract in section 3a, the `off`/`ask`/`auto` setting, and the 24-hour hold. Where this revision and an earlier section disagree, section 3b wins.

> **Revision, 2026-12-02.** The first version delivered a held introduction with no word back to the sender until the recipient accepted, which can take hours. The client gives up on a message after about 90 seconds, so a delivered message would show as **failed**. That's the defect #1223 and #316 just removed. The owner ruled **option (b)**: the sender sees a new state, **awaiting acceptance**, on Offband firmware, while non-Offband radios keep today's behavior. This revision adds the over-the-air receipt and the client contract that state needs (section 3a), and drops the plain retries to a recipient that can't decrypt them.

## At a glance

- **What:** a companion can DM a node that doesn't hold its public key yet. The recipient sees who it is, accepts or ignores it, and only then reads the message.
- **Why now:** today that DM is dropped without a trace. The recipient can't decrypt it, the sender gets no ACK, and nobody is told why (diagnosis D6). Strangers at an event, a contact added one way from a QR code, or someone who deleted you all hit this, and the only fix is a flood advert.
- **How (as revised 2026-12-07, section 3b):** before the DM, send Keymind Cascade's signed `DMK1` introduction in MeshCore's existing anonymous-request packet. It carries the sender's full key and name, signed with Ed25519. Then send the DM itself as an ordinary `TXT_MSG`, full length. A recipient that verified the introduction can decrypt that DM, holds it, and answers with Keymind's signed `DMR1` reply plus, from Offband, a per-message **held** receipt. The sender's client shows **awaiting acceptance**. Accepting sends the ordinary ACK, and the message shows delivered. An Offband recipient that refuses or drops it sends a **revoked** receipt, and it shows not accepted. A stock recipient ignores the introduction and handles the DM exactly as today. Five Epics: diagnostics and tests, receive, send, the `DMK1` rebuild, then integration testing.
- **Done when:** on two radios, a DM from a sender the recipient never heard shows awaiting acceptance, then delivered after accept or not accepted after refuse. It never shows failed while an Offband recipient holds it. An Offband radio and a Keymind Cascade radio introduce themselves to each other and deliver in both directions, with the states section 3b lists. A stock-firmware recipient and a stock client still work, also on hardware.

## 1. Diagnosis

Recorded in full, with `file:line` evidence, on [#2327](https://github.com/OffbandMesh/meshcore-firmware/issues/2327#issuecomment-7235913026). Everything below is from reading `firmware-base` at `25486222`, not from running it.

| # | Finding | Evidence | Effect |
|---|---|---|---|
| D1–D3 | A DM is `TXT_MSG`: 1-byte dest hash, 1-byte src hash, encrypted with the pair's shared secret. The expected ACK is `sha256(plaintext, sender key)[0..3]`. | `BaseChatMesh.cpp:470-504` | Both sides need the other's key. |
| D5–D6 | The receiver tries only contacts whose 1-byte hash matches. With no match, the packet is dropped with a debug-only log. | `Mesh.cpp:147-191` | The failure this Feature fixes. It's silent today. |
| D7 | The ACK is encrypted with the shared secret. | `BaseChatMesh.cpp:286-300` | The recipient can't ACK until it holds the sender. |
| D8–D9 | `ANON_REQ` (0x07) carries the sender's long-term 32-byte key, and its MAC is keyed by `ECDH(sender, recipient)`. | `Mesh.cpp:197-223, 512-538` | An introduction needs no new packet type, and the MAC already authenticates the sender at the same strength as a normal DM. |
| D10 | `createAnonDatagram` takes at most 136 bytes of plaintext (`136 + 1 + 32 + 15 = 184`). After the 4-byte timestamp, the sub-type and the flags byte, **130 characters** fit. A normal DM holds 160. | `Mesh.cpp:514`, `MeshCore.h:21`, `BaseChatMesh.h:8` | Longer texts can't ride in the introduction. *(Superseded 2026-12-07: under `DMK1` the text never rides in the introduction, so the DM keeps its full 160. See 3b.)* |
| D11–D12 | A stock companion decrypts an `ANON_REQ` and then discards it in the base no-op, without counting or logging it. | `Mesh.cpp:197-222`, `Mesh.h:130` | A plain-DM fallback is still needed for a recipient that isn't Offband. It's also a second silent drop, which Epic A counts (A5). *(2026-12-07: the fallback is now unconditional, because the DM is always an ordinary `TXT_MSG`. See 3b.)* |
| D17 | An ACK carried in a path return is matched against the sender's expected-ACK table. A value with no match is ignored. | `MyMesh.cpp:1094-1112` | A held or revoked receipt encoded as a distinct ACK value can't confuse a stock sender. [hypothesis: untested] that no stock path mishandles an unmatched ACK; A3 tests it. |
| D13 | Every stock non-chat role reads an `ANON_REQ` as a login. A repeater or sensor treats a 5th byte of 0 or ≥ `' '` as a password. A room server reads a password at byte 8, and with read-only access allowed it **adds the sender to its ACL as a guest**. | `simple_repeater/MyMesh.cpp:905-917`, `simple_sensor/SensorMesh.cpp:454-467`, `simple_room_server/MyMesh.cpp:325-52` | Introduce only to chat-type contacts. Sending one to a room would sign the sender in. |
| D15–D16 | `PUSH_CODE_NEW_ADVERT` (0x8A) already offers a not-yet-added contact to the client. | `companion_radio/MyMesh.cpp:316, 1015-1027` | A stock client can accept an introduced sender with its existing add-contact flow. |

## 2. Scope

> **2026-12-07:** the first, third and fourth "In" items and the "DM longer than an introduction" item below describe the superseded format. Under section 3b the introduction carries no text, the DM always goes as an ordinary full-length `TXT_MSG`, and retries go on to Keymind and stock recipients. Section 3b and Epic E (#2483) are in scope.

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
| **D1 · Hardware matrix:** two Offband companions (ESP32 and nRF52), **one Keymind Cascade companion**, one stock companion, one stock repeater in path, with stock Android and Offband clients. Every row of section 3b's "Who talks to whom" table, and every acceptance criterion on #2327, with captures. | 4 |
| **D2 · Airtime and edge cases:** the airtime of an introduction plus its DM against a plain DM, the held queue full, a reboot with messages held, a refusal, and a `TXT_MSG` that arrives before its introduction. | 2 |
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
| `0x21` | `[0xC5][0x21][ack:4 LE][reason]` | radio → client, unsolicited | **INTRO_REVOKED**: show not accepted. Reason 1 full or per-sender cap, 2 expired, 3 declined, 4 blocked, 5 recipient has introductions off. *(2026-12-07: 4 and 5 stay reserved but are no longer sent, because those messages are never decrypted. See 3b.)* |
| `0x22` | `[0xC5][0x22][pubkey:32]` → echo | client → radio (recipient) | **INTRO_DECLINE**: drop that sender's held messages and send a revoke |
| `0x23` | `[0xC5][0x23][pubkey:32][held][name_len][name]` | radio → client (recipient), unsolicited | **INTRO_INBOUND**, added 2026-12-10: who is waiting and how many messages. Section 3c |

`ack` is the same 4-byte expected ACK `RESP_CODE_SENT` carries, so the client looks it up in the maps it already keeps. Delivery needs no new frame: the ordinary `PUSH_CODE_SEND_CONFIRMED` for that `ack` resolves it. A recipient-side "list held introductions" request was considered and left out: the existing `PUSH_CODE_NEW_ADVERT` already tells the client who is waiting. *(2026-12-10: it doesn't, in any way a person notices, and re-sending it after every sync makes the Offband client loop. Section 3c adds `0x23` `INTRO_INBOUND`, which pushes who is waiting and how many, so no list request is needed.)*

**Opt-in, so a stock client is never surprised:** the radio sends `0x20`/`0x21` (and, from Epic F, `0x23`) only after the connected client sets `signal=1` with `0x1F`. The client does that after connecting, only when the advert carries tag `0x09`. With a stock client connected, the radio behaves as today: no new frames, plain retries allowed, and a held message may show failed. That's today's behavior, not a new defect.

**Hold timer on the sender:** the client's awaiting-acceptance state ends after the same hold time the recipient uses (choice 7), as **not accepted (expired)**. This covers the one case where no revoke can be sent: the recipient rebooted and lost its queue.

## 3b. Compatible with Keymind Cascade (revision, 2026-12-07)

### Why

Offband's rule is to add features without breaking compatibility (owner, 2026-12-07). Keymind Cascade is a MeshCore fork that already ships this capability, and #2327 names its design as prior art. A format of our own means an Offband radio and a Keymind radio can't introduce themselves to each other, which would fail the moment an Offband user meets a Keymind user. So **we speak Keymind's format**. Anything Offband adds rides alongside it and is ignored cleanly by a Keymind radio.

### Source of record

Keymind's [payload spec](https://mikecarper.github.io/MeshCore/payloads/) and [companion protocol](https://mikecarper.github.io/MeshCore/companion_protocol/), plus their source, `mikecarper/MeshCore` branch `keymindCascade` at `001f7df898`. The repository is MIT, and its `license.txt` keeps the MeshCore copyright. Our implementation is our own: the source was read to settle byte-level details the spec leaves open, and none of it is copied. The `file:line` references below are to their tree.

| # | Finding | Their source | What it means for us |
|---|---|---|---|
| K1 | The introduction is an `ANON_REQ` (0x07) built with the stock `createAnonDatagram`: dest hash (1), the sender's full key (32), MAC (2), ciphertext. Same cipher and MAC as every anonymous request. | `MyMesh.cpp:1536-1539` | No new crypto. Our `Mesh.cpp:530` builds the same packet. |
| K2 | Plaintext: `tag (4, LE)` · `"DMK1"` · `name` (1–31 bytes) · `0x00` · `Ed25519 signature (64)`. `tag` is the sender's `getCurrentTimeUnique()`. An empty node name is sent as `Unknown XXYYZZ`, the sender key's first three bytes in hex. | `MyMesh.cpp:359, 1518-1529` | 74 to 104 bytes before block padding, so it always fits. |
| K3 | The signature covers `recipient's full key (32)` · `tag` · `"DMK1"` · `name` · `0x00`, made with the sender's identity key. | `MyMesh.cpp:1530-1534` | Binding the recipient's key means a captured introduction can't be replayed to anyone else. |
| K4 | It goes flood (scoped) when the contact has no path and direct otherwise. The ordinary `TXT_MSG` follows after a delay: half the flood timeout for its airtime, or `(airtime × 3 + 500) × (hops + 1)` direct. | `MyMesh.cpp:1541-1555` | The DM is a normal DM at full length (`MAX_TEXT_LEN`), so choice 3 no longer applies. |
| K5 | The receiver requires `len ≥ 74`, the marker, a non-empty name with its NUL inside the first `min(32, len − 72)` bytes after the marker, and the signature, which sits **right after the NUL**, not at the end. The cipher's zero padding follows it. It verifies against the header key over its **own** key, then the body through the NUL. | `MyMesh.cpp:1561-1576` | Our decoder must find the signature by the NUL. A decoder that reads the last 64 bytes fails on every padded packet. |
| K6 | It ignores the introduction if the sender is already a contact. With auto-accept on, it adds the sender, carrying the name. Otherwise it remembers the sender as **verified pending** (FIFO of 15), offers it to the client as a synthetic `PUSH_CODE_NEW_ADVERT` carrying the name, and answers with `DMR1`. | `MyMesh.cpp:1577-1619, 1741-1750` | The recipient sees the sender's real name before accepting. |
| K7 | `DMR1` is a `PAYLOAD_TYPE_RESPONSE` datagram (pair secret), sent flood (scoped) after 300 ms: `tag (4, copied from the introduction)` · `"DMR1"` · `Ed25519 signature (64)` over `introducer's full key (32)` · `tag` · `"DMR1"`. | `MyMesh.cpp:360, 1591-1601` | This is the recipient saying "I verified you and I'm holding your messages for my user." It plays the role of our held receipt. |
| K8 | The sender accepts `DMR1` when `72 ≤ len < 88`, the marker matches, the signature verifies with that contact's key, and the tag matches its last introduction to that contact. It then stops introducing to that contact and pushes `0x91` plus the key to its client. That state lives in an **8-entry ring** of recent peers, so it lasts until reboot or until 8 other peers push it out. `DMR1` is checked **first** in `onContactResponse`, before any pending login or status match. | `MyMesh.cpp:3143-3161, 1479-1512`, `MyMesh.h:1350` | We accept the same `DMR1`, ahead of our own response matching. We don't push `0x91` (choice 9). |
| K9 | For a `TXT_MSG` only, **before** the normal contact search, a hook tries each verified pending sender whose key starts with the src hash, decrypts with that pair's secret, keeps `TXT_TYPE_PLAIN` only, de-duplicates on `sha256(timestamp · text)`, and holds it. | `src/Mesh.cpp:1371-1374`, `MyMesh.cpp:1779-1866` | Our hook can sit at the unknown-sender drop, `src/Mesh.cpp:199-209` (A1's counter), as long as it is filtered to `TXT_MSG`. The order doesn't change the result, because a pending sender is by definition not a contact. |
| K10 | Once the sender is a contact, each held DM is delivered once and the **ordinary ACK** `sha256(plaintext[0..5+len], sender key)[0..3]` goes back. Holding has no time limit; the queue is lost on reboot. | `MyMesh.cpp:1868-1960` | The sender's existing ACK matching resolves it to delivered, ours included. |
| K11 | The sender introduces before **every** attempt to a chat contact whose text passes `tlen ≤ MAX_TEXT_LEN && (attempt ≤ 3 \|\| tlen ≤ MAX_TEXT_LEN − 2)`, except after a `DMR1` from that contact, and except attempt 0 once an ACK from that contact has been seen. Each introduction resets that contact's state, so after a retry the ACK exemption is gone until the next ACK. | `MyMesh.cpp:8011-8023, 1495-1499` | A recipient that missed one introduction gets another on the retry. The resend rule is the sender's own policy and isn't on the wire, so ours may differ (E3). |
| K12 | There's no revoke, no expiry and no capability flag. Support is inferred from the replies. | spec, `MyMesh.h:1365` | Our revoked receipt and 24-hour hold are Offband additions, and a Keymind sender ignores them. |

### What changes, what stays

| Piece | Before (shipped in #2448, #2449) | After |
|---|---|---|
| Introduction | `ANON_REQ` sub-type `0x1F` carrying flags and the first 130 characters | `DMK1`: tag, name, signature (K2, K3). It carries no text |
| The message | Inside the introduction; plain `TXT_MSG` only on retries with no held receipt | Always an ordinary `TXT_MSG`, full length, after the introduction (K4) |
| Authentication | ECDH MAC only (choice 1, A) | MAC plus an Ed25519 signature bound to the recipient's key (choice 1, now B) |
| Sender's name | None; the recipient saw `intro-XXXXXX` | Carried and signed; the recipient sees it before accepting |
| Receive | Decode the introduction's text and hold it | Verify `DMK1`, remember the sender as pending, offer it by name, send `DMR1`; then hold the `TXT_MSG` that the hook decrypts (K9) |
| Held queue | `IntroHold.h`: 32 entries, at most 2 per sender, 24 h | **Kept.** Entries now come from the decrypted `TXT_MSG` |
| Pending senders | n/a | A list of verified `DMK1` senders, **sized to the held queue (32)**, not Keymind's 15, since the size isn't on the wire. Oldest out when full. A `DMK1` whose tag is no newer than the last one seen for that key is dropped (B1's replay rule), and `DMR1` goes at most once per key per 60 s, so a repeated or replayed introduction can't make us flood |
| Held receipt | `ack ⊕ kHeldMask` per message | **Kept**, sent when the `TXT_MSG` is held, **plus** `DMR1` once per introduction |
| How a receipt travels | Always a path return built from the incoming packet's path | **Fixed.** A path return only when the message arrived **flood**, as the stock ACK does (`BaseChatMesh.cpp:292-298`). When it arrived direct, a bare ACK packet. A path return with an empty path overwrites the sender's stored route (`BaseChatMesh.cpp:374-381`), so a multi-hop direct route would collapse to zero hops. The release ACK follows the same rule |
| Revoked receipt | `ack ⊕ kRevokedMask` + reason | **Kept** for reasons 1 (full or per-sender cap), 2 (expired) and 3 (declined), which all hold a decrypted `TXT_MSG` and so its ACK value. **Reasons 4 (blocked) and 5 (introductions off) can no longer be sent:** the `DMK1` is ignored, the `TXT_MSG` is never decrypted, and there's no ACK value to revoke. The sender sees today's failed, and nothing is leaked. The values stay reserved |
| Sender, on `DMR1` | n/a | **Stop introducing to that contact (K8), nothing more.** `DMR1` leaves 300 ms after the introduction arrives, before the `TXT_MSG` has even been sent, so it doesn't prove the message is held. `INTRO_HELD` (0x20) comes only from a per-message held receipt. Toward a Keymind recipient, retries go on as plain `TXT_MSG` |
| Proven set (C1) | Introduce on attempt 0 only, to unproven contacts | **Kept.** Introduce before every attempt to an unproven chat contact with K11's length gate, until a `DMR1`, a held receipt or an ACK arrives. Unlike K11, a retry doesn't clear proof already gained |
| Stock fallback (C2) | Plain retries only when no held receipt came back | **Removed.** The `TXT_MSG` always goes, so a stock recipient that holds us gets it on the first attempt |
| `dm.intro` | `off` / `ask` / `auto` | **Kept.** `ask` matches Keymind's `dm.one_key off`, `auto` matches `on`. `off` adds no pending sender, so the DM can't be decrypted, held or answered: a Keymind or Offband sender sees what it sees today |
| Login guard (D13) | Sub-type pinned to `0x04–0x1F` | **Gone.** `DMK1` puts `'D'` at byte 4, which a stock repeater or sensor reads as a password login, and a room reads the name as one. Sending only to chat-type contacts is now the **only** guard, so E3 enforces it with a negative test |
| Client contract (3a) | `0x1E`–`0x22`, tag `0x09` | **Unchanged** |

### Who talks to whom

| Sender → recipient | Recipient setting | Recipient sees | Sender's client sees |
|---|---|---|---|
| Offband → Offband | `ask` | The sender by name; message delivered on accept | Awaiting acceptance (held receipt and `DMR1`), then delivered, or not accepted with a reason |
| Offband → Offband | `auto` | The sender added by name, the message at once | Delivered (ordinary ACK) |
| Offband → Keymind | `dm.one_key off` | The sender by name; message delivered on accept | **Today's states.** Keymind sends `DMR1` but no per-message receipt, so there's no awaiting acceptance: the retries run out and the message shows failed while Keymind holds it. If the user accepts while the ACK slot is still live, it turns delivered. A known limit of a recipient with no held receipt |
| Offband → Keymind | `dm.one_key on` | The sender added by name, the message at once | Delivered. **If Keymind can't add the contact** (its table is full, or contacts can't be changed right now), it sends no `DMR1`, holds nothing and says nothing (`MyMesh.cpp:1603-1607`), so the message shows failed |
| Keymind → Offband | `ask` | The sender by name; message delivered on accept | What Keymind shows today: its `0x91` on `DMR1`, then the ordinary ACK on accept. Our held and revoked receipts carry ACK values it doesn't expect. Sent as a flooded path return, one sets its stored route to the flood path, exactly as an ordinary ACK's path return does, and then matches nothing. Sent direct, it's a bare ACK that matches nothing and is dropped |
| Keymind → Offband | `auto` | The sender added by name, the message at once | Delivered |
| Offband → stock | n/a | Nothing new. The introduction is decrypted and discarded (D11, counted by A5). The DM arrives if the recipient holds us, and is dropped as today if not | Today's states |
| Stock → Offband | any | Today's behavior: a stock sender never introduces | Today's states |

### Epic E: Rebuild on `DMK1`

#2483. Runs after this revision merges and before Epic D. Epics A–C have landed; D's hardware matrix gains a Keymind radio (D1).

| Task | Pts |
|---|---|
| **E1 · Pure codec, `src/helpers/IntroDm.h` rewritten:** encode and decode `DMK1` and `DMR1`, byte for byte to K2, K3, K5, K7 and K8, with signing and verification behind an interface so the host tests use real Ed25519 (`test/mocks_realcrypto`). Keep `kHeldMask`, `kRevokedMask`, the receipt matching and `ProvenSet`. Tests, positive: round trip; padding after the signature still decodes; the empty-name fallback; a 31-byte name. Negative: wrong marker; no NUL in the window; empty name; a 32-byte name; the signature checked against a different recipient key; a tampered tag or name; a truncated signature; a `DMR1` outside `72 ≤ len < 88`. Vectors we generate ourselves only prove we agree with ourselves, so the **cross-check against Keymind is E5's**, on a real Keymind radio, before this Epic merges. | 3 |
| **E2 · Receive:** `onAnonDataRecv` accepts `DMK1` on chat nodes only (D13), and ignores it from a current contact or a blocked key, or when its tag is no newer than the last one seen for that key. Under `ask`, it adds the sender to the pending list (32, oldest out), pushes `PUSH_CODE_NEW_ADVERT` with the signed name, and sends `DMR1` at most once per key per 60 s. Under `auto`, it adds the contact with that name (a full table falls back to `ask`, as B4). Under `off`, nothing. A new hook at the unknown-sender drop (`src/Mesh.cpp:199-209`), **for `TXT_MSG` only** and named in MeshCore's style, decrypts a message from a pending sender (K9) and hands it to the existing held queue, which sends the held receipt. Every receipt and the release ACK use a path return **only for a message that arrived flood**, and a bare ACK otherwise. This also fixes the shipped `sendIntroReceipt`, which always builds a path return. Accept and release keep B3's path: delivery, the ordinary ACK, de-duplication. The A3 harness gains end-to-end receive tests, positive and negative. They include a `TXT_MSG` arriving **before** its introduction (dropped and counted, then held on the retry), a replayed `DMK1`, a `DMR1` storm attempt, and a receipt for a direct-routed message that leaves the sender's stored route unchanged. | 5 |
| **E3 · Send:** in `cmdSendDirect`, introduce before each attempt to an unproven **chat** contact (the only login guard now, D13) with K11's length gate, then send the ordinary `TXT_MSG` after K4's delay. The introduced-text path and the stock-fallback mapping are removed. A `DMR1` (K8) is checked **before** `onContactResponse`'s login and status matching, and only stops introductions. `INTRO_HELD` still comes only from a held receipt. Each attempt keeps its own expected-ACK slot, and a held message's slot stays pinned (C2, C3). Tests, positive and negative: the attempt rule; a non-chat contact is never introduced to; a `DMR1` with a stale tag, a bad signature or an unknown sender; and a `DMR1` arriving while a status request to that contact is outstanding, which must not reach the client as a status response. | 3 |
| **E4 · Remove the old format:** delete sub-type `0x1F`, the 130-character limit and its error path, and their tests. Nothing in a release reads them (`ca42d118` is in no tag), so no reader needs a transition. Update `docs/changes/` and the user docs that mention the limit. | 1 |
| **E5 · Epic verification, with a Keymind radio:** two Offband radios and one Keymind Cascade companion (the image is your call, section 5), every row of "Who talks to whom" that involves Offband or Keymind, `ask` and `auto`, accept and decline. Ciphertext always differs between two senders, so the comparison is of the **decrypted plaintext**: our `DMK1` and `DMR1` and Keymind's, side by side from `rig` captures and the debug log, field by field, and each side's signature accepted by the other. This must pass before E merges. | 3 |

### Choice 9: tell the client about a `DMR1` the way Keymind does?

Keymind pushes `0x91` plus the key to its client on a `DMR1`. A stock client has never seen `0x91`, and client interop is with the stock client. The Offband client already gets `INTRO_HELD`. **Recommended: don't push `0x91`.** `0x91` is unused in Offband today (`examples/companion_radio/MyMesh.cpp:316-322`), so it stays available if a Keymind client ever needs it.

## 3c. Alert the recipient (revision, 2026-12-10)

### Why

Section 3a assumed the synthetic `PUSH_CODE_NEW_ADVERT` already tells the recipient who is waiting. It doesn't, in any way a person notices. On every client it lands as one more node in Discovered Contacts, two taps from the menu, with nothing saying a message is behind it or that adding the node releases it. Owner, 2026-12-07: *"Having to go to Discovered contacts to find a new introduction is a workflow that's useless to users. How would they know?"* (OffbandMesh/meshcore-client#1398). A held message that nobody notices waits out its 24 hours and reaches the sender as not accepted, expired.

Keymind Cascade has the same gap. It offers the sender once, with the same synthetic advert (K6), and raises nothing on the radio or in its app. This section is an Offband addition. It adds nothing on the air, so it changes nothing for a Keymind or stock radio.

### Diagnosis

| # | Finding | Evidence (`firmware-base` at `64b41172`) | Effect |
|---|---|---|---|
| R1 | Holding a message calls no UI. The receiving radio makes no sound and shows nothing, though an ordinary DM raises `newMsg` | `examples/companion_radio/MyMesh.cpp:1473-1510` (`holdFromPending`), `AbstractUITask.h:50` | A recipient with a screen radio and no phone never learns of it |
| R2 | The client frames for introductions all go to the **sender's** client: `0x20` held, `0x21` revoked. Nothing tells the recipient's client that a message is waiting, from whom, or how many | `OffbandConfigProtocol.h:405-412`, section 3a | The client can't show a request, a badge or a count (client#1398 needs one) |
| R3 | After **every** completed contacts sync, the radio offers each held sender again as `PUSH_CODE_NEW_ADVERT` | `MyMesh.cpp:5897-5906` | With the Offband client this is a loop, R4 |
| R4 | The Offband client answers an advert for a node the radio hasn't saved with a contacts reconcile (client#838's fix, still correct on its own). It does so only when its "auto-add users" setting is on (`_isAutoAddEligible`). That reconcile is a contacts sync **filtered by `since`** (`CMD_GET_CONTACTS` plus 4 bytes, `04 d2 ad 16 6b` in the log). It returns no such contact, because a held sender is never in the table, so the radio offers it again | client `meshcore_connector.dart:10921`, `:6338`, `:6348` at `24b77caa`; client#1399; `MyMesh.cpp:4663-4666` | **A contact sync about once a second for as long as anything is held**, measured on T1000E-2 for at least seven hours across a reconnect `[verified: client#1399, debug log 2026-12-07]` |

### The contract: `INTRO_INBOUND`

| Value | Frame | Direction | Use |
|---|---|---|---|
| `0x23` | `[0xC5][0x23][pubkey:32][held][name_len][name:name_len]` | radio → client, unsolicited | **INTRO_INBOUND**: this sender has `held` messages waiting for the user to accept. `held` = 0 means nothing is waiting from that key any more, so the client clears the request; it then carries `name_len` = 0 and no name. For `held` > 0, `name` is the bytes the sender signed (K2), passed through unvalidated and not NUL-terminated, 1–31 bytes. If the pending list has forgotten the sender (it evicts, section 3b), it is the radio's own `intro-XXYYZZ` fallback, never Keymind's `Unknown XXYYZZ`, which is a name a sender can really sign. A client keeps the name it already shows rather than replacing it with a fallback |
| `0x23` end | `[0xC5][0x23][32 × 0x00][0][0]` | radio → client | **End of sweep** (below). An all-zero key is never a real sender |

- **Opt-in, like `0x20`/`0x21`:** sent only to a client that set `signal=1` with `0x1F`, which it does only when the advert carries tag `0x09`. A stock client never sees it. No new advert tag: tag `0x09` already means "this radio sends and accepts introductions", and `0x23` ships in the same Epic as everything that sends it. F2 also corrects the `0x1F` comment in `OffbandConfigProtocol.h`, which today says `signal` opts in to `0x20`/`0x21` only.
- **The sweep is the source of truth; single frames are updates.**
  - Whenever the client sets `signal=1` with `0x1F`, the radio sends one `0x23` per sender still held, then the end-of-sweep frame. Normally that is once per connection, because `signal` resets at `CMD_APP_START`. *(Built in F2, 2026-12-10: the sweep follows **every** `0x1F` echo with `signal=1`, not only a change from 0. The client marks its requests unconfirmed at each such echo, so a set that repeated `signal=1` without a sweep would leave it waiting for an end marker that never comes, then drop every request.)* *(Review fixes, 2026-12-10: every sweep now opens with a **start marker**, an all-zero key with `held` 0xFF. The client marks its requests unconfirmed there, not at the `0x1F` echo. A notice dropped on queue overflow starts a sweep with its own start marker, so a sender whose count went to 0 in the overflow is still cleared. An unsolicited copy of the `0x1F` echo was considered and rejected: a client with its own `0x1F` set in flight could take it for its reply. The opt-in also now ends when the link drops, not only at the next `CMD_APP_START`. Frames go out at most one per main-loop pass.)* So the client rule below reads "mark requests unconfirmed at the start marker".
  - The client treats the sweep as the **complete list**. When it gets the `0x1F` echo with `signal=1`, it marks every request it shows as unconfirmed. Each frame confirms one, and at the end of the sweep it drops every request still unconfirmed.
  - So anything that ended while the client was away is cleared: an expiry, a decline from another client, or a radio reboot that lost the queue.
  - Tying the sweep to the opt-in rather than to the contacts sync removes the race between the two (review finding 6).
- **Between sweeps,** a frame goes out for each sender whose held count changes, including to 0, through F2's single hook (below).
- **Nothing is dropped silently.** Frames go through a paced drain, the same pattern as `blockListDrain` (`MyMesh.cpp:5534`): write only when `!isWriteBusy()`, and retry while the link is up.
  - The BLE send queue holds 12 frames and the held queue 32 senders, so a burst would overflow it.
  - Pending updates live in a small set of dirty keys. If that set overflows, the radio runs a full sweep instead, and the sweep's end marker covers anything that was lost.
- **Size:** at most 2 + 32 + 1 + 1 + 31 = 67 bytes. That fits any link the companion protocol already works over: a single `PUSH_CODE_NEW_ADVERT` is about 148.
- **Allocation:** `0x23` is the next free sub-code (`OffbandConfigProtocol.h:412`). It is allocated at merge, per the registry rule there. If another branch takes it first, F2 takes the next one and this table follows.

### The re-offer rule (fixes R3 and R4 at the source)

The live offer already happens **when a `DMK1` is accepted into the pending list** (`MyMesh.cpp:1440-1441`), not when a message is held. That stays as it is, with one change: only a **new** pending sender is offered. A newer `DMK1` from a sender who is already pending is not offered again, and an Offband sender introduces before every attempt until it gets an answer (E3).

The re-offer **after a contacts sync** (`MyMesh.cpp:5897-5906`) runs only when both of these hold:
- the sync was a **full** sync, with no `since` filter (`_iter_filter_since == 0`, `MyMesh.cpp:4663-4666`);
- and it ended normally, at the end-of-file branch (`:5875`). A stall abort or the `CMD_APP_START` terminator does not count as a completed sync, and offers nothing.

A since-filtered sync never re-offers. That is what breaks the loop: the Offband client's reconcile is since-filtered (R4). It holds for **any** client and doesn't depend on client#1399's own fix. Both fixes are right, and either one alone ends the loop.

A user who missed an offer still gets it again on any full refresh. That is today's recovery path for a stock client, and it is kept. **[hypothesis: untested]** that the stock Android app's manual refresh, or its reconnect, is a full sync.

**Owner ruling, 2026-12-11: once per connection as well (`SyncReoffer`, `IntroOffer.h`).** Rather than depend on that hypothesis, the **first** sync of each connection that ends normally re-offers too, filtered or not. So a stock app that reconnects and asks only for contacts changed since its last sync still hears of a sender who introduced while it was away. The latch resets at `CMD_APP_START` and when a BLE link drops. A later since-filtered sync in the same connection still never re-offers, so a client that re-syncs on every offer (client#1399) gets one extra round per connection, not one a second. If the stock app's syncs are full after all, this changes nothing.

The re-offer is also paced through the same drain, so a room of held senders can't overflow the BLE queue. Today's single-pass loop ignores whether each write succeeded (review finding 3).

### The on-device alert

A new `AbstractUITask` virtual, `notifyIntro(const char* name, uint8_t held)`. Its default body is **empty**: it does not fall back to `notify()`, unlike `notifyChannel` (`AbstractUITask.h:74-77`), so a UI that doesn't opt in stays silent. Each UI family opts in:
- **Screen UIs** (`ui-new`, the GUI, the badge) show "Message request: Alice" while unlocked and play the same alert as an incoming DM, through the existing tone engine and buzzer mute.
- **`ui-orig`** (T1000-E and other screenless builds) plays the DM alert tone only.
- **While locked: tone only, nothing on the lock screen** (choice 11). The e-ink lock-screen rule allows nothing private and no unread count, and "Message request" would be an unread indicator. The request shows after unlock.
- It fires when a sender's held count goes from 0 to 1. A later message from the same sender updates any count shown, without sound (choice 10).
- **The radio can't accept on its own yet.** On-device accept is #1770 (section 2). Until that lands, the on-screen text says to accept from the app. A screen radio with no phone can see the request but can't act on it. F4 says so in the user docs.

### Epic F: Alert the recipient

#2490. Runs after Epic E (merged 2026-12-10, `64b41172`) and before Epic D, whose D1 matrix gains these checks.

| Task | Pts |
|---|---|
| **F1 · Re-offer rule and paced drain:**<br>• Offer at `DMK1` time only for a `New` pending sender.<br>• After a sync, re-offer only when it was a full sync that ended normally.<br>• Send through a paced drain.<br>Tests: a pure policy helper decides "offer now?" from the `NoteResult`, the sync's `since`, and how the sync ended.<br>• Positive: a new sender is offered; a full sync that ended normally re-offers; a second full sync re-offers again.<br>• Negative: a `Newer` `DMK1` doesn't re-offer; a since-filtered sync doesn't; a stall-aborted or `APP_START`-terminated sync doesn't.<br>A drain test: 20 held senders and a write queue that refuses every third write still get all 20 offers.<br>Bench check first: is the stock Android app's manual refresh a full sync? | 3 |
| **F2 · `INTRO_INBOUND`:**<br>• Reserve `0x23`, move the "Next free" line, and fix the `0x1F` comment.<br>• A pure encoder that refuses a name over 31 bytes, writes `name_len` = 0 when `held` = 0, and returns 0 when there is no room.<br>• **One hook,** called once per affected sender after each operation, reading `HeldQueue::countFrom()` (`IntroHold.h:137`). It must be called after the operation, because `release`, `drop`, `dropAll` and `expire` run their callbacks before freeing the slot, so a count read inside a callback is one too high.<br>• The operations: hold (`Held`, and `HeldReplaced` for **both** senders), release (inside `releaseHeldIntros`, and only when it released something, since `onDiscoveredContact` calls it for every advert from an existing contact), decline, block (`MyMesh.cpp:3337-3342`), expiry, `dm.intro off`.<br>• The sweep on `signal` 0 → 1 with its end marker, and the dirty set with sweep-on-overflow.<br>• Correct section 3a's sentence about who is told.<br>Tests, positive: the frame layout byte for byte, the end marker, and a count reaching 0 after each of release, decline, block, expiry and replace.<br>Tests, negative: nothing sent with `signal=0`; an oversize name refused; no frame for a duplicate retry; no frame when `releaseHeldIntros` released nothing. | 5 |
| **F3 · On-device alert:**<br>• `notifyIntro` on `AbstractUITask` with an empty default, and the screen-UI and `ui-orig` behavior above.<br>• Called from F2's hook when a count goes from 0 to 1.<br>• Nothing on the lock screen; the on-screen text says to accept from the app.<br>• Builds for one env per UI family, with RAM and flash reported.<br>• Native tests: the 0 → 1 rule fires once (positive), not on 1 → 2 or 2 → 1 (negative), and the default body makes no sound. | 3 |
| **F4 · User docs:** in `docs/user/guides/companion-dm-introductions.md`, what the recipient sees and hears, that a stock app shows only a new discovered contact, and that the radio itself can't accept yet (#1770). Plus a `docs/changes/` entry. | 1 |
| **F5 · Epic verification** on the #2327 bench pair (`sensecap-t1000e-2`, `hv4-r8-saw-1`), with the Offband client set to **auto-add users on**, which is the setting that loops today (R4), and with a stock client.<br>• **Alerts:** on the R8's screen, and the T1000-E's tone.<br>• **Counts:** `0x23` reaching 0 on accept and on decline. A reconnect after an expiry clears the request through the sweep.<br>• **No loop:** count the radio's `PUSH_CODE_NEW_ADVERT` pushes for a held sender in the client's debug log. Over 10 minutes connected, it is one per new introduction plus one per full sync plus one at the connection's first sync, never one per later since-filtered sync.<br>• **Stock reconnect:** a sender who introduces while the stock app is away is offered after it reconnects, whatever kind of sync it sends. With client#1399 unfixed, that means at most one extra since-filtered sync per offer, not one a second.<br>• **USB:** the same run on USB serial, where a disconnect can't be seen.<br>• **Stock client:** sees no new frame. | 3 |

**What this leaves to the client:**
- Showing `0x23` as a request at the top of the DM list is client#1398.
- So is the sweep rule: mark requests unconfirmed at the `signal=1` echo, confirm one per frame, and drop the unconfirmed at the end marker. Stopping its own reconcile loop is client#1399, which is worth doing anyway, so a non-Offband radio that re-offers can't spin it either. The client's manual page `message-requests.md` says both radios need Offband firmware. Since Epic E that is wrong for Keymind radios, and the correction belongs to the client repo.

## 4. Order and dependencies

A, then B, then C, then **E** (section 3b), then **F** (section 3c), then D. A–C have landed; E replaces their wire format and keeps the rest. B needs A's codec and tests. C needs B, because there's no point introducing before anything can receive one. Every Epic touches `examples/companion_radio/MyMesh.cpp`, so they run in sequence, never side by side. B4 lands after #1491 if that Epic has a fix by then; if not, B4's refusal path alone keeps the exposure closed.

## 5. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Building Epics A–F on `feat/2327-*` branches, each PR against `firmware-base` (never stacked), and the flashes listed below. | The whole Feature, end to end. |
| **Merges** | 6 | One per Epic, A to F. A, B, C and E have merged. |
| **Epic verification** | Owner | Each Epic's proof is on hardware; you approve each PR. |
| **Owner steps during the run** | At E5: provide or approve the Keymind Cascade image for the bench (built from source at a pinned commit, or their published image; your call, since it's third-party firmware), and confirm the stock Android app's behavior. | The firmware and rig steps are mine. |
| **Stops** | Any failed verification, any stock-interop surprise, **any field of our decrypted `DMK1` or `DMR1` that differs from Keymind's, or a signature either side rejects**, any change to a wire format already shipped. | Protocol, stock-client and Keymind compatibility are the Feature's hard constraints. |
| **Flash** | None in the grant | A plan grant's flash budget can name only one device (`grant.py` requires `flash.device`), and this Feature needs two bench companions, ESP32 and nRF52, plus a Keymind and a stock companion. Each flash is approved by you for that device with `dw-approve flash`, as every other plan here does. Expect about 6 more for the two Offband companions across E5, D1 and D2, 1 for the Keymind companion, and 1 for the stock companion. |

The Epics are #2329 (A), #2330 (B), #2331 (C), #2483 (E), #2490 (F) and #2332 (D). Epic A's tasks are #2333–#2336, and Epic E's are #2485–#2488. Epic F's and D's tasks get filed when each starts.

```grant-terms
{
  "epic_chain": [2329, 2330, 2331, 2483, 2490, 2332],
  "chain": true,
  "verification": { "mode": "owner" },
  "merge": { "budget": 6, "basis": "one merge per Epic, A through F (sections 3, 3b and 3c)" },
  "flash": null,
  "reset": null,
  "expires_after_hours": 168
}
```

## 6. Can't-tell branches

> **2026-12-07:** rows B1 (sub-type and length), B6 (`dm.intro off` and blocked send a revoke) and both C2 rows describe the superseded format. The E2, E3 and 3b rows at the end replace them.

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
| E2 | A `DMK1` fails any K5 check, or its signature doesn't verify | **stop**: drop and count, no reply |
| E2 | A `TXT_MSG` matches no peer and no pending sender | **stop**: dropped and counted, as today (A1) |
| E2 | A `TXT_MSG` arrives before its introduction | **stop**: dropped and counted. The sender introduces again before its retry (K11), and the retry is held |
| E2 | The pending list is full (32) | The oldest pending sender is forgotten. Its messages already held stay held. A later message from it is dropped until it introduces again, which it does before its next retry (K11) |
| E2 | A `DMK1` from a blocked key, or with `dm.intro off` | **stop**: ignore it. No `DMR1`, no pending entry, so the `TXT_MSG` is never decrypted and no revoke can be sent. The sender sees today's failed |
| E2 | A repeated or replayed `DMK1` (tag no newer than the last for that key) | **stop**: drop and count. No `DMR1`, no new-contact push |
| E3 | A `DMR1` whose tag isn't our last introduction to that contact, or whose signature fails | **stop**: ignore it, and don't pass it on as any other response |
| 3b | A Keymind recipient holds, declines, or reboots with our message held | Keymind sends no per-message receipt and no revoke, so the sender shows today's states: retries, then failed. If the user accepts while the ACK slot is live, it turns delivered; after that, the late ACK finds no slot. A known limit of a recipient with no held receipt |
| 3b | A Keymind recipient on `dm.one_key on` can't add the contact | Keymind says nothing. The message shows failed |
| F1 | A sync is stall-aborted or cut off by `CMD_APP_START` | Not a completed sync: nothing is re-offered. The next full sync re-offers |
| F1 | We can't see a disconnect (USB serial's `isConnected()` is always true, `ArduinoSerialInterface.cpp:49-51`) | Nothing depends on seeing one. The re-offer follows full syncs, and the `0x23` sweep follows the opt-in, which resets at `CMD_APP_START` |
| F1 | A write to the client is refused (the BLE queue is full) | The paced drain retries it. Nothing is dropped while the link is up |
| F2 | The connected client hasn't set `signal=1` (a stock client, or one that didn't opt in) | No `0x23`. The client gets the re-offer rule only: today's behavior minus the loop |
| F2 | The link drops with `0x23` updates still unsent | They are lost with the connection. The next opt-in's sweep sends the complete list with its end marker, so the client drops anything that ended while it was away |
| F2 | The dirty set overflows | Fall back to a full sweep, and its end marker covers anything lost |
| F3 | The build has no UI task, or its UI doesn't override `notifyIntro` | The silent default: nothing on the radio. The client alert still works |
| F3 | The buzzer is muted | No sound. The screen request still shows, under the existing mute rule |

There are no fail-open branches. Every way a hold can end reaches the sender as delivered, revoked, or expired.

## 7. Verification

- **Named command:** `pio test -e native` (the native suite, including the new `test_intro_dm`) and `pio run` for every env in the CI matrix. Every Epic PR shows both outputs.
- **Acceptance bar:** A3's before-state tests flip to pass. The D1 captures show each acceptance criterion on #2327. No existing native test changes behavior, **except** the old-format tests that E4 deletes and E1 replaces.

## 8. Done when

- A DM from a sender the recipient never heard is delivered after accept and dropped after ignore, on two radios.
- Nothing from an unaccepted sender reaches the message store, the client or a screen.
- A stock-firmware recipient that holds the sender still gets the DM, on the first attempt.
- A stock client sends, and accepts an introduced sender, with no change.
- A DM dropped because the sender is unknown is visible in a capture.
- An Offband radio and a Keymind Cascade radio introduce themselves to each other in both directions, and our `DMK1` and `DMR1` match a real Keymind packet byte for byte.
- The recipient sees the sender's name before accepting.
- The recipient is alerted to a held message on the radio itself, and in the Offband client with the count of messages waiting. A held message no longer makes any client loop on contact syncs: the radio offers a held sender once per new introduction, once per full sync and once more at the first sync of each connection, never once per later since-filtered sync.

## 9. Your choices

You said "Proceed with the plan" without picking, so each row below takes the recommended option. Any of them can be reversed before the Epic it affects starts.

| # | Question | Option A | Option B | Rec. | Your choice |
|---|---|---|---|---|---|
| 1 | Sign the introduction (64 extra bytes, about 74 characters of text left) or rely on the ECDH MAC (D9)? | MAC only: same strength as every DM today, and room for text | Add an Ed25519 signature | ⭐ A | ~~A (default)~~ **B, 2026-12-07.** Keymind's `DMK1` is signed, and compatibility decides it. The text no longer rides in the introduction, so the signature costs no message length (section 3b) |
| 2 | When the recipient ignores or refuses an introduction, tell the sender? | Silent: it leaks nothing, and the sender's retries just go unconfirmed | Send a refusal the sender's client can show | ⭐ A | **B, by the option (b) ruling, 2026-12-02.** A hold that ends without delivery must reach the sender, or "awaiting acceptance" never resolves. See B6 and section 3a. |
| 7 | How long a recipient holds an introduction | 24 hours | Until reboot only | ⭐ A | (open: 24 h assumed until you say otherwise) |
| 8 | Acknowledging a held introduction | (a′) the ordinary ACK on hold | (b) a new client state, **awaiting acceptance**, on Offband firmware only | — | **B**, owner ruling 2026-12-02 (*"I ruled B."*) |
| 3 | A first DM too long for an introduction (more than 130 characters)? | Send it plain, and mark it "may not arrive: recipient may not have you" | Send an introduction without the text, then the full DM | ⭐ A | ~~A (default)~~ **No longer applies, 2026-12-07.** Every first DM is option B's shape now: introduction, then the full DM (section 3b) |
| 9 | Push Keymind's `0x91` to the client on a `DMR1`? | No: the Offband client gets `INTRO_HELD`, and a stock client has never seen `0x91` | Yes, as Keymind does | ⭐ A | (open: A assumed until you say otherwise) |
| 4 | Default for `dm.intro` | `ask` | `auto` | ⭐ A | A (default) |
| 5 | Initiative | #1650, as filed | Standalone, like #2246 | ⭐ A | A (default) |
| 6 | #470 | Close it as superseded by #2327 | Keep it open as a child note | ⭐ A | A, but **closing is yours**: #470 gets a pointer to #2327 and stays open until you close it |
| 10 | On-device alert for a second message from a sender already waiting | Silent: update any count shown | Alert again, as for each DM | ⭐ A | (open: A assumed until you say otherwise) |
| 11 | What a **locked** screen radio shows for a request | Tone only; the request appears after unlock. Keeps the lock-screen rule (nothing private, no unread count) | "Message request" on the lock screen, without the name. That is an unread indicator, so it would be an exception to the lock-screen rule | ⭐ A | (open: A assumed until you say otherwise) |
| 12 | When the radio re-offers a held sender after a sync | After a full sync only, never a since-filtered one (F1). Keeps the manual-refresh recovery path, **if** the stock app's refresh is a full sync, which F1 checks first | Once per connection (per `CMD_APP_START`). Simpler, but a stock user who missed an offer only gets it back by reconnecting | ⭐ A | **Ruled 2026-12-11: both.** Every full sync re-offers (A), and so does the first sync of each connection, filtered or not (B), so a stock reconnect is covered without relying on the untested hypothesis. Today's rule, every sync, causes client#1399's loop |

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

**`DMK1` revision review, 2026-12-07:** a clean Claude session (Opus, medium effort, no shared context), 159,125 tokens, 14 tool calls, 235 s. It checked K1–K7 and K10 byte for byte against Keymind's source and found them correct. Its 9 findings were all accepted:

| # | Finding | Disposition |
|---|---|---|
| 1 | A receipt sent as a path return with an empty path overwrites the sender's stored route, so a multi-hop direct route collapses to zero hops. This affects the shipped `sendIntroReceipt` too | **Fixed.** Path return only for a flood-arrived message, a bare ACK otherwise, as the stock ACK does (3b, E2) |
| 2 | `INTRO_HELD` on a `DMR1` is premature: `DMR1` leaves before the `TXT_MSG` is sent | **Fixed.** `DMR1` only stops introductions. `INTRO_HELD` comes only from a held receipt (3b, E3) |
| 3 | Our own known-answer vectors are circular, and the first Keymind comparison was after merge | **Fixed.** E5 adds a Keymind radio, compares decrypted plaintext field by field and checks signatures both ways, before E merges |
| 4 | A 15-entry pending list caps the 32-entry queue, and a replayed `DMK1` makes us flood `DMR1` | **Fixed.** 32 pending, B1's replay rule, `DMR1` at most once per key per 60 s (3b, E2) |
| 5 | Earlier sections contradict 3b | **Fixed.** Each is marked superseded, and revoked reasons 4 and 5 are recorded as no longer sendable |
| 6 | K8, K9 and K11 were inexact: the 8-entry ring, the hook's place and filter, the length gate, the status reset | **Fixed** in the K table, E2 and E3 |
| 7 | A `DMR1` could be read as a status response | **Fixed.** E3 checks `DMR1` first, with a test |
| 8 | The `0x04–0x1F` login guard is gone | **Recorded.** Only chat-type contacts are introduced to, enforced by a negative test (3b, E3) |
| 9 | Keymind on `dm.one_key on` stays silent when it can't add the contact | **Recorded** in the interop table and section 6 |

**Recipient-alert revision review, 2026-12-10:** a clean Claude session (Opus, no shared context), 166,153 tokens, 16 tool calls, 223 s. It confirmed that section 3c changes nothing on the air and that the grant terms are consistent. Its 15 findings were all accepted, and section 3c was rewritten around them:

| # | Finding | Disposition |
|---|---|---|
| 1 | A client can't clear a request it missed while away | **Fixed.** A sweep on opt-in, with an end marker, is the complete list |
| 2 | USB serial never shows a disconnect | **Fixed.** Nothing depends on seeing one: the re-offer follows full syncs, and the sweep follows the opt-in |
| 3 | A burst overflows the 12-frame BLE queue, and today's re-offer ignores refused writes | **Fixed.** A paced drain, plus a dirty set that falls back to a sweep |
| 4 | The offer happens when the `DMK1` arrives, not when a message is held | **Fixed.** Offer only for a `New` pending sender |
| 5 | F5's "one sync per connection" can't be met | **Fixed.** F5 counts offers against the rule, and sets auto-add on |
| 6 | The opt-in can arrive after the first sync | **Fixed.** The sweep follows the opt-in, not the sync |
| 7 | Block missing from the count changes; counts read inside callbacks are one too high; release runs on every advert | **Fixed.** One hook, after the operation, reading `countFrom()`; release only when something was released |
| 8 | Wrong fallback name; the name in a `held=0` frame is meaningless | **Fixed.** `intro-XXYYZZ`; `held=0` carries no name; the client keeps the name it shows |
| 9 | Once-per-connection drops a stock client's manual-refresh recovery | **Fixed.** Re-offer after any full sync, pending a bench check of the stock app (choice 12) |
| 10 | A "completed" sync wasn't defined | **Fixed.** Only the normal end counts |
| 11 | The client loops only with auto-add users on | **Recorded** in R4. F5 sets it on |
| 12 | "Message request" on the lock screen is an unread indicator, and the radio can't accept yet | **Fixed.** Tone only while locked (choice 11). The screen says to accept from the app, and F4 documents the limit |
| 13 | `notifyChannel`'s default isn't silent | **Fixed.** `notifyIntro`'s default is empty |
| 14 | "Any BLE frame" overstated | **Fixed** |
| 15 | The `0x1F` comment says sender-only | **Fixed** in F2 |

The first review confirmed that MAC-only authentication matches the existing DM's strength, that stock companions ignore the packet, and that `PUSH_CODE_NEW_ADVERT` works as a no-client-change accept path.

## Alternatives considered but not chosen

- **(a′) The ordinary ACK on hold.** It's firmware-only, but it shows the sender "delivered" for a message the recipient may never accept, and nothing ever corrects it. A false success prompts nothing, while a false failure at least prompts a resend. The owner ruled (b) on 2026-12-02.
- **(a) A separate "held" ACK with no client state.** This revision adopts its over-the-air half as the held receipt. Without the client state it can only render as delivered or nothing, so on its own it's (a′) again.

- **A new packet type for introductions.** Stock repeaters would still forward it, but nothing else in MeshCore understands it. `ANON_REQ` already carries the key and is ignored cleanly by stock companions (D11).
- ~~**A separate introduction packet, then the normal DM.** That's two packets on every first DM, and the recipient has to hold ciphertext it can't yet attribute. One introduced DM is no extra packets when the text fits.~~ **Reversed 2026-12-07, and now the design (section 3b).** This is Keymind Cascade's shape. Rejecting it weighed one packet of airtime against nothing else: not compatibility with the fork the idea came from, not the sender's name, not the signature, and not the 30 characters it cost. The extra packet goes only to contacts not yet proven to hold our key (C1), and stops at the first `DMR1`, held receipt or ACK from them. The "can't attribute" concern doesn't hold either: the introduction arrives first and makes the DM decryptable, and a DM that beats it is retried after a new introduction (K11).
- **Our own format, kept alongside `DMK1`.** Two formats for one capability, and ours is read by nobody else. Nothing in a release reads it, so there's no transition to protect.
- **Introducing on every attempt** (Gemini's suggested fix for the ACK concern). It would keep one packet format per message, but it loses the DM on every stock recipient, which ignores `ANON_REQ` (D12). The late-ACK risk it was meant to fix is handled in C2 and measured in D2. *(2026-12-07: under `DMK1` the introduction carries no text, so introducing on every attempt loses nothing, and it is now the design (K11, E3).)*
- **Persisting the proven set and the held queue to flash.** It's a storage-format change for a cost of one extra introduction after a reboot.
