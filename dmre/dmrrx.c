#ifdef __clang__                     // the radio: the processor's float unit, not the library
#pragma clang attribute push (__attribute__((target("arch=r3"))), apply_to = function)
#endif
// DMR receiver. The facts are from ETSI TS 102 361-1 as MMDVMHost's and DSD's sources describe it; written anew, nothing copied.
// 5 samples a symbol, a root raised cosine low pass (0.2). A burst is 132 symbols (27.5 ms), its middle 24 either a frame sync or,
// in voice bursts B..F, an EMB with a piece of the link control. A base station sends two slots turn about, each burst after 12
// symbols of CACH (which says the slot), so one slot's bursts are 288 symbols (60 ms) apart; a handheld sends only its own slot.
//   syncs      voice and data syncs are each other upside down: a data burst's slot type (Golay 20,8) settles which way up the
//              levels are
//   a burst    is read whole once its last symbol has come: the sampling instant tried from -1 to +1 samples, the middle and the
//              levels' size fitted to the decisions, the closest fit kept
//   data       slot type: colour code and kind; BPTC(196,96): voice header and terminator (Reed-Solomon 12,9), control blocks,
//              data and privacy headers (CRC)
//   voice      three AMBE+2 frames of 72 bits a burst; A has the voice sync, B..F an EMB (QR 16,7,6): colour code, and with B..E
//              the link control again (BPTC 128,77, 5-bit checksum), so a call joined late is still named
//   encrypted  the link control says so (its privacy bit) and whose way it is. Without more it is a basic one: a pattern from the key under every
//              frame. Else a privacy header after the voice header brings cipher, key ID and a 32-bit indicator, which makes the superframe's
//              key stream, 7 bytes a frame; each superframe steps it. For who comes late: burst F's middle has cipher and key ID, and the
//              lowest four bits of every voice frame together the next superframe's indicator (three Golay words, a CRC-4)
#include "dmri.h"
#include "avoice.h"
#include "cipher.h"

void *memcpy(void *to, const void *from, __SIZE_TYPE__ n);

Dmr_t gDmr;

#define RING   2048u                 // samples, 85 ms: the wire brings 32 at a time, voice is made between
#define HIST   1024u                 // filtered samples kept: more than a burst with its CACH
#define SPS    5u
#define NOISY  67u                    // AVoiceLast_t's wrong: a weak call gives 48, noise 83 (4.5 and 7.8 wrong bits of a frame's 47)
#define PERIOD 1440u                 // samples from a burst to the same slot's next (60 ms)
#define TAIL   276u                  // samples after a sync's last symbol until its burst is all there
#define NTAP   25u
#define NPAT   4u
#define EQF    2u                    // the equalizer: symbols on each side of the one decided,
#define EQB    3u                    // and how many decided ones it feeds back
#define EQN    (2u * EQF + 1u + EQB)
#define MU_SYNC 0.4f                 // how fast it learns: on a sync, whose symbols are known,
#define PASSES 1u                   // times a burst is gone over to learn before the pass that decides
#define LAST 0.0f
#define QEQ 0
#define MU_DATA 0.15f                // and on its own decisions

#define K_OFFS 0.5f                  // how fast the timing follows a sync,
#define K_OFFD 0.1f                  // and a burst without one
#define S_ALIVE 0.3f                 // this much of a sync where one is due: the call goes on (noise is seldom that like it)
#define S_NEAR 0.65f                 // how alike a sync must be: where one is due,
#define S_FAR 0.82f                  // and elsewhere
static const float TAP[13] = { 0.019773f, 0.019476f, 0.009174f, -0.009069f, -0.028797f, -0.040830f, -0.036345f, -0.010347f,
                               0.035814f, 0.093942f, 0.150908f, 0.192462f, 0.207676f };

// the voice syncs (base station, handheld, direct slot 1, direct slot 2); each data sync is its voice sync upside down
static const uint8_t SYNC[NPAT][6] = {
	{ 0x75, 0x5F, 0xD7, 0xDF, 0x75, 0xF7 }, { 0x7F, 0x7D, 0x5D, 0xD5, 0x7D, 0xFD },
	{ 0x5D, 0x57, 0x7F, 0x77, 0x57, 0xFF }, { 0x7D, 0xFF, 0xD5, 0xF5, 0x5D, 0x5F },
};

enum { P_BS, P_MS, P_DS1, P_DS2 };

enum { H_ASK, H_CLEAR, H_BASIC, H_SURE };    // nothing yet; not encrypted; encrypted, how is not said (a basic way, if nothing comes); known

typedef struct {
	bool     on, pend, bs;               // bs: a base station's slot (it has a CACH before it)
	uint8_t  n;                          // the voice burst due: 1..5 = B..F, 0 = a sync (A, or data)
	uint8_t  bad, missed, frags;         // EMBs wrong in a row, syncs missed in a row, link control pieces held
	uint8_t  ecc, eccn;                  // the last EMB's colour code, and how many in a row said it
	uint8_t  pat;
	int8_t   vote;                       // how sure the slot number is
	int8_t   q;                          // the sampling instant past a symbol's sample, quarter samples, from the last sync
	bool     voice_sync;                 // the pending sync is a voice sync's shape (sign as found)
	uint8_t  how;                        // of the call's encryption: what is known
	uint8_t  fid;                        // whose way of it
	uint8_t  alg, kid, mi[4];            // cipher.h
	bool     mi_ok, mi_new;              // the indicator is known; it is the next superframe's already
	bool     here;                       // this radio sends a superframe's own indicator in it, not the next one's
	bool     torn;                       // a data burst could not be read: it may have been the privacy header
	bool     keyed;                      // ks is this superframe's
	uint8_t  age;                        // voice bursts of the call so far
	uint8_t  le[9];                      // the pieces of the indicator, 72 bits
	uint8_t  ks[CIPH_BYTES];
	bool     good;                       // the call is a real one: its link control or an EMB was right. Only then is it played
	bool     alive;                      // the last voice sync was there, or something like it where it was due: the call goes on
	uint8_t  proof;                      // how much speaks for that so far: EMBs one after the other with one color code
	uint8_t  held;                       // frames in hold: the first bursts', until that is known
	uint8_t  hold[9][AVOICE_BITS];
	AVoiceLast_t last;                   // of the voice frames before (AVOICE_Mend)
	bool     fresh;                      // src and dst belong to the call now beginning or running
	uint32_t at, due, seen;              // the pending sync's end; where this slot's next burst's sync would end; the last burst
	float    r, a, m;                    // the pending sync: how alike, the signed level size, the middle
	float    off;                        // a call's sampling instant past end, quarter samples, followed over its bursts
	float    ta, tm;                     // the last good burst's level size and middle
	uint8_t  emb[16];                    // the four pieces, 32 bits each
} Track_t;

