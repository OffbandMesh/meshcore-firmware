---
title: The channels your radio starts with
feature: companion-default-channels
---

# The channels your radio starts with

A brand-new Offband companion starts out holding **Public** plus four more channels, so
you can check the radio works and find other people without having to type anything in
first.

| Channel | What it is for | Sound |
|---|---|---|
| **Public** | The channel every MeshCore radio shares. Busy. | your normal channel sound |
| **#test** | Say anything here to prove your radio transmits, without interrupting a conversation. | silent |
| **#echo** | An automated channel: send to it and you get a reply back, which tells you your radio both sends and receives. | silent |
| **#offband** | The Offband project's own channel. | your normal channel sound |
| **#bot** | Automated services. | your normal channel sound |

**#test and #echo arrive silently on purpose.** They carry automated traffic, and a radio
that chimes for every echo reply is a radio you end up muting completely — which would cost
you the alerts that matter. You can give either of them a sound of its own later if you
want one.

These four are not secret and not private. Each is a **hashtag channel**, which means its
key comes from its name: anyone who knows the name `#offband` can join `#offband`. That is
why you can add them back by name if you remove them, and why they are the same channels on
everybody's radio.

## Applies to

Companion firmware — the `companion_radio` images — on boards with room in their channel
list for them.

- **Repeater, room-server, sensor and terminal-chat images start with Public alone.** They
  are not devices you read messages on.
- **Observer images start with Public alone**, even though they can also act as a
  companion. An observer trades channel and contact space for the memory its uplink needs,
  so it keeps that space free for the channels you choose.
- **A few older or smaller boards start with Public alone** because their channel list only
  holds eight entries in total and filling most of it with defaults would leave you no room.
  The Heltec LoRa32 V2 is the one in current releases. You can add any of the four by name.

**Radios you already own are not changed.** The channels are only ever written when a radio
has no channel list at all, which means the very first boot after a factory-fresh install.
Updating firmware on a radio you have been using never adds, removes or reorders anything.
If you want these channels on a radio you already use, add them by name.

## Before you start

Nothing. This is what the radio does on its own.

If you want to add one of these to a radio you already use, you need the Offband client or
another MeshCore client connected to it, and the channel name exactly as written above,
including the `#`.

## Steps

There is nothing to do to get them — a factory-fresh companion boots holding them.

**To add one to a radio you already use:**

1. Open your client and go to the channel list.
2. Add a channel and type the name with its `#` — for example `#offband`.
3. Save. The radio works out the key from the name, so there is nothing else to enter.

**To remove one you do not want:**

1. Open the channel in your client's chat list.
2. Leave the channel, the same way you would leave any other.
3. It stays gone. Nothing puts it back, including a firmware update.

## Check it worked

1. Open your client's channel list. You should see **Public**, **#test**, **#echo**,
   **#offband** and **#bot**.
2. Send any message to **#echo**.
3. Within a few seconds you should get a reply back on the same channel. That reply proves
   your radio both transmitted and received, which is the fastest whole-path check there
   is.

If you would rather not transmit on a shared channel, sending to **#test** and watching
your client show the message as sent still confirms the radio accepted it.

## Troubleshooting

**The channel list only shows Public.** Either the board is one of the images listed under
*Applies to* that start with Public alone, or the radio was not factory-fresh when you
flashed it — it had a channel list already, so nothing was seeded. Add the ones you want by
name; it takes a few seconds each.

**Nothing comes back from #echo.** That is a radio or coverage result, not a channel
problem. Nothing answers if no node running an echo responder is in range. Try **#test**
and confirm your client shows the message as sent, then check your region and frequency
settings against the people you are trying to reach.

**I see two of the same channel.** Report it. A channel is identified by its key, not its
name, and the radio is meant to recognise a channel it already holds and leave it alone.
Two entries with the same name is a bug worth a report rather than something to tidy up by
hand.

**I removed one and I want it back.** Add it by name, exactly as written above. Because the
key comes from the name, re-adding it puts you back on the same channel as everyone else —
you have not lost anything by leaving.

## Limits and recovery

- **The list has a fixed size.** Most boards hold 40 channels, so the defaults use five of
  them and leave you 35. Smaller boards hold fewer, which is why they do not get the
  defaults at all.
- **These are public channels.** Anyone who knows the name can read them. Do not use them
  for anything you would not say in the open. For a private conversation, create a channel
  with its own key and share that key by hand.
- **Removing one is permanent on that radio** until you add it back. Nothing re-seeds it,
  by design: a default you have to keep removing is worse than no default.
- **A factory-fresh install seeds them again**, because that is the one moment the radio has
  no channel list. If you deliberately want a radio with Public alone, leave the ones you do
  not want after the first boot.
