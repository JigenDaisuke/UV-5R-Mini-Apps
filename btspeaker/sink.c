/* Open-UV5R-Mini: an A2DP sink, the host side of a Bluetooth speaker (sink.h). Written from the Bluetooth specifications (L2CAP, SDP, AVDTP, A2DP);
 * the SDP server is the one of AUDIO LINK. */
#include "sink.h"

#define CID_SIG   1u
#define LCID_SIG  0x40u
#define LCID_SDP  0x42u
#define PSM_SDP   1u
#define PSM_AVDTP 0x19u
#define SEID      1u

typedef struct { uint16_t lcid, rcid, mtu; uint8_t st; bool our_ack, peer_cfg; } Ch_t;   /* st: 0 free, 2 configuring, 3 open */
static Ch_t s_sig = { .lcid = LCID_SIG }, s_med = { .lcid = SINK_CID_MEDIA }, s_sdp = { .lcid = LCID_SDP };
static const SppHost_t *s_h;
static uint16_t s_handle;
static bool     s_up;
static uint8_t  s_ident, s_state, s_conf[4];
static uint8_t  s_rx[200], s_tx[200];
static uint16_t s_rx_n, s_rx_need;

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static void mcopy(uint8_t *d, const uint8_t *s, uint16_t n) { while (n--) *d++ = *s++; }

static int l2send(uint16_t cid, uint16_t n)
{
	put16(s_tx, n);
	put16(s_tx + 2, cid);
	return s_up && s_h && s_h->send ? s_h->send(s_handle, s_tx, (uint16_t)(n + 4u)) : -1;
}

static void sig(uint8_t code, uint8_t ident, const uint8_t *d, uint16_t n)
{
	s_tx[4] = code;
	s_tx[5] = ident;
	put16(s_tx + 6, n);
	mcopy(s_tx + 8, d, n);
	(void)l2send(CID_SIG, (uint16_t)(n + 4u));
}

static void l2_config_req(Ch_t *c)
{
	uint8_t b[8];

	put16(b, c->rcid);
	put16(b + 2, 0);
	b[4] = 1; b[5] = 2;                  /* the biggest frame we take */
	put16(b + 6, c == &s_med ? SINK_MTU : 190u);
	sig(0x04, ++s_ident ? s_ident : ++s_ident, b, 8);
}

/* ------------------------------------------------------------------------------------------------- SDP: one record, "audio sink" */
static const uint8_t REC[] = {
	0x09, 0x00, 0x00, 0x0A, 0x00, 0x01, 0x00, 0x01,
	0x09, 0x00, 0x01, 0x35, 0x03, 0x19, 0x11, 0x0B,
	0x09, 0x00, 0x04, 0x35, 0x10, 0x35, 0x06, 0x19, 0x01, 0x00, 0x09, 0x00, 0x19, 0x35, 0x06, 0x19, 0x00, 0x19, 0x09, 0x01, 0x03,
	0x09, 0x00, 0x05, 0x35, 0x03, 0x19, 0x10, 0x02,
	0x09, 0x00, 0x09, 0x35, 0x08, 0x35, 0x06, 0x19, 0x11, 0x0D, 0x09, 0x01, 0x03,
	0x09, 0x03, 0x11, 0x09, 0x00, 0x02,  /* a speaker */
};

/* does the search ask for something the record holds? (16 bit UUIDs; anything longer is taken as yes) */
static bool sdp_wanted(const uint8_t *p, uint16_t n)
{
	static const uint16_t OURS[] = { 0x110Bu, 0x0100u, 0x0019u, 0x1002u, 0x110Du };

	for (uint16_t i = 2; i < n; i = (uint16_t)(i + 3u)) {
		if (p[i] != 0x19u || i + 3u > n)
			return true;
		for (unsigned k = 0; k < sizeof OURS / sizeof OURS[0]; k++)
			if ((uint16_t)(p[i + 1] << 8 | p[i + 2]) == OURS[k])
				return true;
	}
	return false;
}

/* The answer keeps to the frame the other side takes (48 bytes for some headsets) and to the byte count it asked for; what is left is
 * fetched with the continuation state (our offset). A longer answer is thrown away, and the headset waits 30 seconds for another. */
