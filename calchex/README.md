# CALC HEX

A programmer's calculator in reverse Polish notation (RPN) for the Baofeng UV-5R Mini running
[Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini). It shows every result in hexadecimal, decimal, octal and
binary at once, and has the logical functions, shifts and rotates. It works like
[CALC RPN](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps/tree/main/calcrpn): the same three level stack, the same keys;
tap a number key for its digit, hold it for a function.

**Version 1.0 tested on a real radio (UV5RMINI NRF V0.26, Hardware:V1.0).** Also tested on a PC and in the project's radio
emulator.

![CALC HEX: the stack, X in the other bases, and the keys](calchex.png)

## Keys

| Key | Tap | Hold (half a second) | After `*` |
| --- | --- | --- | --- |
| `1` | 1 | AND | A |
| `2` | 2 | OR | B |
| `3` | 3 | XOR | C |
| `4` | 4 | NOT | D |
| `5` | 5 | SHL, shift left | E |
| `6` | 6 | SHR, shift right | F |
| `7` | 7 | ASR, shift right and keep the sign | NAND |
| `8` | 8 | ROL, rotate left | NOR |
| `9` | 9 | ROR, rotate right | XNOR |
| `0` | 0 | MOD, the remainder | word size: 32, 16, 8 bits |
| `UP` | + | | X shifted left by one bit |
| `DOWN` | - | | X shifted right by one bit |
| `V/M` | multiply | | |
| `A/B` | divide | | |
| `MENU` | ENTER | | |
| `=` | change sign | next base: HEX, DEC, OCT, BIN | signed / unsigned |
| `#` | swap X and Y | clear everything | |
| `EXIT` | delete a digit, then clear X, then leave | drop X | only takes the `*` back |
| `*` | the next key's other job | the radio's key lock (1 second) | keeps A to F on |
| flashlight | the flashlight | the list of keys | |

The number keys, `=`, `#`, `*` and `EXIT` act when let go, because the app first has to see whether they are being held.
After `*` the bottom of the screen shows what the keys do now.

## Typing A to F

- Tap `*`, then `1` to `6`: `*` `1` is A, `*` `6` is F.
- For several in a row tap `*` twice: `1` to `6` are then A to F until you tap `*` again. `0`, `7`, `8` and `9` stay digits,
  and holding a key is still its function.
- Only in HEX. A digit that the base does not have is refused, `NO 9 IN OCT`.

## The screen

| Part | What |
| --- | --- |
| title bar | the base you type in, and the word size: `HEX 32` |
| Z, Y | the two upper levels of the stack, in that base |
| large number | X |
| the line under it | the last function or an error, and `SIGNED` or `UNSIGNED`, or `CARRY`, `OVERFLOW` or `CUT` |
| the middle | X in the other three bases, binary in groups of four |
| the bottom | what the keys do |

Numbers with more than ten digits are in small digits. In BIN, Y and Z have room for 16 digits; a longer one is shown in
hexadecimal with an `H` after it.

## The stack

It is the one of CALC RPN.

- ENTER copies X up to Y, and Y to Z. What was in Z is lost.
- A function of two numbers works on Y and X: Y - X, Y / X, Y AND X, Y shifted by X bits. The result goes to X, and Z drops
  to Y and also stays in Z.
- NOT, change sign and the shifts by one bit work on X alone.
- Holding EXIT drops X: Y moves down to X, Z to Y, and Z becomes 0.
- A number typed after a result pushes the stack up by itself, so ENTER is only needed between two typed numbers.

## Examples

In HEX unless it says something else:

| To work out | Press | X |
| --- | --- | --- |
| type 5A | `5` `*` `1` | 5A |
| F0 AND 3C | `*` `6` `0` `MENU` `3` `*` `3`, hold `1` | 30 |
| set bit 5 of 41 | `4` `1` `MENU` `2` `0`, hold `2` | 61 |
| 1 shifted left by 12 | `1` `MENU` `*` `3`, hold `5` | 1000 |
| 1234 XOR FF | `1` `2` `3` `4` `MENU` `*` `6` `*` `6`, hold `3` | 12CB |
| (10 + 2) x 4 | `1` `0` `MENU` `2` `UP` `4` `V/M` | 48 |
| -5 as bits | `5` `=` | FFFFFFFB |
| twice 10 | `1` `0` `*` `UP` | 20 |
| decimal 255 in hex | hold `=` for DEC, `2` `5` `5` | 255, and FF in the line HEX |

## Shifts and rotates