typedef struct {
	volatile int16_t ring[RING];
	volatile uint32_t in;
	uint32_t out, n;
	float    fir[2u * NTAP];             // the last NTAP samples in one piece from fi on (each kept twice)
	uint8_t  fi;
	uint32_t fine;                       // a sync may be near: every sample is looked at until this one
	int16_t  h[HIST];
	int8_t   pat[NPAT][24];
	float    psum[NPAT], pvar[NPAT];
	uint32_t b_at;                       // the best sync match not yet taken
	float    br, ba, bm;
	uint8_t  bp;
	uint8_t  stcc;                       // the last slot type's color code
	Track_t  tr[2];
	float    sym[144], sym2[144];        // a burst's symbols as sampled, with the CACH's 12 first
	uint8_t  bits[33], cach[3];
	uint8_t  m196[196], d96[12], g[128];
	float    w[EQN], good[EQN];          // the equalizer's weights, and as they were after the last burst that made sense
} Rx_t;

_Static_assert(sizeof(Rx_t) <= DMR_ROOM, "DMR_ROOM too small");
_Static_assert(sizeof(((Rx_t *)0)->sym2) >= 512u && sizeof(((Rx_t *)0)->m196) >= 132u, "AVOICE_Mend's and SOFT's room");

static Rx_t *s;
static int8_t s_pol = 2;             // which way up this radio gives the levels, learned from what was read right: over 0 as sent, under 0
                                     // upside down. As sent to begin with (so it came on a real site). Kept over a retune: it is the receiver's doing

static void learn_pol(bool inv, int by)
{
	int v = s_pol + (inv ? -by : by);
	s_pol = (int8_t)(v > 6 ? 6 : v < -6 ? -6 : v);
}

void DMR_Reset(void *room)
{
	s = 0;
	memset(&gDmr, 0, sizeof gDmr);
	gDmr.cc = 0xFF;
	if (!room)
		return;
	memset(room, 0, sizeof(Rx_t));
	Rx_t *p = room;
	for (unsigned k = 0; k < NPAT; k++) {
		float sum = 0, sq = 0;
		for (unsigned i = 0; i < 24u; i++) {
			int v = (SYNC[k][i >> 2] >> (6u - 2u * (i & 3u)) & 3) == 1 ? 3 : -3;   // 01 is +3, 11 is -3
			p->pat[k][i] = (int8_t)v;
			sum += (float)v;
			sq += (float)(v * v);
		}
		p->psum[k] = sum;
		p->pvar[k] = sq - sum * sum / 24.0f;
	}
	p->w[EQF] = p->good[EQF] = 1;           // the equalizer starts by changing nothing
	s = p;
}

void DMR_Push(const int16_t *x, uint32_t n)
{
	Rx_t *p = s;

	if (!p)
		return;
	while (n--)
		p->ring[p->in++ & (RING - 1u)] = *x++;
}

static float at(uint32_t k) { return (float)s->h[k & (HIST - 1u)]; }

// ---- codes ----

#ifdef __clang__                                         // not in a hurry: as small as it gets
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)
#endif
// a Hamming word in bits (one bit a byte), at p[0], p[step], ...: nd data bits then np parity bits, each parity the sum of the
// data bits in its mask. One wrong bit is put right; false: more than that.
static bool hamming(uint8_t *p, unsigned step, unsigned nd, unsigned np, const uint16_t *mask)
{
	unsigned syn = 0;

	for (unsigned k = 0; k < np; k++) {
		unsigned v = p[(nd + k) * step];
		for (unsigned i = 0; i < nd; i++)
			if (mask[k] >> i & 1u)
				v ^= p[i * step];
		syn |= v << k;
	}
	if (!syn)
		return true;
	for (unsigned i = 0; i < nd + np; i++) {
		unsigned col = 0;
		if (i < nd)
			for (unsigned k = 0; k < np; k++)
				col |= (mask[k] >> i & 1u) << k;
		else
			col = 1u << (i - nd);
		if (col == syn) {
			p[i * step] ^= 1u;
			return true;
		}
	}
	return false;
}

static const uint16_t H15[4] = { 0x01AF, 0x035E, 0x06BC, 0x04D7 };         // Hamming(15,11,3)
static const uint16_t H13[4] = { 0x006B, 0x00D7, 0x01AF, 0x0135 };         // Hamming(13,9,3)
static const uint16_t H16[5] = { 0x01AF, 0x035E, 0x06BC, 0x04D7, 0x0765 }; // Hamming(16,11,4)
static const uint16_t H7[3]  = { 0x0007, 0x000E, 0x000B };                 // Hamming(7,4,3)

// the slot type's Golay(20,8): the byte, then 12 parity bits; the nearest of the 256 words and how far
static unsigned golay_decode(uint32_t w, unsigned *dist)
{
	unsigned best = 99, pick = 0;

	for (unsigned d = 0; d < 256u; d++) {
		uint32_t r = d << 11;
		for (int i = 18; i >= 11; i--)
			if (r >> i & 1u)
				r ^= 0xC75u << (i - 11);
		uint32_t par = r << 1 | (uint32_t)((__builtin_popcount(d) + __builtin_popcount(r)) & 1);
		unsigned k = (unsigned)__builtin_popcount(w ^ (d << 12 | par));
		if (k < best)
			best = k, pick = d;
	}
	*dist = best;
	return pick;
}

// the EMB's QR(16,7,6)
static unsigned qr_decode(uint32_t w, unsigned *dist)
{
	static const uint16_t ONE[7] = { 0x0273, 0x04E5, 0x09C9, 0x11E2, 0x21B7, 0x411E, 0x804F };
	unsigned best = 99, pick = 0;

	for (unsigned d = 0; d < 128u; d++) {
		uint32_t c = 0;
		for (unsigned i = 0; i < 7u; i++)
			if (d >> i & 1u)
				c ^= ONE[i];
		unsigned k = (unsigned)__builtin_popcount(w ^ c);
		if (k < best)
			best = k, pick = d;
	}
	*dist = best;
	return pick;
}

