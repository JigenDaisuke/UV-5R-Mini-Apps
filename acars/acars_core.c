/* ACARS decoder core. See acars_core.h.
 *
 * Input: 24 kHz int16 audio (AM demodulated). ACARS is 2400 bit/s MSK: 2400 Hz is a
 * bit equal to the previous one, 1200 Hz is a change (NRZI); characters are 7-bit
 * ASCII, LSB first, odd parity in bit 7. Frame: '+' '*' SYN SYN SOH, then mode,
 * 7-char address, ack, 2-char label, block id, [STX text] ETX/ETB, BCS (2 raw bytes,
 * CRC-16/KERMIT low first), DEL. The BCS covers mode..suffix including parity bits.
 */
#include "acars_core.h"

/* 17-tap Hamming low-pass, fc 1400 Hz at 24 kHz (passes 1200 and 2400 Hz). */
static const float acars_fir[17] = {
	0.00081484f, 0.00350719f, 0.01134731f, 0.02755663f, 0.05261870f,
	0.08334614f, 0.11345512f, 0.13553190f, 0.14364438f, 0.13553190f,
	0.11345512f, 0.08334614f, 0.05261870f, 0.02755663f, 0.01134731f,
	0.00350719f, 0.00081484f,
};

/* local oscillator: cos/sin of 2*pi*1800/24000 */
#define OSC_CW  0.891006524f
#define OSC_SW  0.453990500f
#define OSC_RENORM 1024u

#define GATE_RATIO  0.06f
#define GATE_DECAY  0.9994f
#define EDGE_HI     0.03f
#define PLL_GAIN    0.25f

/* 40 bits of "+ * SYN SYN SOH" (0xAB, 0x2A, 0x16, 0x16, 0x01), each LSB first, first bit at bit 39. */
#define SYNC_NORMAL 0xD554686880ULL
#define SYNC_COMP   0x2AAB97977FULL

#ifdef __clang__
#pragma clang attribute push (__attribute__((target("arch=r3"))), apply_to = function)
#endif

static void arr_zero(void *p, uint32_t n)
{
	uint8_t *b = (uint8_t *)p;
	while (n--)
		*b++ = 0;
}

uint16_t acars_crc_kermit(uint16_t crc, const uint8_t *p, uint32_t n)
{
	while (n--) {
		crc ^= *p++;
		for (uint8_t i = 0; i < 8u; i++)
			crc = (crc & 1u) ? (uint16_t)((crc >> 1) ^ 0x8408u) : (uint16_t)(crc >> 1);
	}
	return crc;
}

static bool printable(uint8_t c)
{
	return c >= 0x20u && c < 0x7Fu;
}

static void decoder_math_reset(AcarsDecoder *d)
{
	/* everything before the message ring, then the ring itself */
	arr_zero(d, (uint32_t)((uint8_t *)&d->msg - (uint8_t *)d));
	d->osc_i = 1.0f;
	d->osc_si = 0.0f;
	d->prev_bit = 1u;
	d->ring_head = 0;
	d->ring_tail = 0;
}

static void framer_reset(AcarsDecoder *d)
{
	d->hist = 0;
	d->hist_n = 0;
	d->collect = 0;
	d->inv = 0;
	d->bitn = 0;
	d->curbyte = 0;
	d->frame_len = 0;
	d->body_len = 0;
	d->after = 0;
	d->suffix_more = 0;
}

