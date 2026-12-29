#ifdef __clang__
#pragma clang attribute push (__attribute__((target("arch=r3"))), apply_to = function)   /* the chip's float unit */
#endif
/* Open-UV5R-Mini: an SBC decoder (sbcdec.h). Written from the A2DP specification, appendix B. */
#include "sbcdec.h"
#include "sbcdec_tables.h"

static const int8_t OFFSET8[4][8] = {
	{ -2, 0, 0, 0, 0, 0, 0, 1 }, { -3, 0, 0, 0, 0, 0, 1, 2 }, { -4, 0, 0, 0, 0, 0, 1, 2 }, { -4, 0, 0, 0, 0, 0, 1, 2 },
};

unsigned SBCD_Size(const uint8_t *d, unsigned n)
{
	unsigned blocks, mode, pool, bits;

	if (n < 4u || d[0] != 0x9Cu || !(d[1] & 1u))
		return 0;
	blocks = 4u * ((d[1] >> 4 & 3u) + 1u);
	mode = d[1] >> 2 & 3u;               /* mono, dual channel, stereo, joint stereo */
	pool = d[2];
	if (pool < 2u || pool > (mode < 2u ? 128u : 250u))
		return 0;
	bits = blocks * pool * (mode == 1u ? 2u : 1u) + (mode == 3u ? 8u : 0u);
	return 4u + (mode ? 8u : 4u) + (bits + 7u) / 8u;
}

unsigned SBCD_Rate(const uint8_t *d)
{
	static const uint16_t R[4] = { 16000, 32000, 44100, 48000 };

	return R[d[1] >> 6];
}

static uint8_t crc_bits(uint8_t crc, unsigned v, unsigned n)
{
	while (n--) {
		uint8_t top = crc >> 7;

		crc = (uint8_t)(crc << 1);
		if (top ^ (v >> n & 1u))
			crc ^= 0x1D;
	}
	return crc;
}

/* how many bits each subband has: for one channel, or for two that share the pool */
static void allocate(uint8_t bits[2][8], const uint8_t sf[2][8], unsigned from, unsigned to, unsigned freq, bool snr, int pool)
{
	int8_t need[2][8];
	int max = -99, count = 0, slice = 0, at;

	for (unsigned c = from; c < to; c++)
		for (unsigned s = 0; s < 8u; s++) {
			int v = sf[c][s];

			if (!snr) {
				if (!v)
					v = -5;
				else {
					v -= OFFSET8[freq][s];
					if (v > 0)
						v /= 2;
				}
			}
			need[c][s] = (int8_t)v;
			if (v > max)
				max = v;
		}
	at = max + 1;
	do {
		at--;
		count += slice;
		slice = 0;
		for (unsigned c = from; c < to; c++)
			for (unsigned s = 0; s < 8u; s++) {
				if (need[c][s] > at + 1 && need[c][s] < at + 16)
					slice++;
				else if (need[c][s] == at + 1)
					slice += 2;
			}
	} while (count + slice < pool);
	if (count + slice == pool) {
		count += slice;
		at--;
	}
	for (unsigned c = from; c < to; c++)
		for (unsigned s = 0; s < 8u; s++) {
			int v = need[c][s] < at + 2 ? 0 : need[c][s] - at;

			bits[c][s] = (uint8_t)(v > 16 ? 16 : v);
		}
	for (unsigned s = 0; s < 8u && count < pool; s++)
		for (unsigned c = from; c < to && count < pool; c++) {
			if (bits[c][s] >= 2u && bits[c][s] < 16u) {
				bits[c][s]++;
				count++;
			} else if (need[c][s] == at + 1 && pool > count + 1) {
				bits[c][s] = 2;
				count += 2;
			}
		}
	for (unsigned s = 0; s < 8u && count < pool; s++)
		for (unsigned c = from; c < to && count < pool; c++)
			if (bits[c][s] < 16u) {
				bits[c][s]++;
				count++;
			}
}

