/* Open-UV5R-Mini: RFCOMM, the serial port beside the sound (rfcomm.h). Written from the ETSI TS 07.10 and Bluetooth RFCOMM specifications. */
#include "rfcomm.h"

#define DLCI_OURS (SPP_CHANNEL * 2u)     /* the phone opens the channel: its D bit is 0 (RFCOMM 5.4) */
#define N1        64u                    /* what the phone may put in one frame, and how many frames before we took them: the system keeps */
#define CREDITS   4u                     /* 256 bytes for the remote control */

static struct {
	bool     mux;                        /* the multiplexer (DLCI 0) is up */
	bool     open;                       /* the serial DLC is up */
	bool     credit;                     /* credit based flow control was agreed in PN */
	bool     fc;                         /* the phone said stop (MSC FC) */
	uint8_t  n1;                         /* the biggest frame payload the phone takes */
	uint16_t credits;                    /* frames we may still send */
	uint8_t  owe;                        /* frames taken, and the phone does not know yet that it may send as many again */
} s_rf;

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

void RFC_Reset(void) { s_rf.mux = s_rf.open = s_rf.credit = s_rf.fc = false; s_rf.n1 = 0; s_rf.credits = 0; s_rf.owe = 0; }
bool RFC_Open(void) { return s_rf.open; }

static uint8_t fcs(const uint8_t *data, uint8_t len)
{
	uint8_t crc = 0xFF;

	while (len--) {
		crc ^= *data++;
		for (int k = 0; k < 8; k++)
			crc = (uint8_t)((crc & 1u) ? (crc >> 1) ^ 0xE0u : crc >> 1);
	}
	return (uint8_t)(0xFFu - crc);
}

/* One RFCOMM frame to the phone. cr: the C/R bit as we set it (we are the responder: 1 for UA and DM, 0 for commands and
 * data). len bytes of data follow the header. */
static int rf_send(uint8_t dlci, uint8_t cr, uint8_t ctrl, const uint8_t *data, uint16_t len)
{
	uint8_t *p = SINK_Frame();
	unsigned k = 0;
	uint8_t fcs_len = (ctrl & 0xEFu) == 0xEFu ? 2u : 3u;   /* UIH: the address and control; else also the length */

	p[k++] = (uint8_t)(dlci << 2 | cr << 1 | 1u);
	p[k++] = ctrl;
	if (len < 128u)
		p[k++] = (uint8_t)(len << 1 | 1u);
	else {
		p[k++] = (uint8_t)(len << 1);
		p[k++] = (uint8_t)(len >> 7);
	}
	for (uint16_t i = 0; i < len; i++)
		p[k + i] = data[i];
	k += len;
	p[k] = fcs(p, fcs_len);
	return SINK_SendSerial((uint16_t)(k + 1u));
}

/* credits for the phone: a UIH frame with the P/F bit set, no data, the credit byte after the length */
static int rf_credit(uint8_t credits)
{
	uint8_t *p = SINK_Frame();

	p[0] = (uint8_t)(DLCI_OURS << 2 | 1u);
	p[1] = 0xFF;
	p[2] = 1;                            /* length 0 */
	p[3] = credits;
	p[4] = fcs(p, 2);
	return SINK_SendSerial(5);
}

/* a multiplexer message in a UIH frame on DLCI 0 (cr 0: ours, a command; the type byte's C/R bit says what it is) */
static void mcc_send(uint8_t type, uint8_t cmd, const uint8_t *v, uint8_t n)
{
	uint8_t b[16];

	b[0] = (uint8_t)(type << 2 | (cmd ? 2u : 0u) | 1u);
	b[1] = (uint8_t)(n << 1 | 1u);
	for (uint8_t i = 0; i < n; i++)
		b[2 + i] = v[i];
	rf_send(0, 0, 0xEF, b, (uint16_t)(n + 2u));
}

static void send_msc(void)
{
	uint8_t v[2] = { (uint8_t)(DLCI_OURS << 2 | 3u), 0x8D };   /* EA, RTC, RTR, DV: ready for data */

	mcc_send(0x38, 1, v, 2);
}

static void mcc(const uint8_t *d, uint16_t n)
{
	while (n >= 2u) {
		uint8_t type = d[0] >> 2, cr = (d[0] >> 1) & 1u, len;
		uint8_t v[16];

		if (!(d[1] & 1u))
			return;                      /* a length of more than 127 bytes: not used by anything we answer */
		len = d[1] >> 1;
		if (len > 16u || 2u + len > n)
			return;
		for (uint8_t i = 0; i < len; i++)
			v[i] = d[2 + i];
		if (cr) {                        /* a command from the phone: answer it */
			switch (type) {
			case 0x20:                   /* PN: dlci, frame type and credit bits, priority, timer, N1, retries, credits */
				if (len == 8u) {
					uint16_t n1 = get16(v + 4);

					if ((v[1] >> 4) == 0xF) {
						s_rf.credit = true;
						s_rf.credits = v[7];
						v[1] = 0xE0;
						v[7] = CREDITS;
					} else {
						s_rf.credit = false;
						v[1] = 0;
						v[7] = 0;
					}
					s_rf.n1 = (uint8_t)(n1 > N1 ? N1 : n1);
					put16(v + 4, s_rf.n1);
					v[3] = 0;
					v[6] = 0;
					mcc_send(0x20, 0, v, 8);
				}
				break;
			case 0x38:                   /* MSC: the phone's lines */
				if (len >= 2u) {
					s_rf.fc = (v[1] & 2u) != 0;
					mcc_send(0x38, 0, v, len);
				}
				break;
			case 0x24:                   /* RPN: the port settings; a request has the dlci only */
				if (len == 1u) {
					uint8_t r[8] = { v[0], 0x07, 0x03, 0x00, 0x11, 0x13, 0x00, 0x00 };   /* 115200, 8N1 */
					mcc_send(0x24, 0, r, 8);
				} else
					mcc_send(0x24, 0, v, len);
				break;
			case 0x08:                   /* test: echoed */
			case 0x28:                   /* FCon */
			case 0x18:                   /* FCoff */
				mcc_send(type, 0, v, len);
				break;
			default: {                   /* not supported: NSC, with the command's type byte */
				uint8_t t = d[0];
				mcc_send(0x04, 0, &t, 1);
				break;
			}
			}
		}
		d += 2u + len;
		n = (uint16_t)(n - 2u - len);
	}
}

