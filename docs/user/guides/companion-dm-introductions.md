---
title: Message someone who doesn't have you as a contact yet
feature: companion-dm-introductions
---

# Message someone who doesn't have you as a contact yet

A MeshCore direct message only gets through when **both** radios hold each other's key.
If you add someone from a QR code or a contact card, or you meet at an event where
nobody has heard anyone's advert yet, your first message to them would normally vanish:
their radio can't read it and says nothing.

Offband companions fix that with an **introduction**. Before your message, your radio
sends a short signed note that carries your key and your node name. Their radio checks
the signature, holds your message, and offers you to them as a new contact under your
name. Once they add you, the message appears and you see it as delivered.

Introductions use the same format as Keymind Cascade's one-key DMs, so an Offband radio
and a Keymind Cascade radio can introduce themselves to each other.

## Applies to

Companion firmware, the `companion_radio` images. Repeater, room-server and sensor images
neither send nor accept introductions, and your radio only ever introduces itself to a
contact that is a person, never to a repeater or room.

**One exception — the Heltec LoRa32 V2 cannot accept introductions.** It can still send
them, so you can introduce yourself from a V2 as normal. But a V2 has less memory than any
other board Offband supports, and holding introductions needs more of it than that board
has to give. A V2 therefore behaves as though its owner had switched introductions off: it
ignores an introduction from someone it doesn't know, and your message isn't delivered. If
you need to reach someone running a V2 who doesn't have you as a contact, contact them
another way and ask them to add you first. Every other supported board accepts
introductions.

A recipient running stock MeshCore firmware ignores the introduction. Your message
itself is an ordinary direct message, so a stock recipient that already has you as a
contact gets it exactly as before.

Not in any release yet.

## Before you start

- Your radio runs an Offband companion image that includes this feature. The other
  radio runs one too, or Keymind Cascade with one-key DMs.
- You have the other person as a contact (a QR code, a shared card, or a typed key).
  They don't need to have you.
- The message states below come from the Offband client. A stock MeshCore app still
  sends and receives, but shows only its usual message states.
- A touchscreen build needs no app for any of this. In this guide that means the Offband
  touchscreen images for the Heltec V4 TFT, Heltec V4 R8 TFT, LilyGo T-Deck and LilyGo
  T-Deck Pro.

## Steps

**To send:** message the contact as usual. If your radio has no sign that they hold
your key, it introduces itself before each attempt. Messages can be full length.

**To receive:** someone who isn't in your contacts appears as a new contact under the
name their radio introduced them by, offered but not added. Their message is **not**
shown yet.

- Add them, and the message appears.
- Decline them, and the message is dropped and they are told.

**On a touchscreen build,** open the **DMs** tab. Senders who are waiting are listed at
the top, under **Requests**, with their name, the start of their key and how many messages
are waiting. It lists eight at a time, and the next one appears as you answer them. Tap
one, then choose **Accept** or **Decline**. Accept adds them as a contact and opens the
conversation. If you answer in a connected app instead, the request leaves the radio's
screen too.

When the first message from a new sender is waiting, your radio tells you:

- **It sounds** the same alert as a new direct message, on any radio with a buzzer,
  including ones without a screen such as the T1000-E. It stays silent when your
  direct-message sounds are off. A second message from someone already waiting doesn't
  sound again.
- **Radios with a small screen**, including the QCC badge, show **Request:** and
  the sender's name for a few seconds, cut short with ".." if it is too long for the screen. The screen turns on for it only when no app
  is connected, the same as for a direct message.
- **Touchscreen builds** show a banner with the sender's name and "wants to message you"
  for a few seconds. Tap it to go to the request. The number on the DMs tab counts waiting
  requests as well as unread messages. No banner shows while the screen is locked.
- **The Offband client** shows who is waiting and how many messages they've sent. A
  stock MeshCore app shows only the new contact offer.

On a radio that isn't a touchscreen build, add or decline the sender from your app.

**To change how your radio handles introductions,** set `dm.intro` from the Offband
client:

| Value | Effect |
|---|---|
| ask (default) | Hold messages from an introduced sender until you add them |
| auto | Add the sender and show the message straight away |
| off | Ignore introductions, and send none of your own |

## Check it worked

On the sending side, the Offband client shows:

- **Awaiting acceptance** once the other radio confirms it is holding the message. Your
  client stops retrying it.
- **Delivered** when they add you.
- **Not accepted** if, while your message is waiting, they decline, block you or turn
  introductions off, or their queue is full, or 24 hours pass. The
  reason is shown when the message went by flood; a message sent along a known route
  can't carry one.

A touchscreen build shows the same states under your own message in the conversation, in
its own words:

| On the radio's screen | What happened |
|---|---|
| Waiting for them to accept your message request. | Their radio is holding it |
| They declined your message request. | They declined |
| The request expired before anyone answered. | 24 hours passed |
| Their radio could not take the request right now. | Their queue was full |
| You are blocked on their radio. | They blocked you |
| They do not accept message requests. | They turned introductions off |
| Not accepted. They may not have seen the request. | No reason came back |

On the receiving side, the message is in your conversation with the new contact as soon
as you add them.

## Troubleshooting

- **It shows failed instead of awaiting acceptance.** The other radio is probably on
  stock MeshCore firmware, has introductions off, or has blocked you; or your app is a
  stock MeshCore app. A recipient that already has you as a contact still gets the
  message.
- **Not accepted: queue full.** Their radio holds **32** messages at once. When it's
  full, a new one replaces the oldest, and whoever sent the oldest sees this. It also
  shows if you already have **2** waiting with them. Wait for them to deal with those.
- **Adding the sender fails with "contacts full"**, or a touchscreen build says "Contact
  list is full". When your contact list is full,
  adding someone whose message is waiting replaces your oldest repeater that isn't a
  favorite. It never replaces a person. If you have no such repeater, the add fails
  and the message stays waiting. Remove a contact, then add the sender again.
- **No sound when a request arrived.** Your direct-message sounds are off, or the sender
  already had a message waiting. A radio without a buzzer can't sound at all.
- **The new contact offer went away before you added them.** Your app shows it again
  when you refresh your contact list or reconnect, as long as the message is still
  waiting.
- **The new contact is called `intro-…`.** Your radio met more than 32 new senders
  since they introduced themselves, so it lost the name. Rename them, or wait to hear
  their advert.

## Limits and recovery

- A held message is dropped after **24 hours** if the sender isn't added, and the sender
  is told.
- Held messages live in memory only. A reboot drops them, and the sender's client shows
  not accepted once its own 24 hours are up.
- After your radio reboots, it introduces itself again before messages to each contact,
  until it hears from them. A recipient that already has you ignores the introduction.
- If the recipient's radio restarts before they add you, it forgets that you introduced
  yourself. Your next retry introduces you again, so resend if your app shows the message
  failed. A Keymind Cascade radio doesn't introduce itself again once it has been
  answered, so after the recipient's restart its messages aren't seen until the Keymind
  radio restarts too.
