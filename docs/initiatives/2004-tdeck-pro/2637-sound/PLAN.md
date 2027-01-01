# Feature PLAN: T-Deck Pro sound, through the 4G modem's speaker

| | |
|---|---|
| **Feature** | [#2637](https://github.com/OffbandMesh/meshcore-firmware/issues/2637) |
| **Serves** | Initiative [#2004](https://github.com/OffbandMesh/meshcore-firmware/issues/2004), LilyGo T-Deck Pro e-paper device support. It builds on the shared speaker work, Epic [#2720](https://github.com/OffbandMesh/meshcore-firmware/issues/2720). |
| **Status** | For the owner's approval by merge. All five §9 choices ruled 2027-01-01. |
| **Owner** | @Strycher |
| **Last updated** | 2027-01-01 |

## At a glance

- **What:** the T-Deck Pro plays the same tunes as our other boards: message and channel tunes, custom tunes, and mute from the device or the client.
- **Why now:** the board has a speaker, and Offband treats it as a board with no sound. The owner wants sound in the bring-up (2026-12-25).
- **How:**
  - The speaker is wired to the 4G modem, not to the ESP32, so the modem has to play the sound.
  - Offband turns each tune into a small sound file, copies it to the modem once, and tells the modem to play it when a message arrives.
  - The modem's cellular radio is switched off as soon as it starts, and the modem sleeps between sounds.
- **First step:** a bench test on `tdeck-pro-1`. SIMCom's manuals describe every command this needs, but they don't say whether it works with no SIM, how loud it is, or how fast it is.
- **Done when:** a message tune, a channel tune and a custom tune are heard on the Pro, mute works from both ends, and the battery cost is measured.

## 1. Diagnosis

Read 2027-01-01 at `firmware-base` `419bc01d`. Tags:

- **[AT]** SIMCom A76XX AT Command Manual V1.12.
- **[HW]** A7682E Hardware Design V1.05.
- **[sch]** LilyGo's V1.1 schematic.
- **[read]** read in our source or LilyGo's.
- **[computed]** worked out from those.
- **[inference]** reasoned, not observed.

Nothing below has been measured on a T-Deck Pro yet. Epic A does that.

| # | Finding | Evidence | Effect |
|---|---|---|---|
| 1 | On the 4G model the speaker connector is wired straight to the A7682E modem's audio output. The ESP32 has no audio line to it. The owner's units are this model. | [sch], sheet with U15: SPK1P and SPK1N go through filters to the speaker connector, with no amplifier between | The modem has to make the sound. The color T-Deck's I2S output can't be used here. |
| 2 | The modem can play a sound file kept in its own storage: `AT+CCMXPLAY="c:/x.wav",0,0`. It takes WAV, AMR, MP3 and PCM, and reports when playing starts and ends. | [AT] §21.2.1. The manual gives no sample rates. | The main route: tunes as files. |
| 3 | The ESP32 can copy a file to the modem over the serial line: `AT+CFTRANRX`. The file name must not exist yet. If a transfer fails, the manual says to pause 50 ms every 256 bytes, and LilyGo's own upload script does that. | [AT] §13.2.1; LilyGo `upload_file.py` [read] | Files go over once and are played many times. |
| 4 | The modem has a tone command, `AT+SIMTONE`: 20 to 4000 Hz, tone length in steps of 50 ms. The manual says it is "just supported on ASR1603 standard branch" and never names the A7682E. | [AT] §21.2.8 | Too coarse for our tunes. Tick is one 62 ms note at 4186 Hz, which is out of range. It's the fallback, not the plan. |
| 5 | The modem's output is rated 37 mW into 32 ohms, an earpiece driver. | [HW] §3.6 | It may be quiet. Loudness is a bench question. |
| 6 | `AT+VMUTE` works only during a call, and the gain command `AT+COUTGAIN` is described only for calls. | [AT] §7.2.18, §7.2.22 | The issue's idea of muting with `AT+VMUTE` is out. Mute means not playing and stopping what is playing, as on every other board. Volume goes into the file. |
| 7 | From the power key to a working serial line takes about 8 s. | [HW] table 10, typical | Starting the modem for each sound would make every alert about 8 s late. |
| 8 | Typical current at 3.8 V, LTE: **2 mA asleep, 12 mA awake and idle, 0.03 mA switched off.** The board idles at 120 mA with the screen asleep. | [HW] tables 8 and 35; #2341 [measured] | Kept on and asleep, sound should cost about 2% of idle battery use [computed]. Switched off and on per sound saves almost nothing more. |
| 9 | Sleep needs `AT+CSCLK=1` and the DTR line high. Pulling DTR low wakes it. DTR is GPIO8. | [HW] §3.3; [AT] §10.2.7; LilyGo's pin list [read] | One pin wakes the modem before each sound. |
| 10 | `AT+CFUN=4` turns the cellular radio off. It isn't saved, so the modem starts with the radio on every time. | [AT] §3.2.1; [HW] §5.3.3 | For about 8 s after each modem start, the radio may search for a network. Offband sends `CFUN=4` as its first command. |
| 11 | **Cutting the modem's power while it runs "will damage the flash."** It has to be shut down first, with `AT+CPOF` or the power key, which takes about 2 s. | [HW] §3.2.1, §3.2.2 | A hard rule for this design (§3, rule 1). |
| 12 | **Our firmware cuts that power at every boot.** SafeBoot drives `PIN_MODEM_EN` (GPIO41) low on entry to every boot, and `TDeckProBoard::begin()` does it again. Today the modem is never started, so nothing is harmed. | `src/SafeBoot.cpp` `safeBootPowerPinsAtEntry()`; `TDeckProBoard.cpp` `begin()` [read] | With sound on, any restart, crash or RST press would cut a running modem's power. This is fixed before any image leaves the modem running. |
| 13 | The ESP32 can't see whether the modem is running: its STATUS pin goes only to an LED. GPIO41 comes out of reset pulled up, so the modem probably keeps its power through a restart. | [sch]; `SafeBootPowerHold.h` [read]; the second half is [inference] | After a restart, the only way to know is to ask the modem. Epic A checks that it survives an RST press. |
| 14 | The modem runs from its own 4.2 V boost converter (SGM6609), which GPIO41 switches. | [sch]; the output voltage is [computed] from the feedback resistors | A low battery doesn't drop the modem below its 3.4 V minimum. |
| 15 | The serial line is GPIO10 and 11, and the power key is GPIO40. GPIO7, 8 and 9 are the modem's RI, DTR and reset. Our build uses none of them. UART0 is the log and UART1 is the GPS. | LilyGo's pin list; `variants/lilygo_tdeck_pro/platformio.ini`, `target.cpp` [read] | UART2 is free for the modem. |
| 16 | Every screen family plays through one class, `genericBuzzer`, behind the shared tune engine. Nothing above it knows what makes the sound. | `ToneEngine.h`, `buzzer.h` [read] | A modem output behind that class gets every feature built on it: Settings › Sounds, the client's tunes and mute, and the Settings › Experimental switch. |
| 17 | Epic #2720 is adding speakers to that class for the color T-Deck. Its "has sound" switch (SP0), tune-to-samples code (SP1) and Low / Medium / High volume (SP2) are committed on its branch. The output (SP3) is part-built. Nothing has merged, and work has been paused since 2026-12-29. | Branch `epic/2720-tdeck-speaker`; [#2803](https://github.com/OffbandMesh/meshcore-firmware/issues/2803) | The Pro needs SP0 to SP3 and SP5. Epic B waits for it (§9 choice 4). |
| 18 | Our six named tunes last 62 to 250 ms, 1.0 s in all. As 22,050 Hz 16-bit files that is 44 KB: 4 s at 115200 baud, 0.5 s at 921600. | `Tunes.h` [computed]; the modem accepts up to 3,686,400 baud, [AT] §10.2.3 | The first copy is quick. A custom tune can be much longer, because its only limit is 240 characters. |

## 2. Scope

**In:**
- The T-Deck Pro GUI build, `LilyGo_TDeck_Pro_companion_radio_ble_gui_diag`, and any GUI build added for the Pro later.
- Safe modem power in **every** T-Deck Pro build, because any of them can be flashed or restarted while the modem is running.
- Everything the shared tune engine already plays: event tunes, channel tunes, custom tunes, previews and mute.
- The Pro guide's sound section.

**Out:**
- **Calls, texts and mobile data.** The cellular radio stays off. A SIM in the slot is ignored.
- **Speech.** The modem can read text aloud (`AT+CTTS`). Nobody has asked for it.
- **Music or your own sound files** (§9 choice 2).
- **The audio version** of the T-Deck Pro, which has a PCM5102A chip in place of the modem (§9 choice 3). It boots, stays silent and logs that no modem answered.
- **The text-UI build** makes no sound. It is the bring-up fallback image, as in the SD card plan.

## 3. Design

**Four rules:**

1. **The modem's power is never cut while it might be running.** Every path that removes power asks the modem first and shuts it down.
2. **The cellular radio goes off first.** `AT+CFUN=4` is the first command after every start, and no sound plays until the modem confirms it.
3. **Nothing waits on the modem.** It is driven by short steps from the main loop, so the radio and the screen never stop for it. The only exceptions are shutdown and a boot SafeBoot refuses, where the board is going to sleep anyway.
4. **Only Offband's own files are touched.** They share one name prefix. Nothing else in the modem's storage is changed or deleted.

**The modem's states:**

| State | What happens | Leaves when |
|---|---|---|
| **Off** | No power. Used when sound is muted. | Sound is turned on |
| **Finding** | Power on. Ask `AT` for a while, in case the modem was already running before a restart. DTR is held low, in case it's asleep. 115200 is tried first, then the raised speed, which a running modem keeps, with the serial buffers cleared in between. | It answers, or the power key is pressed and it starts |
| **Preparing** | Radio off, echo off, serial speed raised, sleep allowed. Then missing tune files are copied over. | All files are there |
| **Asleep** | DTR high, about 2 mA. | A tune is due |
| **Waking** | DTR low, `AT` until it answers. Nothing else is sent before that. | It answers |
| **Playing** | DTR stays low. Play the file, wait for "play stop". | The tune ends |
| **Changing tune** | `AT+CCMXSTOP`, and wait for it to be confirmed before the next play. Used for a stop, a mute, or a tune that outranks the one playing. | It's confirmed |
| **Shutting down** | `AT+CPOF`, wait for the modem to go quiet, release the serial pins, then cut the power. | Power is off |

**One command at a time.** A reply is always waited for before the next command, and a file's data goes out only after the modem's `>` prompt. Files are copied in pieces of about half a second, using the command's position argument, so a tune that comes due during a copy plays after the current piece. If A3 finds that argument doesn't work, a copy runs whole and the tune waits for it.

**A tune becomes a file:**
- #2720's synth renders it, with the volume step already applied. It streams straight to the serial line, so no large buffer is needed.
- The file's name is a fingerprint of the tune, the volume and the format. If the name is already on the modem, it isn't sent again. Changing a tune or the volume gives a new name, and files no longer used are deleted.
- The tunes in use are copied in the background after the modem starts, and again when one is changed. A tune that isn't there yet is copied first and plays late. The log says so.

**Restarts:**
- **Planned restart or crash:** the modem stays powered and is found again on the next boot, so sound is back in about a second instead of eight. GPIO41 is held high by the chip's pad hold for as long as the modem is on, so a restart shouldn't drop it. An RST press clears that hold, and then the pad's own pull-up has to keep the power on. A3 checks both.
- **Power off, low-battery cutoff:** the modem is shut down first, which adds up to about 3 s.
- **SafeBoot refusing a boot:** it asks the modem, shuts it down if it answers, then cuts the power and sleeps.

## 4. Epics

Tasks are 3 to 4 points. Each Epic ends with a verification task and gets one PR.

### Epic P: PLAN OF RECORD ([#2992](https://github.com/OffbandMesh/meshcore-firmware/issues/2992))

| Task | Pts |
|---|---|
| **P1 · Write the plan** ([#2993](https://github.com/OffbandMesh/meshcore-firmware/issues/2993)): this document, reviewed, with the owner's §9 choices written in. | 3 |
| **P2 · Push, PR and merge** ([#3006](https://github.com/OffbandMesh/meshcore-firmware/issues/3006)). Merging is the owner's approval. | 1 |

### Epic A: THE MODEM — safe power, and the bench answers ([#3002](https://github.com/OffbandMesh/meshcore-firmware/issues/3002))

| Task | Pts |
|---|---|
| **A1 · Safe power, tests first:** a test that fails today because a boot cuts GPIO41 (finding 12). Then the fix: on entry, SafeBoot leaves GPIO41 as it finds it, and so does `begin()`. Every path that removes power goes through the shutdown in §3, and its waits feed the watchdog. Applies to every T-Deck Pro build. | 4 |
| **A2 · The modem driver:** the states in §3, as plain logic with no hardware in it, tested on the PC against a scripted modem: normal start, already running, no answer, half a reply, an error, and a shutdown that never finishes. A thin layer connects it to UART2 and the pins. | 4 |
| **A3 · The bench image:** a diag-only build that runs the list below by itself and logs every answer. | 3 |
| **A4 · Epic verification on `tdeck-pro-1`:** one flash. The results go on #2637 and in `RESULTS.md` beside this plan. | 2 |

**What A3 finds out:**

| Question | How |
|---|---|
| Does sound work with no SIM and the cellular radio off? | Play a file with `CFUN=4` set |
| Which file formats play? | The same tune at 8, 16, 22.05 and 44.1 kHz |
| Is the shortest tune whole? | Tick, 62 ms, with and without a little silence in front |
| How loud is it? | Three levels, and both ends of `AT+COUTGAIN` |
| How long from "message" to sound? | Wake the modem, play, time the "audio play" report |
| How long do start and shutdown take? | Timed from the log |
| How much room is there, and do files survive a shutdown? | `AT+FSMEM`, then list the files after `AT+CPOF` and a restart |
| How fast can files be copied? | 115200 and 921600 baud, with and without the pauses |
| Does the modem survive a restart and an RST press? | After each, it is still running with the radio still off |
| Can a file be copied in pieces? | `AT+CFTRANRX` with its position argument, then play the result |
| How fast does a tune stop? | `AT+CCMXSTOP` in the middle of one, timed, then play another |
| Does the running modem hurt LoRa reception? | The radio's noise floor with the modem off, asleep, awake and playing |
| Does the tone command work? | `AT+SIMTONE`, for the fallback |
| What does it draw? | The battery gauge with the modem off, awake, asleep and playing, screen asleep |

**What the owner does in A4:** listen to the numbered sounds, which repeat once a minute for the first ten minutes; press RST once; and leave the board unplugged for about 25 minutes for the current readings, because the gauge can't measure them on USB.

### Epic B: THE SOUND — tunes through the modem ([#3003](https://github.com/OffbandMesh/meshcore-firmware/issues/3003))

Starts once #2720 is on `firmware-base`.

| Task | Pts |
|---|---|
| **B1 · Tune to file:** #2720's synth output as a WAV file in the format A4 picked, with the fingerprint name. Tested for length, header, volume steps, and that the same tune always gives the same name. | 3 |
| **B2 · Keeping the files in step:** which files should be there, which to send, which to delete. Tested for a full modem, a failed copy, a changed tune and a changed volume, and that a file without our prefix is never deleted. | 4 |
| **B3 · The modem behind `genericBuzzer`:** `OFFBAND_SPEAKER_MODEM`, with the same play, stop, mute and priority rules. `isPlaying()` follows the modem's own reports, with a time limit so a lost report can't block the next tune. A failed play is reported as a failure, never as played. No startup chirp on this board; the shutdown chirp stays (§9 choice 5). | 4 |
| **B4 · Switch it on in the GUI build:** the flags, and `check_sound_switch.py` and `check_tone_engine_wired.py` taught about the third kind of output, with failing examples. Settings › Sounds is checked on the e-paper screen against #2720's approved mockups. | 3 |
| **B5 · Epic verification on `tdeck-pro-1`:** one flash. Everything in §8's list that can be heard or seen. | 2 |

### Epic C: INTEGRATION — battery, guide and sign-off ([#3005](https://github.com/OffbandMesh/meshcore-firmware/issues/3005))

| Task | Pts |
|---|---|
| **C1 · Battery cost:** idle current with sound on and with sound muted, against the 120 mA baseline, from the image that ships. | 2 |
| **C2 · A day of normal use on `tdeck-pro-1`,** with the log captured: no missed tune, no reset, no modem that stops answering, and no change in received packets. | 2 |
| **C3 · The guide's sound section, `OUTCOMES.md`, and the owner's result.** | 2 |

## 5. Order, dependencies and grants

- **A doesn't wait for #2720.** It can start as soon as `tdeck-pro-1` is free.
- **B waits for #2720's PR.** Nothing is stacked on its branch.
- **C follows B.**
- **Shared files:** A1 changes `src/SafeBoot.cpp`, which every ESP32 board builds. The change stays inside the power-hold list that only the T-Deck Pro sets, and the full build matrix proves the others still build. Files are reserved on Agent Mail before each edit.

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Building Epics A to C in order, as written. Each Epic's PR goes to the owner. | The design is settled here. |
| **Merges** | 3, one PR per Epic. | This plan's own PR is the approval and uses none. |
| **Epic verification** | Owner. | Sound is judged by ear. |
| **Owner steps** | One flash go each for A4 and B5. The listening, the RST press and the unplugged time in A4. The listening in B5. C1's unplugged time. | The unit is on his bench. |
| **Stops** | See below. | Each is a design question, not something to fix on the fly. |
| **Flash** | None granted. Each flash gets its own go, naming the unit. | Standing rule. |

**Stops, back to the owner:**
- No sound with the cellular radio off and no SIM.
- Too quiet to be useful, by his ear.
- More than 1 second from message to sound.
- More than 5 mA added to idle.
- A worse LoRa noise floor with the modem on.
- The modem loses power on an RST press.

```grant-terms
{
  "epic_chain": [3002, 3003, 3005],
  "chain": true,
  "verification": { "mode": "owner" },
  "merge": { "budget": 3, "basis": "One PR each for Epic A (safe modem power and the bench answers), Epic B (tunes through the modem) and Epic C (battery, guide and sign-off). This plan's own PR merges as the approval and uses no budget." },
  "flash": null,
  "reset": null,
  "expires_after_hours": 168
}
```

## 6. Can't-tell branches

| Where | Can't tell what | Does |
|---|---|---|
| A normal boot | Whether the modem is already running | **ask:** GPIO41 is left alone or raised, never lowered. `AT` is sent for up to 10 s, which covers a modem still starting. Only then is the power key pressed. |
| A boot with sound muted | The same | **ask:** the same way. If it answers, it is shut down, then the power is cut. |
| SafeBoot refusing a boot | The same | **ask:** up to 10 s. An answer gets a shutdown first. No answer in 10 s means it isn't running, since it would have started by then. After SafeBoot's own sleep the power was already off, so nothing is asked. |
| Shutting down | `AT+CPOF` gets no reply | **stop:** hold the power key for 3 s, the manual's other way to shut down, wait 2 s, then cut the power. Logged. Only for a modem that had answered since it was powered: on one that is off, the same key press would start it. |
| After a modem start | `CFUN=4` isn't confirmed | **stop:** tried three times, then the modem is shut down and the board is silent until the next boot. Logged. It is never left running with its radio on. |
| No modem answers at all | Whether it is broken or this is the audio version | **stop:** the board is silent, GPIO7, 8 and 9 are left undriven, and the log says no modem answered. The client is still offered tunes, as on any board with sound, and a preview reports the failure. |
| Copying a file | The modem doesn't confirm it | **stop:** the file is deleted and sent once more with the pauses. If that fails, the tune is marked missing and logged, and is tried again at the next start. |
| Playing | "Audio play stop" never comes | **stop:** after the tune's length plus 1 s, `AT+CCMXSTOP` is sent and the tune counts as ended. Logged. |
| Storage full | Whether other files may be removed | **stop:** only files with our prefix are removed. If there's still no room, the tune is marked missing and logged. |
| The low-battery cutoff | Whether the modem is still busy | **stop and wait:** up to 5 s for its shutdown, then the board goes to sleep as it does today. |

The last row proceeds after its time limit, and so does a shutdown where the power key gets no result. Both end with the power being cut, because a board at its battery cutoff has to sleep. That risk is small and can't be removed.

## 7. Verification

- **Named command:** `pio test -e native`, `python scripts/check_sound_switch.py`, `python scripts/check_tone_engine_wired.py`, `python scripts/test_tdeck_pro_env.py`, and a build of both T-Deck Pro envs. Every Epic's PR shows their output. `ci-green` runs the full matrix.
- **Acceptance bar:** A1's test fails on today's code and passes after. A2's and B2's scripted-modem tests cover every row of §6.
- **On the unit:** A4, B5, C1 and C2, each from a saved capture.

## 8. Done when

- [ ] On `tdeck-pro-1`, a direct message tune, a channel tune set from the client, a custom tune and a Settings preview are heard.
- [ ] Mute set on the device shows in the client, and mute set in the client silences the device, including a tune already playing.
- [ ] Low, Medium and High can be told apart by ear.
- [ ] A sound starts within 1 second of its message.
- [ ] Sound works with no SIM fitted, and the log shows the cellular radio off.
- [ ] Restart, crash, RST, power off and low-battery cutoff never cut a running modem's power, shown by tests and by the capture.
- [ ] Idle current with sound on is measured against the 120 mA baseline and recorded on #2637.
- [ ] Sound doesn't add any missed packets.
- [ ] The guide covers sound, and the owner's result is recorded.

## 9. Your choices

⭐ marks the recommendation.

| # | Question | Option A | Option B | Rec. | Your choice |
|---|---|---|---|---|---|
| 1 | **When is the modem powered?** | **Asleep between sounds** while sound is on, and fully off while muted. About 2 mA, and sounds play promptly. | **Off between sounds.** Saves about 2 mA, but every sound comes about 8 s late. | ⭐ A | **A** (2027-01-01) |
| 2 | **What can it play?** | **The same tunes as our other boards**, including custom ones. | **Sound files as well**, such as your own WAV or MP3. It needs a way to send them from the client, which doesn't exist on any board. | ⭐ A. It can be added later without undoing anything. | **A** (2027-01-01) |
| 3 | **The audio version of the T-Deck Pro?** | **4G model only for now.** The audio version stays silent. | **Both.** #2720's speaker code would mostly fit it, but we have no unit to test on, and its three audio pins are the modem's reset and control pins on your model, so a wrong guess would drive those. | ⭐ A | **A** (2027-01-01) |
| 4 | **Epic B needs the shared speaker work (#2720), which is paused.** | **Finish #2720 first,** as one PR, then build B on it. | **Merge its first three parts on their own now.** B starts sooner, but that Epic becomes two PRs, and the volume setting arrives with no screen for it. | ⭐ A. Epic A doesn't wait either way. | **A** (2027-01-01) |
| 5 | **The startup chirp.** The modem isn't ready until about 10 s after power-on. | **No startup chirp on this board.** Ten seconds late, it would sound like a message. The shutdown chirp stays. | **Play it late.** | ⭐ A | **A** (2027-01-01) |

## 10. Carried-in work

| Item | Goes to |
|---|---|
| #2637's three open questions | §9 choices 1 to 3 |
| #2637's idea of muting with `AT+VMUTE` | Replaced (finding 6) |
| #2720's note that a third kind of output can be added later | Epic B |
| The guide draft's line that 4G and audio are not used (`2005-bringup/GUIDE-DRAFT.md`) | C3 |

Epics A to C were filed 2027-01-01, after the §9 rulings. Each Task gets its issue when its Epic starts.

## 11. Review

Gemini (`gemini-3.8-flash`, thinking low) reviewed the draft on 2027-01-01 for $0.0466. Twelve findings, each checked against the source or the manuals:

| # | Finding | Disposition |
|---|---|---|
| 1 | SafeBoot cuts GPIO41 before anything can ask the modem. | **Taken.** It was finding 12. A1 now says outright that SafeBoot leaves the pin alone on entry. Asking stays in SafeBoot's refused-boot path, because that is where the power is about to be removed. |
| 2 | A restart could drop GPIO41 unless the pad is held. | **Taken:** the pad hold (§3, Restarts). The deep sleep half doesn't apply, because the modem is shut down before every sleep. |
| 3 | The copy command needs its prompt and its confirmation handled. | **Taken:** §3, one command at a time. |
| 4 | An alert during a copy would collide with it or wait many seconds. | **Taken:** copies go in pieces, and A3 tests that. |
| 5 | `ToneEngine.h` is compiled only where `PIN_BUZZER` is set. | **Already covered:** #2720's SP0 replaces that guard with the "has sound" switch (finding 17). It is why Epic B waits. |
| 6 | Shutdown waits could trip the watchdog; cap them at 2 s. | **Taken in part:** the waits feed the watchdog. The cap isn't adopted: 2 s is the manual's typical figure, so it would cut the power on a modem still shutting down. |
| 7 | The modem needs time to wake before it takes a command. | **Taken:** the Waking state. |
| 8 | Asking at the wrong serial speed could confuse the modem. | **Taken:** 115200 first, buffers cleared between speeds. |
| 9 | A second play while one is running may be refused. | **Taken:** the Changing tune state, and A3 times a stop. |
| 10 | The modem or its converter could make LoRa reception worse. | **Taken:** A3 compares the noise floor, and a worse one is a stop. |
| 11 | Playback might be cut off by the modem's sleep setting. | **Already covered:** DTR stays low while a tune plays. §3 now says so. |
| 12 | The shutdown chirp could be lost when the power goes. | **Already covered:** the GUI's power-off waits for `isPlaying()` to end, up to 2.5 s (`ui-gui/UITask.cpp`). B3 makes that report the modem's. |
