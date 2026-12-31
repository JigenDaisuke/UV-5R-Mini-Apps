// The browser's way into the IMBE voice encoder. SPDX-License-Identifier: GPL-3.0-or-later
#include "imbe_vocoder.h"

static int16_t pcm[160], u[8];
#define EXPORT(n) extern "C" __attribute__((export_name(n)))
EXPORT("pcm") int16_t *pcm_buffer() { return pcm; }        // 160 samples, 8 kHz: 20 ms
EXPORT("encode") int16_t *encode_frame()                   // -> the 8 code words u0..u7
{
	static imbe_vocoder v;
	v.imbe_encode(u, pcm);
	return u;
}
