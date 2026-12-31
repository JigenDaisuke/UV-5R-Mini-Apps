# MARCO POLO

A two-way signal test for two Baofeng UV-5R Minis running
[Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini). One press on one radio measures both directions, so you can
compare antennas, places or power levels without a second person.

![The A/B result page, from the emulator](marco_polo.png)

**Status:** 0.4 works between two radios (UV5RMINI NRF V0.27, hardware V1.7, system 1.0.29b): calls answered both ways and the
A/B test. Not tried on an NRFB radio.

## Use

Open the app on both radios, on the same simplex frequency. **While it is open it answers any MARCO it hears by itself: it transmits.**

| Key | What it does |
| --- | --- |
| MENU | one call: MARCO out, POLO back, with the level in both directions |
| 1 | five calls for antenna A |
| 2 | five calls for antenna B |
| 3 | the results page |
| 0 | clears everything, the saved results too |
| PTT | talk |
| EXIT | leaves; during a run, any key stops the run first |

To compare antennas: press 1, wait for A DONE: SAVED, switch the radio off, change the antenna, put the radio back in the same place,
open the app and press 2. Pressing 1 or 2 again adds five calls. First try it with the same antenna for both, to see how much the
result moves by itself.

## Good to know

- A missed call is counted as missed. Nothing is sent again by itself.
- The result is the average of both directions, over the calls that came back.
- The levels are the radio's own RSSI, not checked against a lab instrument. Use them to compare.
- TOO STRONG stands for 0 dBm or more. Move the radios apart.
- You don't hear voice while the app is open.
- The radio's name is sent in clear in every packet. It is not checked to be a call sign: identify as your rules ask.
- Repeater shifts are refused, and the radio's own transmit checks apply.

## Credits

By K1KFX, written with Claude (Anthropic). The modem set-up, sending, receiving and noise floor follow the project's
[TEXT](../text) app. Same licence as this repository.