// the data burst's 196 bits (around the slot type and sync) to 96, into s->d96
static void bptc196(void)
{
	uint8_t *m = s->m196;

	for (unsigned a = 0; a < 196u; a++) {
		unsigned r = (a * 181u) % 196u;
		m[a] = (uint8_t)bit(s->bits, r < 98u ? r : r + 68u);
	}
	for (unsigned turn = 0; turn < 3u; turn++) {
		for (unsigned c = 0; c < 15u; c++)
			hamming(m + 1u + c, 15u, 9u, 4u, H13);
		for (unsigned r = 0; r < 9u; r++)
			hamming(m + 1u + r * 15u, 1u, 11u, 4u, H15);
	}
	memset(s->d96, 0, sizeof s->d96);
	unsigned n = 0;
	for (unsigned r = 0; r < 9u; r++)
		for (unsigned c = r ? 0u : 3u; c < 11u; c++)
			put(s->d96, n++, m[1u + r * 15u + c]);
}

static uint8_t gf_mul(uint8_t a, uint8_t b)          // GF(256), x^8+x^4+x^3+x^2+1
{
	unsigned r = 0, x = a;
	for (; b; b >>= 1) {
		if (b & 1u)
			r ^= x;
		x <<= 1;
		if (x & 0x100u)
			x ^= 0x11Du;
	}
	return (uint8_t)r;
}

// Reed-Solomon (12,9), roots a, a^2, a^3: right, or one byte put right
static bool rs129(uint8_t *c)
{
	uint8_t syn[3], root = 1;

	for (unsigned k = 0; k < 3u; k++) {
		uint8_t v = 0;
		root = gf_mul(root, 2);
		for (unsigned i = 0; i < 12u; i++)
			v = (uint8_t)(gf_mul(v, root) ^ c[i]);
		syn[k] = v;
	}
	if (!(syn[0] | syn[1] | syn[2]))
		return true;
	if (!syn[0] || !syn[1] || !syn[2])
		return false;
	uint8_t x = 1;                                     // a^j: j the wrong byte's power
	for (unsigned j = 0; j < 12u; j++, x = gf_mul(x, 2))
		if (gf_mul(syn[0], x) == syn[1] && gf_mul(syn[1], x) == syn[2]) {
			for (unsigned e = 1; e < 256u; e++)
				if (gf_mul((uint8_t)e, x) == syn[0]) {
					c[11u - j] ^= (uint8_t)e;
					return true;
				}
		}
	return false;
}

static bool crc_ok(const uint8_t *d, uint16_t mask)   // 10 bytes and their CRC-CCITT, inverted and masked
{
	uint16_t c = 0;

	for (unsigned i = 0; i < 80u; i++) {
		unsigned top = (unsigned)(c >> 15) ^ (unsigned)bit(d, i);
		c = (uint16_t)(c << 1);
		if (top)
			c ^= 0x1021u;
	}
	return (uint16_t)(~c ^ mask) == (uint16_t)(d[10] << 8 | d[11]);
}

// ---- encryption ----
static void told(Track_t *k, DmrSlot_t *o)           // to the app: is it to be heard
{
	o->alg = k->how == H_CLEAR ? CIPH_CLEAR : k->how == H_SURE ? k->alg : 0u;
	o->kid = k->kid;
	o->enc = k->how == H_BASIC || (k->how == H_SURE && !DMR_Key(k->alg, k->kid));
}

static void basic(Track_t *k)                        // no header, nothing in burst F: a basic way
{
	k->alg = k->fid == 0x10u ? CIPH_BASIC : k->fid == 0x68u ? CIPH_H40 : 0xF0u;
	if (k->fid == 0x68u && !DMR_Key(CIPH_H40, 0))    // how long the key is, it does not say
		k->alg = DMR_Key(CIPH_H128, 0) ? CIPH_H128 : DMR_Key(CIPH_H256, 0) ? CIPH_H256 : CIPH_H40;
	k->kid = 0;
	k->how = H_SURE;
}

static bool cipher(Track_t *k, unsigned n, unsigned kid)   // the standard's number of it
{
	uint8_t alg = n == 1u ? CIPH_ADP : n == 2u ? CIPH_DES : n == 4u ? CIPH_AES128 : n == 5u ? CIPH_AES256 : 0u;

	if (!alg)
		return false;
	k->alg = alg;
	k->kid = (uint8_t)kid;
	k->how = H_SURE;
	return true;
}

static void superframe(Track_t *k)                   // one begins: its key stream
{
	uint8_t room[CIPH_ROOM] __attribute__((aligned(4))), mi[9] = { 0 };
	const uint8_t *key = k->how == H_SURE ? DMR_Key(k->alg, k->kid) : 0;

	if (k->mi_ok && !k->mi_new)
		CIPH_Step4(k->alg, k->mi);
	k->mi_new = false;
	for (unsigned i = 0; i < 4u; i++)
		mi[i] = k->mi[i];
	k->keyed = key && (k->mi_ok || k->alg <= CIPH_H256) && CIPH_Stream(k->alg, key, mi, k->ks, room);
	for (volatile uint8_t *p = room; p < room + sizeof room; p++)
		*p = 0;
}

static uint32_t golay24(uint32_t w)                  // the nearest of the 4096 words' 12 bits; ~0: more than 3 wrong
{
	for (unsigned d = 0; d < 4096u; d++) {
		uint32_t r = d << 11;
		for (int i = 22; i >= 11; i--)
			if (r >> i & 1u)
				r ^= 0xC75u << (i - 11);
		r |= d << 11;
		if (__builtin_popcount(w ^ (r << 1 | (uint32_t)(__builtin_popcount(r) & 1))) <= 3)
			return d;
	}
	return ~0u;
}

