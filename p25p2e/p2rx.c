// P25 Phase 2 (TIA-102.BBAC, the site's side: 6000 symbols a second, two calls in turns). The facts are from published descriptions; this is
// written anew from them.
//   A superframe is 360 ms, 12 slots of 180 symbols: 20 between bursts, 160 of burst. Of the 20s the ones before slots 2, 3, 6, 7, 10 and 11
//   are the sync, the others a number (not read here: the scrambling fits in one place only, which says the same).
//   Slots 0 2 4 6 8 11 are the first call's, the others the second's.
//   A burst: four symbols say its kind; four voice frames of 36 (AMBE+2, as DMR's) and 24 bits about the encryption, or two frames and
//   the check of those, or a message (its Reed-Solomon check is not used here: only one received whole counts, they are repeated).
//   All but the kind and the 20s is scrambled: a register of 44 bits started from the network, the system and the access code.
//   Encrypted: the message that begins a call says the cipher, the key's ID and an indicator of 72 bits, from which the first superframe's key
//   stream is made, seven bytes a voice frame. The 24 bits of four bursts together say the same of the next superframe, and the check in the
//   pair's burst puts them right (Reed-Solomon (44,16,29) over GF(64)). One that cannot be read is made from the one before.
#include "p2.h"
#include "cipher.h"

// ---- P25-E's rs64.c ----
#define RS64_MOST 28u                                       // of check
// The Reed-Solomon codes of P25's six-bit words (TIA-102.BAAA): GF(64) by x^6 + x + 1, the generator's roots a^1, a^2 and on. The call's header
// is (36,20), the encryption's words of a voice unit (24,16). The usual way: syndromes, Berlekamp and Massey, Chien, Forney.
#ifdef __clang__                                         // not in a hurry: as small as it gets
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)
#endif

static uint8_t s_exp[126], s_log[64];

static uint8_t mul(uint8_t a, uint8_t b) { return a && b ? s_exp[s_log[a] + s_log[b]] : 0; }

static int RS64_Fix(uint8_t *w, unsigned n, unsigned check)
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
// ---- to here ----

void *memset(void *to, int v, __SIZE_TYPE__ n);

const DvKind_t DV_KIND[DV_KINDS] = {
	{ { 3, 3, 3, -3, 3, 3, -3, 3, 3, 3, 3, -3, -3, -3, 3, -3, -3, -3, -3, -3 }, 20, 0, 160, 0.72f },
};
P2_t gP2;
static struct { uint32_t wacn; uint16_t sys, nac; uint8_t slot; bool enc; } s_tune;

#define ALIVE 12u                                // slots without a sync that a signal lives through
enum { V4 = 0, SACCH_S = 3, V2 = 6, FACCH_S = 9, SACCH_U = 12, LCCH_U = 13, FACCH_U = 15 };

typedef struct {
	int8_t   y[160];
	uint8_t  mix[12][40];                        // the scrambling of each slot's burst, two bits a symbol
	int16_t  tab[256];
	AVoiceLast_t vlast;
	uint8_t  seen, n;                            // the last 8 slots, the newest lowest: did it begin with a sync; and how many are known
	uint8_t  quad, third;                        // which slot of a group of four this is, 4: not known; which group, 3: not known
	bool     hold;
	uint8_t  alive, wrong, ess, last;            // wrong: bursts in a row that the scrambling did not fit
	uint8_t  part[33], parts;                    // the encryption's bits and their check; which of the four are here
	uint8_t  mi[9];                              // the indicator,
	bool     mi_ok, mi_new, here;                // known; the next superframe's already; this site sends each superframe's own in it
	bool     begun;                              // this superframe's key stream is made:
	const uint8_t *ks;
} P2Rx_t;
_Static_assert(sizeof(P2Rx_t) <= MODE_ROOM, "MODE_ROOM too small");
static P2Rx_t *s;

static void scramble(void)
{
	uint32_t hi = s_tune.wacn >> 8 & 0xFFFu, lo = s_tune.wacn << 24 | (uint32_t)(s_tune.sys & 0xFFFu) << 12 | (s_tune.nac & 0xFFFu);

	for (unsigned i = 0; i < 12u; i++)
		for (unsigned k = 0; k < 40u; k++)
			s->mix[i][k] = 0;
	for (unsigned i = 0; i < 4320u; i++) {       // it begins halfway through the 20 symbols before slot 0
		unsigned at = i % 360u;
		if (at >= 20u && at < 340u)
			dv_put(s->mix[i / 360u], at - 20u, hi >> 11 & 1u);
		uint32_t f = (hi >> 11 ^ hi >> 1 ^ lo >> 19 ^ lo >> 14 ^ lo >> 8 ^ lo >> 3) & 1u;   // bits 43, 33, 19, 14, 8, 3
		hi = (hi << 1 | lo >> 31) & 0xFFFu;
		lo = lo << 1 | f;
	}
}

