# Source and license

GPL-3.0-or-later (`LICENSE`).

| File | What it is |
| --- | --- |
| `p25.c`, `c4fm.c`, `tsbk.c`, `voice.c` and their headers | the receiver, from [P25](../p25) 2.3, made smaller to fit |
| `mbe_*`, `mbelib*` | mbelib (ISC, `MBELIB-COPYRIGHT`) |
| `talk.c`, `talk.h` | the sender |
| `alloc.c`, `alloc.h` | the IMBE bit allocation table from OP25's `imbe_vocoder` (GPL-3.0-or-later) |
| `web/main.ts`, `index.html`, `style.css` | the page: P25 framing (layout as p25.rs, MIT, and mbelib describe it) |
| `web/imbe.wasm` | the IMBE voice encoder, built from `encoder/` with `encoder/build.sh` |
| `encoder/` | `imbe_vocoder` by Pavel Yazev, as shipped in [OP25](https://github.com/boatbod/op25) (GPL-3.0-or-later), plus `wasm.cc`, a small entry point for the browser |

Tried on NRF radios. Never tested on NRFB.