static void burst_f(Track_t *k)                      // what burst F brings for who came late; the indicator pieces are all there
{
	uint8_t w[32], mi[4], next[4];
	uint32_t got = 0, crc = 0, v[3];
	bool same = true, own = true;

	for (unsigned i = 0; i < 32u; i++) {
		unsigned h = i / 2u + (i & 1u ? i < 16u ? 24u : 8u : 0u);          // even bits: row 1 from the left; odd ones: row 2 from its middle, round
		w[h] = (uint8_t)bit(s->bits, 116u + i);
	}
	if (hamming(w, 1u, 11u, 5u, H16) && hamming(w + 16, 1u, 11u, 5u, H16)) {
		for (unsigned i = 0; i < 11u; i++) {
			got = got << 1 | w[i];
			same &= w[i] == w[16u + i];
		}
		if (same && k->how != H_CLEAR && got >> 3)
			cipher(k, got & 7u, got >> 3);
	}
	if (k->how == H_BASIC)
		basic(k);
	if (k->how != H_SURE || k->alg < CIPH_CLEAR)
		return;
	for (unsigned j = 0; j < 3u; j++) {                // row j of the 12 x 3 bits and of its parity
		v[j] = golay24(field(k->le, 12u * j, 12) << 12 | field(k->le, 36u + 12u * j, 12));
		if (v[j] > 4095u)
			return;
	}
	got = v[0] << 20 | v[1] << 8 | v[2] >> 4;
	for (unsigned i = 0; i < 32u; i++) {
		crc = crc << 1 ^ ((crc >> 3 ^ got >> (31u - i)) & 1u ? 0x13u : 0u);
		crc &= 15u;
	}
	if ((crc ^ 15u) != (v[2] & 15u))
		return;
	for (unsigned i = 0; i < 4u; i++) {
		mi[i] = next[i] = (uint8_t)(got >> (24u - 8u * i));
		own &= mi[i] == k->mi[i];
	}
	if (k->mi_ok && own)                              // the one this superframe had
		k->here = true;
	if (k->here)
		CIPH_Step4(k->alg, next);
	for (unsigned i = 0; i < 4u; i++)
		k->mi[i] = next[i];
	k->mi_ok = k->mi_new = true;
}

// ---- calls ----

static void call_over(Track_t *k, DmrSlot_t *o)
{
	k->good = false;
	k->held = k->proof = 0;
	o->voice = false;
	k->n = 0;
	k->fresh = false;
	k->how = H_ASK;
	k->mi_ok = k->mi_new = k->torn = k->keyed = false;
	k->age = 0;
	o->alg = 0;
	o->enc = false;
	k->frags = 0;
}

// nine bytes of link control: who calls whom
static void link_control(Track_t *k, DmrSlot_t *o, const uint8_t *c)
{
	unsigned flco = c[0] & 0x3Fu, fid = c[1];
	uint32_t dst = field(c, 24, 24), src = field(c, 48, 24);
	bool group = flco == 0u;

	if (fid == 0x10u && (flco == 4u || flco == 7u)) {                     // Capacity Plus: group, private
		group = flco == 4u;
		src = field(c, 56, 16);
	} else if (flco != 0u && flco != 3u)                                  // group voice, unit to unit; GPS and the rest are left alone
		return;
	if (!k->fresh || (o->known && (dst != o->dst || src != o->src || group != o->group)))   // joined late: counted already
		o->calls++;
	k->fresh = true;
	o->known = true;
	o->dst = dst;
	o->src = src;
	o->group = group;
	o->emerg = (c[2] & 0x80u) != 0;
	if (!(c[2] & 0x40u))
		k->how = H_CLEAR;
	else if (k->how < H_BASIC) {
		k->how = H_BASIC;
		k->fid = (uint8_t)fid;
	}
	told(k, o);
}

static void data_burst(Track_t *k, DmrSlot_t *o, unsigned type)
{
	uint8_t *d = s->d96;

	if (type > 10u)
		return;
	if (type == 9u) {                                  // idle: nothing in this slot
		call_over(k, o);
		return;
	}
	if (type >= 4u) {                                  // data, control blocks of more than one
		call_over(k, o);
		return;
	}
	bptc196();
	if (type == 1u || type == 2u) {                    // voice header, terminator
		uint8_t mask = type == 1u ? 0x96u : 0x99u;
		d[9] ^= mask;
		d[10] ^= mask;
		d[11] ^= mask;
		if (!rs129(d)) {
			gDmr.lc_bad++;
			k->torn = true;
			return;
		}
		gDmr.lc_ok++;
		gDmr.sure = true;
		learn_pol(gDmr.inv, 3);
		k->good = true;
		link_control(k, o, d);
		if (type == 2u)
			call_over(k, o);
		else
			o->voice = false;                          // it begins with the next voice sync
		return;
	}
	if (!crc_ok(d, type == 0u ? 0x6969u : 0xA5A5u)) {
		k->torn |= type == 0u;
		if (type == 3u)
			gDmr.csbk_bad++;
		return;
	}
	gDmr.sure = true;
	learn_pol(gDmr.inv, 3);
	if (type == 0u) {                                  // privacy header: the call, or the data, is encrypted
		if (d[1] != 0x10u || !cipher(k, d[0] & 7u, d[2])) {   // a maker's own way
			k->how = H_SURE;
			k->alg = 0xF0u;
			k->kid = d[2];
		}
		for (unsigned i = 0; i < 4u; i++)
			k->mi[i] = d[3u + i];
		k->mi_ok = k->mi_new = true;
		told(k, o);
		return;
	}
	call_over(k, o);
	gDmr.csbk_ok++;
}

static void embedded_lc(Track_t *k, DmrSlot_t *o)
{
	uint8_t *g = s->g, lc[9] = { 0 };
	unsigned col, n = 0, crc = 0, sum = 0;

	for (unsigned a = 0; a < 128u; a++)
		g[a == 127u ? 127u : a * 16u % 127u] = (uint8_t)bit(k->emb, a);
	for (unsigned r = 0; r < 7u; r++)
		if (!hamming(g + 16u * r, 1u, 11u, 5u, H16)) {
			gDmr.lc_bad++;
			return;
		}
	for (col = 0; col < 16u; col++) {                  // the eighth row: each column's parity
		unsigned v = 0;
		for (unsigned r = 0; r < 8u; r++)
			v ^= g[16u * r + col];
		if (v) {
			gDmr.lc_bad++;
			return;
		}
	}
	for (unsigned r = 0; r < 7u; r++)
		for (unsigned c = 0; c < (r < 2u ? 11u : 10u); c++)
			put(lc, n++, g[16u * r + c]);
	for (unsigned r = 2; r < 7u; r++)
		crc = crc << 1 | g[16u * r + 10u];
	for (unsigned i = 0; i < 9u; i++)
		sum += lc[i];
	if (sum % 31u != crc) {
		gDmr.lc_bad++;
		return;
	}
	gDmr.lc_ok++;
	gDmr.sure = true;
	learn_pol(gDmr.inv, 3);
	k->good = true;
	link_control(k, o, lc);
}

#ifdef __clang__
#pragma clang attribute pop
#endif

// ---- a burst ----

// the 144 symbols (12 of CACH, 132 of the burst) of the burst whose sync ends at sample end, shifted by q quarter samples
static void gather(float *to, uint32_t end, int q)
{
	int w = q >= 0 ? q / 4 : -((3 - q) / 4);
	float f = (float)(q - 4 * w) * 0.25f;

	for (int i = -12; i < 132; i++) {
		uint32_t k = end + (uint32_t)((i - 77) * (int)SPS + w);
		float v = at(k);
		to[i + 12] = v + f * (at(k + 1u) - v);
	}
}

