# Nearby repeaters: GMRS

**GMRS RPTRS** finds, lists and scans nearby analog GMRS repeaters using your Android
phone's location. It is a separate app alongside **NEAR RPTRS**, with the same
[free RS-NearRepeater companion](https://mini5r.repeater-scores.app/#phone).
Install either app or both; opening one selects the matching repeater feed.

<img src="gmrs.png" width="256" alt="GMRS RPTRS list with four sample repeaters, state badges and distances in miles">

The image is rendered from the app's real drawing code using illustrative repeater
names and distances. It is not a live coverage or availability report.

## Install and use

Requires Open UV-5R Mini 1.0.25 or newer (or compatible UI+) with Bluetooth, and
RS-NearRepeater **0.9.0 or later** on Android. Stock firmware cannot run this app.

1. In [Mini Apps](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#apps),
   find **Nearby repeaters: GMRS** under **Listen**. Install and Apply, then confirm
   with MENU on the radio. Unlock the keypad first if it blocks confirmation.
2. Open **Apps → GMRS RPTRS** on the radio. Connect to the radio in RS-NearRepeater.
   If the phone was paired previously, the same pairing can be used.
3. Choose **List** or **Scan**. The phone supplies the nearest repeaters, sorted
   by distance. GPS coordinates stay on the phone.

- **List:** UP/DOWN selects a repeater; MENU shows details, then MENU tunes it.
- **Scan:** MENU pauses/resumes; UP/DOWN changes direction or steps; 0 temporarily
  skips a repeater and 1 clears skips. Both PTT buttons use the selected repeater.
- **Settings:** 10–100 results, 12/16-character names, KM/MI and refresh. GMRS results
  have no score threshold or amateur activity badges. State badges say `OR GMRS`,
  for example. Receive and transmit tones are independent.
- EXIT restores the previous radio context. Saved memory channels are not edited.

The two radio apps keep separate settings and offline lists. The companion keeps
separate caches and reconnects when switching apps. Firmware with storage revision 2
(Open 1.0.26 or compatible) saves up to 100 entries across restart; older firmware
saves five. Offline distances are from the last search.

The public GMRS feed and Android download are already deployed. Firmware transmit
restrictions continue to apply; the app does not unlock transmit bands.

## Validation and maintenance

GMRS RPTRS 1.0 was installed alongside NEAR RPTRS 1.4 on an NRF radio running UI+
`main-c31854c` (API 1.212). Installation size/CRC and app startup were verified;
Jesse reported successful phone/radio use on December 30, 2026. This does not claim
that every tone, PTT, reconnect or cold-start case was individually checked on hardware.

Protocol and scanner tests cover service selection, valid GMRS repeater pairs,
wrong-band rejection, tones, partial transfers, skip behavior and offline backup
round trips for 1–100 entries. Run with a compatible firmware checkout:

```sh
python3 gmrs/tests/run.py /path/to/Open-UV5R-Mini
python3 gmrs/tests/render.py /path/to/Open-UV5R-Mini /tmp/gmrs-preview
```

The runtime sources are the GMRS variant of the shared Nearby implementation.
Keep corresponding protocol/scanner fixes synchronized with NEAR RPTRS. This folder
is self-contained for the catalog builder and does not require changes to the
existing amateur app.

Repeater data courtesy of [RepeaterBook](https://www.repeaterbook.com/); feed and
companion by [Repeater Scores](https://repeater-scores.app/). Based on
[Open UV-5R Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini) and
[UV-5R-Mini-Apps](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps).
See [the app license](../LICENSE.md) and
[firmware code license](LICENSE-Open-UV5R-Mini.md).
