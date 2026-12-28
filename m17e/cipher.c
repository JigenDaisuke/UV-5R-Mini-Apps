// The same file in every app with -E in its name. The ciphers of P25 (TIA-102.AAAD) and NXDN whose descriptions are public, as the key stream that is laid over a call's voice. Each makes the same 213
// bytes for a superframe (two voice units) from the key and the call's message indicator (MI):
//   ADP      RC4, the key's 5 bytes and 8 of the MI; its first 256 bytes are not used
//   DES      FIPS 46-3 in output feedback, from 8 bytes of the MI; its first block is not used. 3DES the same with two or three keys
//   SCR15    a register of 15 bits that starts as the key: x^15 + x^14 + 1, its lowest bit out. No indicator
//   DMR      its indicator has 32 bits. RC4 takes them behind the key; DES and AES make them longer with x^32 + x^22 + x^2 + x + 1. A voice frame
//            has 7 bytes of the stream, of which 49 bits count. BASIC: one of 255 numbers, each a pattern of 16 bits that every frame gets alike.
//            40, 128 and 256 BIT: the key itself, over and over
//   M17      SCR8, SCR16, SCR24: registers that run on from the call's start; AES in counter mode: the call's 14 bytes and the frame's number
//   AES      FIPS 197 in output feedback, from the MI made longer by its own shift register; its first block is not used
// Our own code from those descriptions; tests/p25e_host.py of the firmware checks it against OpenSSL's.
#include "cipher.h"
#ifdef __clang__                                             // a superframe's in some ms is soon enough: as small as it gets
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)
#endif

#if C_AES
static const uint8_t SBOX[256] = {
	0x63, 0x7C, 0x77, 0x7B, 0xF2, 0x6B, 0x6F, 0xC5, 0x30, 0x01, 0x67, 0x2B, 0xFE, 0xD7, 0xAB, 0x76,
	0xCA, 0x82, 0xC9, 0x7D, 0xFA, 0x59, 0x47, 0xF0, 0xAD, 0xD4, 0xA2, 0xAF, 0x9C, 0xA4, 0x72, 0xC0,
	0xB7, 0xFD, 0x93, 0x26, 0x36, 0x3F, 0xF7, 0xCC, 0x34, 0xA5, 0xE5, 0xF1, 0x71, 0xD8, 0x31, 0x15,
	0x04, 0xC7, 0x23, 0xC3, 0x18, 0x96, 0x05, 0x9A, 0x07, 0x12, 0x80, 0xE2, 0xEB, 0x27, 0xB2, 0x75,
	0x09, 0x83, 0x2C, 0x1A, 0x1B, 0x6E, 0x5A, 0xA0, 0x52, 0x3B, 0xD6, 0xB3, 0x29, 0xE3, 0x2F, 0x84,
	0x53, 0xD1, 0x00, 0xED, 0x20, 0xFC, 0xB1, 0x5B, 0x6A, 0xCB, 0xBE, 0x39, 0x4A, 0x4C, 0x58, 0xCF,
	0xD0, 0xEF, 0xAA, 0xFB, 0x43, 0x4D, 0x33, 0x85, 0x45, 0xF9, 0x02, 0x7F, 0x50, 0x3C, 0x9F, 0xA8,
	0x51, 0xA3, 0x40, 0x8F, 0x92, 0x9D, 0x38, 0xF5, 0xBC, 0xB6, 0xDA, 0x21, 0x10, 0xFF, 0xF3, 0xD2,
	0xCD, 0x0C, 0x13, 0xEC, 0x5F, 0x97, 0x44, 0x17, 0xC4, 0xA7, 0x7E, 0x3D, 0x64, 0x5D, 0x19, 0x73,
	0x60, 0x81, 0x4F, 0xDC, 0x22, 0x2A, 0x90, 0x88, 0x46, 0xEE, 0xB8, 0x14, 0xDE, 0x5E, 0x0B, 0xDB,
	0xE0, 0x32, 0x3A, 0x0A, 0x49, 0x06, 0x24, 0x5C, 0xC2, 0xD3, 0xAC, 0x62, 0x91, 0x95, 0xE4, 0x79,
	0xE7, 0xC8, 0x37, 0x6D, 0x8D, 0xD5, 0x4E, 0xA9, 0x6C, 0x56, 0xF4, 0xEA, 0x65, 0x7A, 0xAE, 0x08,
	0xBA, 0x78, 0x25, 0x2E, 0x1C, 0xA6, 0xB4, 0xC6, 0xE8, 0xDD, 0x74, 0x1F, 0x4B, 0xBD, 0x8B, 0x8A,
	0x70, 0x3E, 0xB5, 0x66, 0x48, 0x03, 0xF6, 0x0E, 0x61, 0x35, 0x57, 0xB9, 0x86, 0xC1, 0x1D, 0x9E,
	0xE1, 0xF8, 0x98, 0x11, 0x69, 0xD9, 0x8E, 0x94, 0x9B, 0x1E, 0x87, 0xE9, 0xCE, 0x55, 0x28, 0xDF,
	0x8C, 0xA1, 0x89, 0x0D, 0xBF, 0xE6, 0x42, 0x68, 0x41, 0x99, 0x2D, 0x0F, 0xB0, 0x54, 0xBB, 0x16
};