static int level(float x) { return x > 2 ? 3 : x > 0 ? 1 : x > -2 ? -1 : -3; }

// the middle and the level size fitted to the burst's own decisions; returns how far off the symbols are
static float fit(const float *x, float *a, float *m)
{
	const float *b = x + 12;
	float err = 0;

	for (unsigned turn = 0; turn < 3u; turn++) {
		float sv = 0, sl = 0, sll = 0, svl = 0;
		for (unsigned i = 0; i < 132u; i++) {
			float l = (float)level((b[i] - *m) / *a);
			sv += b[i];
			sl += l;
			sll += l * l;
			svl += b[i] * l;
		}
		float den = sll - sl * sl / 132.0f;
		if (den < 1.0f)
			break;
		float na = (svl - sv * sl / 132.0f) / den;
		if (na < 0.6f * *a)
			na = 0.6f * *a;
		if (na > 1.6f * *a)
			na = 1.6f * *a;
		*a = na;
		*m = (sv - na * sl) / 132.0f;
	}
	for (unsigned i = 0; i < 132u; i++) {
		float v = (b[i] - *m) / *a, d = v - (float)level(v);
		err += d * d;
	}
	return err;
}

// The equalizer. A transmitter or receiver that cuts the low end (a voice path's high pass: a handheld sending DMR as sound,
// say) leaves each symbol short of what the ones before it should have left behind. That is put back from the decisions already
// made (decision feedback). The weights learn from each sync, which is known, and from the decisions (LMS); on a clean signal
// they stay as they start. s->sym, with the burst's middle m and level size a, into s->sym2. want: the sync's 24 symbols, or 0.
// Returns the mean squared distance from the levels.
static float equalize(float a, float m, const int8_t *want, int sign, float step)
{
	float past[EQB] = { 0 }, x[2u * EQF + 1u], err = 0;

	for (unsigned i = 0; i < 144u; i++) {
		float v = 0, n = 1.0f, d, mu = MU_DATA;
		for (unsigned j = 0; j < 2u * EQF + 1u; j++) {
			int k = (int)(i + j) - (int)EQF;
			x[j] = (s->sym[k < 0 ? 0 : k > 143 ? 143 : k] - m) / a;
			v += s->w[j] * x[j];
			n += x[j] * x[j];
		}
		for (unsigned j = 0; j < EQB; j++) {
			v += s->w[2u * EQF + 1u + j] * past[j];
			n += past[j] * past[j];
		}
		s->sym2[i] = v;                              // equalized, in levels (sym2 is free once the instant is chosen)
		if (want && i >= 66u && i < 90u) {           // the sync: symbols 54..77 of the burst, after the CACH's 12
			d = (float)(sign * want[i - 66u]);
			mu = MU_SYNC;
		} else
			d = (float)level(v);
		err += (v - (float)level(v)) * (v - (float)level(v));
		mu = step * mu * (d - v) / n;
		for (unsigned j = 0; j < 2u * EQF + 1u; j++)
			s->w[j] += mu * x[j];
		for (unsigned j = 0; j < EQB; j++)
			s->w[2u * EQF + 1u + j] += mu * past[j];
		for (unsigned j = EQB - 1u; j; j--)
			past[j] = past[j - 1u];
		past[0] = d;
	}
	return err / 144.0f;
}

#define EQ_WINS 0.5f                 // the equalized reading is taken only when it is this much closer to the levels

#define SOFT ((int8_t *)s->m196)     // the burst's 132 symbols, 16 a level; a voice burst does not need that room for anything else

static void decide(const float *x, float a, float m)       // 144 symbols into s->cach and s->bits, and SOFT
{
	for (unsigned i = 0; i < 144u; i++) {
		float y = (x[i] - m) / a;
		int l = level(y);
		if (i >= 12u)
			SOFT[i - 12u] = (int8_t)(y > 7.0f ? 112 : y < -7.0f ? -112 : (int)(y * 16.0f));
		unsigned d = l == 3 ? 1u : l == 1 ? 0u : l == -1 ? 2u : 3u;      // +3 01, +1 00, -1 10, -3 11
		uint8_t *to = i < 12u ? s->cach : s->bits;
		unsigned k = i < 12u ? i : i - 12u;
		put(to, 2u * k, (int)(d >> 1));
		put(to, 2u * k + 1u, (int)(d & 1u));
	}
}

// slice the burst at end into s->bits and s->cach as if the levels were the right way up, in one of two ways. As it is: the
// instant from..to (quarter samples) that fits best. Equalized: at q, the sync's instant (on a distorted signal the fit misleads), then the equalizer.
// The second only when it comes much closer: on a good signal in noise the first is the better one. Returns the shift taken.
static int slice(uint32_t end, float a0, float m0, int q, int from, int to, const int8_t *want, int sign)
{
	float best = 1e30f, ba = a0, bm = m0, a = a0, m = m0, e;
	int bq = 0;

	for (int t = from; t <= to; t++) {
		float ta = a0, tm = m0;
		gather(s->sym2, end, t);
		e = fit(s->sym2, &ta, &tm);
		if (e < best) {
			best = e;
			ba = ta;
			bm = tm;
			bq = t;
			for (unsigned i = 0; i < 144u; i++)
				s->sym[i] = s->sym2[i];
		}
	}
	decide(s->sym, ba, bm);
	gDmr.dev = ba;
	gDmr.mid = bm;
	gather(s->sym, end, q);
	(void)fit(s->sym, &a, &m);
	for (unsigned p = 0; p < PASSES; p++)
		(void)equalize(a, m, want, sign, 1);
	e = equalize(a, m, want, sign, LAST);
	if (e < 0.5f)                                  // a burst that made sense: keep what was learned; noise: forget it
		memcpy(s->good, s->w, sizeof s->w);
	else
		memcpy(s->w, s->good, sizeof s->w);
	if (e >= EQ_WINS * best / 132.0f)
		return bq;
	decide(s->sym2, 1.0f, 0.0f);                   // sym2 is already in levels
	gDmr.dev = a;
	gDmr.mid = m;
	return 0;
}

#ifdef __clang__                                         // not in a hurry: as small as it gets
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)
#endif
static void turn_over(void)                          // the levels the other way up: each dibit's first bit
{
	for (unsigned i = 0; i < 33u; i++)
		s->bits[i] ^= 0xAAu;
	for (unsigned i = 0; i < 132u; i++)
		SOFT[i] = (int8_t)-SOFT[i];
	for (unsigned i = 0; i < 3u; i++)
		s->cach[i] ^= 0xAAu;
}