void MODE_Reset(void *room)
{
	s = room;
	memset(&gP2, 0, sizeof gP2);
	if (!s)
		return;
	s->quad = 4;
	s->third = 3;
	s->ess = 255;
	s->vlast = (AVoiceLast_t){ 255, 0, 0 };
	gDv.sealed = false;
	s->hold = true;                              // until it is known whether it is encrypted
	scramble();
}

void P2_Tune(uint32_t wacn, uint16_t sys, uint16_t nac, unsigned slot, bool enc)
{
	s_tune.wacn = wacn;
	s_tune.sys = sys;
	s_tune.nac = nac;
	s_tune.slot = (uint8_t)slot;
	s_tune.enc = enc;
}

bool MODE_Call(void) { return s->alive != 0; }
bool MODE_Symbol(unsigned k, int soft) { s->y[k] = (int8_t)soft; return true; }

void MODE_Begin(unsigned kind, float r)
{
	int best = -1, next = -1, pick = 4;

	(void)kind;
	if (!s->alive) {                             // a signal begins
		s->n = 0;
		s->quad = 4;
		s->third = 3;
	}
	s->seen = (uint8_t)(s->seen << 1 | (r > DV_ALIVE));
	if (s->n < 8u)
		s->n++;
	if (r > DV_ALIVE)
		s->alive = ALIVE;
	else if (s->alive)
		s->alive--;
	for (int q = 0; q < 4; q++) {                // syncs before the third and fourth of a group: which is this one?
		int hit = 0;
		for (int i = 0; i < s->n; i++)
			hit += (s->seen >> i & 1) == ((q - i) >> 1 & 1);
		if (hit > best)
			next = best, best = hit, pick = q;
		else if (hit > next)
			next = hit;
	}
	unsigned was = s->quad;
	if (was < 4u) {
		was = (was + 1u) & 3u;
		if (!was && s->third < 3u)
			s->third = (uint8_t)((s->third + 1u) % 3u);
	}
	if (s->n > 1u && best > next && (unsigned)pick != was) {
		s->quad = (uint8_t)pick;
		s->third = 3;
	} else
		s->quad = (uint8_t)was;
}

static unsigned mixed(const uint8_t *mix, unsigned k) { return (unsigned)(mix[k >> 2] >> (6u - 2u * (k & 3u)) & 3u); }
static unsigned dibit(unsigned k) { int v = s->y[k]; return (v < 0 ? 2u : 0u) | (v > 32 || v < -32 ? 1u : 0u); }

static unsigned kind_of(void)                    // four symbols of eight bits: one of sixteen words, at least four bits apart
{
	static const uint8_t WORD[16] = { 0x00, 0x17, 0x2E, 0x39, 0x4B, 0x5C, 0x65, 0x72, 0x8D, 0x9A, 0xA3, 0xB4, 0xC6, 0xD1, 0xE8, 0xFF };
	static const uint8_t AT[4] = { 0, 37, 122, 159 };
	int best = -30000, pick = 0;

	for (int w = 0; w < 16; w++) {
		int sum = 0;
		for (unsigned i = 0; i < 4u; i++) {
			int y = s->y[AT[i]], hi = dv_hi(y), lo = dv_lo(y);
			hi = hi > 32 ? 32 : hi < -32 ? -32 : hi;
			lo = lo > 32 ? 32 : lo;
			sum += (WORD[w] >> (7u - 2u * i) & 1 ? hi : -hi) + (WORD[w] >> (6u - 2u * i) & 1 ? lo : -lo);
		}
		if (sum > best)
			best = sum, pick = w;
	}
	return (unsigned)pick;
}

static const uint8_t FRAME[4] = { 1, 38, 86, 123 };      // where a voice frame begins

static unsigned misfit(unsigned slot, unsigned frames)   // wrong bits of the frames' first words, read as this slot's
{
	unsigned sum = 0, off;

	for (unsigned f = 0; f < frames; f++) {
		uint32_t w = 0;
		for (unsigned i = 0; i < 24u; i++) {     // its 24 bits: the first of each symbol, then the second of the first 12, every other
			static const uint8_t AT[24] = { 0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 48, 52, 56, 60, 64, 68, 1, 5, 9, 13, 17, 21 };
			unsigned k = FRAME[f] + (AT[i] >> 1), d = dibit(k) ^ mixed(s->mix[slot], k);
			w = w << 1 | (AT[i] & 1u ? d & 1u : d >> 1);
		}
		FEC_Golay(w, &off);
		sum += off;
	}
	return sum;
}