static void sdp_pdu(const uint8_t *d, uint16_t n)
{
	static uint8_t all[sizeof REC + 4];
	uint16_t total, max, off = 0, room, chunk, m, at, pl;
	uint8_t pid;

	if (n < 8u || (d[0] != 0x04u && d[5] != 0x35u))   /* the attribute request has a record handle there */
		return;
	pid = d[0];
	s_tx[5] = d[1];
	s_tx[6] = d[2];
	pl = (uint16_t)(d[6] + 2u);                /* the search pattern, or the start of the record handle */
	if (pid == 0x02u) {                        /* service search: one record, its handle, or none */
		bool ours = sdp_wanted(d + 5, pl <= n - 5u ? pl : (uint16_t)(n - 5u));

		s_tx[4] = 0x03;
		s_tx[9] = 0; s_tx[10] = ours; s_tx[11] = 0; s_tx[12] = ours;
		at = 13;
		if (ours) {
			s_tx[13] = 0; s_tx[14] = 1; s_tx[15] = 0; s_tx[16] = 1;
			at = 17;
		}
		s_tx[at++] = 0;
		m = (uint16_t)(at - 9u);
	} else if (pid == 0x04u || pid == 0x06u) { /* service attributes, or search and attributes (a list of lists) */
		if (pid == 0x06u) {
			bool ours = sdp_wanted(d + 5, pl <= n - 5u ? pl : (uint16_t)(n - 5u));

			at = (uint16_t)(5u + pl);
			all[0] = 0x35;
			all[1] = ours ? (uint8_t)(sizeof REC + 2u) : 0;
			all[2] = 0x35;
			all[3] = (uint8_t)sizeof REC;
			mcopy(all + 4, REC, sizeof REC);
			total = ours ? (uint16_t)(sizeof REC + 4u) : 2u;
		} else {
			at = 9;                            /* after the record handle */
			all[0] = 0x35;
			all[1] = (uint8_t)sizeof REC;
			mcopy(all + 2, REC, sizeof REC);
			total = (uint16_t)(sizeof REC + 2u);
		}
		if (at + 4u > n)
			return;
		max = (uint16_t)(d[at] << 8 | d[at + 1]);
		at = (uint16_t)(at + 2u);
		at = (uint16_t)(at + 2u + d[at + 1]);  /* the attribute list: all of the record is given whatever it names */
		if (at + 3u <= n && d[at] == 2u)
			off = (uint16_t)(d[at + 1] << 8 | d[at + 2]);
		if (off > total)
			off = total;
		room = s_sdp.mtu > 58u ? 58u - 10u : (uint16_t)(s_sdp.mtu - 10u);   /* header 5, count 2, continuation 3 */
		chunk = (uint16_t)(total - off);
		if (chunk > room)
			chunk = room;
		if (chunk > max)
			chunk = max;
		s_tx[4] = (uint8_t)(pid + 1u);
		s_tx[9] = 0; s_tx[10] = (uint8_t)chunk;
		mcopy(s_tx + 11, all + off, chunk);
		at = (uint16_t)(11u + chunk);
		off = (uint16_t)(off + chunk);
		if (off < total) {
			s_tx[at++] = 2;
			s_tx[at++] = (uint8_t)(off >> 8);
			s_tx[at++] = (uint8_t)off;
		} else
			s_tx[at++] = 0;
		m = (uint16_t)(at - 9u);
	} else {
		s_tx[4] = 0x01;
		s_tx[9] = 0; s_tx[10] = 3;
		m = 2;
	}
	s_tx[7] = (uint8_t)(m >> 8);
	s_tx[8] = (uint8_t)m;
	(void)l2send(s_sdp.rcid, (uint16_t)(5u + m));
}

/* ------------------------------------------------------------------------------------------------- AVDTP: the phone asks, we answer */
static void answer(uint8_t head, uint8_t type, const uint8_t *p, uint8_t n)
{
	s_tx[4] = (uint8_t)((head & 0xF0u) | type);   /* s_tx[5]: the signal, set by avdtp_rx */
	mcopy(s_tx + 6, p, n);
	(void)l2send(s_sig.rcid, (uint16_t)(n + 2u));
}

/* the codec part of a configuration: SBC, one choice each, what our decoder takes. 0, or the A2DP error */
static uint8_t check(const uint8_t *p, uint16_t n, uint8_t *cat)
{
	bool media = false;

	for (uint16_t i = 0; i + 2u <= n && i + 2u + p[i + 1] <= n; i = (uint16_t)(i + 2u + p[i + 1])) {
		const uint8_t *c = p + i + 2;

		*cat = p[i];
		if (p[i] != 7u)
			continue;
		if (p[i + 1] < 6u || c[0] || c[1])
			return 0xC1;                 /* not a codec of ours */
		if (!(c[2] & 0x30u) || !(c[3] & 4u) || c[5] > SINK_BITPOOL || c[4] > c[5])
			return 0xC2;
		mcopy(s_conf, c + 2, 4);
		media = true;
	}
	*cat = 7;
	return media ? 0 : 0x29;             /* a configuration we do not take */
}

