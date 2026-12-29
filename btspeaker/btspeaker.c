/* Open-UV5R-Mini: BT SPEAKER. The radio as a Bluetooth speaker: a phone or PC finds it, connects and plays through the radio's own speaker, or
 * out on the FM broadcast band (a system built with ENABLE_APP_FMTX; a few centimeters, there is no antenna on that pin).
 * The host side is here: btc.c (HCI and pairing), sink.c (SDP, L2CAP, AVDTP), sbcdec.c (the decoder). The packets wait in a ring of about
 * a quarter of a second, so a late one is not heard. The phone's clock and ours differ: the sound is played a little faster or slower to
 * keep that ring half full.
 * Beside the sound the same link has a serial port (rfcomm.c) for the remote control (web/remote.html). A phone pairs without a code, so the
 * radio asks before a new one may control it; a phone that pairs again is new, as anybody can take its address. */
#include "app/userapp.h"
#include "app/monitor.h"
#include "bt/bt.h"
#include "platform/jl_sdk/fmrx.h"
#include "platform/jl_sdk/fmtx.h"
#include "radio/radio.h"
#include "store/name.h"
#include "btc.h"
#include "sink.h"
#include "rfcomm.h"
#include "sbcdec.h"

#define APP_VERSION "0.3"
#define APP_BT 1                         /* under BLUETOOTH */
#define APP_NEEDS "FMRX_Source"
#define APP_RESIDENT 1                   /* for the RAM: 12 KB of its own, and the Bluetooth library makes do with fewer buffers */

#define RING  512u                       /* events and signals, to be handled outside the controller's call */
#define CRING 8192u                      /* SBC as it came: 280 ms at 229 kbit/s */
#define PRING 2048u                      /* decoded samples: 46 ms */
#define NPAIR 4u

typedef struct { uint8_t addr[6], key[16]; } Pair_t;
typedef struct { uint8_t n, vol, fm, pwr; uint16_t f10, ctl; Pair_t d[NPAIR]; } Cfg_t;   /* f10: the FM frequency in 100 kHz; ctl: bit i, phone i may control the radio */
_Static_assert(sizeof(Cfg_t) <= 256, "what an app can keep");

typedef struct {
	uint8_t  ring[RING];
	uint8_t  tmp[300];
	uint8_t  media[SINK_MTU + 4u];
	uint8_t  frame[164];                 /* the longest: dual channel, bitpool 35 */
	int16_t  p[PRING];
	int16_t  out[128];
	SbcDec_t dec;
} W_t;

static W_t      s_work, *W;
static uint8_t *s_c;                     /* the ring of SBC, from the heap */
static Cfg_t    s_cfg;
static bool     s_live, s_dirty, s_redraw, s_classic, s_no_bt, s_no_fm, s_fm_on, s_playing;
static uint16_t s_rw, s_rr;              /* ring */
static uint16_t s_cw, s_cr;              /* c, both sides in the main loop */
static volatile uint16_t s_pw, s_pr;     /* p: the main loop fills it, the interrupt empties it */
static uint16_t s_mn, s_mneed;           /* media: so far, in all */
static bool     s_direct;                /* the ACL packets coming in are one of its frames */
static uint32_t s_frames, s_lost, s_bad, s_gaps;
static uint16_t s_fs = 44100, s_cframes; /* the phone's rate; frames that wait in c */
static volatile uint32_t s_step = 60211u, s_ph, s_asked;   /* 16.16 samples of ours in one of the output; what was asked for since s_t0 */
static volatile bool s_run;
static uint32_t s_t0, s_quiet_t, s_draw_t, s_saved_t;
static uint8_t  s_was;
static uint8_t  s_peer[6];               /* the phone on the link */
enum { CTL_NONE, CTL_ASK, CTL_ON, CTL_NO };
static uint8_t  s_ctl, s_hold[64], s_hold_n;   /* the serial port; what came before the answer */
static uint32_t s_ask_t;                 /* the last answer or question */
static bool     s_denied;
#define ASK_MS 30000u                    /* to answer, and before a phone that was told no may ask again */

