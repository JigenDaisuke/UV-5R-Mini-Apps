# RAILROAD

Listens to the analog VHF railroad channels of the Association of American Railroads (AAR) on a Baofeng UV-5R Mini running
[Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini). Receive only. It is made after the firmware's WEATHER app
and has the same screen, squelch and monitor.

> Version 1.0. An early build has run on a radio; the current scan display and direction keys were tested on a PC with a
> simulated receiver only.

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

## To check on a radio

- [ ] The scan stops on real signals and does not skip any
- [ ] The scan is silent between channels
- [ ] A narrow channel sounds clear, and its neighbors do not bleed in
- [ ] After EXIT, the selected side has its frequency, bandwidth and modulation as before

## Sources

The channel list was taken from [RadioReference](https://www.radioreference.com/apps/db/?aid=7747). Channels 002-097 were
checked against [N4JRI's AAR list](https://www.qsl.net/n4jri/aar_ch.htm). AAR's own plan, Standard S-9556, was not consulted.