static void avdtp_rx(const uint8_t *d, uint16_t n)
{
	static const uint8_t SEP[2] = { SEID << 2, 0x08 };   /* audio, sink */
	static const uint8_t CAPS[10] = { 1, 0, 7, 6, 0, 0, 0x3F, 0xF7, 2, SINK_BITPOOL };   /* 44.1 and 48 kHz, all modes and blocks, 8 subbands */
	uint8_t id, e[2] = { 0, 0 };

	if (n < 2u || (d[0] & 0x0Fu))        /* a command in one packet */
		return;
	id = d[1] & 0x3Fu;
	s_tx[5] = id;
	switch (id) {
	case 0x01:                           /* discover */
		e[0] = s_state >= SINK_CONFIG ? 2u : 0u;   /* in use */
		e[0] |= SEP[0]; e[1] = SEP[1];
		answer(d[0], 2, e, 2);
		return;
	case 0x02: case 0x0C:                /* capabilities, all capabilities */
		answer(d[0], 2, CAPS, sizeof CAPS);
		return;
	case 0x03: case 0x05:                /* set configuration (our end, theirs, the services), reconfigure (our end, the services) */
		if (n > (id == 3u ? 4u : 3u))
			e[1] = check(d + (id == 3u ? 4 : 3), (uint16_t)(n - (id == 3u ? 4u : 3u)), &e[0]);
		else
			e[1] = 0x11;
		if (id == 3u && s_state >= SINK_CONFIG)
			e[1] = 0x13;                 /* in use */
		if (e[1]) {
			answer(d[0], 3, e, 2);
			return;
		}
		if (id == 3u)
			s_state = SINK_CONFIG;
		break;
	case 0x04: {                         /* what is configured */
		uint8_t c[10] = { 1, 0, 7, 6, 0, 0 };

		mcopy(c + 6, s_conf, 4);
		answer(d[0], 2, c, 10);
		return;
	}
	case 0x06:                           /* open: the media channel comes next */
		s_state = SINK_OPEN;
		break;
	case 0x07:                           /* start */
		if (s_state < SINK_OPEN) {
			e[0] = SEID << 2; e[1] = 0x31;
			answer(d[0], 3, e, 2);
			return;
		}
		s_state = SINK_STREAM;
		break;
	case 0x09:                           /* suspend */
		if (s_state == SINK_STREAM)
			s_state = SINK_OPEN;
		break;
	case 0x08: case 0x0A:                /* close, abort */
		s_state = SINK_LINK;
		break;
	default:
		answer(d[0], 1, e, 0);           /* not ours */
		return;
	}
	answer(d[0], 2, e, 0);
}

/* ------------------------------------------------------------------------------------------------- L2CAP */
static Ch_t *by_lcid(uint16_t cid) { return cid == LCID_SIG ? &s_sig : cid == SINK_CID_MEDIA ? &s_med : cid == LCID_SDP ? &s_sdp : 0; }