/* ---- the sound out: in an interrupt */
static void source(int16_t *o, uint32_t n)
{
	int vol = s_cfg.vol * 26;            /* 0 to 260 of 256 */

	s_asked += n;
	while (n--) {
		uint16_t r = s_pr;
		int a, b;

		if (!s_run || (uint16_t)(s_pw - r) < 2u) {
			if (s_run) {
				s_run = false;           /* ran dry: it starts again when there is enough */
				s_gaps++;
			}
			*o++ = 0;
			continue;
		}
		a = W->p[r & (PRING - 1u)];
		b = W->p[(r + 1u) & (PRING - 1u)];
		a += (b - a) * (int)(s_ph >> 2) / 16384;
		a = a * vol >> 8;
		if (s_fm_on) {                   /* louder, the peaks rounded off: a weak station's hiss is lower against it */
			a *= 2;
			if (a > 20000)
				a = 20000 + (a - 20000) / 4;
			else if (a < -20000)
				a = -20000 + (a + 20000) / 4;
		}
		*o++ = (int16_t)(a > 32767 ? 32767 : a < -32768 ? -32768 : a);
		s_ph += s_step;
		s_pr = (uint16_t)(r + (s_ph >> 16));
		s_ph &= 65535u;
	}
}

static unsigned waiting(void) { return (uint16_t)(s_pw - s_pr) + 128u * s_cframes; }   /* samples, decoded or not */

static void clear(void)
{
	s_run = false;
	s_cr = s_cw;
	s_cframes = 0;
	s_pr = s_pw;
}

/* what one second of output takes of ours, corrected by how full the rings are */
static void pace(void)
{
	uint32_t t = SYSTEM_Ms() - s_t0, rate = s_fm_on ? 41700u : 48000u;
	int want = (int)(s_fs / 6u), off;    /* 167 ms */

	if (t > 3000u) {                     /* measured: the transmitter's rate is not in the library */
		uint32_t m = (uint32_t)((uint64_t)s_asked * 1000u / t);

		if (m > rate - rate / 16u && m < rate + rate / 16u)
			rate = m;
	}
	if (t > 60000u) {                    /* the figure stays, the sums stay small */
		s_t0 += t / 2u;
		s_asked /= 2u;
	}
	off = ((int)waiting() - want) * 1000 / want;   /* thousandths */
	off = off > 1000 ? 1000 : off < -1000 ? -1000 : off;
	s_step = (uint32_t)(((uint64_t)s_fs << 16) / rate * (uint32_t)(100000 + off) / 100000u);   /* up to 1 % faster or slower */
	if (!s_run && (int)waiting() >= want && (uint16_t)(s_pw - s_pr) >= PRING / 2u)
		s_run = true;
}

static void decode(void)
{
	for (unsigned k = 0; k < 24u && s_cr != s_cw && (uint16_t)(s_pw - s_pr) <= PRING - 130u; k++) {
		uint8_t h[4];
		unsigned n, got;

		for (unsigned i = 0; i < 4u; i++)
			h[i] = s_c[(uint16_t)(s_cr + i) & (CRING - 1u)];
		n = SBCD_Size(h, 4);
		if (!n || n > sizeof W->frame || n > (uint16_t)(s_cw - s_cr)) {
			s_bad++;
			clear();
			return;
		}
		for (unsigned i = 0; i < n; i++)
			W->frame[i] = s_c[(uint16_t)(s_cr + i) & (CRING - 1u)];
		s_cr = (uint16_t)(s_cr + n);
		if (s_cframes)
			s_cframes--;
		s_fs = (uint16_t)SBCD_Rate(h);
		got = SBCD_Decode(&W->dec, W->frame, n, W->out);
		if (!got)
			s_bad++;
		for (unsigned i = 0; i < got; i++)
			W->p[(uint16_t)(s_pw + i) & (PRING - 1u)] = W->out[i];
		s_pw = (uint16_t)(s_pw + got);
	}
}