// Which group of four slots this is: only there the scrambling comes off. Back: whether these are voice frames, not noise (of which a
// first word is 3 to 4 wrong bits off the nearest right one)
static bool place(unsigned frames)
{
	unsigned best = 99, next = 99, pick = 3;

	if (s->third < 3u && misfit(s->third * 4u + s->quad, frames) <= (s->seen & 15u && gP2.op != 2u ? 5u * frames / 2u : frames)) {   // over, or no sync lately
		s->wrong = 0;
		return true;
	}
	if (s->third < 3u && ++s->wrong < 6u)
		return false;
	for (unsigned t = 0; t < 3u; t++) {
		unsigned m = misfit(t * 4u + s->quad, frames);
		if (m < best)
			next = best, best = m, pick = t;
		else if (m < next)
			next = m;
	}
	if (best <= 3u * frames / 2u && next >= best + 3u * frames / 2u) {
		s->third = (uint8_t)pick;
		s->wrong = 0;
		return true;
	}
	return false;
}

#ifdef __clang__                                         // not in a hurry: as small as it gets
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)
#endif
static void encryption(uint8_t alg)              // read without its check: clear is taken at once; anything else waits for the check
{
	if (alg == 0x80u && (gP2.alg == 0x80u || !gP2.alg || s->last == alg)) {
		gP2.alg = alg;
		P2_Seal(alg, 0);
		s->hold = false;
	} else if (alg != 0x80u && alg != gP2.alg && alg == s->last && CIPH_Name(alg))
		s->hold = true;
	s->last = alg;
}

static void sure(const uint8_t *b, const uint8_t *mi)    // cipher and key ID, and the indicator of the superframe to come
{
	uint8_t next[9];
	bool own = s->mi_ok;

	gP2.alg = b[0] ? b[0] : 0x80u;
	gP2.kid = (uint16_t)(b[1] << 8 | b[2]);
	P2_Seal(gP2.alg, gP2.kid);
	s->hold = false;
	for (unsigned i = 0; i < 9u; i++) {
		next[i] = mi[i];
		own &= i == 8u || mi[i] == s->mi[i];
	}
	s->here |= own;
	if (s->here)
		CIPH_Step(next, false);
	for (unsigned i = 0; i < 9u; i++)
		s->mi[i] = next[i];
	s->mi_ok = s->mi_new = true;
}

static void piece(unsigned slot, unsigned from, unsigned to, unsigned at)     // symbols from .. to into part, from bit at on
{
	for (unsigned k = from; k < to; k++, at += 2u) {
		unsigned d = dibit(k) ^ mixed(s->mix[slot], k);
		dv_put(s->part, at, d >> 1);
		dv_put(s->part, at + 1u, d & 1u);
	}
}

static void whole(void)                          // the four and their check are here
{
	uint8_t w[44];

	if (s->parts == 15u) {
		for (unsigned i = 0; i < 44u; i++)
			w[i] = (uint8_t)dv_get(s->part, 6u * i, 6);
		if (RS64_Fix(w, 44, 28) >= 0) {
			for (unsigned i = 0; i < 96u; i++)
				dv_put(s->part, i, w[i / 6u] >> (5u - i % 6u) & 1);
			sure(s->part, s->part + 3);
		}
	}
	s->parts = 0;
}

static void bits_of(const uint8_t *mix, bool fast, unsigned len, uint8_t *m)
{
	unsigned n = 0;

	for (unsigned i = 2; n < len; i++) {
		if (i == 74u || i == 244u)               // the kind's bits are in between
			i += 2u;
		if (fast && i == 138u)
			i = 180;
		unsigned d = dibit(i >> 1) ^ (mix ? mixed(mix, i >> 1) : 0u);
		dv_put(m, n++, i & 1u ? d & 1u : d >> 1);
	}
}

static bool checked(const uint8_t *m, unsigned len, unsigned n, unsigned poly)   // n check bits after len, sent turned over
{
	unsigned c = 0;

	for (unsigned i = 0; i < len + n; i++) {
		c = c << 1 | (unsigned)(dv_bit(m, i) ^ (i >= len));
		if (c >> n)
			c ^= poly;
	}
	return !c;
}