static uint32_t slot_type_word(void) { return field(s->bits, 98, 10) << 10 | field(s->bits, 156, 10); }

// the CACH's first part (7 of its 24 bits, spread out): which slot the burst after it is
static void cach(Track_t *k, DmrSlot_t *o)
{
	static const uint8_t AT[7] = { 0, 4, 8, 12, 14, 18, 22 };
	uint8_t w[7];

	for (unsigned i = 0; i < 7u; i++)
		w[i] = (uint8_t)bit(s->cach, AT[i]);
	if (!hamming(w, 1u, 4u, 3u, H7))
		return;
	uint8_t slot = (uint8_t)(w[1] + 1u);
	if (o->slot == slot) {
		if (k->vote < 3)
			k->vote++;
	} else if (!o->slot || --k->vote < 0) {
		o->slot = slot;
		k->vote = 0;
	}
}

#ifdef __clang__
#pragma clang attribute pop
#endif

static void voice_frames(unsigned t, unsigned at)     // at: 0 to 5, burst A to F
{
	static const uint8_t FROM[3][2] = { { 0, 18 }, { 36, 78 }, { 96, 114 } };   // a frame's first 18 symbols, and its last 18
	Track_t *k = &s->tr[t];
	DmrSlot_t *o = &gDmr.t[t];
	bool sure;

	if (at == 0u) {
		if (k->how == H_BASIC && !k->torn && !k->age)   // the call from its start, and no privacy header in it
			basic(k);
		superframe(k);
	}
	if (k->age < 255u)
		k->age++;
	if (at == 0u)
		memset(k->le, 0, sizeof k->le);
	told(k, o);
	// Who comes late does not know yet whether it is encrypted: the link control says it with burst E. Until then the voice waits (and
	// what is too old goes). When none can be read for two superframes, it is taken as not.
	sure = k->good && (k->how != H_ASK || k->age > 12u);
	if (sure && (k->how == H_BASIC || k->how == H_SURE) && k->held)
		k->held = 0;                                   // those had no key taken off
	if (sure)                                         // what waited, first
		for (unsigned f = 0; f < k->held; f++) {
			gDmr.voice++;
			DMR_Voice(t, k->hold[f]);
		}
	if (sure)
		k->held = 0;
	else if (k->held == 9u) {                         // the oldest burst makes room
		memcpy(k->hold[0], k->hold[3], sizeof k->hold[0] * 3u);
		memcpy(k->hold[3], k->hold[6], sizeof k->hold[0] * 3u);
		k->held = 6;
	}
	for (unsigned f = 0; f < 3u; f++) {
		uint8_t b[AVOICE_BITS], over[7];
		const uint8_t *key = k->keyed ? over : 0;
		int8_t y[36];
		memcpy(y, SOFT + FROM[f][0], 18);
		memcpy(y + 18, SOFT + FROM[f][1], 18);
		for (unsigned i = 0; i < 7u; i++)
			over[i] = k->ks[7u * (3u * at + f) + i];
		over[6] = (uint8_t)((over[6] & 0x80u) | (k->alg > CIPH_CLEAR));   // the lowest four bits are not voice then
		AVOICE_Mend(y, b, (int16_t *)s->sym2, &k->last, key);
		// the pieces: frame f's are in row f, burst A to C of the indicator, D to F of its parity. As sent: the sign of the symbols
		for (unsigned i = 0; i < 4u; i++) {
			static const uint8_t AT[4] = { 35, 33, 31, 29 };   // the symbols whose second bit is c3's bit 0, 1, 2, 3
			int v = y[AT[i]];
			put(k->le, (at / 3u) * 36u + f * 12u + (at % 3u) * 4u + i, v > 32 || v < -32);
		}
		if (key && k->alg != CIPH_BASIC && (b[0] ^ over[0]) == 0xF8u && (b[1] ^ over[1]) == 0x01u && (b[2] ^ over[2]) == 0xA9u)
			for (unsigned i = 0; i < 7u; i++)          // a frame of silence goes out as it is
				b[i] = (uint8_t[]){ 0xF8, 0x01, 0xA9, 0x9F, 0x8C, 0xE0, 0x80 }[i];
		if (!sure) {
			memcpy(k->hold[k->held++], b, sizeof b);
			continue;
		}
		gDmr.voice++;
		gDmr.errs = (uint8_t)(k->last.wrong / 5u + 1u);
		if (k->how < H_BASIC || k->keyed)
			DMR_Voice(t, b);
	}
	if (at == 5u)
		burst_f(k);
}

static float likeness(uint32_t e, unsigned p);

