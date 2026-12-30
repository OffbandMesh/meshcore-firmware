# DRAFT — Use your LilyGo T-Deck Pro

> Not published. Moves to `docs/user/guides/tdeck-pro.md` (front matter
> `title: Use your LilyGo T-Deck Pro`, `feature: tdeck-pro`, catalog coverage `documented`)
> when a release carries a non-diagnostic T-Deck Pro image, and after the hardware checks
> listed under "Applies to" are recorded.

The LilyGo T-Deck Pro is a handheld MeshCore radio with a 3.1" e-paper screen, a keyboard,
touch, GPS and a LoRa radio. Offband runs on it as a companion radio: you pair it with the
Offband client on a phone or computer, and the e-paper screen shows the Offband home screen.

## Applies to

The T-Deck Pro **V1.1** only, and two development images, both Bluetooth companions with
the diagnostic log turned on. Neither is in any release yet.

- `LilyGo_TDeck_Pro_companion_radio_ble_gui_diag`: the Offband GUI, the same screens as
  the color radios, in black and white.
- `LilyGo_TDeck_Pro_companion_radio_ble_diag`: the simpler text screens, kept as a
  fallback.

To tell V1.1 from V1.0 without opening the case: V1.1 has a haptic motor driver on the
I2C bus at 0x5A (LilyGo's own detection rule), and its factory firmware reports hardware
version `v2.0-250915`.

What has been checked, and how:

| Behavior | Checked |
|---|---|
| Pins (radio, screen, SD, power enables) | Against LilyGo's V1.1 schematic and pin header. |
| The image builds | In CI, with source tests of its pins, shared SPI bus and diag flags. |
| Text screens on the e-paper panel | On a T-Deck Pro V1.1: the home screen drew; a full refresh took 1.9 s and a partial one 0.8 s. |
| Offband GUI on the e-paper panel | On a T-Deck Pro V1.1: the screens drew in black and white; a partial refresh took 0.7–0.8 s and a full one 1.2 s. |
| Touch | On a T-Deck Pro V1.1 with the CST3530 touch chip: taps landed where touched, in every corner; taps made while the screen was still changing were kept; a drag stopped when the finger lifted; a hold opened the LoRa details. |
| Keyboard | Not yet checked on a radio. The key layout and modifiers are tested in CI against the keycaps' layout; a press of every key on a T-Deck Pro V1.1 is the next check. |
| Radio | On a T-Deck Pro V1.1, it received timed packets from a second radio for hours: none lost in 40 minutes with the screen redrawing every 2 seconds, and 4 of 742 lost with the screen, card and radio all busy. It sent 746 replies in that second run, and the second radio's count of packets heard rose by 750. A message typed and sent from the screen is not yet confirmed. |
| GPS On | On a T-Deck Pro V1.1: a position about 13 seconds after start, and 49 seconds on a later start, in the same spot. |
| GPS turned off and on | On a T-Deck Pro V1.1: the GPS's power was cut for a fifth of a second and came back cleanly. Its next position took 35 minutes (see step 6). |
| GPS Power save, and the GPS row in Settings | Tested in CI. Not yet checked on a radio. |
| Micro-SD card | On a T-Deck Pro V1.1: **Format card** fixed a card that couldn't be read; the message history was copied to it; it was found at start; pulled out and put back while the radio ran, it caught up on what it had missed. Moving a card between radios is not yet checked. |
| Battery level and size | On a T-Deck Pro V1.1 with the stock battery: the gauge took 1,400 mAh at the first start and kept it across a restart; the screen showed the gauge's 96% and 1,400 mAh; with the cable pulled it ran on, reported battery power and drew about 0.1 A, and plugged back in it reported charging. |

## Before you start

- Charge the radio, and [download the Offband client](https://offband.app/).
- Keep a backup of the factory firmware before flashing anything else onto the radio.

## Steps

### 1. Pair it with the client

Both images are Bluetooth companions. Pair from the Offband client as you would any other
companion radio, with the PIN the screen shows. It is a new random PIN each time the radio
starts, unless you have set a fixed one, from the client or on the radio in
**Settings › Connectivity › PIN**. A PIN you set is used the next time a phone pairs, with no
restart. A phone that is already paired stays paired.

### 2. Read the home screen

The GUI image shows the Offband home screen in black and white, with no grey, so text and
lines stay sharp. It always uses the high-contrast theme, so **Settings › Display** has no
Theme row on this radio and opens on **Look**.

Because nothing is grey, a few things look different from a color screen:

- A setting that can't be changed right now, such as the rows under **Enable
  notifications** while it is off, says **Disabled** where its value would be.
- A menu or picker opened over a screen hides that screen, rather than darkening it.
- In a direct message, your message is a filled bubble once it has gone out, a thin outline
  while it is still sending, and a heavy outline if it was not delivered. The line above
  each message also says which.
- While the GPS looks for a fix, its icon at the top shows a plain circle, without the four
  marks around it, and holds still instead of pulsing.

Each e-paper update takes
most of a second, and the screen waits at least a second after one before the next, so
changes show up a moment late. The whole screen flashes once when the radio starts and
when the screen wakes, to set a clean image; after that it only redraws what changed.

### 3. Use touch

- **Tap** a tab or a row to open it. The new screen takes about a second to appear, because
  the e-paper has to redraw first.
- **Taps are not lost while the screen is redrawing.** A tap made during an update counts,
  and acts as soon as the update finishes. If what you tapped has changed meanwhile, the
  screen shows the change first, then the tap acts.
- **Drag** a list to scroll it. The screen redraws once your finger lifts, where the drag
  ended, and does not keep gliding. A drag held longer than about a second and a half
  also redraws partway, so you can see where you are.
- **Newest** appears at the bottom of a conversation while you are scrolled up into its
  history. Tap it to go back to the latest message.
- **Hold** for about half a second where the GUI has a hold action. Holding a message that
  wasn't delivered sends it again, and holding the signal bars at the top shows the LoRa
  details.

The BOOT button works as well.

### 4. Use the keyboard

- **Type** wherever the screen shows a text field: a message, a node name, a channel
  name, a search. Letters are lowercase unless you add Shift.
- **A message starts each sentence with a capital** by itself: the first letter, and the
  first letter after `.`, `!` or `?` and a space. To start one in lowercase, tap Shift
  first. Names, searches, passwords, hashtags and channel keys get no automatic capitals.
- **Shift** gives a capital. Hold it while you press the letter, or tap it once and the
  next letter you type is a capital. Tap it twice to lock it, and a third time to turn it
  off.
- **Alt** or **Sym** gives the symbol printed on the key: Alt then Q types `#`, Alt then
  M types `.`. Like Shift, hold it, tap it once for the next key, or tap it twice to lock
  it. The microphone key types `0` with Alt, and nothing on its own.
- **Hold a letter** for a little over half a second and it changes to the symbol printed on
  its key. The letter appears first, then the symbol replaces it.
- **While you write a message**, the bottom line shows what is waiting: `⇧` for Shift, and
  `SYM` for Alt or Sym. An outline means the next key only; a filled mark means locked.
- **To turn these off**, open Settings › Display › Keyboard. "Sticky Shift, Sym and Alt"
  covers the taps, and "Hold a key for its symbol" covers holding a letter. With the first
  one off, Shift, Alt and Sym work only while you hold them, so a tap of Shift can't start
  a sentence in lowercase.
- **Backspace** deletes one character. Hold it to keep deleting: after half a second it
  repeats about ten times a second. It stops when the field is empty. In a message it
  never takes you out, however many times you press it: to leave, use touch. In any other
  field, such as a name or a search, one more press on the empty field goes back.
- **Enter** sends the message or saves the field.
- **To mention someone in a channel**, type `@` (Alt then P) at the start of a word. The
  row under the message shows names: people who have posted in this channel since the
  radio started, newest first, then your contacts. Each letter you type after the `@`
  narrows them. Tap a name, or press Enter for the first one, which has the heavier
  border. It goes in as `@[Name]`, the form that alerts that person, and Enter then sends
  as usual. The hint at the foot reads "Enter mention" while names are showing.
- When no text field is open, **Enter** opens the highlighted item and **Backspace** goes
  back. Use touch to move between items.
- In an open conversation, any letter, digit or symbol starts a reply with it. The four quick
  replies are the buttons under the message: tap one and its text goes in the message, then
  Enter sends it.
- **Keys aren't lost while the screen is redrawing.** What you type during an update is
  kept and appears when the update finishes.
- A key that types wakes a dark screen; that key only wakes it, and types nothing. Shift,
  Alt and Sym on their own don't wake it. The keys light up while the screen is on, and
  go dark when it dims or turns off.

E-paper keeps its last image with no power, so when the screen times out it changes to the
lock screen first, then sleeps. This takes about a second. The lock screen shows the
Offband logo, the radio's name and how to unlock it, and nothing else: no messages, and no clock, since
nothing would update it while the screen sleeps. Holding BOOT for 3 seconds locks it the
same way, and then only BOOT wakes it.

Tap the screen, press BOOT or press a key to wake it, then press BOOT or Enter, or swipe
up, to unlock. Typing on the lock screen does nothing. You return
to the screen you were on, and a message you were writing is kept. The front-light follows
the GUI's brightness setting.

### 5. Add a channel

In **Chats**, tap **+**. Add Channel offers the same four choices as the Offband client:
**Create a Private Channel**, **Join a Private Channel**, **Join the Public Channel** and
**Join a Hashtag Channel**. Creating a private channel makes its key and shows it, for you
to share. Joining one asks for its name, then its key. To message a node, open it in
**Nodes**.

### 6. Choose how the GPS runs

The GPS can be **Off**, **On** or in **Power save**, and it starts **On**. To change it on
the radio, open **Settings › Node**, tap **GPS**, then tap **Off**, **On** or **Power save**.
Tapping the row only opens the list, and the setting changes only when you pick a different
one. You can also choose it in the client's location settings. Nothing else changes it,
except a factory reset, which sets it back to On.

While Power save has the GPS off between tries, the home screen and **Settings › Sensors**
show **Asleep**, or **No sky** once tries keep failing. They show **Off** only when the
setting is Off. **Settings › Sensors** also shows **Next try** with the time left, such as
`in 42m`, and counts it down while the page is open.

- **On** keeps the GPS powered. On the radio we tested, the first position after start took
  between about 13 seconds and a minute.
- **Off** turns the GPS's power off. Set the radio's position by hand in
  **Settings › Node › Position** instead.
- **Power save** turns the GPS on to get a position, then off for an hour before the next
  try. The client can change the wait, down to five minutes. Each try gives up after three
  minutes. If the GPS has already picked up the time from the satellites by then, the try
  carries on for up to five minutes. If tries keep failing, the wait grows, up to eight
  hours, and drops back to the normal wait as soon as a try gets a position.

**Why On is the default.** On the radio we tested, cutting the GPS's power for just a fifth
of a second lost the satellite data it keeps to find a position quickly. Its next position
took 35 minutes, in the same spot where it otherwise took about 13 seconds. Off and Power
save cut the power for far longer than that. In Power save on that radio, each try had to
start from scratch: the try that got a position took a little over two minutes, and two
others found nothing in three. On keeps the GPS ready.

**On the diagnostic images, the side-port log stops while the GPS is off.** The GPS and the
log on the side connector share a pin. Before the log stops, it prints
`[gps] power off: P6 log dark until GPS is on again`. When it is back, it prints
`[gps] power on: P6 log was dark` and how long, in milliseconds. Lines in between are not
sent on the side connector; the USB log still has them. With the GPS set to Off, the
side-port log stays dark until the GPS is turned on again.

### 7. Check the battery

- **The percentage** on the home screen and in **Settings › Power › Now** comes from the
  radio's fuel gauge, a chip that counts the charge going into and out of the battery. It
  doesn't guess from the voltage, as most radios do. **Now** shows the voltage beside it.
- **Battery size**, in **Settings › Power**, is the capacity of the battery fitted. The
  gauge needs it to turn what it counts into a percentage. It starts at the stock battery,
  1,400 mAh. If you fit a different battery, set its capacity here, from 500 to
  10,000 mAh in steps of 100. The gauge takes the new size straight away, and the radio
  keeps it across restarts.
- **Use the stock cell** appears once you have set a size, and goes back to 1,400 mAh.
- **On USB the percentage can stay a little under 100%.** Once the battery is full, the
  charger waits for it to drop about 0.1 V before charging again, and the radio runs from
  USB meanwhile.
- The Offband client shows the battery from the voltage the radio sends, as it does for
  every radio, so its percentage can differ from the one on the radio's screen.
- **The radio sets how the battery charges.** At every start it tells the charger to
  charge the stock 1,400 mAh battery at 512 mA, up to 4.208 V, and to draw at most 1 A
  from USB. Left to itself the charger starts at about 2 A, more than that battery should
  take. If the charger ever loses those settings, the radio puts them back within
  5 seconds.
  <!-- DRAFT: values are the plan's recommendation for §9 choice 3, pending the owner's ruling. -->
- **If it's plugged in but not charging, the home screen says so.** The Battery card reads
  **Not charging** and the battery's voltage when the charger has had power for a minute
  and still isn't charging the battery. Check the battery's connector first: a loose wire
  there does exactly this. It goes back to normal as soon as charging starts or you unplug
  it. The diagnostic log has a `[batt] NOT CHARGING` line with the charger's own status.

### 8. Know what happens when the battery runs low

- **Below 3.4 V for five minutes on battery, the radio shuts down.** It saves its contacts
  and messages and turns off. On USB it never shuts down for a low battery.
- **The screen tells you why.** The e-paper keeps showing **Battery low**, the battery's
  voltage, and that the radio is off to protect it and starts by itself once charged.
- **To turn it back on, charge it.** While it's off, it checks the battery every few
  minutes, up to every 10 minutes. Once the battery reaches 3.7 V it starts on its own, so
  leave it charging. Pressing **RST** makes it check straight away.
- **On USB it starts even with a low battery,** and charges it while it runs, so you
  don't wait for 3.7 V. The one exception: right after an unexpected reset it waits one
  check, a couple of minutes, before starting.
- **If you press RST on battery while it's too low, it shows the same screen.** Below 3.4 V
  it goes straight back to sleep without turning anything on. Between 3.4 and 3.7 V a
  press of RST starts it, but it soon shuts down again until it's charged.
  <!-- DRAFT: 3.4 V / 3.7 V are the plan's recommendation for §9 choice 5, pending the owner's
       ruling. The screen and the charge-to-start recovery were checked on the bench in D1
       #2568 (#2648), at test thresholds. -->

### 9. Keep more messages on a micro-SD card

The GUI image keeps your message history on a micro-SD card if one is in the slot. Without
a card it works as before, from its own memory.

- **What goes on the card:** your channel and direct messages, up to the newest 5,000. The
  radio's own memory holds the newest 1,000 either way. The diagnostic image also writes
  its log to the card.
- **Put a card in** at any time, on or off. The radio finds it and copies the messages it
  already has. If that takes more than a moment, the screen says **Copying messages to the
  SD card**; leave the card in until it finishes.
- **Take it out** at any other time. New messages are kept in the radio's memory until the
  card is back, then copied to it.
- **Settings › SD card** shows the free space, or what is wrong: **No card**, **Can't read
  card** or **Unavailable**. **Messages on card** is how many it holds.
- **Format card** erases everything on the card and sets it up for the radio. Use it when a
  card can't be read. It asks first.
- **A card from another radio** is not mixed with yours: its messages are set aside on the
  card, and yours start a new history.
  <!-- DRAFT: this last point is not yet checked on a T-Deck Pro. The rest was, in bench task
       #2919. The text build doesn't use the card. -->

## Not yet supported

A charging indicator, the motion sensor, the light sensor, 4G and audio are not used by
this image. Each is planned as its own
feature. Touch works only on units with the CST3530 touch chip; V1.1 also shipped with a
CST328, which this image does not drive.

## If something goes wrong

- **The screen stays blank after flashing.** Report it with the diagnostic log from the
  USB port.
- **Touch does nothing.** The radio may have the other touch chip. The diagnostic log says
  `touch none (buttons only)` at start-up; report it with that log. The BOOT button still
  works.
- **The keyboard does nothing.** The diagnostic log says `keyboard none` at start-up when
  the keyboard chip didn't answer; report it with that log. Touch and the BOOT button
  still work.
- **No position for a long time after the GPS was off or in Power save.** On the radio we
  tested, the GPS started from scratch after its power was cut for a fifth of a second, and
  took 35 minutes to find a position. Set it to On, give it a view of the sky, and wait.
- **The side-port log stops.** Check the GPS setting: the side-port log is dark whenever
  the GPS is off, and between Power save tries (step 6). The USB log carries on.
- **It won't start and the screen doesn't change.** The battery may be too low to start
  (step 8). Plug it into USB and press RST: on USB it starts. The diagnostic
  log says `[SafeBoot]` with the voltage it read, and whether the charger saw USB power.
- **The battery shows — · 0%.** The fuel gauge didn't answer. The diagnostic log has a
  `[batt] gauge capacity` line at start-up, which then ends in `bus-error`; report it with
  that log.
- **You need the factory firmware back.** Restore the backup you took before flashing.