static void l2_sig(const uint8_t *d, uint16_t n)
{
	while (n >= 4u) {
		uint8_t code = d[0], id = d[1], b[8];
		uint16_t len = get16(d + 2);
		const uint8_t *p = d + 4;
		Ch_t *c = 0;

		if ((uint32_t)len + 4u > n)
			return;
		switch (code) {
		case 0x02:                       /* a channel to us: SDP, then AVDTP twice, its signals first and the sound second */
			if (len < 4u)
				break;
			if (get16(p) == PSM_SDP)
				c = &s_sdp;
			else if (get16(p) == PSM_AVDTP)
				c = s_sig.st ? &s_med : &s_sig;
			if (c && c->st)
				c = 0;
			if (c) {
				c->rcid = get16(p + 2);
				c->st = 2;
				c->our_ack = c->peer_cfg = false;
				c->mtu = c == &s_sdp ? 48u : 672u;
			}
			put16(b, c ? c->lcid : 0);
			put16(b + 2, get16(p + 2));
			put16(b + 4, c ? 0u : 2u);   /* refused: this PSM is not supported */
			put16(b + 6, 0);
			sig(0x03, id, b, 8);
			if (c)
				l2_config_req(c);
			break;
		case 0x04:                       /* configuration request: dcid, flags, options */
			c = len >= 4u ? by_lcid(get16(p)) : 0;
			if (!c || !c->st)
				break;
			for (uint16_t i = 4; i + 2u <= len; i = (uint16_t)(i + 2u + p[i + 1]))
				if (p[i] == 1u && p[i + 1] == 2u && i + 4u <= len)
					c->mtu = get16(p + i + 2);
			put16(b, c->rcid);
			put16(b + 2, get16(p + 2) & 1u);
			put16(b + 4, 0);
			sig(0x05, id, b, 6);
			if (get16(p + 2) & 1u)       /* more of it follows */
				break;
			c->peer_cfg = true;
			if (c->our_ack)
				c->st = 3;
			break;
		case 0x05:                       /* configuration response: scid, flags, result */
			c = len >= 6u ? by_lcid(get16(p)) : 0;
			if (!c || c->st != 2u || get16(p + 4) != 0u)
				break;
			c->our_ack = true;
			if (c->peer_cfg)
				c->st = 3;
			break;
		case 0x06:                       /* disconnection request: dcid, scid */
			c = len >= 4u ? by_lcid(get16(p)) : 0;
			if (!c)
				break;
			sig(0x07, id, p, 4);
			c->st = 0;
			if (c == &s_sig || c == &s_med)
				s_state = SINK_LINK;
			break;
		case 0x08:                       /* echo */
			if (len <= 64u)
				sig(0x09, id, p, len);
			break;
		case 0x0A:                       /* information request: not supported */
			put16(b, len >= 2u ? get16(p) : 0);
			put16(b + 2, 1);
			sig(0x0B, id, b, 4);
			break;
		default:
			break;
		}
		n = (uint16_t)(n - 4u - len);
		d += 4u + len;
	}
}

/* ------------------------------------------------------------------------------------------------- the SPP_ interface that btc.c uses */
void SPP_Init(const SppHost_t *host) { s_h = host; s_up = false; s_state = SINK_IDLE; }
void SPP_Secure(bool on) { (void)on; }   /* the phone sees to it before it opens a channel */

void SPP_LinkUp(uint16_t handle)
{
	s_handle = handle;
	s_up = true;
	s_sig.st = s_med.st = s_sdp.st = 0;
	s_rx_n = s_rx_need = 0;
	s_state = SINK_LINK;
}

void SPP_LinkDown(void)
{
	s_up = false;
	s_sig.st = s_med.st = s_sdp.st = 0;
	s_state = SINK_IDLE;
}

void SPP_Acl(uint16_t handle, uint8_t flags, const uint8_t *data, uint16_t len)
{
	uint16_t cid;

	if (!s_up || handle != s_handle)
		return;
	if ((flags & 3u) != 1u) {
		s_rx_n = s_rx_need = 0;
		if (len < 4u || (uint32_t)get16(data) + 4u > sizeof s_rx)
			return;
		s_rx_need = (uint16_t)(get16(data) + 4u);
	} else if (!s_rx_need)
		return;
	if ((uint32_t)s_rx_n + len > s_rx_need)
		len = (uint16_t)(s_rx_need - s_rx_n);
	mcopy(s_rx + s_rx_n, data, len);
	s_rx_n = (uint16_t)(s_rx_n + len);
	if (s_rx_n != s_rx_need)
		return;
	len = (uint16_t)(s_rx_need - 4u);
	cid = get16(s_rx + 2);
	s_rx_n = s_rx_need = 0;
	if (cid == CID_SIG)
		l2_sig(s_rx + 4, len);
	else if (cid == LCID_SIG && s_sig.st == 3)
		avdtp_rx(s_rx + 4, len);
	else if (cid == LCID_SDP && s_sdp.st == 3)
		sdp_pdu(s_rx + 4, len);
}

bool SPP_Open(void) { return false; }
int  SPP_Write(const uint8_t *data, uint16_t len) { (void)data; (void)len; return 0; }

uint8_t SINK_State(void) { return s_state; }

/* a media frame's sound: past the RTP header and the byte that counts the SBC frames. 0: none */
uint16_t SINK_Media(const uint8_t *f, uint16_t n, uint16_t *at)
{
	uint16_t h;

	if (n < 13u || (f[0] & 0xC0u) != 0x80u)
		return 0;
	h = (uint16_t)(12u + 4u * (f[0] & 15u));
	if (f[0] & 0x10u) {                  /* a header extension */
		if (h + 4u > n)
			return 0;
		h = (uint16_t)(h + 4u + 4u * (f[h + 2] << 8 | f[h + 3]));
	}
	if (h + 1u >= n || (f[h] & 0x80u))   /* (a frame in several packets: only with frames larger than ours) */
		return 0;
	*at = (uint16_t)(h + 1u);
	return (uint16_t)(n - h - 1u);
}
