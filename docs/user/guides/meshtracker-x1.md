---
title: Use your SenseCAP MeshTracker X1
feature: meshtracker-x1
---

# Use your SenseCAP MeshTracker X1

The Seeed SenseCAP MeshTracker X1 is a handheld MeshCore radio with GPS, a buzzer, a
vibration motor, one button, a three-color status LED and no screen. Its radio is a
Semtech LR2021. You use it through the Offband client or the MeshCore app on a phone or
computer. This page covers what the radio does on its own: what its LED means, what its
button does, how its GPS saves power, and what it does on a low battery.

## Applies to

Needs firmware newer than `offband-v1.7.1`. No Offband release carries X1 images yet;
the first release after `offband-v1.7.1` will.

| Image | What it is |
|---|---|
| `MeshTracker_X1_companion_radio_ble` | A Bluetooth companion for the Offband client or the MeshCore app |
| `MeshTracker_X1_companion_radio_usb` | A USB companion |
| `MeshTracker_X1_repeater` | A repeater |
| `MeshTracker_X1_room_server` | A room server |

The two companions also come as `_diag` builds, which log more and are meant for testing.

What has been checked, and how. "One unit" is a single X1 on a test bench.

| Behavior | Checked |
|---|---|
| Start-up and battery reading | On one unit, on USB: the start-up check read 4,229 mV and started the radio, and it agreed with the running reading. |
| Pairing and messages | On one unit: paired, sent and received messages over the mesh, and reconnected after a restart without pairing again. |
| Frequency change without a restart | Not on a radio. The fix is tested on a computer against a model of the radio chip. |
| Repeater and room server | On one unit: each answered its USB console, sent an advert another radio received, and listened to the mesh. Switching to each and back kept the companion's pairing. |
| USB companion | Built, not run on a radio. |
| The LED's once-a-second dip over a lit color | On one unit, Bluetooth companion charging on USB: the radio's own log counted one dip a second. On battery, the color flashes ran and the radio's log counted each one. The rule for every color, and the LED switch, are tested on a computer. |
| A hung radio's LED | On one unit: a test build stopped its own main loop. The LED froze, and the watchdog restarted the radio 30 seconds later with the color sweep. |
| The green blink on the repeater and the room server | On one unit: each blinked green, `led off` turned the LED off and kept it off, and `led on` brought it back. |
| Dark after turning off | On one unit, with the app connected: after a hold, the radio's log showed all three LED pins off before the radio turned off, and the LED was dark. |
| Low-battery sleep and wake | Not tested on a radio. The rules are tested on a computer. |
| GPS power save | Not on an X1. The same rules run on the T1000-E and the QCC badge. |

## Before you start

