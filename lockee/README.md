# Lockee

A radio locked to a few channels, for children, a company or an event. Whoever holds it can step through the channels
you chose, transmit, and set the volume. Your PIN opens the settings.
An app for [Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini), by @michalsiman.

> **Status:** version 1.4 was tested on a real radio and works: **UV5RMINI NRF V0.26 Hardware:V1.0**.

## What is new in 1.4

- **ZONE** in the settings: use all the memories, or only the channels of one of the radio's zones.
- With a zone chosen, **FIRST CH** and **LAST CH** count that zone's channels: 1 is its first.
- The channel number below the name is larger.
- Your PIN and settings from an earlier version are kept. ZONE starts as ALL, so nothing changes until you pick one.

## Needs

- Open-UV5R-Mini system **1.0.26 or newer**.
- For zones: a zone table in the radio, written by the CPS or Codeplug Studio. Without one, LOCKEE works as before.

## Install

1. Open the [Make an app](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#make) page in Chrome or Edge.
2. Use **Open files** to load `lockee.c`, `manifest.json` and `lockee.png` together.
3. Click **Build**, connect the radio, then click **Build and install**.

Install it over the old version. Deleting LOCKEE first also deletes your PIN and settings.

The first time it opens, the radio asks `SET AS HOME?`. Press MENU for yes, so that LOCKEE opens at power-on. Then choose a PIN.

## Keys

| Key | What it does |
| --- | --- |
| `UP` / `DN` | next or previous channel in the range |
| `PTT` | transmits on the channel shown |
| Knob | volume |
| `*`, held | key lock |
| `MENU` | asks for the PIN, then opens the settings |

## Settings

`UP` / `DN` choose a row, `MENU` changes it, `EXIT` locks. They lock by themselves after a minute with no key.

| Row | What it is |
| --- | --- |
| ZONE | ALL, or one of the radio's zones |
| FIRST CH, LAST CH | the range: type the number, three digits or fewer and `MENU` |
| BELOW NAME | under the channel's name: nothing, its number, or your own text |
| LINE 1, LINE 2 | that text |
| CHANGE PIN | a new PIN, typed twice |
| ABOUT | how it works, on the radio |
| RADIO MENU | the radio's own menu; leaving it comes back here, locked |
| LOCK | back to the main screen |

## Using a zone

1. Press `MENU` on the ZONE row. The list shows ALL CHANNELS, then each zone with the number of channels in it.
2. Choose with `UP` / `DN`, or type the zone's number. `MENU` uses it, `EXIT` goes back with nothing changed.
3. The whole zone is now the range. To use only part of it, set FIRST CH and LAST CH.

For example, the zone HILLS holds memories 5, 50, 200 and 301:

| FIRST CH | LAST CH | Channels available |
| --- | --- | --- |
| 001 | 004 | memories 5, 50, 200, 301 |
| 002 | 003 | memories 50, 200 |

- Empty memories in a zone are not counted. Zones with only empty memories are not listed.
- The channel number under the name is also the zone's: memory 50 above shows as `CH 002`.
- A number past the end of the zone is refused with a beep.
- Until you type a LAST CH, the range goes to the zone's end, also when you add channels to the zone later.
- Choosing another zone starts with the whole zone. ALL has its own range, which is kept while a zone is in use.
- LOCKEE does not change the zone set in the radio's menu or in the ZONES app.

### If the zone changes in the CPS

| What happened | What LOCKEE does |
| --- | --- |
| The zone moved in the list | finds it by its name |
| Channels were added, removed or emptied | the numbers count the zone as it is now, so check FIRST CH and LAST CH |
| The zone was renamed or deleted, or the table is damaged | shows **NO ZONE**; choose a zone again in the settings |
| No channel is left in the range | shows **EMPTY** |

LOCKEE never falls back to all the memories by itself.

## Limits

- It guards against fingers only. `EXIT` held at power-on starts the normal screen, and programming over the cable still works.
- With NO ZONE or EMPTY on the screen, the radio stays on the channel it was last on, and PTT still transmits there.
- Going back to version 1.3 loses the PIN and the settings: 1.3 cannot read what 1.4 saved.
- **Forgotten PIN:** hold `EXIT` at power-on, set HOME APP to NORMAL, delete LOCKEE and install it again.