static void parse_frame(AcarsDecoder *d)
{
	const uint8_t *f = d->frame;
	uint16_t bl = d->body_len;
	AcarsMsg m;

	arr_zero(&m, sizeof m);
	m.mode = (char)(f[0] & 0x7Fu);

	/* address: 7 characters, left-padded with '.' or NUL (broadcast) */
	bool all_zero = true;
	for (unsigned i = 1; i <= 7u; i++)
		if (f[i] & 0x7Fu)
			all_zero = false;
	if (all_zero) {
		m.reg[0] = 'A'; m.reg[1] = 'L'; m.reg[2] = 'L'; m.reg[3] = 0;
	} else {
		uint8_t n = 0;
		bool started = false;
		for (unsigned i = 1; i <= 7u; i++) {
			uint8_t c = f[i] & 0x7Fu;
			if (!started && (c == '.' || c == 0))
				continue;
			started = true;
			m.reg[n++] = printable(c) ? (char)c : '.';
		}
		m.reg[n] = 0;
		if (n == 0) {
			m.reg[0] = 'A'; m.reg[1] = 'L'; m.reg[2] = 'L'; m.reg[3] = 0;
		}
	}

	/* technical acknowledgement */
	{
		uint8_t a = f[8] & 0x7Fu;
		m.ack = a == 0x15u ? '!' : (printable(a) ? (char)a : '?');
	}

	/* label: two characters; DEL as the second character of "_d" is shown as 'd' */
	{
		uint8_t c0 = f[9] & 0x7Fu, c1 = f[10] & 0x7Fu;
		m.label[0] = printable(c0) ? (char)c0 : '?';
		m.label[1] = c1 == 0x7Fu ? 'd' : (printable(c1) ? (char)c1 : '?');
		m.label[2] = 0;
	}

	/* block id and direction */
	{
		uint8_t b = f[11] & 0x7Fu;
		m.bid = printable(b) ? (char)b : ' ';
		if (b >= '0' && b <= '9')
			m.dir = 0;
		else if (b >= 'A' && b <= 'Z')
			m.dir = 1;
		else
			m.dir = 2;
	}

	/* text: STX (0x02) after the block id when there is text; suffix ETX/ETB ends it */
	char raw[ACARS_TEXT_MAX + 1];
	uint16_t raw_n = 0;
	uint16_t start = ((f[12] & 0x7Fu) == 0x02u) ? 13u : 12u;
	uint16_t end = bl > 0 ? (uint16_t)(bl - 1u) : 0;   /* suffix index */
	if (end > start) {
		for (uint16_t i = start; i < end && raw_n < ACARS_TEXT_MAX; i++) {
			uint8_t c = f[i] & 0x7Fu;
			raw[raw_n++] = printable(c) ? (char)c : ' ';
		}
	}
	raw[raw_n] = 0;

	uint16_t body_off = 0;
	if (m.dir == 0 && raw_n >= 10u) {
		/* downlink text starts with message sequence number (4) + flight id (6) */
		for (unsigned i = 0; i < 4u; i++) m.msn[i] = raw[i];
		m.msn[4] = 0;
		for (unsigned i = 0; i < 6u; i++) m.flight[i] = raw[4u + i];
		m.flight[6] = 0;
		body_off = 10u;
	}
	uint8_t tn = 0;
	for (uint16_t i = body_off; i < raw_n && tn < ACARS_TEXT_MAX; i++)
		m.text[tn++] = raw[i];
	m.text[tn] = 0;
	m.text_len = tn;
	m.more = d->suffix_more;
	m.raw_len = bl;
	m.seq = d->good;

	d->head = (uint8_t)((d->head + 1u) % ACARS_KEEP);
	d->msg[d->head] = m;
	if (d->nmsg < ACARS_KEEP)
		d->nmsg++;
	if (d->on_msg)
		d->on_msg(d->user, &d->msg[d->head]);
}