- Charge the radio over USB.
- [Download the Offband client](https://offband.app/), or use the MeshCore app.

## Steps

### 1. Install

Once a release carries the X1 images, install with the Offband web flasher, with the radio
connected over USB, as in [Choose an image, install or update](install-update.md): choose
**Seeed Studio SenseCAP MeshTracker X1** and a role. The flasher puts the radio into update
mode itself.

The X1's update mode is a USB serial port, not a USB drive. It takes the `.zip` image
through the flasher, and there is no drive to copy a `.uf2` onto.

### 2. Pair it

The Bluetooth companion has no screen, so its PIN is fixed at **123456**.

### 3. Use the button

On a companion:

| Press | What it does |
|---|---|
| Double press | Sends an advert, so nearby radios learn about yours. |
| Triple press | Steps the radio's notification setting All → Self → None → All. |
| Four presses | Turns GPS on or off. |
| Hold | Turns the radio off. It plays its shutdown chime, then goes dark. If you are still holding when the chime ends, the green LED stays lit until you let go. Press the button to turn it back on. |

These are the defaults. The client can assign other actions to the double, triple and
four-press sequences. Holding the button in the first eight seconds after it starts opens
the rescue console over USB instead of turning it off.

### 4. Read the LED

**The LED changes once a second for as long as the radio is running.** When a color is
lit, it goes dark for a moment. When no color is lit, it blinks green. This is the
heartbeat. It is driven by the radio's main loop, so if the radio stops responding the
LED stops changing: it stays lit, or stays dark. The watchdog then restarts the radio
within about 30 seconds.

| Color | What it does | What it means | Shown on |
|---|---|---|---|
| **Green** | A short blink, once a second | Running. This is the heartbeat when no other color is lit. | Every role |
| **All colors** | Sweeps through the colors, for about a second | The radio has just started, or a message has just arrived. | Companion |
| **Amber** | Slowly brightens and dims, and goes dark for a moment once a second | Charging over USB. | Companion, on USB |
| **Dim green** | Stays lit, and goes dark for a moment once a second | Fully charged, still on USB. | Companion, on USB |
| **Red** | A flash every 4 seconds | The battery is low (under 3.5 V). Charge it. | Companion |
| **Amber** | A flash every 4 seconds, about a fifth of a second long | Unread messages are waiting on the radio. | Companion |
| **Blue** | A flash every 4 seconds | The app is connected. | Companion |
| **Green** | An extra short flash every 4 seconds, easy to miss among the once-a-second blinks | No app is connected. | Companion |
| **Any color, not changing** | Stays lit, or stays dark, for more than a couple of seconds | The radio has stopped responding. The watchdog restarts it within about 30 seconds. | Every role |
| **None** | Stays dark | The LED is switched off (below), or the radio is off or asleep. | Every role |

**How a companion picks what to show:**

- **On USB with no unread messages:** amber while charging, dim green once charged.
- **On battery, or on USB with unread messages:** the green once-a-second blink, plus one
  flash every 4 seconds. Only one flash color shows, the first that applies in this order:
  red, amber, blue, green. So a low battery hides the unread-message flash, and unread
  messages hide the app-connected flash.
- The 4-second flash is a brief blip, except while messages are unread, when it lasts
  about a fifth of a second whatever its color.
- An unread message replaces the charging colors, so the charge display never hides a
  message. The charging colors come back once the client has collected the messages.

A repeater or a room server shows only the green once-a-second blink.

**Turn the LED off.** On a companion, use the client's LED switch. On a repeater or a room
server, send `led off` at its console, and `led on` to turn it back on; `led` shows the
setting. Either way the setting is saved, and it turns off the whole LED, the
once-a-second blink included. The radio keeps running, and the watchdog still restarts it
if it stops responding.

### 5. Save power with GPS

The companion's GPS can be **Off**, **On**, or in **Power save**. Choose it in the
client's location settings. In Power save the radio turns the GPS on to get a position,
then off again, and waits before the next try, an hour by default. If it can't get a
position, for example indoors, it waits longer between tries rather than searching
continuously.

## Check it worked

- The client connects and shows the radio's battery.
- An advert from the radio reaches another radio nearby, and messages pass both ways.
- The LED goes dark for a moment once a second, or blinks green once a second, and keeps
  doing so.
- Have someone send you a message while the radio is on battery: you see a color sweep,
  then the amber flash every 4 seconds until the client collects the message.
- Changing the radio's frequency from the client takes effect without a restart.

## Troubleshooting

| What you see | What to check |
|---|---|
| The LED stays lit, or stays dark, and doesn't change | If the LED is switched on, the radio has stopped responding. Wait 30 seconds for the watchdog to restart it. If it happens again, collect a log from a `_diag` build ([support logs](support-logs.md)). |
| The LED is dark but the radio answers the client | The LED is switched off. Turn it back on with the client's LED switch, or `led on` at a repeater's or room server's console. |
| It shows the 4-second flash on USB instead of the charging colors | A message is waiting. The charging colors come back once the client collects it. |
| It won't start, or stops, on a low battery | That is the low-battery protection below. Charge it over USB, then press the button. |
| It won't pair | The PIN is 123456. Remove any old pairing for the radio from the phone and try again. If the radio ran MeshCore before and someone set a PIN, it keeps that PIN through an install: use that PIN, or erase the radio and install again. |
| A frequency change from the client did nothing | Fixed in this image (an earlier build ignored it until a restart). If it happens, a `_diag` build logs why: `[radio] LR2021 ... refused`. |

## Limits and recovery

**Low battery.** One rule covers every role:

- **At start-up** it won't start below **3.4 V**, and goes to sleep instead. From a normal
  power-on it starts at 3.4 V or more. After a low-battery sleep it waits until the cell
  is back to **3.7 V**, so it doesn't start and stop over and over on a cell that is still
  nearly flat.
- **While running**, if the battery stays under 3.4 V for five minutes, it restarts into
  that same sleep. A reading back above the line restarts the five minutes, and a radio on
  USB never counts as low.
- **Waking up:** the sleep has no timer. **Press the button** to make it check the battery
  again. Charge it over USB first.

The LED is dark while the radio is off or asleep.

Settings survive a restart, the LED setting included. A factory reset clears them.

[Back to the manual](../index.md).