// ---- AES, enciphering only ----
static uint8_t x2(uint8_t a) { return (uint8_t)(a << 1 ^ (a & 0x80u ? 0x1Bu : 0u)); }

static void aes_keys(const uint8_t *key, unsigned nk, uint8_t w[240])
{
	uint8_t rc = 1;

	for (unsigned i = 0; i < 4u * nk; i++)
		w[i] = key[i];
	for (unsigned i = nk; i < 4u * (nk + 7u); i++) {
		uint8_t t[4];
		for (unsigned j = 0; j < 4u; j++)
			t[j] = w[4u * i - 4u + j];
		if (i % nk == 0u) {
			uint8_t f = t[0];
			t[0] = SBOX[t[1]] ^ rc;
			t[1] = SBOX[t[2]];
			t[2] = SBOX[t[3]];
			t[3] = SBOX[f];
			rc = x2(rc);
		} else if (nk > 6u && i % nk == 4u)
			for (unsigned j = 0; j < 4u; j++)
				t[j] = SBOX[t[j]];
		for (unsigned j = 0; j < 4u; j++)
			w[4u * i + j] = w[4u * (i - nk) + j] ^ t[j];
	}
}

static void aes_block(const uint8_t w[240], unsigned rounds, uint8_t b[16])
{
	uint8_t t[16];

	for (unsigned i = 0; i < 16u; i++)
		b[i] ^= w[i];
	for (unsigned r = 1; r <= rounds; r++) {
		for (unsigned i = 0; i < 16u; i++)               // the bytes changed, the rows shifted
			t[i] = SBOX[b[(i + 4u * (i & 3u)) & 15u]];
		for (unsigned c = 0; c < 16u; c += 4u) {
			uint8_t all = t[c] ^ t[c + 1u] ^ t[c + 2u] ^ t[c + 3u];
			for (unsigned j = 0; j < 4u; j++) {
				uint8_t v = t[c + j];
				if (r < rounds)
					v ^= all ^ x2(t[c + j] ^ t[c + ((j + 1u) & 3u)]);
				b[c + j] = v ^ w[16u * r + c + j];
			}
		}
	}
}

#endif

#if C_DES
// ---- DES. Bit 1 of the tables is the highest, as in the standard ----
static const uint8_t PC1[56] = { 57, 49, 41, 33, 25, 17, 9, 1, 58, 50, 42, 34, 26, 18, 10, 2, 59, 51, 43, 35, 27, 19, 11, 3, 60, 52, 44, 36,
	63, 55, 47, 39, 31, 23, 15, 7, 62, 54, 46, 38, 30, 22, 14, 6, 61, 53, 45, 37, 29, 21, 13, 5, 28, 20, 12, 4 };
static const uint8_t PC2[48] = { 14, 17, 11, 24, 1, 5, 3, 28, 15, 6, 21, 10, 23, 19, 12, 4, 26, 8, 16, 7, 27, 20, 13, 2,
	41, 52, 31, 37, 47, 55, 30, 40, 51, 45, 33, 48, 44, 49, 39, 56, 34, 53, 46, 42, 50, 36, 29, 32 };
