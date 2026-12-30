# Use your SenseCAP MeshTracker X1

> **Draft, not published.** No release carries these images yet. This draft is published
> once a release carries the non-diagnostic images and the bench results are recorded in
> its "What has been checked" table. Until then the table says what was checked on one
> unit, in plan #2739 Epic C.

The Seeed SenseCAP MeshTracker X1 is a handheld MeshCore radio with GPS, a buzzer, a
vibration motor, one button and no screen. Its radio is a Semtech LR2021. You use it
through the Offband client or the MeshCore app on a phone or computer.

## Applies to

| Image | What it is |
|---|---|
| `MeshTracker_X1_companion_radio_ble` | A Bluetooth companion for the Offband client or the MeshCore app |
| `MeshTracker_X1_companion_radio_usb` | A USB companion |
| `MeshTracker_X1_repeater` | A repeater |
| `MeshTracker_X1_room_server` | A room server |

The two companions also come as `_diag` builds, which log more and are meant for testing.

What has been checked, and how:

| Behavior | Checked |
|---|---|
| Start-up and battery reading | On one unit, on USB: the start-up check read 4,229 mV and started the radio, and it agreed with the running reading. |
| Pairing and messages | On one unit: paired with PIN 123456, sent and received messages over the mesh, and reconnected after a restart without pairing again. |
| Frequency change without a restart | Not on a radio. The fix is host-tested against a model of the radio chip. |
| Repeater and room server | On one unit: each answered its USB console, sent an advert another radio received, and listened to the mesh. Switching to each and back kept the companion's pairing. |
| USB companion | Built, not run on a radio. |
| Low-battery sleep and wake | Not tested on a radio, and will not be on the bench unit: its case is sealed, so its cell can't be run down safely or measured. The rules are host-tested. |
| GPS power save | Not on an X1. The same rules run on the T1000-E and the QCC badge. |

## Before you start

- Charge the radio over USB.
- [Download the Offband client](https://offband.app/), or use the MeshCore app.

## Steps

### 1. Install

Use the Offband web flasher, with the radio connected over USB, as in
[Choose an image, install or update](../../../user/guides/install-update.md). Choose
**Seeed Studio SenseCAP MeshTracker X1** and a role. The flasher puts the radio into update
mode itself.

The X1's update mode is a USB serial port, not a USB drive: it takes the `.zip` image
through the flasher, and there is no drive to copy a `.uf2` onto.

### 2. Pair it

The Bluetooth companion has no screen, so its PIN is fixed at **123456**.

### 3. Use the button

| Press | What it does |
|---|---|
| Double press | Sends an advert, so nearby radios learn about yours. |
| Triple press | Steps the radio's notification setting All → Self → None → All. |
| Four presses | Turns GPS on or off. |
| Hold | Turns the radio off. The green LED lights while you hold; let go and it goes off. Press the button to turn it back on. |

These are the defaults. The client can assign other actions to the double, triple and
four-press sequences. Holding the button in the first eight seconds after it starts opens
the rescue console over USB instead of turning it off.

### 4. Read the LED

The LED blinks once a second for as long as the radio is running. If it stops blinking and
stays lit or stays dark, the radio has stopped responding. The watchdog restarts it within
about 30 seconds.

| What you see | What it means |
|---|---|
| A short green blink, once a second | Running, with nothing else to show. |
| Amber, slowly brightening and dimming, with a short dark gap once a second | Charging over USB. |
| Dim green, with a short dark gap once a second | Charged, still on USB. |
| A short colored flash every 4 seconds, between the green blinks | On battery. Blue: the app is connected. Green: no app connected. Amber: unread messages. Red: the battery is low. |
| A color sweep | The radio has just started, or a message has just arrived. |
| Dark | The LED is switched off in the client, or the radio is off. |

The client's LED switch turns the whole LED off, the once-a-second blink included. The radio
keeps running, and the watchdog still restarts it if it stops responding.

On a repeater or a room server, the LED shows only the green blink.

### 5. Save power with GPS

The companion's GPS can be **Off**, **On**, or in **Power save**. Choose it in the
client's location settings. In Power save the radio turns the GPS on to get a position,
then off again, and waits before the next try, an hour by default. If it can't get a
position, for example indoors, it waits longer between tries rather than searching
continuously.

## Check it worked

- The client connects and shows the radio's battery.
- An advert from the radio reaches another radio nearby, and messages pass both ways.
- Changing the radio's frequency from the client takes effect without a restart.

## Troubleshooting

| What you see | What to check |
|---|---|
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

Settings survive a restart. A factory reset clears them.