void RFC_Frame(const uint8_t *d, uint16_t n)
{
	uint8_t addr, ctrl, dlci, fcs_n, pf;
	uint16_t len, hl;
	uint8_t cb;
	const uint8_t *data;

	if (n < 4u)
		return;
	addr = d[0];
	ctrl = d[1];
	dlci = addr >> 2;
	pf = (ctrl & 0x10u) != 0;
	if (d[2] & 1u) {
		len = d[2] >> 1;
		hl = 3;
	} else {
		if (n < 5u)
			return;
		len = (uint16_t)((d[2] >> 1) | d[3] << 7);
		hl = 4;
	}
	/* A UIH frame with the P/F bit set carries a credit byte between the length and the data once credit based flow control was agreed
	 * (RFCOMM 6.5.2); the length does not count it (Windows, 2026-12-22: 'hello' arrived and was dropped for a bad FCS before this). */
	cb = (ctrl & 0xEFu) == 0xEFu && pf && dlci != 0 && s_rf.credit ? 1u : 0u;
	if ((uint16_t)(hl + cb + len + 1u) > n)
		return;
	data = d + hl + cb;
	fcs_n = (ctrl & 0xEFu) == 0xEFu ? 2u : (uint8_t)hl;
	if (fcs(d, fcs_n) != d[hl + cb + len])
		return;                          /* a damaged frame: dropped, the phone sends it again if it matters */

	switch (ctrl & 0xEFu) {
	case 0x2F:                           /* SABM */
		if (dlci == 0) {
			s_rf.mux = true;
			rf_send(0, 1, (uint8_t)(0x63 | (pf ? 0x10u : 0u)), 0, 0);
		} else if (dlci == DLCI_OURS && s_rf.mux) {
			s_rf.open = true;
			if (!s_rf.n1)
				s_rf.n1 = 127;
			rf_send(dlci, 1, (uint8_t)(0x63 | (pf ? 0x10u : 0u)), 0, 0);
			send_msc();
		} else
			rf_send(dlci, 1, 0x1F, 0, 0);   /* DM: no such channel */
		break;
	case 0x43:                           /* DISC */
		if (dlci == 0) {
			rf_send(0, 1, 0x73, 0, 0);
			RFC_Reset();
		} else if (dlci == DLCI_OURS) {
			s_rf.open = false;
			rf_send(dlci, 1, 0x73, 0, 0);
		} else
			rf_send(dlci, 1, 0x1F, 0, 0);
		break;
	case 0xEF:                           /* UIH */
		if (dlci == 0)
			mcc(data, len);
		else if (dlci == DLCI_OURS && s_rf.open) {
			if (cb)                      /* credits from the phone */
				s_rf.credits = (uint16_t)(s_rf.credits + d[hl]);
			if (len)
				SINK_Serial(data, len);
			if (s_rf.credit && len) {    /* one frame taken: the phone may send one more */
				s_rf.owe++;
				RFC_Tick();
			}
		}
		break;
	default:                             /* UA, DM from the phone: nothing of ours is waiting */
		break;
	}
}

void RFC_Tick(void)
{
	if (s_rf.owe && s_rf.open && rf_credit(s_rf.owe) == 0)
		s_rf.owe = 0;
}

int RFC_Write(const uint8_t *data, uint16_t len, uint16_t mtu)
{
	uint16_t n = len, room = mtu > 6u ? (uint16_t)(mtu - 6u) : 0u;   /* the header (4), a long length (1) and the FCS (1) are in it */

	if (!s_rf.open || s_rf.fc || (s_rf.credit && !s_rf.credits))
		return 0;
	if (n > s_rf.n1)
		n = s_rf.n1;
	if (n > room)
		n = room;
	if (n > RFC_ROOM)
		n = RFC_ROOM;
	if (!n || rf_send(DLCI_OURS, 0, 0xEF, data, n) != 0)
		return 0;                        /* the controller had no room: try again later */
	if (s_rf.credit)
		s_rf.credits--;
	return n;
}

void RFC_Close(void)
{
	if (s_rf.open)
		(void)rf_send(DLCI_OURS, 0, 0x53, 0, 0);   /* DISC; the phone's answer needs nothing of us */
	s_rf.open = false;
}