// the burst of slot t whose sync (or EMB) ends at sample end; sync: one was found there
static void burst(unsigned t, uint32_t end, bool sync)
{
	Track_t *k = &s->tr[t];
	DmrSlot_t *o = &gDmr.t[t];
	float a = sync ? (k->a < 0 ? -k->a : k->a) : k->ta, m = sync ? k->m : k->tm;
	int q;
	uint32_t next;

	if (!sync && !o->voice) {                         // nothing due here but a sync
		k->due = end + PERIOD;
		return;
	}
	if (o->voice) {
		// In a call the instant is known from the bursts before, and one burst moves it only a little: half of what a sync says,
		// a tenth of what the fit does. When every burst set it anew the noise did: by the sixth burst the errors were up by half,
		// and a fifth of a weak call's frames were lost (one NRF radio, 2026-12-26).
		if (sync) {
			float d = 4.0f * (float)(int32_t)(end - k->due) + (float)k->q - k->off;
			if (d > -8.0f && d < 8.0f) {
				k->off += K_OFFS * d;
				end = k->due;
			} else
				k->off = k->q;
		}
		int c = (int)(k->off + 100.5f) - 100;
		if (c > 2 || c < -2) {                         // half a sample and more: the next one is nearer
			int w = c > 0 ? 1 : -1;
			end += (uint32_t)w;
			k->off -= 4.0f * (float)w;
			c -= 4 * w;
		}
		q = slice(end, a, m, c, c - 1, c + 1, sync ? s->pat[k->pat] : 0, k->a < 0 ? -1 : 1);
		k->off += K_OFFD * ((float)q - k->off);
		next = end + PERIOD;
	} else {
		q = slice(end, a, m, k->q, -4, 4, sync ? s->pat[k->pat] : 0, k->a < 0 ? -1 : 1);
		k->off = (float)q;
		next = end + PERIOD + (uint32_t)(q >= 2 ? 1 : q <= -2 ? -1 : 0);
		if (q >= 2 || q <= -2)                          // next is a sample on: off counts from it
			k->off -= q > 0 ? 4.0f : -4.0f;
	}
	k->due = next;
	if (sync) {
		k->seen = end;
		bool vshape = k->voice_sync, data = false;
		unsigned dist, type = 0;
		// As a data sync the levels' sense is the opposite of the shape found. A slot type that reads right says data. One that
		// does not is a voice sync only if the levels are known to come that way up: else it is a data burst too weak to read.
		// (Until 1.6 that was played as voice: an idle channel, received weakly, sounded like jumbled speech.)
		bool dinv = vshape, known = s_pol >= 2 || s_pol <= -2, unread = false;
		if (dinv)
			turn_over();
		type = golay_decode(slot_type_word(), &dist);
		if (dist <= 1u || (dist <= 3u && known && dinv == (s_pol < 0))) {
			data = true;
			if (dist <= 1u && (gDmr.cc == 0xFF || type >> 4 == gDmr.cc))
				learn_pol(dinv, 1);
		} else if (known && dinv == (s_pol < 0))
			unread = true;
		gDmr.inv = data || unread ? dinv : !dinv;
		if (!data && !unread)
			turn_over();                              // a voice sync then
		if (k->pat == P_DS1 || k->pat == P_DS2)
			o->slot = (uint8_t)(k->pat == P_DS1 ? 1u : 2u);
		if (k->bs)
			cach(k, o);
		k->missed = 0;
		k->ta = gDmr.dev;
		k->tm = gDmr.mid;
		if (unread) {
			gDmr.dsync++;
			gDmr.st_bad++;
			if (o->voice && ++k->missed >= 2u)        // in a call one may be a misread voice sync
				call_over(k, o);
			else if (o->voice)
				k->n = 1;
			return;
		}
		if (data) {
			gDmr.dsync++;
			if (dist <= 3u) {
				gDmr.st_ok++;
				if (type >> 4 == s->stcc || (gDmr.cc == 0xFF && dist == 0u))   // twice, or without an error
					gDmr.cc = (uint8_t)(type >> 4);
				s->stcc = (uint8_t)(type >> 4);
				data_burst(k, o, type & 15u);
			}
			return;
		}
		gDmr.vsync++;
		if (!o->voice) {
			o->voice = true;
			k->last = (AVoiceLast_t){ 255, 0, 0 };
			if (!k->fresh) {                          // no header heard: who it is comes with bursts B..E
				o->known = false;
				o->emerg = false;
				o->calls++;
				k->fresh = true;
				o->src = o->dst = 0;
			}
		}
		k->n = 1;
		k->bad = 0;
		k->alive = true;
		k->frags = 0;
		voice_frames(t, 0);
		return;
	}
	// no sync where this slot's next burst was due
	if (gDmr.inv)
		turn_over();
	if (k->bs)
		cach(k, o);
	if (k->n == 0) {                                   // A was due: its sync lost in noise; once is stepped over
		k->alive = likeness(end, k->pat) > S_ALIVE;       // noise is seldom that like it
		if (k->alive)
			k->seen = end;
		if (++k->missed >= 2u && k->last.wrong > NOISY && !k->alive) {
			call_over(k, o);
			return;
		}
		k->n = 1;
		k->frags = 0;
		k->bad = 3;                                   // two bad middles more and the call is over
		voice_frames(t, 0);
		return;
	}
	unsigned dist, v = qr_decode(field(s->bits, 108, 8) << 8 | field(s->bits, 148, 8), &dist);
	if (dist <= 2u && (gDmr.cc == 0xFF || (v >> 3) == gDmr.cc || dist == 0u)) {
		gDmr.emb_ok++;
		uint8_t c = (uint8_t)(v >> 3);               // one EMB misread must not set the code the next ones are held to
		k->eccn = c != k->ecc ? 1u : k->eccn < 4u ? (uint8_t)(k->eccn + 1u) : k->eccn;
		k->ecc = c;
		if (gDmr.cc == 0xFF ? k->eccn >= 2u : k->eccn >= 4u)
			gDmr.cc = c;
		// Noise passes as an EMB one time in four (two bits may be wrong), so one alone says little: one without an error,
		// or two in a row that agree, and the call is real.
		k->proof = (uint8_t)((k->eccn > 1u ? k->proof : 0u) + 3u - dist);
		if (k->proof >= (gDmr.cc == 0xFF || c != gDmr.cc ? 4u : 3u))
			k->good = true;
		k->bad = 0;
		k->missed = 0;
		k->seen = end;
		k->ta = gDmr.dev;
		k->tm = gDmr.mid;
		if (k->n <= 4u) {
			for (unsigned i = 0; i < 32u; i++)
				put(k->emb, (k->n - 1u) * 32u + i, bit(s->bits, 116u + i));
			k->frags |= (uint8_t)(1u << (k->n - 1u));
		}
	} else {
		gDmr.emb_bad++;
		k->proof = 0;
		k->eccn = 0;
		// Three unread in a row, and the voice words are noise too: silence is better than what comes of it. While those read,
		// or the last voice sync was there, it goes on: an EMB has 16 bits and a weak call's are often unread three times over (the
		// speech was cut to pieces).
		bool noise = !k->good || (k->last.wrong > NOISY && !k->alive);
		if (k->bad >= 2u && noise)
			k->good = false;
		if (k->bad < 5u)
			k->bad++;
		if (k->bad >= 5u && noise) {
			call_over(k, o);
			return;
		}
	}
	if (k->n == 4u && k->frags == 0x0Fu)
		embedded_lc(k, o);
	voice_frames(t, k->n);
	k->n = (uint8_t)(k->n == 5u ? 0u : k->n + 1u);
}

// ---- the samples ----

// how alike the signal ending at sample e is to pattern p, squared (0..1)
static float likeness(uint32_t e, unsigned p)
{
	float sum = 0, sq = 0, dot = 0;

	for (unsigned i = 0; i < 24u; i++) {
		float v = at(e - (23u - i) * SPS);
		sum += v;
		sq += v * v;
		dot += v * (float)s->pat[p][i];
	}
	float var = sq - sum * sum / 24.0f, cov = dot - sum * s->psum[p] * (1.0f / 24.0f);
	return var > 0 ? cov * cov / (var * s->pvar[p]) : 0;
}