static const uint8_t PBOX[32] = { 16, 7, 20, 21, 29, 12, 28, 17, 1, 15, 23, 26, 5, 18, 31, 10, 2, 8, 24, 14, 32, 27, 3, 9, 19, 13, 30, 6, 22, 11, 4, 25 };
static const uint8_t DSBOX[8][64] = {
	{ 14, 4, 13, 1, 2, 15, 11, 8, 3, 10, 6, 12, 5, 9, 0, 7, 0, 15, 7, 4, 14, 2, 13, 1, 10, 6, 12, 11, 9, 5, 3, 8,
	  4, 1, 14, 8, 13, 6, 2, 11, 15, 12, 9, 7, 3, 10, 5, 0, 15, 12, 8, 2, 4, 9, 1, 7, 5, 11, 3, 14, 10, 0, 6, 13 },
	{ 15, 1, 8, 14, 6, 11, 3, 4, 9, 7, 2, 13, 12, 0, 5, 10, 3, 13, 4, 7, 15, 2, 8, 14, 12, 0, 1, 10, 6, 9, 11, 5,
	  0, 14, 7, 11, 10, 4, 13, 1, 5, 8, 12, 6, 9, 3, 2, 15, 13, 8, 10, 1, 3, 15, 4, 2, 11, 6, 7, 12, 0, 5, 14, 9 },
	{ 10, 0, 9, 14, 6, 3, 15, 5, 1, 13, 12, 7, 11, 4, 2, 8, 13, 7, 0, 9, 3, 4, 6, 10, 2, 8, 5, 14, 12, 11, 15, 1,
	  13, 6, 4, 9, 8, 15, 3, 0, 11, 1, 2, 12, 5, 10, 14, 7, 1, 10, 13, 0, 6, 9, 8, 7, 4, 15, 14, 3, 11, 5, 2, 12 },
	{ 7, 13, 14, 3, 0, 6, 9, 10, 1, 2, 8, 5, 11, 12, 4, 15, 13, 8, 11, 5, 6, 15, 0, 3, 4, 7, 2, 12, 1, 10, 14, 9,
	  10, 6, 9, 0, 12, 11, 7, 13, 15, 1, 3, 14, 5, 2, 8, 4, 3, 15, 0, 6, 10, 1, 13, 8, 9, 4, 5, 11, 12, 7, 2, 14 },
	{ 2, 12, 4, 1, 7, 10, 11, 6, 8, 5, 3, 15, 13, 0, 14, 9, 14, 11, 2, 12, 4, 7, 13, 1, 5, 0, 15, 10, 3, 9, 8, 6,
	  4, 2, 1, 11, 10, 13, 7, 8, 15, 9, 12, 5, 6, 3, 0, 14, 11, 8, 12, 7, 1, 14, 2, 13, 6, 15, 0, 9, 10, 4, 5, 3 },
	{ 12, 1, 10, 15, 9, 2, 6, 8, 0, 13, 3, 4, 14, 7, 5, 11, 10, 15, 4, 2, 7, 12, 9, 5, 6, 1, 13, 14, 0, 11, 3, 8,
	  9, 14, 15, 5, 2, 8, 12, 3, 7, 0, 4, 10, 1, 13, 11, 6, 4, 3, 2, 12, 9, 5, 15, 10, 11, 14, 1, 7, 6, 0, 8, 13 },
	{ 4, 11, 2, 14, 15, 0, 8, 13, 3, 12, 9, 7, 5, 10, 6, 1, 13, 0, 11, 7, 4, 9, 1, 10, 14, 3, 5, 12, 2, 15, 8, 6,
	  1, 4, 11, 13, 12, 3, 7, 14, 10, 15, 6, 8, 0, 5, 9, 2, 6, 11, 13, 8, 1, 4, 10, 7, 9, 5, 0, 15, 14, 2, 3, 12 },
	{ 13, 2, 8, 4, 6, 15, 11, 1, 10, 9, 3, 14, 5, 0, 12, 7, 1, 15, 13, 8, 10, 3, 7, 4, 12, 5, 6, 11, 0, 14, 9, 2,
	  7, 11, 4, 1, 9, 12, 14, 2, 0, 6, 10, 13, 15, 3, 5, 8, 2, 1, 14, 7, 4, 10, 8, 13, 15, 12, 9, 0, 3, 5, 6, 11 } };

static void des_keys(const uint8_t key[8], uint8_t sub[16][8])   // eight groups of six bits a round
{
	static const uint16_t ONE = 0x8103u;                     // the rounds that turn by one: 1, 2, 9, 16
	uint32_t c = 0, d = 0;

	for (unsigned i = 0; i < 28u; i++) {
		unsigned a = PC1[i] - 1u, b = PC1[i + 28u] - 1u;
		c = c << 1 | (key[a >> 3] >> (7u - (a & 7u)) & 1u);
		d = d << 1 | (key[b >> 3] >> (7u - (b & 7u)) & 1u);
	}
	for (unsigned r = 0; r < 16u; r++) {
		for (unsigned n = ONE >> r & 1u ? 1u : 2u; n; n--) {
			c = (c << 1 | c >> 27) & 0x0FFFFFFFu;
			d = (d << 1 | d >> 27) & 0x0FFFFFFFu;
		}
		for (unsigned g = 0; g < 8u; g++) {
			unsigned v = 0;
			for (unsigned j = 0; j < 6u; j++) {
				unsigned p = PC2[6u * g + j];
				v = v << 1 | (p <= 28u ? c >> (28u - p) & 1u : d >> (56u - p) & 1u);
			}
			sub[r][g] = (uint8_t)v;
		}
	}
}

