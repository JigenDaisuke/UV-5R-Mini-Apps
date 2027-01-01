# RAILROAD

Listens to the analog VHF railroad channels of the Association of American Railroads (AAR) on a Baofeng UV-5R Mini running
[Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini). Receive only. It is made after the firmware's WEATHER app
and has the same screen, squelch and monitor. A second screen shows the data that head-of-train and end-of-train units (HOTD/EOTD) send.

> Version 1.2. Scanning, skipping channels and the HOTD/EOTD data screen have all run on a radio.

## Channels

| AAR channels | Frequencies | Notes |
| --- | --- | --- |
| 001-006 | 159.570, 159.810, 159.930, 160.050, 160.185, 160.200 MHz | Canada, and some railroad trucking in the US |
| 007-097 | 160.215 to 161.565 MHz, every 15 kHz | the main road and yard channels |
| 107-196 | 160.2225 to 161.5575 MHz, every 15 kHz | "splinter" channels halfway between the main ones, little used |

To work out a frequency in MHz:

- 007-097: `160.110 + channel x 0.015`
- 107-196: `160.2225 + (channel - 107) x 0.015`

The channels numbered in the 300s and 400s use NXDN, a digital mode. This app can't play them.

## Install

You need Chrome or Edge, and system 1.0.22 or newer on the radio.

1. Open the [Make an app](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#make) page.
2. Replace the code in the editor with `railroad.c`.
3. Click **Build** and check that there are no errors.
4. Connect the radio by cable or Bluetooth, then click **Build and install**.
5. Press MENU on the radio. It restarts, and RAILROAD is in MENU → APPS.

To remove it, hold EXIT on it in the radio's menu.

## Keys

| Key | What it does |
| --- | --- |
| `0`-`9` | go to a channel: three digits (`036`), or fewer and a wait of 1.5 seconds |
| `UP` / `DOWN` | next or previous channel; while scanning, the direction of the scan (and on from a signal it is holding on) |
| `*` | start the scan, stop it, or go on from a signal it is holding on |
| `MENU` | skip this channel in the scan, or stop skipping it |
| `MENU` held 1 second | all channels: clear every skip if there are any, otherwise skip all of them |
| `V/M` | the HOTD/EOTD data screen, and back |
| `=` held 1 second | monitor: the squelch is open until you let go |
| `EXIT` | cancel a number you are typing, or leave the app |

**PTT is not blocked.** It leaves the app and transmits on the radio's selected side as usual, not on the railroad channel.

## Scan

- The app opens scanning 001-097. Started from a splinter channel, the scan covers 107-196 instead.
- It starts going up. `UP` and `DOWN` change the direction without stopping it; `*` stops it.
- It is silent until the squelch opens, then plays that channel.
- It stays for 3 seconds after the signal ends, to catch the reply.
- Every channel is tuned in order, and shown as it is. One round of 001-097 should take 4 to 5 seconds.
- Where the signal is strong enough but the squelch has not opened yet, it waits up to 0.1 seconds instead of 0.04.
- It needs a squelch of 1 to 9. At 0 the squelch is always open, so the app shows `SQ0 NO SCAN`.

## Skipping channels

- **One channel:** stop on it, or wait until the scan holds on it, and press `MENU`. From a signal, the scan then goes on.
  Press `MENU` on it again to put it back. While the scan runs between channels, `MENU` only says `STOP FIRST`.
- **All channels:** hold `MENU` for 1 second. If any channel is skipped, every skip is cleared. If none is, all are skipped.
- **Only a few channels:** clear all skips, hold `MENU` to skip all, then go to each channel you want and press `MENU`.
- A skipped channel shows in gray with `SKIPPED`. You can still tune it by hand and hear it.
- If every channel in the range is skipped, `*` shows `ALL SKIPPED` and does not scan.
- Skips are kept when you leave the app or turn the radio off. They are saved 5 seconds after the last change, or when you
  leave the app. A change made right after a save, followed by leaving within 5 seconds, can be lost.

## HOTD/EOTD data

`V/M` opens the data screen. It needs no wire or soldering: the radio chip's own modem receives the data. The sound is off.

`UP` and `DOWN` choose what it listens to, and the app remembers the choice:

| Choice | Frequency | What is heard |
| --- | --- | --- |
| `EOTD` | 457.9375 MHz | reports from the unit on the last car |
| `HOTD` | 452.9375 MHz | requests and commands from the locomotive |
| `HOTD+EOTD` | both | stays on EOTD and checks HOTD four times a second |

| On the screen | What it is |
| --- | --- |
| `UNIT`, `PSI` | the end-of-train unit's number and its brake pipe pressure |
| `MOVING` / `STOPPED` | its motion sensor |
| `LIGHT` | its marker light |
| `NORMAL` / `ARMING` / `ARMED` | whether two-way emergency braking is being set up, or is set up |
| `BATT` | battery state and charge; `TURB` when its air turbine is running |
| `HOT` | the last message from a locomotive: the unit it is for, and `STATUS REQ`, `EMERGENCY` or a command number |
| `AGO` | how long ago each was heard |
| `SYNC`, `GOOD` | possible messages caught, and messages that passed their check |

- Noise alone raises `SYNC` about once a minute, so it should climb slowly even with no train near. `GOOD` should not.
- Every message carries a check code. One wrong bit is corrected; anything worse is thrown away.
- Hold `=` for 1 second to hear the channel. Data sounds like short, rough chirps. Nothing is decoded while it is held.
- `V/M` or `EXIT` goes back to the voice channels, and the scan goes on if it was running.
- Only the latest message of each kind is kept. With several trains near, the numbers change from one to the other.

**Do not use it for safety.** It cannot tell you that a track is clear.

## Squelch and filter

The app uses the radio's own squelch setting for the selected side, and follows it if it changes. It listens in narrow FM
(12.5 kHz), because the wide filter would let the neighboring channels in.

While the app is open, calls on the selected side do not come through.

## Files

| File | What |
| --- | --- |
| `railroad.c` | the app |
| `manifest.json` | its name, version and description for the Apps page |
| `railroad.png` | the picture on its card |

## Still to check on a radio

- [ ] `SYNC` climbs slowly on the data screen with no train near
- [ ] `GOOD` counts and the fields look right near a train
- [ ] The scan works as before after leaving the data screen

## Sources

The channel list was taken from [RadioReference](https://www.radioreference.com/apps/db/?aid=7747). Channels 002-097 were
checked against [N4JRI's AAR list](https://www.qsl.net/n4jri/aar_ch.htm). AAR's own plan, Standard S-9556, was not consulted.

The HOTD/EOTD formats are from [PyEOT](https://github.com/ereuter/PyEOT) (whose recording was used to test the decoder) and
[fredhub](https://github.com/jschmall/fredhub); no code was taken from either. The modem settings are those of the MPT 1327 and
PAGER apps in [UV-5R-Mini-Apps](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps).