static void take_sync(void)                          // the best match is past its peak: which slot is it
{
	uint32_t e = s->b_at;
	unsigned t;

	for (t = 0; t < 2u; t++) {
		Track_t *k = &s->tr[t];
		if (!k->on)
			continue;
		int32_t d = (int32_t)((e - k->due + PERIOD * 8u + PERIOD / 2u) % PERIOD) - (int32_t)(PERIOD / 2u);
		if (d >= -8 && d <= 8)
			break;
	}
	if (t == 2u) {                                     // a slot not followed yet: a free place, or the one least alive
		if (s->tr[0].on && s->tr[1].on && s->br < 0.9f && e - s->tr[0].seen < 2u * PERIOD && e - s->tr[1].seen < 2u * PERIOD)
			return;                                     // both slots are well followed: a weak third is a chance likeness
		t = !s->tr[0].on ? 0u : !s->tr[1].on ? 1u : gDmr.t[0].voice != gDmr.t[1].voice ? (gDmr.t[0].voice ? 1u : 0u) :
		    (int32_t)(s->tr[0].seen - s->tr[1].seen) < 0 ? 0u : 1u;
		memset(&s->tr[t], 0, sizeof s->tr[t]);
		memset(&gDmr.t[t], 0, sizeof gDmr.t[t]);
		s->tr[t].on = true;
		gDmr.t[t].on = true;
		s->tr[t].seen = e;
	}
	Track_t *k = &s->tr[t];
	if (k->pend && s->br <= k->r)
		return;
	gDmr.syncs++;
	k->pend = true;
	k->at = e;
	{                                                // the top of the parabola through the likeness at the peak and beside it
		float b = likeness(e - 1u, s->bp), c = likeness(e + 1u, s->bp), f = b + c - 2.0f * s->br;
		float x = f < 0 ? 2.0f * (b - c) / f : 0;
		k->q = (int8_t)(x >= 1.5f ? 2 : x >= 0.5f ? 1 : x > -0.5f ? 0 : x > -1.5f ? -1 : -2);
	}
	k->r = s->br;
	k->a = s->ba;
	k->m = s->bm;
	k->pat = s->bp;
	k->bs = s->bp == P_BS;
	k->voice_sync = s->ba > 0;
}

static bool near_due(uint32_t now)
{
	for (unsigned t = 0; t < 2u; t++) {
		int32_t d = (int32_t)(now - s->tr[t].due);
		if (s->tr[t].on && d >= -4 && d <= 4)
			return true;
	}
	return false;
}

static bool look(uint32_t now)                       // is a sync's last symbol at sample now? true: at least something like it
{
	float v[24], sum = 0, sq = 0;
	bool some = false;

	for (unsigned i = 0; i < 24u; i++) {
		v[i] = at(now - (23u - i) * SPS);
		sum += v[i];
		sq += v[i] * v[i];
	}
	float var = sq - sum * sum * (1.0f / 24.0f), least = near_due(now) ? S_NEAR : S_FAR;
	if (var <= 0)
		return false;
	for (unsigned p = 0; p < NPAT; p++) {
		float dot = 0;
		for (unsigned i = 0; i < 24u; i++)
			dot += v[i] * (float)s->pat[p][i];
		float cov = dot - sum * s->psum[p] * (1.0f / 24.0f), full = var * s->pvar[p];
		some |= cov * cov > 0.45f * full;
		if (cov * cov <= least * full)                  // nearly always: no division
			continue;
		float r = cov * cov / full;
		if (r > s->br) {
			s->br = r;
			s->b_at = now;
			s->ba = cov / s->pvar[p];
			s->bm = (sum - s->ba * s->psum[p]) / 24.0f;
			s->bp = (uint8_t)p;
		}
	}
	return some;
}

static void sample(int16_t in)
{
	float f;
	const float *x;

	s->fir[s->fi] = s->fir[s->fi + NTAP] = (float)in;
	s->fi = (uint8_t)(s->fi + 1u == NTAP ? 0u : s->fi + 1u);
	x = s->fir + s->fi;                                 // the oldest
	f = x[12] * TAP[12];
	for (unsigned i = 0; i < 12u; i++)                  // the taps are the same from both ends
		f += (x[i] + x[NTAP - 1u - i]) * TAP[i];
	f = f > 32767.0f ? 32767.0f : f < -32767.0f ? -32767.0f : f;
	uint32_t now = s->n++;
	s->h[now & (HIST - 1u)] = (int16_t)f;
	if (now < HIST)
		return;
	// Looking takes most of the processor. A sync is alike for some samples around its end, so every other sample will do until
	// one looks a little like it: then the one before it and all of the next.
	bool fine = (int32_t)(s->fine - now) > 0;
	if (fine || !(now & 1u)) {
		if (look(now)) {
			if (!fine)
				look(now - 1u);
			s->fine = now + 4u;
		}
	}
	if (s->br > 0 && now - s->b_at >= 3u) {
		take_sync();
		s->br = 0;
	}
	for (unsigned t = 0; t < 2u; t++) {
		Track_t *k = &s->tr[t];
		if (!k->on)
			continue;
		if (k->pend) {
			if (now - k->at >= TAIL) {
				k->pend = false;
				burst(t, k->at, true);
			}
		} else if ((int32_t)(now - k->due) >= (int32_t)TAIL) {
			burst(t, k->due, false);
		}
		if (!k->pend && (int32_t)(now - k->seen) > (int32_t)(PERIOD * 7u)) {   // nothing real for 0.4 s: this slot is gone
			k->on = false;
			gDmr.t[t].on = false;
			gDmr.t[t].voice = false;
		}
	}
}

void DMR_Poll(void)
{
	if (!s)
		return;
	uint32_t to = s->in;                            // what is there now, not what comes meanwhile: a processor too slow for it
	while (s->out != to) {                          // must still come back (it hung until the watchdog restarted the radio)
		// A main loop held up for longer than the ring: what was overwritten is read as it is now, a few ms of nonsense, and the
		// place in the call is kept. Only far behind it starts afresh (a turn of 90 ms every time used to leave no voice at all).
		uint32_t behind = s->in - s->out;
		if (behind > RING)
			gDmr.lost++;
		if (behind > 3u * RING) {
			gDmr.lost += behind - RING / 2u;
			to = s->in;
			s->out = to - RING / 2u;
			memset(s->tr, 0, sizeof s->tr);
			gDmr.t[0].on = gDmr.t[0].voice = gDmr.t[1].on = gDmr.t[1].voice = false;
		}
		sample(s->ring[s->out++ & (RING - 1u)]);
	}
}

#ifdef __clang__
#pragma clang attribute pop
#endif
