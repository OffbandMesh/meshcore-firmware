---
title: Message someone who doesn't have you as a contact yet
feature: companion-dm-introductions
---

# Message someone who doesn't have you as a contact yet

A MeshCore direct message only gets through when **both** radios hold each other's key.
If you add someone from a QR code or a contact card, or you meet at an event where
nobody has heard anyone's advert yet, your first message to them would normally vanish:
their radio can't read it and says nothing.

Offband companions fix that with an **introduction**. Your radio sends your first
message to an unfamiliar contact with your key attached. Their radio checks it, holds
the message, and asks them whether to add you. Once they do, the message appears and
you see it as delivered.

## Applies to

Companion firmware, the `companion_radio` images, on any supported board, on **both**
ends. Repeater, room-server and sensor images neither send nor accept introductions.

A recipient running stock MeshCore firmware ignores an introduction. Your radio then
sends the same message the ordinary way on its next retry, so a stock recipient that
already has you as a contact still gets it.

Not in any release yet.

## Before you start

- Both radios run an Offband companion image that includes this feature.
- You have the other person as a contact (a QR code, a shared card, or a typed key).
  They don't need to have you.
- The status messages below come from the Offband client. A stock MeshCore app still
  sends and receives, but shows only today's message states.

## Steps

**To send:** message the contact as usual. If your radio has no sign that they hold
your key, it sends the first attempt as an introduction. Keep the first message to
**130 characters or fewer**; a longer one goes the ordinary way.

**To receive:** someone who isn't in your contacts appears as a new contact named
`intro-` followed by six hex digits, offered but not added. Their message is **not**
shown yet.

- Add them, and the message appears.
- Decline them, and the message is dropped and they are told.

**To change how your radio handles introductions,** set `dm.intro` from the Offband
client:

| Value | Effect |
|---|---|
| ask (default) | Hold an introduction until you add the sender |
| auto | Add the sender and show the message straight away |
| off | Refuse introductions, and send none of your own |

## Check it worked

On the sending side, the Offband client shows:

- **Awaiting acceptance** once the other radio confirms it is holding the message. Your
  client stops retrying it.
- **Delivered** when they add you.
- **Not accepted**, with the reason, if they decline, have introductions off, have a
  full queue, have blocked you, or 24 hours pass.

On the receiving side, the message is in your conversation with the new contact as soon
as you add them.

## Troubleshooting

- **It shows failed instead of awaiting acceptance.** The other radio is probably on
  stock MeshCore firmware, or your app is a stock MeshCore app. A stock recipient that
  has you as a contact still gets the message on the next retry.
- **Not accepted: queue full.** Their radio holds **32** introductions at once. When it's
  full, a new one replaces the oldest, and whoever sent the oldest sees this. It also
  shows if you already have **2** waiting with them. Wait for them to deal with those.
- **Not accepted: introductions off.** They have set `dm.intro` to off. Ask them to add
  you, or exchange adverts.
- **Adding the sender fails with "contacts full".** When your contact list is full,
  adding someone whose introduction is waiting replaces your oldest repeater that isn't
  a favourite. It never replaces a person. If you have no such repeater, the add fails
  and the message stays waiting. Remove a contact, then add the sender again.
- **The new contact is called `intro-…`.** An introduction carries no name. Rename them,
  or wait to hear their advert.

## Limits and recovery

- A held message is dropped after **24 hours** if the sender isn't added, and the sender
  is told.
- Held introductions live in memory only. A reboot drops them, and the sender's client
  shows not accepted once its own 24 hours are up.
- After your radio reboots, your first message to each contact goes out as an
  introduction again, until it hears from them. With an Offband recipient this costs
  nothing. A stock recipient ignores it, and the message arrives on the next retry.
