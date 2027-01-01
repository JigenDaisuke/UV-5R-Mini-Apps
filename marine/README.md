# Marine

The VHF marine channels on the UV-5R Mini, ship and coast side, using the radio's squelch setting.
An app for [Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini). The app's own channel screen is receive only.

[RAILROAD](../railroad) is a sister app to MARINE.

> **Status:** Version 1.5 tested on real radio hardware "UV5RMINI NRF V0.26, Hardware:V1.0".

![Three MARINE screens: the scan holding on channel 12, a channel being typed, and channel 12 just skipped](marine-screens.png)

## What is new

- **Skipping channels in the scan** with `MENU`. **Channel 16 moved to `V/M`.**
- **Scanning**. The app now opens scanning, starting with channel 16.
- `*` starts and stops the scan.
- While the app is open, calls on the radio's selected side do not come through.

## Scan

- It is silent until the squelch opens, then plays that channel.
- It stays for 3 seconds after the signal ends, to catch the reply.
- It goes up through the channels. `UP` and `DOWN` change the direction, or move on from a signal; `*` stops it.
- It listens on the side shown, **SHIP** or **COAST**. To change it, tap `=` (this stops the scan), then press `*`.
- It leaves out channel 70 (digital calling) and, on the coast side, 87 and 88 (AIS data).
- It gives channel 16 no priority: a call on 16 is heard only when the scan reaches it.
- It needs a squelch of 1 to 9. At 0 the squelch is always open, so the app shows `SQ0 NO SCAN`.

## Skipping channels

- **One channel:** stop on it, or wait until the scan holds on it, and press `MENU`. From a signal, the scan then goes on.
  Press `MENU` on it again to put it back. While the scan runs between channels, `MENU` only says `STOP FIRST`.
- **All channels:** hold `MENU` for 1 second. If any channel is skipped, every skip is cleared. If none is, all are skipped.
- **Only a few channels:** clear all skips, hold `MENU` to skip all, then go to each channel you want and press `MENU`.
- A skipped channel shows in gray with `SKIPPED`. You can still tune it by hand and hear it.
- A skip applies to both the ship and coast sides of the channel. Data channels show `DATA CHAN`: they are never scanned.
- If every channel is skipped, `*` shows `ALL SKIPPED` and does not scan.
- Skips are kept when you leave the app or turn the radio off. They are saved 5 seconds after the last change, or when you
  leave the app. A change made right after a save, followed by leaving within 5 seconds, can be lost. With squelch 0 they
  are saved only when you leave the app.

## Needs

- A UV-5R Mini running Open-UV5R-Mini system **1.0.22 or newer**.
- Chrome or Edge to build and install.

## Install

1. Open the [Make an app](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#make) page.
2. Use **Open files** to load `marine.c`, `manifest.json` and `marine.png` together.
3. Click **Build**.
4. Connect the radio by cable or Bluetooth, then click **Build and install**.

On the radio it is under **MENU → APPS** as **MARINE**. If you have the original MARINE installed, check that this
one replaced it (the app's version should read 1.5).

## Keys

| Key | What it does |
| --- | --- |
| `0` to `9` | two digits pick a channel (`06`, `16`, `72`), or one and a wait of 1.5 seconds |
| `UP` / `DN` | next or previous channel; while scanning, the direction of the scan |
| `*` | start the scan, stop it, or go on from a signal |
| `MENU` | skip this channel in the scan, or stop skipping it |
| `MENU` held 1 second | all channels: clear every skip if there are any, otherwise skip all of them |
| `V/M` | channel 16, and stop scanning |
| `=`, tapped | stop the scan and switch between the ship and coast (shore) frequency, on release |
| `=`, held 1 second | stop the scan and monitor: squelch open until you let go |
| `EXIT` | cancel a half-typed channel, or leave the app |
| Flashlight key, held | help page |
| `PTT` | leaves the app and transmits on the radio's selected side |

## Squelch

The app has no squelch control of its own. Set **SQUELCH** in the radio's menu; the app shows it as `SQ` and the level.

- The level used is the **selected side's** (A or B). In channel mode, a memory channel can carry its own level.
- **0** keeps the audio always on.
- Holding `=` for 1 second opens the squelch without changing the setting.
- A higher level needs a stronger signal. If weak stations are cut off, lower it.

## Channels

| Channels | Ship side | Coast side |
| --- | --- | --- |
| 1 to 28 | 156.050 MHz + 50 kHz per channel | 4.6 MHz higher, on two-way channels |
| 60 to 88 | 156.025 MHz + 50 kHz per channel | 4.6 MHz higher, on two-way channels |

In the US, several channels (such as 22A) use the ship frequency only, but the app still lets you switch them to the
coast side. **For US working channels, leave the app on SHIP.** NOAA weather channels are not included.

Channels 6, 8 to 17 and 67 to 77 have one frequency only. Tapping `=` there shows **NO SHORE FREQUENCY**; try channel
20 to see the switch work. The scan starts with channel 16.

## Transmitting

This app is for listening. PTT still works as usual once it leaves the app. In many countries, including the US, the
UV-5R Mini is not approved for transmitting on marine channels. Use a marine radio for that, especially for safety at sea.

## How it works

| Part | Detail |
| --- | --- |
| Thresholds | the app points the radio's settings at 156.8 MHz, calls `RADIO_Apply()` once, then puts them back |
| Detecting a signal | the BK4819 chip's squelch result (`REG_0C` bit 1) |
| Muting | the chip's audio output (`REG_47`); the receiver stays on the channel |
| Timing | 40 ms settle after a channel change; audio mutes 100 ms after the squelch closes |

## License

Part of [UV-5R-Mini-Apps](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps). Its license is the MIT License with the
Commons Clause condition and a credit condition: you may use, change and share it, but not sell it. Keep the credit,
and include a copy of that project's
[LICENSE.md](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps/blob/main/LICENSE.md) if you share the files on their own.