/* one whole media frame: its SBC into the ring, if all of it fits and all of it is SBC */
static void media(const uint8_t *f, uint16_t n)
{
	uint16_t at, len = SINK_Media(f, n, &at);
	unsigned count = 0;

	for (unsigned i = 0; i < len; count++) {
		unsigned k = SBCD_Size(f + at + i, len - i);

		if (!k || i + k > len) {
			s_bad++;
			return;
		}
		i += k;
	}
	if (!count)
		return;
	if ((uint16_t)(s_cw - s_cr) + len > CRING) {
		s_lost += count;
		return;
	}
	for (unsigned i = 0; i < len; i++)
		s_c[(uint16_t)(s_cw + i) & (CRING - 1u)] = f[at + i];
	s_cw = (uint16_t)(s_cw + len);
	s_cframes = (uint16_t)(s_cframes + count);
	s_frames += count;
}

/* ---- controller side: only copy (inside the controller's call) */
static void put(uint8_t kind, const uint8_t *p, unsigned n)
{
	uint16_t w = s_rw;

	if ((uint16_t)(w - s_rr) + n + 3u > RING)
		return;
	W->ring[w++ & (RING - 1u)] = kind;
	W->ring[w++ & (RING - 1u)] = (uint8_t)n;
	W->ring[w++ & (RING - 1u)] = (uint8_t)(n >> 8);
	for (unsigned i = 0; i < n; i++)
		W->ring[w++ & (RING - 1u)] = p[i];
	s_rw = w;
}

static bool hook_acl(const uint8_t *p, uint16_t size)
{
	unsigned n;

	if (!W || size < 4u)
		return true;
	n = size - 4u;
	if ((p[1] >> 4 & 3u) != 1u) {        /* the first piece of a frame: length, channel */
		s_direct = n >= 4u && (p[6] | p[7] << 8) == SINK_CID_MEDIA;
		s_mn = 0;
		s_mneed = s_direct ? (uint16_t)(4u + (p[4] | p[5] << 8)) : 0;
		if (s_mneed > sizeof W->media)
			s_mneed = 0;
	}
	if (!s_direct) {
		put(2, p, size);
		return true;
	}
	if (!s_mneed)
		return true;
	if (n > (unsigned)(s_mneed - s_mn))
		n = (unsigned)(s_mneed - s_mn);
	memcpy(W->media + s_mn, p + 4, n);
	s_mn = (uint16_t)(s_mn + n);
	if (s_mn == s_mneed) {
		media(W->media + 4, (uint16_t)(s_mneed - 4u));
		s_mneed = 0;
	}
	return true;
}

static bool hook_evt(const uint8_t *p, uint16_t n)
{
	if (n < 2u || p[0] == 0x3E)          /* LE events belong to the system */
		return false;
	if (W)
		put(4, p, n);
	return true;
}

static int h_cmd(const uint8_t *p, uint16_t n) { return BT_HciSend(1, p, n); }
static int h_acl(const uint8_t *p, uint16_t n) { return BT_HciSend(2, p, n); }

static void h_rx(const uint8_t *d, uint16_t n)
{
	if (s_ctl == CTL_ON)
		MON_BtReceive(d, n);             /* kept there, and done after our tick */
	else
		for (; n && s_hold_n < sizeof s_hold; n--)
			s_hold[s_hold_n++] = *d++;
}

static const BtcHost_t HOST = { h_cmd, h_acl, h_rx };

/* ---- the paired phones */
static bool same(const uint8_t *a, const uint8_t *b)
{
	unsigned i = 0;

	while (i < 6u && a[i] == b[i])
		i++;
	return i == 6u;
}