/* one block: 8 subband samples in, 8 samples out */
static void synth(SbcDec_t *s, const float *sb, int16_t *out)
{
	float *v;

	s->pos = (uint8_t)(s->pos ? s->pos - 1u : 9u);
	v = s->v + 16u * s->pos;
	for (unsigned i = 0; i < 16u; i++) {
		/* cos((k + 1/2)(i + 4) pi / 8): the analysis table holds cos((k + 1/2)(i - 3) pi / 8), so column i + 7, and past its end
		 * minus the column 16 before it. */
		float a = 0.0f;
		unsigned col = i + 7u;
		bool neg = col > 15u;

		if (neg)
			col -= 16u;
		for (unsigned k = 0; k < 8u; k++)
			a += SBC_COS[k][col] * sb[k];
		v[i] = v[i + 160u] = neg ? -a : a;
	}
	for (unsigned j = 0; j < 8u; j++) {
		float y = 0.0f;

		for (unsigned i = 0; i < 5u; i++)
			y += v[32u * i + j] * SBC_D[16u * i + j] + v[32u * i + 24u + j] * SBC_D[16u * i + 8u + j];
		out[j] = (int16_t)(y > 32767.0f ? 32767.0f : y < -32768.0f ? -32768.0f : y);
	}
}

unsigned SBCD_Decode(SbcDec_t *st, const uint8_t *d, unsigned n, int16_t *out)
{
	unsigned size = SBCD_Size(d, n), blocks, mode, ch, freq, pos = 32, join = 0;
	uint8_t sf[2][8], bits[2][8], crc;

	if (!size || size > n)
		return 0;
	freq = d[1] >> 6;
	blocks = 4u * ((d[1] >> 4 & 3u) + 1u);
	mode = d[1] >> 2 & 3u;
	ch = mode ? 2u : 1u;
	crc = crc_bits(crc_bits(0x0F, d[1], 8), d[2], 8);
	if (mode == 3u) {
		join = d[4];
		crc = crc_bits(crc, join, 8);
		pos = 40;
	}
	for (unsigned c = 0; c < ch; c++)
		for (unsigned s = 0; s < 8u; s++, pos += 4u) {
			sf[c][s] = d[pos >> 3] >> (4u - (pos & 4u)) & 15u;
			crc = crc_bits(crc, sf[c][s], 4);
		}
	if (crc != d[3])
		return 0;
	if (mode < 2u)
		for (unsigned c = 0; c < ch; c++)
			allocate(bits, sf, c, c + 1u, freq, d[1] & 2u, d[2]);
	else
		allocate(bits, sf, 0, 2, freq, d[1] & 2u, d[2]);
	for (unsigned b = 0; b < blocks; b++) {
		float sb[8];

		for (unsigned c = 0; c < ch; c++)
			for (unsigned s = 0; s < 8u; s++) {
				unsigned nb = bits[c][s], q = 0;
				float v = 0.0f;

				if (nb) {
					for (unsigned got = 0; got < nb;) {
						unsigned room = 8u - (pos & 7u), k = nb - got < room ? nb - got : room;

						q = q << k | (d[pos >> 3] >> (room - k) & ((1u << k) - 1u));
						got += k;
						pos += k;
					}
					v = (float)(2u << sf[c][s]) * (((float)q * 2.0f + 1.0f) / (float)((1u << nb) - 1u) - 1.0f);
				}
				/* both channels as one: half of each. Joined, the first is that half sum already and the second the difference */
				if (!c)
					sb[s] = ch == 1u || (join & 0x80u >> s) ? v : 0.5f * v;
				else if (!(join & 0x80u >> s))
					sb[s] += 0.5f * v;
			}
		synth(st, sb, out + 8u * b);
	}
	return 8u * blocks;
}
#ifdef __clang__
#pragma clang attribute pop
#endif