| Function | What comes in |
| --- | --- |
| SHL | zeros from the right |
| SHR | zeros from the left, also for a negative number |
| ASR | copies of the top bit from the left, also when unsigned |
| ROL, ROR | the bits that leave at the other end |

- `CARRY` is shown when the last bit that left was a 1.
- Shifted by the word size or more, nothing is left (ASR: only copies of the top bit). Rotates go round.
- The number of bits is X in the base on the screen: in HEX, `1` `0` is 16.
- A negative number of bits is refused, `COUNT BELOW 0`.

## Word size and sign

### Changing the word size with `*` `0`

1. Tap `*` and let go. The bottom of the screen changes and shows `0SIZE`.
2. Tap `0`. The word goes to the next size: 32, 16, 8, and then 32 again.

The title bar shows the new size, `HEX 16`, and the line under the large number says `16 BITS`. Tap both keys again for each
further step, because `*` counts for one key only:

| From | To 32 bits | To 16 bits | To 8 bits |
| --- | --- | --- | --- |
| 32 bits | | `*` `0` | `*` `0` `*` `0` |
| 16 bits | `*` `0` `*` `0` | | `*` `0` |
| 8 bits | `*` `0` | `*` `0` `*` `0` | |

- Tap the `0`; holding it is MOD.
- It works in every base. If A to F are kept on (the bottom shows `*123`), tap `*` once to turn that off first.
- To change your mind after `*`, tap `EXIT`.
- The app starts with 32 bits the first time, and then with the size you used last.

### Changing between signed and unsigned with `*` `=`

1. Tap `*` and let go. The bottom of the screen shows what you would change to, `=UNSIGN` or `=SIGNED`.
2. Tap `=`. The line under the large number says `UNSIGNED` or `SIGNED`.

The same two keys change it back. The bits stay the same, only what they mean in decimal changes. In 32 bits:

| HEX | DEC, signed | DEC, unsigned |
| --- | --- | --- |
| FFFFFFFB | -5 | 4294967291 |
| 7FFFFFFF | 2147483647 | 2147483647 |

- Tap the `=`; holding it changes the base.
- If A to F are kept on (the bottom shows `*123`), tap `*` once to turn that off first. Otherwise `=` changes the sign of X.
- To change your mind after `*`, tap `EXIT`.
- The app starts signed the first time, and then with what you used last.

### What it does to the numbers

- The word has 8, 16 or 32 bits; results are cut to it.
- `OVERFLOW` is shown when the result of +, -, multiply, divide or change sign did not fit in the word, signed or unsigned as
  chosen. X then has the lowest bits, as in a processor.
- Signed is two's complement, and only decimal shows the minus sign. Changing between signed and unsigned leaves the bits as
  they are.
- Another word size changes the whole stack. A signed number keeps its sign in a larger word. `CUT` is shown when a number on
  the stack did not fit in the smaller one. Going on to the next size right away starts from the numbers before, so 32, 16, 8
  and back to 32 loses nothing; after any other calculation or digit what was cut is gone.
- Division drops the remainder, toward zero. MOD has the sign of Y, as in C: -7 MOD 3 is -1.
- `DIVIDE BY 0` and `COUNT BELOW 0` leave the stack as it was. A digit for which the word has no room is refused, `TOO LARGE`.

The base, the word size and signed or unsigned are kept when the app closes and when the radio is switched off. They are
written when you leave the app, or ten seconds after a change. The stack is not kept.

## Different from CALC RPN

- `*` is not the decimal point, because there are only whole numbers.
- Tapping a number key twice is just two digits: there are no decimals to fix.
- Holding `=` changes the base instead of degrees and radians.

## Install

It needs system 1.0.22 or newer.

1. Open [Make an app](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#make) in Chrome or Edge.
2. Load `calchex.c` with **Open files**.
3. Connect the radio, read the note on the page, and click **Build and install**.
4. Press MENU on the radio. It restarts, and CALC HEX is in **MENU > APPS**.

## Versions

| Version | What |
| --- | --- |
| 1.0 | the first one |

## Files

| File | What |
| --- | --- |
| `calchex.c` | the app |
| `manifest.json` | its name, version and description for the Apps page |
| `calchex.png` | the picture on its card |
| `calchex-screens.png` | more screens, from the radio emulator |

The app takes 6,108 bytes.

When you change the app, raise the version in both `calchex.c` (`APP_VERSION`) and `manifest.json`.

## Credit and licence

Made from CALC RPN of [UV-5R-Mini-Apps](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps), and under the same
[licence](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps/blob/main/LICENSE.md): MIT with the Commons Clause.