static void key_for(const uint8_t *addr)
{
	for (unsigned i = 0; i < s_cfg.n; i++)
		if (same(s_cfg.d[i].addr, addr)) {
			BTC_SetKey(addr, s_cfg.d[i].key);
			return;
		}
	BTC_SetKey(addr, 0);
}

static unsigned find(const uint8_t *addr)
{
	unsigned i = 0;

	while (i < s_cfg.n && !same(s_cfg.d[i].addr, addr))
		i++;
	return i;
}

static void keep(const uint8_t *addr, const uint8_t *key)
{
	unsigned i = find(addr), above;

	if (i == s_cfg.n && s_cfg.n < NPAIR)
		s_cfg.n++;
	i = i < NPAIR ? i : NPAIR - 1u;
	above = s_cfg.ctl & ~((2u << i) - 1u);   /* those behind it stay, those before it move on, and it has to be let in again */
	s_cfg.ctl = (uint16_t)(above | (s_cfg.ctl & ((1u << i) - 1u)) << 1);
	for (; i; i--)
		s_cfg.d[i] = s_cfg.d[i - 1u];    /* the newest first, the oldest makes room */
	memcpy(s_cfg.d[0].addr, addr, 6);
	memcpy(s_cfg.d[0].key, key, 16);
	s_dirty = true;
}

static void drain(void)
{
	while (s_rr != s_rw) {
		uint8_t kind = W->ring[s_rr++ & (RING - 1u)], *b = W->tmp;
		unsigned n = W->ring[s_rr++ & (RING - 1u)];

		n |= (unsigned)W->ring[s_rr++ & (RING - 1u)] << 8;
		for (unsigned i = 0; i < n; i++, s_rr++)
			if (i < sizeof W->tmp)
				b[i] = W->ring[s_rr & (RING - 1u)];
		if (n > sizeof W->tmp)
			continue;
		if (kind == 4) {
			if (b[0] == 0x17 && n >= 8u)
				key_for(b + 2);
			if (b[0] == 0x18 && n >= 24u)
				keep(b + 2, b + 8);
			if (b[0] == 0x03 && n >= 13u && !b[2] && !BTC_Linked())
				memcpy(s_peer, b + 5, 6);
			BTC_Event(b, (uint16_t)n);
		} else
			BTC_Acl(b, (uint16_t)n);
	}
}

/* ---- the remote control over the serial port */
static void pump(void);

/* the system's lines for the phone (BT_ClassicLink) */
static int ctl_send(const uint8_t *d, uint16_t len)
{
	bool now = (len & BT_CLASSIC_NOW) != 0;
	uint32_t t0 = SYSTEM_Ms();
	BT_LeReport_t r;

	len &= (uint16_t)~BT_CLASSIC_NOW;
	while (len) {
		int k;

		if (!SPP_Open())
			return -1;
		k = SPP_Write(d, len);
		d += k;
		len = (uint16_t)(len - k);
		if (!len)
			break;
		if (k)
			now = false;                 /* the rest of it has to go too */
		else if (now)
			return 1;
		if (SYSTEM_Ms() - t0 > 2000u)
			return -1;
		(void)BT_LePoll(&r);             /* runs the controller and pump, for the phone's credits */
	}
	return 0;
}

static void ctl_set(uint8_t to)
{
	if (to == s_ctl)
		return;
	s_ctl = to;
	s_redraw = true;
	if (to != CTL_NONE)
		s_ask_t = SYSTEM_Ms();
	BT_ClassicLink(to == CTL_ON ? ctl_send : 0, pump);
	if (to == CTL_ON && s_hold_n)
		MON_BtReceive(s_hold, s_hold_n);
	if (to != CTL_ASK)
		s_hold_n = 0;
}

static void ctl_answer(bool yes)
{
	unsigned i = find(s_peer);

	if (yes && i < s_cfg.n) {            /* for good */
		s_cfg.ctl |= (uint16_t)(1u << i);
		s_dirty = true;
	}
	ctl_set(yes ? CTL_ON : CTL_NO);
	s_denied = !yes;
	if (!yes)
		RFC_Close();
}

