// The Reed-Solomon codes of P25's six-bit words (TIA-102.BAAA): GF(64) by x^6 + x + 1, the generator's roots a^1, a^2 and on. The call's header
// is (36,20), the encryption's words of a voice unit (24,16). The usual way: syndromes, Berlekamp and Massey, Chien, Forney.
#include "rs64.h"
#ifdef __clang__                                         // not in a hurry: as small as it gets
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)
#endif

static uint8_t s_exp[126], s_log[64];

static uint8_t mul(uint8_t a, uint8_t b) { return a && b ? s_exp[s_log[a] + s_log[b]] : 0; }

int RS64_Fix(uint8_t *w, unsigned n, unsigned check)
{
	uint8_t syn[RS64_MOST], c[RS64_MOST + 1u] = { 1 }, b[RS64_MOST + 1u] = { 1 }, om[RS64_MOST], b0 = 1;
	unsigned len = 0, m = 1, found = 0, any = 0;

	if (!s_exp[0])
		for (unsigned i = 0, v = 1; i < 63u; i++) {
			s_exp[i] = s_exp[i + 63u] = (uint8_t)v;
			s_log[v] = (uint8_t)i;
			v <<= 1;
			if (v & 64u)
				v ^= 0x43u;
		}
	for (unsigned i = 0; i < check; i++) {
		uint8_t v = 0;
		for (unsigned k = 0; k < n; k++)
			v = mul(v, s_exp[i + 1u]) ^ w[k];
		syn[i] = v;
		any |= v;
	}
	if (!any)
		return 0;
	for (unsigned i = 0; i < check; i++) {
		uint8_t d = syn[i], t[RS64_MOST + 1u], g;
		for (unsigned k = 1; k <= len; k++)
			d ^= mul(c[k], syn[i - k]);
		if (!d) {
			m++;
			continue;
		}
		g = mul(d, s_exp[63u - s_log[b0]]);
		for (unsigned k = 0; k <= check; k++)
			t[k] = c[k];
		for (unsigned k = m; k <= check; k++)
			c[k] ^= mul(g, b[k - m]);
		if (2u * len <= i) {
			len = i + 1u - len;
			for (unsigned k = 0; k <= check; k++)
				b[k] = t[k];
			b0 = d;
			m = 1;
		} else
			m++;
	}
	if (2u * len > check)
		return -1;
	for (unsigned i = 0; i < check; i++) {
		om[i] = 0;
		for (unsigned k = 0; k <= i; k++)
			om[i] ^= mul(c[k], syn[i - k]);
	}
	for (unsigned turn = 0; turn < 2u; turn++)               // the places counted first, then put right: all or none
		for (unsigned k = 0; k < n; k++) {
			unsigned inv = (63u - (n - 1u - k)) % 63u;
			uint8_t v = 0, up = 0, dn = 0;
			for (unsigned i = 0; i <= len; i++) {
				uint8_t x = mul(c[i], s_exp[inv * i % 63u]);
				v ^= x;
				if (i & 1u)
					dn ^= x;                             // the derivative, times the place
			}
			if (v)
				continue;
			if (!turn) {
				found++;
				continue;
			}
			for (unsigned i = 0; i < check; i++)
				up ^= mul(om[i], s_exp[inv * i % 63u]);
			if (dn)
				w[k] ^= mul(mul(up, s_exp[inv]), s_exp[63u - s_log[dn]]);
		}
	if (found != len)
		return -1;
	return (int)len;
}

#ifdef __clang__
#pragma clang attribute pop
#endif
