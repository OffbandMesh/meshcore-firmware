---
title: Connect a touchscreen radio to Wi-Fi
feature: touchscreen-wifi
---

# Connect a touchscreen radio to Wi-Fi

Choose a Wi-Fi network on the radio's own screen, type its password there, and turn
Wi-Fi on or off without a restart. Bluetooth keeps working the whole time, so your
phone stays connected.

While Wi-Fi is on, an app on the same network can connect to the radio over TCP,
alongside a phone on Bluetooth.

## Applies to

Offband touchscreen companion builds for the Heltec V4 TFT, Heltec V4 R8 TFT, LilyGo
T-Deck and LilyGo T-Deck Pro. Observer images have Wi-Fi too, but are set up through a
channel: see [Connect an observer to WiFi](observer-wifi.md).

Not in any release yet. If **Settings › Connectivity** has no Wi-Fi section, your build
doesn't include it.

## Before you start

- The radio can use **2.4 GHz** networks only. Many routers send 2.4 and 5 GHz under one
  name, which is fine.
- The network needs WPA2 or WPA3 security, or no password at all. Older security such as
  WEP, and networks that ask for a username, aren't supported.
- Know the password. Capitals matter.

## Steps

1. Open **Settings › Connectivity** and tap **Network**. Wi-Fi can be off. The radio looks
   for networks and lists them strongest first. A padlock means a network needs a password.
2. Tap your network. A network without a password connects at once.
3. Type the password. It shows as dots; tap **Show** to see it.
4. Tap **Join**, or press Enter on a T-Deck's keyboard. Join works once there are at least
   8 characters, the shortest a Wi-Fi password can be.

When it connects, you're back on Connectivity with Wi-Fi on. The radio remembers the
network and the switch, and connects again after a restart.

**For a network that isn't listed,** such as a hidden one, tap **Other network…** and type
its name, then its password. Leave the password empty if it has none. If the radio can't
find the network, **Save anyway** keeps it, so you can set one up before you get there.
Saving this way doesn't change whether Wi-Fi is on.

**To turn Wi-Fi off or on,** use the **Wi-Fi** switch in Settings › Connectivity.

**To change the password,** tap **Network**, tap the network under **Saved**, then
**Change password**.

**To forget the network,** tap it under **Saved**, then **Forget**. This erases its name
and password from the radio and turns Wi-Fi off.

With buttons instead of touch, Next and Previous move over the keys and then to **Show**.

## Turn Bluetooth off

If you use the radio by itself or only over Wi-Fi, you can turn Bluetooth off with the
**Bluetooth** switch in Settings › Connectivity. This shuts Bluetooth down completely and
frees the memory it was using. A connected phone is disconnected, and Wi-Fi stays as it was.

Turn the switch on to use Bluetooth again; the radio doesn't need a restart. Your phone
stays paired. If Bluetooth was off for more than a few seconds, the app may have stopped
trying to reconnect, so reconnect from the app. Bluetooth also comes back on by itself
whenever the radio restarts.

## Check it worked

Settings › Connectivity shows the network's name on the **Network** row and an
**Address** row. The address and port there are what an app on the same network uses to
connect over TCP. In portrait, the Wi-Fi row also says **Connected**.

## Troubleshooting

| On the screen | What to do |
|---|---|
| Couldn't join. Check the password. | The network refused the password. What you typed is still there: tap **Show**, correct it and join again. Under **Wi-Fi** in Settings › Connectivity, it's about the saved network: change its password as above. |
| Network not found | It's out of range, off, 5 GHz only, or its name was typed differently. |
| Couldn't join | The network turned the radio away without saying why. Try again closer to it. |
| Not enough memory, or Not enough memory to look | The radio is short of memory for Wi-Fi just now. Restart it and try again. |
| Couldn't start Wi-Fi | Restart the radio and try again. |
| Couldn't look for networks | Tap **Look again**. |
| No networks found | Tap **Look again**, or move closer. The radio doesn't see 5 GHz networks. |
| Connected, not saved | It's connected now but couldn't store the network, so it won't reconnect after a restart. Join again. |
| Couldn't erase it. It's still saved. | Nothing was forgotten. Try again. |
| Not enough memory, under **Bluetooth** | The radio is short of memory for Bluetooth just now, so it stayed off. Turn Wi-Fi off and try again, or restart the radio. |
| Couldn't start, under **Bluetooth** | Restart the radio. Bluetooth comes on by itself when it starts. |
| Off after a restart | The radio restarted unexpectedly with Wi-Fi on, so it left Wi-Fi off. Turn it on again. If it keeps happening, [collect a log](support-logs.md). |

## Limits and recovery

- The radio remembers **one** network. Joining another replaces it, but only once the new
  one has connected, so a mistyped password can't lose the one that works.
- The password is never shown again after you leave the screen, and it isn't written to
  the log. It is stored on the radio without encryption, so forget the network before
  giving the radio away.
- Leaving the network list without joining puts Wi-Fi back as it was.
- Wi-Fi uses battery. Turn it off when you don't need it.

[Back to the manual](../index.md)
