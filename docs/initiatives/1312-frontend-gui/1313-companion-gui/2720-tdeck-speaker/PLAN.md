# Epic PLAN: the T-Deck plays the tune engine through its speaker

| | |
|---|---|
| **Epic** | [#2720](https://github.com/OffbandMesh/meshcore-firmware/issues/2720) · Citadel `Crosswire-mdr` |
| **Serves** | Feature #1313, the on-device companion GUI ([its plan](../PLAN.md)), under Initiative #1312. Delivers the speaker part of #1763. |
| **Plan task** | [#2721](https://github.com/OffbandMesh/meshcore-firmware/issues/2721) · Citadel `Crosswire-mvt` (this plan; outside the grant chain) |
| **Build chain** | SP0 → SP1 → SP2 → SP3 → SP4 → SP5 → SP6 → SP7. Task issues are filed once the §9 rulings are in, because the rulings change what SP4 and SP5 contain. |
| **Status** | All four rulings are in (2026-12-28). Approval by merge. |
| **Owner** | @Strycher |
| **Last updated** | 2026-12-28 |

## At a glance

- **What:** the color T-Deck and T-Deck Plus play every Offband sound through their speaker: event tunes, channel tunes, previews, the boot chirp, and the mute set on the device or the client. These are the same sounds the badge, the T1000-E and the Heltec GUI boards play.
- **Why now:** Epic J testers report the T-Deck is silent (#1730, #1763). Epic S (#1765) put every GUI sound through the shared tune engine on 2026-12-26, but that engine can only drive a buzzer pin, and the T-Deck has a speaker behind an I2S amplifier instead. The owner ruled the speaker its own later Epic on 2026-12-24.
- **How:** first, one "has sound" switch replaces the roughly 100 lines that read "has a buzzer pin" to mean "has sound", and a check holds that line. Then a host-tested tone generator is proven to play the same pitches and timing as the buzzer library. Then the T-Deck's I2S output is added, wired as a second sound output behind the same buzzer class. Last, Settings wording and a volume control, designed first, and a listening bench.
- **Done when:** on the T-Deck Plus, a DM, a channel message and a Settings preview are heard; tunes set from the client play; the mute crosses both ways; and CI guards the wiring.

## 1. Diagnosis

Tags: [read] means read in source; [vendor] means read in LilyGo's published source; [verified] means observed on hardware; [unverified] means not yet established.

| # | Finding | Evidence |
|---|---|---|
| 1 | The T-Deck's speaker is on I2S: WS GPIO 5, BCK GPIO 7, DOUT GPIO 6. LilyGo's `I2SPlay` example streams MP3 through it with ESP32-audioI2S. The T-Deck and T-Deck Plus examples share one `utilities.h`. | [vendor] `Xinyuan-LilyGO/T-Deck` `examples/I2SPlay/utilities.h` (`BOARD_I2S_WS/BCK/DOUT`), `I2SPlay.ino` |
| 2 | GPIO 5, 6 and 7 are not used by our T-Deck variant. | [read] `variants/lilygo_tdeck/platformio.ini`, `TDeckBoard.h` |
| 3 | The amplifier has no enable pin in LilyGo's source. It is powered from the peripheral rail (`BOARD_POWERON` GPIO 10, our `PIN_PERF_POWERON`), which the radio and screen need anyway. The amplifier part number is not named in the repo, which publishes no schematic. | [vendor] `utilities.h`, `I2SPlay.ino` `setup()`; [unverified] part and idle draw |
| 4 | The shared tune engine (`ToneEngine.h`) holds a `genericBuzzer*`. `genericBuzzer` plays RTTTL through `NonBlockingRTTTL`, which toggles one pin with `tone()`/`noTone()` (`rtttl::begin(PIN_BUZZER, melody)`). An I2S amplifier needs a sample stream, so it cannot be driven this way. | [read] `src/helpers/ui/buzzer.{h,cpp}`; `NonBlockingRtttl.cpp` (end2endzone, 1.3.0) |
| 5 | Outside `buzzer.cpp`, `PIN_BUZZER` appears on 106 lines across 17 files, mostly as "this board has sound": the UI families, `MyMesh.cpp` (capabilities and the tune protocol), `ToneEngine.h`, `ToneEvents.h`, `TuneSlotStore.h` and `OffbandInfoPlan.h`. A board with sound but no buzzer pin is therefore treated as silent everywhere, including in what it advertises to the client. | [read] `git grep -c PIN_BUZZER` |
| 6 | The client offers tunes when `toneEngine()` is non-null (`OFFBAND_CAP2_TUNES`). Once the T-Deck's GUI holds the engine, the client offers tunes with no protocol change. | [read] `MyMesh.cpp` capability writer; Epic S finding 2 |
| 7 | `check_tone_engine_wired.py` (Epic S, S0) finds sound boards by `PIN_BUZZER`, so it would not check a speaker board. | [read] `scripts/check_tone_engine_wired.py` |
| 8 | The framework (pioarduino 55.03.311, Arduino core 3.x) ships `ESP_I2S` (`I2SClass` over the IDF `i2s_std` driver). No new library is needed. | [read] package `framework-arduinoespressif32/libraries/ESP_I2S` |
| 9 | Internal RAM has room: after #2665 the T-Deck Plus showed 116,060 B free and a 73,716 B largest block at `setup:DONE`. | [verified] T-Deck Plus image 5, 2026-12-26 (#2665) |
| 10 | Settings → Sounds says "Buzzer" in four places, and Alert with offers "Buzzer / Silent". | [read] `ui-gui/SetupScreens.cpp` ~499–521, ~1912, ~2077 |
| 11 | `play()` returns why a tune did not sound, and 14 callers discard the result (#2048). A silent speaker would leave no trace unless this Epic logs its own output's state. | [read] #2048 |
| 12 | The tune engine reuses one staging buffer: it stages a tune and then plays it, on the promise that "no loop() runs between the stage above and the play below". `NonBlockingRTTTL` keeps a pointer into the buffer it is given and reads it as it plays. A player running on another task cannot rely on that promise. | [read] `ToneEngine.h` staging comment; `NonBlockingRtttl.cpp` |
| 13 | The two non-GUI T-Deck companion builds (`_ble`, `_usb`) run `ui-new`, which already plays through the tune engine. Any T-Deck build that gets the "has sound" switch gets sound with no UI change. | [read] `variants/lilygo_tdeck/platformio.ini`; `ui-new/UITask.h` `_tones`, `toneEngine() override` |
| 14 | `TDeckBoard::begin()` drives the peripheral rail high, and `main.cpp` calls `board.begin()` before the UI starts, so the amplifier is powered before the buzzer class begins. | [read] `TDeckBoard.cpp:19-20`; `main.cpp` `setup()` |

## 2. Scope

**In:** SP0–SP7 below, for every color T-Deck companion build with a UI: `LilyGo_TDeck_companion_radio_ble_gui` and its `_diag`, which are benched, and `_ble` and `_usb` (`ui-new`), which get sound through the wiring they already have (finding 13) and are build-checked. The repeater and KISS builds have no UI and no tune engine, and stay silent.

**Out:**
- sound files from the SD card (#1763's tester ask), which is a later Epic, as ruled 2026-12-24
- the T-Deck Pro, whose speaker is on the A7682E modem (#2637). The SP0 switch and SP3's output seam are built so that a third output can be added later.
- the microphone (ES7210)
- custom tunes typed on the device (#1413)

## 3. Tasks

**The rule this Epic enforces:** "has sound" is one switch, `OFFBAND_HAS_SOUND`, set in the build flags beside the board's output (`PIN_BUZZER` or `OFFBAND_SPEAKER_I2S`). It is not derived in a header: a file that missed the include would read the switch as off and silently drop sound, with no compile error. `PIN_BUZZER` is read only by the PWM output itself. A check enforces both, so the next speaker board cannot come up silent.

| Task | Content | Diagnosis |
|---|---|---|
| **SP0** | **One switch, and its guard.** Every env that sets `PIN_BUZZER` also gets `-D OFFBAND_HAS_SOUND=1` in the same ini section. Every "has sound" gate (finding 5) is converted to it; `buzzer.cpp`'s PWM path keeps `PIN_BUZZER`. **No board changes behavior**, and the proof is in the resolved config that `pio project config --json-output` gives, which now carries the switch. New `scripts/check_sound_switch.py` checks three things in every env: `OFFBAND_HAS_SOUND` is set exactly when `PIN_BUZZER` or `OFFBAND_SPEAKER_I2S` is; nothing outside the PWM output and the variant inis reads `PIN_BUZZER`; and no source file defines `OFFBAND_HAS_SOUND` itself. Before this lands, that set of envs is compared with the set that has `PIN_BUZZER` today, and the two must match. The full build matrix then shows every board still builds. `check_tone_engine_wired.py` finds sound boards by the switch. Both checks get positive and negative fixtures in CI. | 5, 7 |
| **SP1** | **A tone generator proven against the buzzer.** Add `src/helpers/ui/RtttlStepper.h`, a pure RTTTL parser that yields timed note and silence events, and `ToneSynth.h`, which renders them to 16-bit samples. The synth keeps a fractional phase accumulator, so high notes keep their pitch at 22,050 Hz and the wave stays continuous across buffer boundaries. Note edges ramp over a few milliseconds so they don't click. The waveform follows ruling 3, and the peak level is capped well below full scale (see SP3). **The timing proof:** a native test builds the real `NonBlockingRTTTL` against a recording stub of `tone()`/`noTone()`/`millis()`. For every tune in `Tunes.h`, plus edge cases (repeated notes, dots, sharps, pauses, missing defaults, octave limits), it checks that the stepper yields the same timeline of tone and silence events, gaps included. **The synth proof:** the rendered samples for a known note have the expected zero-crossing count across several buffer boundaries, no step larger than the ramp allows at a buffer edge, and peaks at the set level. | 4 |
| **SP2** | **Volume and the saved setting.** A `NodePrefs` field for speaker volume, appended at the end of the prefs file so a file without it reads the default, with a host test. Ruling 2 adds it: Low / Medium / High, default Medium. | ruling 2 |
| **SP3** | **The I2S output.** Behind `OFFBAND_SPEAKER_I2S`, `genericBuzzer` plays through an I2S tone player instead of `rtttl::`, with the same API (`play`, `loop`, `stop`, `isPlaying`, `quiet`) and the same priority rules. The output is mono, 16-bit, at 22,050 Hz on `I2S_NUM_0`, pins from the variant ini. A small FreeRTOS task feeds the DMA buffers, so a long LVGL frame doesn't make the sound stutter. **Threading, so the engine's staging promise still holds (finding 12):** `play()` copies the melody into the player's own buffer before returning, so the engine can overwrite its staging buffer at once. The state shared with the feeder task sits behind one lock. `isPlaying()` reads it under that lock. `stop()` asks the feeder to stop, and waits a bounded time for it to say it is idle. **Only the feeder task touches the I2S channel.** On start, it enables the channel and writes a short lead-in of silence so the amplifier can wake. On stop or tune end, it ramps to zero, writes trailing silence, and then disables the channel, which stops the clocks. The lead-in and trailing lengths are set on the bench. **Level:** the peak is capped below full scale, so no tune can drive the speaker or the shared rail at full power, and volume scales under that cap. **No silent failure:** the boot prints one line with the output's init result. The diag build logs one line per tune with the player's result and the samples written, and one line on any I2S write error. Internal RAM use is measured and recorded. `begin()` runs after `board.begin()` has powered the rail (finding 14); a comment states that order, and a boot line reports the rail state when `begin()` runs. | 1, 3, 8, 11, 12, 14 |
| **SP4** | **Wiring.** The T-Deck companion envs that build a UI set `OFFBAND_SPEAKER_I2S`, `OFFBAND_HAS_SOUND` and the three pins. `ui-gui` builds the engine under `OFFBAND_HAS_SOUND`, so the client is offered tunes and the mute crosses as it does on the Heltec GUI. `ui-new` on the `_ble` and `_usb` builds needs no change (finding 13). `check_tone_engine_wired.py` now covers all four builds. | 2, 6, 7, 13 |
| **SP5** | **Settings, designed first.** Per ruling 1, the on-screen word for the sound output is **"Sound" on every board**, buzzer or speaker. That covers the GUI's Settings → Sounds and Alert with rows (`ui-gui/SetupScreens.cpp`: "Buzzer", "Buzzer on", "Buzzer and a tune per event", the "Buzzer / Silent" choice) and the mute toasts and notes on the other UIs ("Buzzer: ON/OFF" in `ui-new/UITask.cpp`, `ui-new/BadgeScreens.cpp`, `ui-tiny/UITask.cpp`). The exact new strings are shown to the owner with the mockups, never shipped unseen. Per ruling 2, speaker boards add a Volume row: Low / Medium / High, default Medium. Mockups of the GUI screens, including the Heltec ones whose labels change, need the owner's yes. Then build to them, update the user guides that quote the on-screen word (the badge and T1000-E guides call the part a buzzer, which stays true; only quotes of a screen's text change), and add the `docs/changes` record. The Offband client's own wording is out of scope here. | 10 |
| **SP6** | **Epic verification on the T-Deck Plus, with the owner.** Checks:<br>• the boot chirp<br>• a DM<br>• a channel message with a channel tune set from the client<br>• a preview in Settings<br>• the mute from the client and from the device<br>• each volume step<br>• no pop at the start or end of a tune, no clipped first note, and no hiss when idle<br>• a tune cut off by a higher-priority one, which must not glitch or reset<br>• a tune at High volume while the radio sends an advert, which must not reset (the capture shows any brownout)<br><br>A buzzer board (WR2) confirms its tunes are unchanged. If a USB power meter is to hand, idle current is compared with sound on and off. This is the TEST task, and it stays open through the push. | 3, 9 |
| **SP7** | **Push, the Epic PR, and merge.** | — |

Each build task leaves host tests in CI and gets a Gemini review, recorded on its issue, before it closes.

## 4. Order and dependencies

SP0 → SP1 → SP2 → SP3 → SP4 → SP5 → SP6 → SP7. SP1 depends on nothing in the firmware and can run beside SP0. The SP5 mockups can be drawn beside SP3.

- **SP0** touches every UI family's `UITask` and `MyMesh.cpp`, so it collides with anyone editing those files. Before starting, check Agent Mail and open PRs (SilverWaterfall's T-Deck Pro work holds `ui-gui`/`ui-new` `UITask`), and reserve the files.
- **SP5** edits `ui-gui/SetupScreens.cpp`, which Epic Look just changed. It starts from `firmware-base` after Look.
- Files are reserved and announced on Agent Mail before each edit.

## 5. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Running SP0–SP7 as written, in order, without a go per task | The autonomous chain after agreement |
| **Merges** | 1: the Epic PR (SP7) | One branch, one PR. This plan's own PR merges as the approval and uses no budget. |
| **Epic verification** | The owner: his bench result in SP6 | Sound is judged by ear on the device |
| **Owner steps during the run** | The SP5 mockups' yes; the SP6 bench | Design and hardware are his |
| **Stops** | At SP5 for the mockups' yes; at SP6 for the bench | Everything else runs back to back |
| **Flash** | Not in the grant: one go per flash, naming the device | The bench uses the T-Deck Plus and WR2, and a flash budget covers one device only |

```grant-terms
{
  "epic_chain": [2720],
  "chain": true,
  "verification": { "mode": "owner" },
  "merge": { "budget": 1, "basis": "One PR for Epic Speaker (#2720), carrying SP0-SP5 and closed out by SP7. This plan's own PR merges as the approval and uses no budget." },
  "flash": null,
  "reset": null,
  "expires_after_hours": 168
}
```

## 6. Can't-tell branches

| Where | Can't tell what | Does |
|---|---|---|
| SP0, the envs with the new switch differ from the envs with `PIN_BUZZER` today | Whether the difference is intended | Stop. SP0 changes no board's behavior, so any difference is a defect. |
| SP3, `stop()` waits and the feeder doesn't answer in time | Whether the feeder is stuck | `stop()` returns, and the tune is marked stopped. The diag log records the timeout. The next `play()` refuses until the feeder reports idle, so the staging buffer is never overwritten under it. |
| SP1, a tune where the stepper and the library disagree | Which one is right | The library wins, since it is what every buzzer board plays today. The stepper is fixed to match, and the case becomes a test. |
| SP3, I2S init fails at boot | The cause | The boot line says so and the board runs silent, as a board with no sound does today. It never crashes or loops. |
| SP6, the T-Deck is silent | Whether it's the pins, the amplifier's power, the mute or the player | Stop and report with the capture: the init line, and the per-tune lines with samples written. No theory is tested on the owner's ear. |
| SP6, an audible hiss or hum when idle | Whether stopping the clocks is enough | Report it with the capture. The fix is a separate decision, since the amplifier has no enable pin (finding 3). |

## 7. Verification

- **Unit (CI):** SP0's two checks with their fixtures, SP1's comparison against the real library, the SP2 prefs test, and SP3's player tests (sample count, ramp, level scaling, stop mid-note). The native suite and config-lint stay green.
- **Build (CI):** the full `ci-green` matrix on the Epic PR, which also proves SP0 left every board building.
- **Hardware (SP6):** the checks listed under SP6, heard and recorded.

## 8. Done when

- [ ] `check_sound_switch.py` and the extended `check_tone_engine_wired.py` run in CI and fail their negative fixtures.
- [ ] SP1's test shows the stepper matches `NonBlockingRTTTL` on every built-in tune.
- [ ] The client offers tunes for the T-Deck GUI build.
- [ ] On the T-Deck Plus, a DM, a channel tune set from the client, and a Settings preview are heard.
- [ ] The mute set from the client silences the T-Deck, and the mute set on the T-Deck shows in the client.
- [ ] WR2's tunes sound as before.
- [ ] Settings → Sounds on the T-Deck matches the approved mockups.
- [ ] The Epic PR is merged.

## 9. Your choices

| # | Choice | A | B | C | Recommended | Owner |
|---|---|---|---|---|---|---|
| 1 | What Settings calls the sound output on the T-Deck | **"Speaker"** where the Heltec boards say "Buzzer". Each board names its own part, and the approved Heltec screens don't change. | **"Sound"** on every board. One word everywhere, but it rewrites merged Heltec screens. | — | ⭐ A | **B, "Sound" on every board** (2026-12-28). SP5 carries it. |
| 2 | Volume | None: one fixed level, as a buzzer has | **Low / Medium / High** in Settings → Sounds, default Medium, on speaker boards only | A level slider | ⭐ B. A speaker can be far louder than a piezo, and the same board is used in a meeting and outdoors. | **B** (2026-12-28) |
| 3 | Tone character | **Square wave**: closest to the buzzer, so a tune sounds like it does on the badge | Sine wave: softer and rounder, but quieter for the same level | — | ⭐ A. Both get the click-free note edges from SP1. | **B, sine** (2026-12-28), after hearing host-rendered samples of both (22,050 Hz, the same peak cap, 3 ms note ramps, the six event tunes plus a scale). A PC speaker is not the T-Deck's, so SP6 confirms it by ear on the device. Since a sine carries less energy at the same peak, SP6 also checks that High is loud enough outdoors. |
| 4 | Boot and shutdown chirps on the T-Deck | **Keep**, as on the Heltec GUI (the mute still silences them) | Silent boot | — | ⭐ A | **A** (2026-12-28) |

## 10. Review

Gemini (`gemini-3.8-flash`, 2026-12-27, $0.0508) reviewed this plan against `buzzer.{h,cpp}`, `ToneEngine.h`, `check_tone_engine_wired.py` and the T-Deck variant ini. Disposition:

| Finding | Disposition |
|---|---|
| The feeder task races `play()`/`stop()` and the engine's shared staging buffer | **Accepted.** SP3 now copies the melody at `play()`, puts shared state behind one lock, and makes `stop()` a bounded handshake. Finding 12 and a §6 row were added. |
| A header-derived `OFFBAND_HAS_SOUND` reads as off in any file that misses the include, and `pio project config` can't see header defines | **Accepted.** The switch moves to the build flags. SP0's check enforces where it is set, and the proof now uses the resolved config, which does carry it. |
| Disabling the I2S channel from another task while the feeder is blocked in a write; pops on clock start and stop; a clipped first note | **Accepted.** Only the feeder task touches the channel. It writes a silent lead-in and ramp-out, and SP6 checks for pops. The amplifier part Gemini named (MAX98357A / NS4168) is **not adopted as fact**: the vendor repo doesn't name it (finding 3). |
| The non-GUI T-Deck builds (`ui-new`) are left ambiguous | **Accepted.** They are in scope, since `ui-new` already plays through the engine (finding 13). Scope and SP4 now name all four builds. |
| The boot chirp may play before the amplifier has power | **Checked, and the order is already right** (finding 14). SP3 still states the order and logs the rail state, so a future reordering shows up. |
| The SP1 proof misses gaps between repeated notes, phase continuity and pitch quantization | **Accepted.** The proof compares the full tone and silence timeline, and the synth uses a phase accumulator, tested for zero crossings and buffer-edge steps. The FFT Gemini suggested is **not adopted**: a zero-crossing count settles pitch for a pure tone, sine or square. |
| A full-scale square wave overdrives the speaker and the shared rail | **Accepted in part.** The level is capped below full scale, and SP6 plays at High during a transmit. The claim of permanent speaker damage is unverified and not stated as fact. The owner then chose sine (ruling 3), which carries less energy than a square at the same peak. |