static void ctl_tick(void)
{
	RFC_Tick();
	if (!SPP_Open()) {
		ctl_set(CTL_NONE);
		return;
	}
	if (s_ctl == CTL_NONE) {
		unsigned i = find(s_peer);

		if (s_denied && SYSTEM_Ms() - s_ask_t < ASK_MS) {
			RFC_Close();
			return;
		}
		s_denied = false;
		ctl_set(i < s_cfg.n && (s_cfg.ctl & 1u << i) ? CTL_ON : CTL_ASK);
	} else if (s_ctl == CTL_ASK && SYSTEM_Ms() - s_ask_t > ASK_MS) {
		ctl_answer(false);
	}
}

/* ---- where it plays */
static void out_stop(void)
{
	if (!s_playing)
		return;
	s_playing = false;
	(void)FMRX_Source(0, false);
	if (s_fm_on)
		FMTX_Close();
	s_fm_on = false;
	(void)FMRX_BeepPrepare();            /* the key beeps have the converter back */
}

static void out_start(void)
{
	out_stop();
	s_no_fm = false;
	if (s_cfg.fm) {
		FMRX_Close();
		(void)FMRX_Source(source, false);
		FMTX_SetAudio(FMTX_APP, 0);
		s_fm_on = FMTX_Open(s_cfg.f10 * 100u, s_cfg.pwr);
		if (!s_fm_on) {
			(void)FMRX_Source(0, false);
			(void)FMRX_BeepPrepare();
			s_no_fm = true;
			return;
		}
	} else if (!FMRX_Source(source, true))
		return;
	s_playing = true;
	s_asked = 0;                         /* from here: opening the transmitter takes a quarter of a second */
	s_t0 = SYSTEM_Ms();
}

static void pump(void)
{
	uint8_t st;

	if (!W)
		return;
	gBtRaw.links = BTC_Linked();
	drain();
	ctl_tick();
	st = SINK_State();
	if (st != s_was) {
		s_redraw = true;
		if (st == SINK_STREAM)
			clear();
		s_was = st;
	}
	if (st == SINK_STREAM) {
		s_quiet_t = SYSTEM_Ms();
		if (!s_playing && !s_no_fm)
			out_start();
	} else if (s_playing && SYSTEM_Ms() - s_quiet_t > 3000u)
		out_stop();                      /* paused: nothing on the air and the amplifier off */
	decode();
	pace();
}

/* ---- */
static const StorageFeature_t *store(void)
{
	const StorageFeature_t *st = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);

	return st && st->size >= 16u ? st : 0;
}

static void save(void)
{
	const StorageFeature_t *st = store();

	if (s_dirty && st && SYSTEM_Ms() - s_saved_t > 5000u && st->save(1, &s_cfg, sizeof s_cfg) == sizeof s_cfg) {
		s_dirty = false;
		s_saved_t = SYSTEM_Ms();
	}
}

/* !app over the cable: how it goes */
static bool info(const char *args)
{
	char b[230], *o = b;

	(void)args;
	o = Put(o, "@s st ");      o = PutInt(o, SINK_State());
	o = Put(o, " frames "); o = PutInt(o, (int)s_frames);
	o = Put(o, " lost ");   o = PutInt(o, (int)s_lost);
	o = Put(o, " bad ");    o = PutInt(o, (int)s_bad);
	o = Put(o, " gaps ");   o = PutInt(o, (int)s_gaps);
	o = Put(o, " wait ");   o = PutInt(o, (int)waiting());
	o = Put(o, " asked ");  o = PutInt(o, (int)s_asked);
	o = Put(o, " ms ");     o = PutInt(o, (int)(SYSTEM_Ms() - s_t0));
	o = Put(o, " fs ");     o = PutInt(o, s_fs);
	o = Put(o, " step ");   o = PutInt(o, (int)s_step);
	o = Put(o, " ctl ");    o = PutInt(o, s_ctl);
	*o = 0;
	MON_Line(b);
	return true;
}