static bool message(const uint8_t *mix, bool fast)      // false: its checksum is wrong
{
	uint8_t m[23];
	unsigned len = fast ? 144u : 168u, op;

	bits_of(mix, fast, len + 12u, m);
	if (!checked(m, len, 12, 0x1897))            // x12 + x11 + x7 + x4 + x2 + x + 1
		return false;
	gP2.macs++;
	op = m[0] >> 5;
	gP2.op = (uint8_t)op;
	if (op == 1u || op == 2u) {
		gP2.src = dv_get(m, 104, 24);
		gP2.tg = (uint16_t)dv_get(m, 128, 16);
	}
	if (op == 1u) {
		gDv.calls++;
		s->mi_ok = s->here = s->begun = false;   // the superframe to come is this one's
		s->parts = 0;
		sure(m + 10, m + 1);
		s->last = 0;
		s->vlast = (AVoiceLast_t){ 255, 0, 0 };
	}
	return true;
}

static bool ours(void)                           // the slot's call is the one asked for
{
	unsigned slot = s->third * 4u + s->quad;

	return (slot >= 10u ? !(slot & 1u) : slot & 1u) == s_tune.slot;
}

static void messages(unsigned kind)
{
	bool fast = kind == FACCH_U || kind == FACCH_S, mix = kind == FACCH_S || kind == SACCH_S, good = false;

	if (s->third < 3u) {
		if (!ours())
			return;
		good = message(mix ? s->mix[s->third * 4u + s->quad] : 0, fast);
	} else if (mix)                              // where we are is not known yet: a message fits in one place only, too
		for (unsigned t = 0; t < 3u && !good; t++) {
			s->third = (uint8_t)t;
			if (ours())
				good = message(s->mix[t * 4u + s->quad], fast);
			if (!good)
				s->third = 3;
		}
	if (s->third == 3u)
		return;
	gP2.placed = true;
	gP2.slots++;
	gP2.badmacs += !good;
	if (fast)
		s->ess = good && gP2.op == 1u ? 0 : 255; // the round of five begins anew; after another message the next pair of frames says where
}

#ifdef __clang__
#pragma clang attribute pop
#endif

bool MODE_End(void)
{
	unsigned kind, slot, frames;

	if (!s->alive)
		return false;
	if (s->quad == 4u)
		return true;
	kind = kind_of();
	if (kind == LCCH_U) {                        // a control channel: not scrambled, no matter where
		uint8_t m[23];
		bits_of(0, false, 180, m);
		if (checked(m, 164, 16, 0x11021)) {
			gP2.macs++;
			P2_Control(m + 1, 19);
		} else {
			gP2.badmacs++;
		}
	}
	frames = kind == V4 ? 4u : kind == V2 ? 2u : 0u;
	if (kind == FACCH_U || kind == FACCH_S || kind == SACCH_U || kind == SACCH_S)
		messages(kind);
	if (!frames)
		return true;
	bool fits = place(frames);
	gP2.placed = s->third < 3u;
	if (!gP2.placed || !ours())
		return true;
	slot = s->third * 4u + s->quad;
	gP2.slots++;
	unsigned at = kind == V2 ? 16u : s->ess < 4u ? 4u * s->ess : 255u;     // the first frame's number of the superframe's 18
	if (at != 255u && !s->begun) {
		if (s->mi_ok && !s->mi_new)
			CIPH_Step(s->mi, false);
		s->mi_new = false;
		s->begun = true;
		s->ks = s->mi_ok ? P2_Stream(s->mi) : 0;
	}
	if (kind == V2) {
		s->ess = 0;
		piece(slot, 74, 122, 96);
		piece(slot, 123, 159, 192);
	} else if (s->ess < 4u) {
		piece(slot, 74, 86, 24u * s->ess);
		s->parts |= (uint8_t)(1u << s->ess);
		if (!s->ess) {
			unsigned a = 0;
			for (unsigned k = 74; k < 78u; k++)
				a = a << 2 | (dibit(k) ^ mixed(s->mix[slot], k));
			encryption((uint8_t)a);
		}
		s->ess++;
	}
	for (unsigned f = 0; f < frames; f++) {
		uint8_t bits[AVOICE_BITS], mix[36], over[7] = { 0 };
		bool clear = gP2.alg == 0x80u;
		const uint8_t *key = !clear && s->ks && at != 255u ? over : 0;
		for (unsigned i = 0; key && i < 7u; i++)
			over[i] = s->ks[7u * (at + f) + i];
		over[6] &= key ? 0x80u : 0u;
		for (unsigned i = 0; i < 36u; i++)
			mix[i] = (uint8_t)mixed(s->mix[slot], FRAME[f] + i);
		P2_Mend(s->y + FRAME[f], bits, s->tab, &s->vlast, mix, key);
		if (bits[7] & 1u)
			gDv.bad++;
		else
			gDv.good++;
		gDv.wrong = s->vlast.wrong / 5u;
		gDv.voice++;
		if (!gDv.sealed && !s->hold && fits && (clear || key))
			DV_Voice(bits);
	}
	if (kind == V2) {
		whole();
		s->begun = false;
	}
	return true;
}