static void frame_byte(AcarsDecoder *d, uint8_t b)
{
	if (d->frame_len >= ACARS_FRAME_MAX) {
		d->bad++;
		framer_reset(d);
		return;
	}
	d->frame[d->frame_len++] = b;
	uint16_t n = d->frame_len;

	if (d->body_len == 0u) {
		if (n <= 12u)
			return;                 /* mode, address, ack, label, block id */
		if (n == 13u) {
			uint8_t v = b & 0x7Fu;
			if (v == 0x02u)
				return;             /* STX: text follows */
			if (v == 0x03u || v == 0x17u) {
				d->body_len = 13u;
				d->suffix_more = (uint8_t)(v == 0x17u);
				d->after = 1u;
				return;
			}
			d->bad++;
			framer_reset(d);
			return;
		}
		/* inside text */
		{
			uint8_t v = b & 0x7Fu;
			if (v == 0x03u || v == 0x17u) {
				d->body_len = n;
				d->suffix_more = (uint8_t)(v == 0x17u);
				d->after = 1u;
				return;
			}
			if (n >= 13u + ACARS_TEXT_MAX + 1u) {
				d->bad++;
				framer_reset(d);
			}
		}
		return;
	}

	if (d->after == 1u) {
		d->after = 2u;              /* BCS low */
		return;
	}
	if (d->after == 2u) {
		d->after = 3u;              /* BCS high */
		return;
	}
	/* DEL */
	if ((b & 0x7Fu) == 0x7Fu) {
		uint16_t crc = acars_crc_kermit(0u, d->frame, (uint32_t)d->body_len + 2u);
		if (crc == 0u) {
			d->good++;
			parse_frame(d);
		} else {
			d->bad++;
		}
	} else {
		d->bad++;
	}
	framer_reset(d);
}

static void framer_bit(AcarsDecoder *d, uint8_t bit)
{
	bit &= 1u;
	if (!d->collect) {
		d->hist = ((d->hist << 1) | (uint64_t)bit) & 0xFFFFFFFFFFULL;
		if (d->hist_n < 40u)
			d->hist_n++;
		if (d->hist_n == 40u) {
			if (d->hist == SYNC_NORMAL) {
				d->collect = 1u;
				d->inv = 0x00u;
				d->bitn = 0;
				d->curbyte = 0;
				d->frame_len = 0;
				d->body_len = 0;
				d->after = 0;
				d->suffix_more = 0;
			} else if (d->hist == SYNC_COMP) {
				d->collect = 1u;
				d->inv = 0xFFu;     /* NRZI started in the other state: every bit is inverted */
				d->bitn = 0;
				d->curbyte = 0;
				d->frame_len = 0;
				d->body_len = 0;
				d->after = 0;
				d->suffix_more = 0;
			}
		}
		return;
	}
	d->curbyte |= (uint8_t)(bit << d->bitn);
	if (++d->bitn == 8u) {
		uint8_t b = (uint8_t)(d->curbyte ^ d->inv);
		d->curbyte = 0;
		d->bitn = 0;
		frame_byte(d, b);
	}
}

