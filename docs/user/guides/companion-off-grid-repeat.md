---
title: Let a companion relay other nodes' traffic
feature: companion-off-grid-repeat
---

# Let a companion relay other nodes' traffic

A companion node normally only sends and receives its own traffic. **Off-Grid Repeat**
tells it to pass on other nodes' messages as well, so a handheld in your pocket can
fill a gap between two nodes that cannot hear each other — on a trail, at a campsite,
or anywhere there is no repeater.

It is off by default, and it is not free: relaying costs airtime and battery, and a
relaying node transmits far more often than a quiet one. Turn it on when the mesh
needs the extra hop, not as a permanent setting on a battery you care about.

Off-Grid Repeat can only be switched on while the node is tuned to one of a small set
of frequencies. That restriction is deliberate: relaying raises a node's duty cycle,
and the permitted list keeps that to frequencies where the extra traffic is
appropriate.

## Applies to

Companion firmware — the `companion_radio` images, on any supported board. Repeater
and room-server images always relay and have no such switch, so this guide does not
apply to them.

Requires firmware newer than `offband-v1.6.0-beta1`. On older firmware the switch
exists but cannot be enabled at the 910.525 MHz default; see
[Limits and recovery](#limits-and-recovery).

## Before you start

- **You need the Offband client.** A companion image has no text console — there are no
  typed commands for this, and the repeater console verbs do not exist on a companion.
  Every step below happens in the client app, over USB or Bluetooth.
- Know which frequency your node is on. Off-Grid Repeat may be enabled only on
  **433.0**, **869.495**, **910.525** or **918.0 MHz**. A build can be compiled with its
  own list, in which case that list applies instead.
- 910.525 MHz is the shipped default for new US nodes, so a node you have not retuned
  is already on a permitted frequency.
- **Use a current client build.** An older client carries its own shorter copy of the
  permitted list and will refuse 910.525 on its own, before the node is ever asked.
  Because there is no console on a companion, there is no way around that from the
  node's side.
- Expect the battery to drain faster afterwards. On a solar or sealed node, think about
  that before turning it on rather than after.

## Steps

1. Connect to the node in the Offband client and open its settings.
2. Check the radio frequency first. If it is not one of the four above, change it and
   save before going any further — the switch cannot be enabled while the node is tuned
   somewhere else.
3. Turn on **Off-Grid Repeat** and save.

The node begins relaying immediately. No reboot is needed.

## Check it worked

The client shows the switch as on when the node has accepted it. Reopening the node's
settings re-reads the value from the node, so a switch that is still on after a
reconnect is the node's own state and not just the app's.

The honest confirmation is on the air, not on a screen: have someone transmit from a
node that the far end cannot hear directly, and watch it arrive at the far end. If the
message now gets through where it did not before, the relay is doing its job.

## Troubleshooting

**The client refuses 910.525 MHz, or moves the frequency to 918 when you enable the
switch.** The client carries its own copy of the permitted list, and older client
builds do not have 910.525 in it. The client refuses the value before the firmware is
ever asked, so the node is not at fault and no node setting will help. **Update the
client.** A companion has no console, so there is no local workaround — the only other
option is to tune the node to 918.0 MHz, which the older client does accept.

**The switch will not turn on.** The node is tuned to a frequency that does not permit
relaying. Change the frequency to one of the four above, save, then enable the switch.

**Repeat was on and is now off by itself.** This is deliberate — see below.

**Nothing relays, but the switch says on.** Off-Grid Repeat only relays traffic the
node can actually hear. Check that the node shares the frequency, bandwidth, spreading
factor and coding rate of the nodes you expect it to relay for; a node that differs in
any of those hears nothing to relay.

## Limits and recovery

**A repeat grant does not outlive the frequency it was given on.** If you later retune
the node to a frequency that does not permit relaying, Off-Grid Repeat is switched off
the next time the node starts, and the change is saved. The node records why, in a line
you can retrieve with [Collect logs for support](support-logs.md):

```
[repeat] disabled: 915000 kHz is not an allowed repeat frequency
```

That is the intended behavior, not a fault. It exists so that retuning a node cannot
quietly leave it relaying where it should not. If the node could not save the change it
records that too, and the switch is off for that boot only.

**A relayed advert stops after 8 hops.** Adverts are how nodes announce themselves, and
they flood the whole mesh. A chain of relaying companions can multiply that traffic
badly, so a companion will not pass on an advert that has already travelled 8 hops.
Direct messages and channel messages are not capped by this.

**Older firmware cannot enable it at the US default.** Before this change 910.525 MHz
was missing from the permitted list, so every US node on the shipped default was
refused. If you are on older firmware, either update, or tune to 918.0 MHz.

**To undo everything:** turn the switch off in the client. The node stops relaying at
once and goes back to carrying only its own traffic. Nothing else is changed, and no
identity, contacts or channels are affected.