static void enter(void)
{
	const StorageFeature_t *st = store();

	W = 0;
	s_c = 0;
	s_live = s_dirty = s_no_bt = s_no_fm = s_fm_on = s_playing = s_direct = s_run = false;
	s_rw = s_rr = s_cw = s_cr = s_cframes = s_mn = s_mneed = 0;
	s_pw = s_pr = 0;
	s_frames = s_lost = s_bad = s_gaps = 0;
	s_was = SINK_IDLE;
	s_ctl = CTL_NONE;
	s_denied = false;
	s_hold_n = 0;
	s_redraw = true;
	s_saved_t = SYSTEM_Ms() - 6000u;
	if (!st || st->load(1, &s_cfg, sizeof s_cfg) != sizeof s_cfg || s_cfg.n > NPAIR || s_cfg.vol > 10u || s_cfg.f10 < 875u || s_cfg.f10 > 1080u ||
	    s_cfg.pwr > FMTX_POWER_MAX) {
		memset(&s_cfg, 0, sizeof s_cfg);
		s_cfg.vol = 7;
		s_cfg.f10 = 881;
		s_cfg.pwr = 2;
	}
	s_classic = (BT_Caps() & BT_CAP_CLASSIC) != 0;
	if (!s_classic)
		return;
	RADIO_ProbeBegin();                  /* the receiver quiet: the speaker is ours */
	if (gBtRaw.acl) {                    /* another app has Bluetooth: AUDIO LINK plays on, say */
		s_no_bt = true;
		return;
	}
	gBtRaw.ver = 2;
	gBtRaw.acl = hook_acl;
	gBtRaw.evt = hook_evt;
	s_live = BT_Raw(true);
	s_c = s_live ? malloc(CRING) : 0;    /* after Bluetooth took its own */
	if (!s_c) {
		s_no_bt = true;
		return;
	}
	W = &s_work;
	memset(W, 0, sizeof *W);
	gBtRaw.spare[0] = BT_KIND_PHONES;
	BT_ClassicLink(0, pump);
	BTC_Init(&HOST, gRadioName, 0x240414u);   /* audio, a loudspeaker */
	BTC_Start();
	BTC_Pairable(true);
	gMonApp = info;
}

static void leave(void)
{
	s_saved_t = SYSTEM_Ms() - 6000u;
	save();
	if (!s_classic)
		return;
	out_stop();
	gMonApp = 0;
	if (!s_no_bt || s_live) {
		BT_ClassicLink(0, 0);
		W = 0;
		gBtRaw.acl = 0;
		gBtRaw.evt = 0;
		gBtRaw.links = 0;
		gBtRaw.spare[0] = 0;
		if (s_live)
			BT_Raw(false);
		gBtRaw.ver = 0;
		free(s_c);
		s_c = 0;
	}
	s_live = false;
	RADIO_ProbeEnd();
}

static AppsResult_t key(KEY_Code_t k)
{
	bool again = false;

	s_redraw = true;
	if (s_ctl == CTL_ASK && (k == KEY_ACT_EXIT || k == KEY_EXIT || k == KEY_MENU)) {
		ctl_answer(k == KEY_MENU);
		return APPS_STAY;
	}
	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (!W)
		return APPS_STAY;
	if (k == KEY_UP && s_cfg.vol < 10u)
		s_cfg.vol++;
	else if (k == KEY_DOWN && s_cfg.vol)
		s_cfg.vol--;
	else if (k == KEY_MENU) {
		s_cfg.fm = !s_cfg.fm;
		s_no_fm = false;
		again = true;
	} else if (s_cfg.fm && (k == KEY_STAR || k == KEY_HASH)) {
		s_cfg.f10 = (uint16_t)(k == KEY_HASH ? (s_cfg.f10 >= 1080u ? 875u : s_cfg.f10 + 1u) : (s_cfg.f10 <= 875u ? 1080u : s_cfg.f10 - 1u));
		if (s_fm_on)
			FMTX_Tune(s_cfg.f10 * 100u);
	} else if (s_cfg.fm && k == KEY_5) {
		s_cfg.pwr = s_cfg.pwr > 1u ? 0 : 2;   /* the chip has four steps, but 0 and 1 are the same on the air, and 2 and 3 (measured) */
		if (s_fm_on)
			FMTX_SetPower(s_cfg.pwr);
	} else
		return APPS_STAY;
	s_dirty = true;
	if (again && s_playing)
		out_start();
	return APPS_STAY;
}