void acars_decoder_feed(AcarsDecoder *d, const int16_t *x, uint32_t n)
{
	while (n--) {
		float v = (float)(*x++) * (1.0f / 32768.0f);
		float oi = d->osc_i, os = d->osc_si;
		float xi = v * oi;
		float xq = -v * os;
		/* advance oscillator */
		d->osc_i = oi * OSC_CW - os * OSC_SW;
		d->osc_si = os * OSC_CW + oi * OSC_SW;
		if ((++d->osc_n & (OSC_RENORM - 1u)) == 0u) {
			float inv = 1.5f - 0.5f * (d->osc_i * d->osc_i + d->osc_si * d->osc_si);
			d->osc_i *= inv;
			d->osc_si *= inv;
		}
		/* FIR low-pass on I and Q */
		uint8_t idx = d->fi_idx;
		d->fi[idx] = xi;
		d->fq[idx] = xq;
		idx = (uint8_t)((idx + 1u) % 17u);
		d->fi_idx = idx;
		float I = 0.0f, Q = 0.0f;
		unsigned k = idx;
		for (unsigned j = 0; j < 17u; j++) {
			float h = acars_fir[j];
			I += h * d->fi[k];
			Q += h * d->fq[k];
			if (++k == 17u)
				k = 0;
		}
		float mag = I * I + Q * Q;
		float disc = d->have ? (Q * d->pI - I * d->pQ) / (mag + 1e-9f) : 0.0f;
		d->pI = I;
		d->pQ = Q;
		d->have = 1u;

		/* carrier gate: only track the bit clock while there is signal */
		float env = d->env * GATE_DECAY;
		if (mag > env)
			env = mag;
		d->env = env;
		bool act = env > 1e-12f && mag > env * GATE_RATIO;
		if (act && !d->active) {
			d->phase = 0.0f;
			d->acc = 0.0f;
			d->state = 0;
			d->pending = 0;
			d->prev_bit = 1u;
			framer_reset(d);
		}
		if (!act) {
			d->active = 0;
			d->state = 0;
			d->pending = 0;
			d->acc = 0.0f;
			continue;
		}
		d->active = 1u;

		/* FM discriminator sign with hysteresis -> tone edge -> PLL nudge */
		{
			int8_t want = disc > EDGE_HI ? 1 : (disc < -EDGE_HI ? -1 : 0);
			if (want && want != d->state) {
				d->state = want;
				float err = d->phase + 5.0f;
				while (err >= 10.0f) err -= 10.0f;
				while (err < 0.0f) err += 10.0f;
				err -= 5.0f;
				d->phase -= err * PLL_GAIN;
			}
		}

		/* integrate the discriminator around the bit centre; emit a bit at the symbol end */
		if (d->phase >= 2.0f && d->phase < 8.0f)
			d->acc += disc;
		d->phase += 1.0f;
		if (d->phase >= 10.0f) {
			uint8_t tone = d->acc >= 0.0f ? 1u : 0u;   /* 1: 2400 Hz (same), 0: 1200 Hz (change) */
			uint8_t bit = tone ? d->prev_bit : (uint8_t)!d->prev_bit;
			d->prev_bit = bit;
			framer_bit(d, bit);
			d->acc = 0.0f;
			d->phase -= 10.0f;
		}
	}
}

#ifdef __clang__
#pragma clang attribute pop
#endif

void acars_decoder_init(AcarsDecoder *d, void (*on_msg)(void *user, const AcarsMsg *m), void *user)
{
	arr_zero(d, sizeof *d);
	d->osc_i = 1.0f;
	d->osc_si = 0.0f;
	d->prev_bit = 1u;
	d->on_msg = on_msg;
	d->user = user;
}

void acars_decoder_flush(AcarsDecoder *d)
{
	decoder_math_reset(d);
}

void acars_decoder_ring_push(AcarsDecoder *d, const int16_t *x, uint32_t n)
{
	uint16_t h = d->ring_head, t = d->ring_tail;
	uint32_t room = ACARS_RING_SIZE - (uint16_t)(h - t);
	if (room < n)
		n = room;
	for (uint32_t i = 0; i < n; i++) {
		d->ring[(uint16_t)(h & (ACARS_RING_SIZE - 1u))] = x[i];
		h++;
	}
	d->ring_head = h;
}

uint32_t acars_decoder_ring_process(AcarsDecoder *d, uint32_t max_samples)
{
	uint32_t done = 0;
	int16_t buf[64];
	while (done < max_samples) {
		uint16_t t = d->ring_tail, h = d->ring_head;
		uint32_t avail = (uint16_t)(h - t);
		if (!avail)
			break;
		uint32_t take = avail;
		if (take > max_samples - done)
			take = max_samples - done;
		if (take > sizeof buf / sizeof buf[0])
			take = (uint32_t)(sizeof buf / sizeof buf[0]);
		for (uint32_t i = 0; i < take; i++)
			buf[i] = d->ring[(uint16_t)(t + i) & (ACARS_RING_SIZE - 1u)];
		d->ring_tail = (uint16_t)(t + take);
		acars_decoder_feed(d, buf, take);
		done += take;
	}
	return done;
}

const AcarsMsg *acars_msg(const AcarsDecoder *d, unsigned back)
{
	if (back >= d->nmsg)
		return 0;
	unsigned i = (d->head + ACARS_KEEP - back) % ACARS_KEEP;
	return &d->msg[i];
}
