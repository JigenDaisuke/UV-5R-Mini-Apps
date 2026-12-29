# REVERSI

A Reversi app for the Baofeng UV-5R Mini running
[Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini). You play white on an 8 x 8 board. The radio plays
black and moves first.

![A REVERSI game in progress, drawn on a PC](reversi.png)

**Status:** version 1.0 was tested on a real radio and works: UV5RMINI NRF V0.26 Hardware:V1.0.

## Files

| File | What it is |
| --- | --- |
| `reversi.c` | The whole app |
| `manifest.json` | Name, version, category and description for the Apps page. Keep it next to `reversi.c` |
| `reversi.png` | A game in progress |
| `reversi_screens.png` | Start, mid-game and game over |
| `README.md` | This file |

## Install

You need a radio that already runs Open-UV5R-Mini, and Chrome or Edge on a computer.

1. Open [Make an app](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#make).
2. Press **Open files** and choose `reversi.c`.
3. Press **Build**.
4. Connect the radio by cable or Bluetooth.
5. Read the note, tick it and press **Build and install**.
6. Press MENU on the radio. After it restarts, open MENU → APPS → REVERSI.

To remove the app, hold EXIT on it in the radio's app menu, or delete it on the web page.

The firmware is experimental. Read its
[testing and recovery notes](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/blob/main/docs/TESTING.md) before you
flash anything.

## Play

1. The radio places the first black disc.
2. Move the yellow frame to a square with a dot.
3. Press MENU or 5 to place your disc.

A move must trap one or more of the radio's discs in a straight line between your new disc and another of yours.
The line can run across, down or diagonally. Trapped discs change color. A player with no legal move passes. The game
ends when neither player can move, and the player with more discs wins.

## Keys

| Key | Action |
| --- | --- |
| 2 / 8 | Up / down |
| 4 / 6 | Left / right |
| UP / DOWN | Previous / next legal move |
| MENU or 5 | Place a disc |
| 0 | New game. During a game, press twice within 3 seconds |
| V/M | Change mode. The board is kept |
| A/B | Swap colors with the radio for this game. A new game makes you white again |
| EXIT | Leave the app |

Hold the flashlight key to see the key help on the radio.

## Modes

| Mode | How it plays |
| --- | --- |
| EASY | The radio looks one move ahead, with some randomness |
| NORMAL | The radio looks three moves ahead. This is the starting mode |
| HARD | The radio looks up to six moves ahead, and up to the end of the game when 8 or fewer squares are empty |
| 2 PLAYER | Two people take turns on one radio. Black moves first |

A long search stops after a fixed number of positions and uses the last completed depth. The keys keep working
while the radio thinks.

## Screen

![Start, mid-game and game over, drawn on a PC](reversi_screens.png)

| Item | Meaning |
| --- | --- |
| `B2 W2` | Black and white discs on the board |
| Yellow frame | Cursor |
| Small dot | Legal move |
| Red mark | Last disc placed |
| `YOU:W D3 NORMAL` | Your color, the cursor's square and the mode |
| `THINKING` | The radio is choosing a move |
| `B PASSES` / `W PASSES` | That color had no legal move |

Columns are A to H from left to right. Rows are 1 to 8 from top to bottom.

## Saved game

The app keeps the board, mode and colors when you leave it, on systems with app storage.

## Testing

| Check on a PC | Result |
| --- | --- |
| Move counts from the start position, depth 1 to 8 | Match the known values |
| 100 games against random moves | EASY won 85, NORMAL 98, HARD 100 |
| Keys, and save and load with a stand-in storage | Passed |
| Drawing outside the 128 x 128 screen | None |

On a radio: version 1.0 works on a UV5RMINI NRF V0.26 Hardware:V1.0.
