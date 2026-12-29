---
title: Use your Wio Tracker L1 Pro
feature: wio-tracker-l1
---

# Use your Wio Tracker L1 Pro

The Seeed Wio Tracker L1 Pro has an nRF52840, an SX1262 radio, a 128 x 64 screen, a
five-way joystick and a Menu button. Its Offband companion image shows your messages,
contacts and nearby nodes on the screen, and you can read and reply without a phone:
the joystick types through an on-screen keyboard. This page covers how to get around and
how to type.

## Applies to

The companion images, Bluetooth and USB (`WioTrackerL1_companion_radio_ble`,
`WioTrackerL1_companion_radio_usb`), from the first Offband release that lists the
joystick keyboard. The E-ink Wio Tracker L1 is not covered: its image keeps the stock
screens.

What has been checked, and how:

| Behavior | Checked |
|---|---|
| Joystick and Menu keys, and the keyboard's layout and rules | Host tests in CI. |
| Both images | Built in CI. Neither has run on an L1 Pro yet. The same screens and keyboard passed every check on an L1 Pro 1W, which differs only in its radio module. |

## Before you start

- [Install the image](install-update.md) the same way as on any nRF52 board.
- If you have the **L1 Pro 1W**, use [its own guide](wio-tracker-l1-1w.md) and its own
  images. A regular L1 image never switches the 1W's radio on.

## Steps

### 1. Get around

The four main screens are **Messages**, **Contacts**, **Nearby** and **Status**.

| Key | What it does |
|---|---|
| Joystick up / down | Move the highlight |
| Joystick left / right | Change screen |
| Joystick press | Open, select or send |
| Menu | Back |
| Menu, three times quickly | Back. On Messages it turns the buzzer on or off instead. |

If the screen has gone dark, the first key only wakes it.

On **Status**, a press opens **Settings**. In Settings, up and down move through the
rows, a press opens or changes the highlighted one, and Menu goes back.

### 2. Read a conversation

Highlight a row on Messages, Contacts or Nearby and press to open the conversation.
In it:

| Key | What it does |
|---|---|
| Up / down | Select an older or newer message |
| Press | Open the keyboard. If the selected message is a direct message of yours that failed, send it again instead. |
| Menu | Drop the selection. With nothing selected, leave the conversation. |
| Left | In a channel: cycle its notifications, Default, All, Mentions or Off |
| Right | In a channel: pick its tune |

### 3. Type and send

A press in a conversation opens the keyboard over the whole screen. Your message is at
the top, with the number of characters left on the right. Under it is a grid of keys,
and the key under the cursor is lit.

- **Move** with the joystick. Every edge wraps round to the other side.
- **Type** the lit key with a press.
- The bottom row holds the special keys:

| Key | What it does |
|---|---|
| `^` | Shift: the next letter is a capital. Press it again to cancel. On the symbol page it goes straight to capitals. |
| `#1` | Numbers and symbols. On that page it reads `ab` and goes back to letters. |
| `space` | A space |
| `<-` | Delete the last character |
| `OK` | Send |
| `x` | Close the keyboard |

After a send goes out, you're back at the conversation. If it can't go out, the reason
takes the place of your message at the top for two seconds, then your message is back
for you to try again.

**Menu**, or `x`, closes the keyboard and keeps what you typed. It's still there the next
time you open the keyboard in that conversation, with the cursor back on `a`.

## Check it worked

- On Messages, joystick up and down move the highlight, and left and right change screen.
- In a conversation, a press opens the keyboard, and a message you type and send shows
  in the conversation.

## Troubleshooting

| What you see | What to do |
|---|---|
| The joystick does nothing | The first key after the screen goes dark only wakes it. Press again. |
| Left and right do nothing in a conversation | They act on channels only. In a direct message they have no job. |
| `OK` does nothing | The message is empty. |
| The send reports `busy, try again` | The radio was still sending. Press `OK` again. |

## Limits and recovery

- Messages use plain text: letters, numbers and the symbols on the keyboard. The
  keyboard has no accented letters or emoji.
- To recover from a wrong image, install the right one over it. The nRF52 bootloader is
  not changed by any image, so double-tapping reset still brings up its USB drive.