static void des_block(uint8_t sub[16][8], uint8_t b[8], bool back)
{
	uint32_t l = 0, r = 0;

	for (unsigned i = 0; i < 32u; i++) {                     // the first permutation: a column of the block's bytes at a time
		unsigned by = 7u - (i & 7u), row = i >> 3;
		l = l << 1 | (b[by] >> (6u - 2u * row) & 1u);
		r = r << 1 | (b[by] >> (7u - 2u * row) & 1u);
	}
	for (unsigned n = 0; n < 16u; n++) {
		const uint8_t *k = sub[back ? 15u - n : n];
		uint32_t f = 0, p = 0;
		for (unsigned g = 0; g < 8u; g++) {
			unsigned sh = 4u * g + 31u, six = 0;             // six bits, one before the group's four to one after
			for (unsigned j = 0; j < 6u; j++)
				six = six << 1 | (r >> (31u - ((sh + j) & 31u)) & 1u);
			six ^= k[g];
			f = f << 4 | DSBOX[g][(six & 0x20u) | (six & 1u) << 4 | (six >> 1 & 15u)];
		}
		for (unsigned i = 0; i < 32u; i++)
			p = p << 1 | (f >> (32u - PBOX[i]) & 1u);
		p ^= l;
		l = r;
		r = p;
	}
	for (unsigned i = 0; i < 8u; i++)
		b[i] = 0;
	for (unsigned i = 0; i < 32u; i++) {                     // the first permutation undone, the halves changed over
		unsigned by = 7u - (i & 7u), row = i >> 3;
		b[by] |= (uint8_t)((r >> (31u - i) & 1u) << (6u - 2u * row) | (l >> (31u - i) & 1u) << (7u - 2u * row));
	}
}

#endif

// ---- the message indicator ----
#if !C_DMR && !C_M17
void CIPH_Step(uint8_t mi[9], bool back)                     // 64 steps of x^64 + x^62 + x^46 + x^38 + x^27 + x^15 + 1: the next superframe's
{
	uint64_t v = 0;

	for (unsigned i = 0; i < 8u; i++)
		v = v << 8 | mi[i];
	for (unsigned i = 0; i < 64u; i++)
		if (!back)
			v = v << 1 | ((v >> 63 ^ v >> 61 ^ v >> 45 ^ v >> 37 ^ v >> 26 ^ v >> 14) & 1u);
		else {
			uint64_t o = v >> 1;                             // all but its highest bit, which made the lowest one of v
			v = o | ((v ^ o >> 61 ^ o >> 45 ^ o >> 37 ^ o >> 26 ^ o >> 14) & 1u) << 63;
		}
	for (unsigned i = 0; i < 8u; i++)
		mi[i] = (uint8_t)(v >> (56u - 8u * i));
	mi[8] = 0;
}
#endif
#if C_DMR
static uint32_t step4(uint32_t v, unsigned n, bool rc4)      // n steps
{
	while (n--)
		v = v << 1 | ((rc4 ? v >> 31 ^ v >> 3 ^ v >> 1 : v >> 31 ^ v >> 21 ^ v >> 1 ^ v) & 1u);
	return v;
}

static uint32_t get4(const uint8_t *b) { return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]; }

static void put4(uint8_t *b, uint32_t v)
{
	for (unsigned i = 0; i < 4u; i++)
		b[i] = (uint8_t)(v >> (24u - 8u * i));
}

void CIPH_Step4(uint8_t alg, uint8_t mi[4]) { put4(mi, step4(get4(mi), 32, alg == CIPH_ADP)); }
#endif

unsigned CIPH_Max(uint8_t alg)
{
	(void)alg;
#if C_SCR15
	if (alg == CIPH_SCR15)
		return 32767u;
#endif
#if C_DMR
	if (alg == CIPH_BASIC)
		return 255u;
#endif
	return 0;
}

