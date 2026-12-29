# CALC RPN

A scientific calculator in reverse Polish notation (RPN) for the Baofeng UV-5R Mini running
[Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini). It has a three level stack; tap a number key for its
digit, hold it for a function.

**Version 1.0 tested on a real radio (UV5RMINI NRF V0.26, Hardware:V1.0).** Also tested on a PC and in the project's radio
emulator. New in 1.1, the kept FIX setting, so far only there.

![CALC RPN: the stack, and the functions of the held keys](calcrpn.png)

## Keys

| Key | Tap | Hold (half a second) |
| --- | --- | --- |
| `1` | 1 | SIN |
| `2` | 2 | COS |
| `3` | 3 | TAN |
| `4` | 4 | ASIN |
| `5` | 5 | ACOS |
| `6` | 6 | ATAN |
| `7` | 7 | X squared |
| `8` | 8 | square root |
| `9` | 9 | 1/X |
| `0` | 0 | PI |
| `UP` | + | |
| `DOWN` | - | |
| `V/M` | multiply | |
| `A/B` | divide | |
| `MENU` | ENTER | |
| `*` | decimal point | the radio's key lock (1 second) |
| `=` | change sign | degrees / radians |
| `#` | swap X and Y | clear everything |
| `EXIT` | delete a digit, then clear X, then leave | drop X |
| flashlight | the flashlight | the list of keys |

The number keys, `=`, `#` and `EXIT` act when let go, because the app first has to see whether they are being held.

## Fixed decimals (FIX)

Tap a number key twice, quickly, to set how many decimals are shown: `2` `2` is FIX 2, `0` `0` is FIX 0, up to FIX 9.
Tap the same one twice again to turn it off. The title bar shows the setting, `F2` for FIX 2.

- The digits show for a moment as if they were typed. If no other key follows for 0.7 seconds they are taken away again, the
  stack is as it was, and FIX is set. If another key does follow, they were a number.
- Only the first two digits of a new number count, with less than 0.3 seconds from one press to the next. To type a number
  that is just a doubled digit, such as 55, tap a little slower or go straight on to the next key.
- FIX changes only what is shown; the sums still use every digit. The number being typed is shown as typed.
- A number too large for ten digits, or so small that it would show as zero, has an exponent: 0.001 in FIX 2 is `1.00E-3`.
- When there is no room for all the decimals in the large number, the line under it has more of them.
- The setting is kept when the app closes and when the radio is switched off, FIX turned off too. It is written when you
  leave the app, or ten seconds after a change. A system without storage for apps starts with FIX off each time.

## The stack

| Level | On the screen |
| --- | --- |
| Z | the top line |
| Y | the second line |
| X | the large number; what you type goes here, and the functions work on it |

- ENTER copies X up to Y, and Y to Z. What was in Z is lost.
- `+`, `-`, multiply and divide work on Y and X: Y - X, Y / X. The result goes to X, and Z drops to Y and also stays in Z.
- Holding EXIT drops X: Y moves down to X, Z to Y, and Z becomes 0. Three drops empty the stack. A number being typed is
  dropped the same way.
- A number typed after a result pushes the stack up by itself, so ENTER is only needed between two typed numbers.

## Examples

| To work out | Press |
| --- | --- |
| 3 + 4 | `3` `MENU` `4` `UP` |
| (1 + 2) x 4 | `1` `MENU` `2` `UP` `4` `V/M` |
| 10 / 4 | `1` `0` `MENU` `4` `A/B` |
| sin 30 degrees | `3` `0`, hold `1` |
| square root of 2 | `2`, hold `8` |
| 2 x PI | hold `0`, `2` `V/M` |
| show two decimals | `2` `2`, quickly |

## Numbers

- Up to ten digits can be typed, and ten are shown unless FIX is on. If the large number had to be shortened, the ten digit one is under it.
- Very large and very small results are shown with an exponent, such as `1.5E-12`. The largest is just under 1E100; anything
  smaller than 1E-99 becomes 0. An exponent cannot be typed.
- The angle is in degrees when the app opens; the title bar shows `DEG` or `RAD`.
- An angle can be up to 1E12 degrees or 1E6 radians.
- When something cannot be done (`DIVIDE BY 0`, `ROOT OF MINUS`, `ONLY -1 TO 1`, `NO TANGENT`, `ANGLE TOO LARGE`,
  `OVERFLOW`) the reason is shown in red and the stack stays as it was.
- The stack is not kept when the app closes; the FIX setting is.

## Install

It needs system 1.0.22 or newer.

1. Open [Make an app](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#make) in Chrome or Edge.
2. Load `calcrpn.c` with **Open files**.
3. Connect the radio, read the note on the page, and click **Build and install**.
4. Press MENU on the radio. It restarts, and CALC RPN is in **MENU > APPS**.

## Versions

| Version | What |
| --- | --- |
| 1.1 | the FIX setting is kept |
| 1.0 | the first one |

## Files

| File | What |
| --- | --- |
| `calcrpn.c` | the app |
| `manifest.json` | its name, version and description for the Apps page |
| `calcrpn.png` | the picture on its card |
| `calcrpn-screens.png` | more screens, from the radio emulator |

The radio's compiler (Clang for the pi32v2) has double precision arithmetic but no math library, so the square root, the
trigonometry and the number formatting are in `calcrpn.c`. The app takes 10,420 bytes.

When you change the app, raise the version in both `calcrpn.c` (`APP_VERSION`) and `manifest.json`.
