# Marine

The VHF marine channels on the UV-5R Mini, ship and coast side, using the radio's squelch setting.
An app for [Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini). The app's own channel screen is receive only.

> **Status:** version 1.3 has passed a type check against the firmware headers and a simulation on a PC.
> It has not yet been compiled for the radio or tried on one.

## What is new

- **Hold `=` to monitor:** after 1 second the squelch opens and stays open until you let go. A shorter tap switches ship and coast.
- The app follows the radio's squelch level, 0 to 9, instead of keeping the audio always on.
- The radio sets the squelch thresholds for each marine frequency, so its calibration is used.
- While squelched, the audio is muted, the green LED is off and the signal bar is gray.
- Marine channels play in FM, even when the selected side is set to AM or USB.

## Needs

- A UV-5R Mini running Open-UV5R-Mini system **1.0.22 or newer**.
- Chrome or Edge to build and install.

## Install

1. Open the [Make an app](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#make) page.
2. Use **Open files** to load `marine.c`, `manifest.json` and `marine.png` together.
3. Click **Build**.
4. Connect the radio by cable or Bluetooth, then click **Build and install**.

On the radio it is under **MENU → APPS** as **MARINE**. If you have the original MARINE installed, check that this
one replaced it (the app's version should read 1.3).

## Keys

| Key | What it does |
| --- | --- |
| `0` to `9` | two digits pick a channel (`06`, `16`, `72`) |
| `UP` / `DN` | next or previous channel |
| `*` | channel 16 |
| `=`, tapped | switch between the ship and coast (shore) frequency, on release |
| `=`, held 1 second | monitor: squelch open until you let go |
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
20 to see the switch work. The app starts on channel 16.

## Transmitting

This app is for listening. PTT still works as usual once it leaves the app. In many countries, including the US, the
UV-5R Mini is not approved for transmitting on marine channels. Use a marine radio for that, especially for safety at sea.

## How it works

| Part | Detail |
| --- | --- |
| Thresholds | the app points the radio's settings at the marine frequency, calls `RADIO_Apply()` once, then puts them back |
| Detecting a signal | the BK4819 chip's squelch result (`REG_0C` bit 1) |
| Muting | the chip's audio output (`REG_47`); the receiver stays on the channel |
| Timing | 40 ms settle after a channel change; audio mutes 100 ms after the squelch closes |

## Still to check on a radio

- An empty channel is silent at your usual level, and a real signal opens it.
- Weak voices are not chopped, and the noise at the end of a transmission is acceptable.
- Holding `=` for 1 second opens the audio, letting go closes it, and a tap (under 1 second) switches sides.
- Your normal frequency receives properly after you leave the app.

## License

Part of [UV-5R-Mini-Apps](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps). Its license is the MIT License with the
Commons Clause condition and a credit condition: you may use, change and share it, but not sell it. Keep the credit,
and include a copy of that project's
[LICENSE.md](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps/blob/main/LICENSE.md) if you share the files on their own.