unsigned CIPH_Len(uint8_t alg)
{
	switch (alg) {
#if C_SCR15
	case CIPH_SCR15: return 2;
#endif
#if C_DMR
	case CIPH_BASIC: return 1;
	case CIPH_H40: return 5;
	case CIPH_H128: return 16;
	case CIPH_H256: return 32;
#endif
#if C_M17
	case CIPH_SCR8: return 1;
	case CIPH_SCR16: return 2;
	case CIPH_SCR24: return 3;
	case CIPH_AES192: return 24;
#endif
#if C_RC4
	case CIPH_ADP: return 5;
#endif
#if C_DES
	case CIPH_DES: return 8;
#endif
#if C_3DES
	case CIPH_3DES2: return 16;
	case CIPH_3DES3: return 24;
#endif
#if C_AES
	case CIPH_AES128: return 16;
	case CIPH_AES256: return 32;
#endif
	}
	return 0;
}

const char *CIPH_Name(uint8_t alg)
{
	switch (alg) {
	case CIPH_CLEAR: return "CLEAR";
#if C_SCR15
	case CIPH_SCR15: return "SCRAMBLER";
#endif
#if C_DMR
	case CIPH_BASIC: return "BASIC";
	case CIPH_H40: return "40 BIT";
	case CIPH_H128: return "128 BIT";
	case CIPH_H256: return "256 BIT";
	case CIPH_ADP: return "RC4";
#endif
#if C_M17
	case CIPH_SCR8: return "SCRAMBLE 8";
	case CIPH_SCR16: return "SCRAMBLE 16";
	case CIPH_SCR24: return "SCRAMBLE 24";
	case CIPH_AES192: return "AES-192";
#endif
#if C_RC4 && !C_DMR
	case CIPH_ADP: return "ADP";
#endif
#if C_DES
	case CIPH_DES: return "DES";
#endif
#if C_3DES
	case CIPH_3DES2: return "3DES-2";
	case CIPH_3DES3: return "3DES-3";
	case 0x9F: return "DES-XL";
#endif
#if C_AES
	case CIPH_AES128: return "AES-128";
	case CIPH_AES256: return "AES-256";
#endif
	}
	return 0;
}

#if C_M17
bool CIPH_Frame(uint8_t alg, const uint8_t *key, const uint8_t *meta, unsigned fn, uint8_t out[16], void *room, uint32_t st[3])
{
	unsigned len = CIPH_Len(alg), n = len * 8u;
	uint32_t v = 0, skip, tap = len == 1u ? 0xB8u : len == 2u ? 0xD008u : 0xE10000u;   // the feedback's bits: 8 6 5 4, 16 15 13 4, 24 23 22 17

	fn &= 0x7FFFu;                                           // its top bit says the call ends
	if (!len)
		return false;
	if (len > 3u) {
		for (unsigned i = 0; i < 14u; i++)
			out[i] = meta[i];
		out[14] = (uint8_t)(fn >> 8);
		out[15] = (uint8_t)fn;
		aes_keys(key, len / 4u, room);
		aes_block(room, len / 4u + 6u, out);
		return true;
	}
	for (unsigned i = 0; i < len; i++)
		v = v << 8 | key[i];
	if (st[2] == v && fn >= st[1] && fn)                     // on from the frame before, as a rule
		skip = fn - st[1];
	else {
		skip = fn;
		st[2] = v;
		st[0] = v;
	}
	st[1] = fn + 1u;
	v = st[0];
	skip = skip * 128u % ((1u << n) - 1u);                   // the register comes round after 2^n - 1
	for (unsigned i = 0; i < skip + 128u; i++) {
		uint32_t x = v & tap;
		x ^= x >> 16;
		x ^= x >> 8;
		x ^= x >> 4;
		x = 0x6996u >> (x & 15u) & 1u;
		v = v << 1 | x;
		if (i >= skip)
			out[(i - skip) >> 3] = (uint8_t)(out[(i - skip) >> 3] << 1 | x);
	}
	st[0] = v;
	return true;
}
#else