static void line(unsigned row, const char *text, uint16_t color)
{
	UI_PrintPadded(text, 2, (uint8_t)(16 + 11 * row), color, COLOR_BG, 21);
}

static void draw(void)
{
	uint8_t st = SINK_State();
	char b[24], *o;

	if (!s_classic || s_no_bt) {
		line(2, "NO BLUETOOTH", COLOR_WARN);
		line(3, s_classic ? "CLOSE AUDIO LINK" : "SYSTEM HAS NO", COLOR_WARN);
		line(4, s_classic ? "AND TRY AGAIN" : "CLASSIC BLUETOOTH", COLOR_WARN);
		return;
	}
	if (s_ctl == CTL_ASK) {
		line(0, "MAY THIS PHONE", COLOR_WARN);
		line(1, "CONTROL THE RADIO?", COLOR_WARN);
		line(2, "MENU: YES  EXIT: NO", COLOR_TEXT);
	} else {
		line(0, "ON YOUR PHONE OR PC", COLOR_DIM);
		line(1, "CONNECT TO", COLOR_DIM);
		line(2, gRadioName, COLOR_TEXT);
	}
	line(3, s_ctl == CTL_ON ? "REMOTE CONTROL ON" : "", COLOR_INFO);
	line(4, st == SINK_STREAM ? "PLAYING" : st >= SINK_CONFIG ? "CONNECTED, PAUSED" : st == SINK_LINK ? "CONNECTING" : "WAITING", st == SINK_STREAM ? COLOR_RX : COLOR_INFO);
	o = Put(b, "VOLUME  ");
	o = PutInt(o, s_cfg.vol);
	*o = 0;
	line(5, b, COLOR_TEXT);
	if (s_no_fm)
		line(6, "SYSTEM HAS NO FM TX", COLOR_WARN);
	else if (s_cfg.fm) {
		o = Put(b, s_fm_on ? "ON AIR  " : "FM  ");
		o = PutInt(o, s_cfg.f10 / 10u);
		*o++ = '.';
		o = PutInt(o, s_cfg.f10 % 10u);
		o = Put(o, s_cfg.pwr > 1u ? "  HIGH" : "  LOW");
		*o = 0;
		line(6, b, s_fm_on ? COLOR_WARN : COLOR_TEXT);
	} else
		line(6, "SPEAKER", COLOR_TEXT);
	line(8, s_cfg.fm ? "* # FREQ  5 POWER" : "", COLOR_DIM);
	line(9, s_cfg.fm ? "MENU: TO THE SPEAKER" : "MENU: TO FM BROADCAST", COLOR_DIM);
}

static AppsResult_t tick(bool full)
{
	if (W)
		pump();
	save();
	if (full)
		Clear("BT SPEAKER", "");
	if (full || s_redraw || SYSTEM_Ms() - s_draw_t > 2000u) {
		s_redraw = false;
		s_draw_t = SYSTEM_Ms();
		draw();
	}
	return APPS_STAY;
}

USER_APP("BT SPEAKER", enter, key, tick, leave,
         "UP/DOWN  VOLUME\n"
         "MENU     SPEAKER OR FM\n"
         "* #      FM FREQUENCY\n"
         "5        FM POWER\n"
         "EXIT     STOP, LEAVE");