bool CIPH_Stream(uint8_t alg, const uint8_t *key, const uint8_t mi[9], uint8_t out[CIPH_BYTES], void *room)
{
	uint8_t *w = room, b[16];
	unsigned len = CIPH_Len(alg), size = alg == CIPH_AES128 || alg == CIPH_AES256 ? 16u : 8u;

	(void)w; (void)b; (void)size; (void)mi;
	if (!len)
		return false;
#if C_DMR
	if (alg == CIPH_BASIC) {                                 // a number's bits each bring their part of the pattern, but for 208 to 223
		static const uint16_t PART[12] = { 0x1F00, 0xE300, 0x2503, 0x4A05, 0x2618, 0x4B28, 0x2B49, 0x4D89, 0x010F, 0x0E03, 0x3205, 0x540A };
		bool odd = key[0] >> 4 == 13u;
		unsigned v = odd ? 0x84D0u : 0u;
		for (unsigned i = 0; i < (odd ? 4u : 8u); i++)
			if (key[0] >> i & 1u)
				v ^= PART[odd ? 8u + i : i];
		for (unsigned i = 0; i < 126u; i++)
			out[i] = i % 7u == 6u ? 0 : i % 7u & 1u ? (uint8_t)(i % 7u == 1u ? v & 15u : v) : (uint8_t)(v >> 8);
		return true;
	}
	if (alg <= CIPH_H256) {
		for (unsigned i = 0; i < 882u; i++) {
			unsigned at = i / 49u * 56u + i % 49u, k = i % (8u * len);
			if (at % 8u == 0u)
				out[at >> 3] = 0;
			out[at >> 3] |= (uint8_t)((key[k >> 3] >> (7u - (k & 7u)) & 1u) << (7u - (at & 7u)));
		}
		return true;
	}
#endif
#if C_SCR15
	if (alg == CIPH_SCR15) {
		unsigned v = ((unsigned)key[0] << 8 | key[1]) & 0x7FFFu;
		for (unsigned i = 0; i < 8u * CIPH_BYTES; i++) {
			out[i >> 3] = (uint8_t)(out[i >> 3] << 1 | (v & 1u));
			v = v >> 1 | ((v ^ v >> 1) & 1u) << 14;
		}
		return true;
	}
#endif
#if C_RC4
	if (alg == CIPH_ADP) {
		unsigned i = 0, j = 0;
		for (unsigned k = 0; k < 256u; k++)
			w[k] = (uint8_t)k;
		for (unsigned k = 0; k < 256u; k++) {
			unsigned m = k % (C_DMR ? 9u : 13u);
			uint8_t t = w[k];
			j = (j + t + (m < 5u ? key[m] : mi[m - 5u])) & 255u;
			w[k] = w[j];
			w[j] = t;
		}
		j = 0;
		for (unsigned k = 0; k < 256u + CIPH_BYTES; k++) {
			uint8_t t;
			i = (i + 1u) & 255u;
			t = w[i];
			j = (j + t) & 255u;
			w[i] = w[j];
			w[j] = t;
			if (k >= 256u)
				out[k - 256u] = w[(w[i] + t) & 255u];
		}
		return true;
	}
#endif
#if C_DMR
	uint32_t v = get4(mi);
	for (unsigned i = 0; i < 16u; i += 4u, v = step4(v, 32, false))
		put4(b + i, v);
	if (size == 16u)
		aes_keys(key, len / 4u, w);
	else
		des_keys(key, (uint8_t (*)[8])w);
#elif C_DES || C_AES
	for (unsigned i = 0; i < 8u; i++)
		b[i] = b[i + 8u] = mi[i];
	if (size == 16u) {
		uint8_t more[9];
		for (unsigned i = 0; i < 8u; i++)
			more[i] = mi[i];
		CIPH_Step(more, false);
		for (unsigned i = 0; i < 8u; i++)
			b[i + 8u] = more[i];
		aes_keys(key, len / 4u, w);
	} else
		for (unsigned i = 0; i < len; i += 8u)
			des_keys(key + i, (uint8_t (*)[8])(w + 16u * i));
#endif
#if C_DES || C_AES
	for (unsigned at = 0;; at++) {                           // the first block is thrown away
		uint8_t (*sub)[8] = (uint8_t (*)[8])w;
		if (size == 16u)
			aes_block(w, len / 4u + 6u, b);
		else {
			des_block(sub, b, false);
#if C_3DES
			if (len > 8u) {
				des_block(sub + 16, b, true);
				des_block(len > 16u ? sub + 32 : sub, b, false);
			}
#endif
		}
		for (unsigned i = 0; at && i < size; i++) {
			unsigned o = (at - 1u) * size + i;
			if (o >= CIPH_BYTES)
				return true;
			out[o] = b[i];
		}
	}
#else
	return false;
#endif
}
#endif
#ifdef __clang__
#pragma clang attribute pop
#endif
