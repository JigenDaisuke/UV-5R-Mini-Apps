/* Open-UV5R-Mini: AUDIO LINK. What the radio hears, to a phone or to Bluetooth headphones.
 * Phone: the system does the work (app/audiolink.h), the Remote page plays it; the TO PHONE row switches it, and it goes on
 * by itself after the app is left.
 * Headphones or a speaker (A2DP, a system built with ENABLE_BT_CLASSIC; without it the app has only TO PHONE): the system gives the controller and standard HCI
 * (BT_HciSend); the host side is here: btc.c (HCI and pairing), a2dp.c (L2CAP and AVDTP), sbc.c (the SBC encoder). The
 * screen is a phone's: the paired devices, "pair new device", and what to play. A paired device is called again when the
 * radio is switched on (CONNECT ON BOOT) or the link drops. tests/a2dp_host.py runs the sound path against a pretend sink on the PC. */
#include "app/userapp.h"
#include "bt/bt.h"
#include "driver/wire.h"
#include "platform/jl_sdk/fmrx.h"
#include "store/name.h"
#include "btc.h"
#include "a2dp.h"
#include "sbc.h"

#define APP_VERSION "2.7"
#define APP_BT 1                         /* under BLUETOOTH */
#define APP_NEEDS "AUDIO_On"
#define APP_RESIDENT 1                   /* RAM of its own: it stays connected while other apps are open */
#define APP_WARN    "Experimental. Headphones need a system with classic Bluetooth."

#define RING 1024u                       /* a power of two */

/* the devices a search found */
#define NDEV 12u
typedef struct { uint8_t addr[6]; bool audio; char name[19]; } Dev_t;
static uint8_t  s_ndev, s_sel;
static bool     s_looking;

/* the paired devices, last used first, and the choices: kept in the app's storage */
#define NPAIR 3u
typedef struct { uint8_t addr[6]; uint8_t key[16]; char name[18]; } Pair_t;
typedef struct { uint8_t n, src; uint16_t fm10; uint8_t rate, spare; Pair_t d[NPAIR]; } Cfg_t;   /* fm10: the FM station in 100 kHz */
_Static_assert(sizeof(Cfg_t) <= 256, "what an app can keep");
enum { SRC_ALL, SRC_FM, SRC_TUNE, SRC_COUNT };  /* all: what the radio itself plays (the wire, the key beeps, the FM radio if it is on) */
#define RATES 5u                         /* the SBC bitpool and what it makes in kbit/s (joint stereo, 44.1 kHz) */
static const uint8_t BITPOOL[RATES] = { 8, 11, 15, 24, 35 };
static const char *const RATE_NAME[RATES] = { "80 KBPS", "96 KBPS", "118 KBPS", "168 KBPS", "229 KBPS" };
enum { V_HOME = 1, V_PAIR, V_FORGET, V_TUNE };
static uint8_t s_view, s_drawn, s_row;   /* the screen wanted, the one on the glass, the line picked */
static uint32_t s_look_t;

typedef struct {                         /* a sound from the radio, from its interrupt (or the main loop) to the mixer */
	volatile uint16_t w, r;
	uint16_t size;                       /* a power of two */
	int16_t *d;
} SRing_t;
#define FM_RATE   37500u                 /* what the FM block delivers: with any other figure here the speaker is starved or flooded */
#define FM_RING   2048u                  /* 55 ms at 37 500 a second: an app drawing its screen longer than that loses sound */
#define BEEP_RING 1024u                  /* 43 ms at 24 kHz: a packet of 8 frames takes 23 ms of a source at once */
#define BEEP_LEAD 620u
#define VOICE_LEAD 1200u                 /* 150 ms at 8 kHz, in the same ring: a decoder's turn of the main loop takes up to 130 */
#define WIRE_LEAD 960u                   /* the wire has the FM radio's ring (85 ms of it): one of them runs. 40 ms are kept ready: the main loop is late now and then, and a gap is a pop */

typedef struct {
	uint16_t rw, rr;
	uint8_t  lost;
	uint8_t  ring[RING];
	uint8_t  tmp[300];
	SbcEnc_t enc;
	int16_t  pcm[128];
	uint8_t  frames[336];
	uint8_t  media[356];                 /* a packet with them */
	SRing_t  wire, fm, beep, voice;      /* the radio's sound: the wire, the FM radio, the key beeps, an app's decoded voice */
	int16_t  d_fm[FM_RING], d_beep[BEEP_RING];
	Dev_t    dev[NDEV];
	Cfg_t    cfg;
	Dev_t    cur;                        /* the device in use or being called */
	bool     dirty;                      /* cfg is to be saved */
	uint32_t saved_at;
} W_t;

static W_t *W;
static W_t s_work;
static bool s_fm;                        /* the FM receiver is on */
static uint32_t s_last_call;            /* when the device was called, or last said something about pairing */
static uint8_t  s_tries;                 /* calls of a new device in a row: after NEW_TRIES the app gives up and says so */
static bool     s_failed;
#define NEW_TRIES 5u
static bool     s_want;                  /* a device is picked: call it, and again when the link drops */
static bool s_live;                      /* Bluetooth is ours, also while the app runs on in the background */
static void drain(void);
static void radio_src(bool on);
static void pump(void);
static bool     s_on, s_redraw, s_in_drain;
static bool     s_busy_bt;               /* Bluetooth could not be taken */
static uint16_t s_tone = 1;             /* Hz; 1: a tune, 2: the radio's own sound (FM, wire, beeps), 0: silence (key 5 changes it) */
static bool     s_classic;               /* the system has classic Bluetooth: without it only TO PHONE is here */
static uint32_t s_nev, s_ncmd, s_t;
static int      s_rc;
static uint8_t  s_hist[16], s_hn;
static uint8_t  s_ah[8], s_ahn;
static uint16_t s_nin, s_nout;
static const char HEX[] = "0123456789ABCDEF";

extern void *memcpy(void *, const void *, size_t);

static void found(const uint8_t *e, unsigned n)   /* an Extended Inquiry Result */
{
	const uint8_t *p = e + 2;
	Dev_t *d;
	unsigned i;

	if (n < 17u || s_view != V_PAIR || !W)
		return;
	for (i = 0; i < s_ndev; i++) {
		unsigned k = 0;

		while (k < 6u && W->dev[i].addr[k] == p[1u + k])
			k++;
		if (k == 6u)
			break;                       /* found before: its name may have come now */
	}
	if (i < s_ndev && W->dev[i].name[0])
		return;
	if (i == s_ndev && s_ndev >= NDEV)
		return;
	if (i == s_ndev)
		s_ndev++;
	d = &W->dev[i];
	for (i = 0; i < 6u; i++)
		d->addr[i] = p[1u + i];
	d->audio = (p[10] & 0x1Fu) == 4u;        /* class of device: major class audio/video */
	for (i = 0; i < sizeof d->name; i++)
		d->name[i] = 0;
	if (n >= 19u && p[16] == 9u && p[15] >= 1u) {
		unsigned len = p[15] - 1u;

		if (len > n - 19u)
			len = n - 19u;
		if (len > sizeof d->name - 1u)
			len = sizeof d->name - 1u;
		for (i = 0; i < len; i++)
			d->name[i] = p[17u + i] >= 32u && p[17u + i] < 127u ? (char)p[17u + i] : '?';
	}
	s_redraw = true;
}

/* ---- controller side: only copy (inside the controller's call) */
static void put(uint8_t kind, const uint8_t *p, unsigned n)
{
	uint16_t w;

	if (!W)
		return;
	w = W->rw;
	if ((uint16_t)(w - W->rr) + n + 3u > RING) {
		W->lost = 1;
		return;
	}
	W->ring[w++ & (RING - 1u)] = kind;
	W->ring[w++ & (RING - 1u)] = (uint8_t)n;
	W->ring[w++ & (RING - 1u)] = (uint8_t)(n >> 8);
	for (unsigned i = 0; i < n; i++)
		W->ring[w++ & (RING - 1u)] = p[i];
	W->rw = w;
}

static uint8_t s_ah[8], s_ahn;           /* L2CAP: the last in (cid low, code) and out, newest last */
static uint16_t s_nin, s_nout;
static void note_l2(uint8_t c, uint8_t code)
{
	if (s_ahn == sizeof s_ah) { for (unsigned i = 2; i < sizeof s_ah; i++) s_ah[i - 2] = s_ah[i]; s_ahn -= 2; }
	s_ah[s_ahn++] = c;
	s_ah[s_ahn++] = code;
}

static bool hook_acl(const uint8_t *p, uint16_t size)
{
	s_nin++;
	if (size >= 9u) note_l2(p[6], p[8]);   /* header 4, L2CAP length 2, channel 2, then a signalling code or data */
	put(2, p, size);
	return true;
}

static bool hook_evt(const uint8_t *p, uint16_t n)
{
	if (n < 2u || p[0] == 0x3E)          /* LE events belong to the system */
		return false;
	s_nev++;
	if (p[0] != 0x13) {
		if (s_hn == sizeof s_hist) { for (unsigned i = 2; i < sizeof s_hist; i++) s_hist[i - 2] = s_hist[i]; s_hn -= 2; }
		s_hist[s_hn++] = p[0];
		s_hist[s_hn++] = n > 2u ? (p[0] == 0x05 && n > 5u ? p[5] : p[2]) : 0;
	}
	put(4, p, n);
	return true;
}

/* ---- the host stack's way out */
static int h_cmd(const uint8_t *p, uint16_t n) { int r = BT_HciSend(1, p, n); s_ncmd++; if (r) s_rc = r; return r; }
static int h_acl(const uint8_t *p, uint16_t n)
{
	int r = BT_HciSend(2, p, n);

	s_nout++;
	if (n >= 9u) note_l2((uint8_t)(0x80u | p[6]), p[8]);   /* 8x: ours */
	if (r) s_rc = r;
	return r;
}
static void h_rx(const uint8_t *d, uint16_t n) { (void)d; (void)n; }
static const BtcHost_t HOST = { h_cmd, h_acl, h_rx };

static void cfg_load(void);
static void cfg_save(void);
static void from_pair(Dev_t *d, const Pair_t *p);
static void call_device(const Dev_t *d);

static bool bt_begin(void);

static void enter(void)
{
	if (s_live) {                        /* it ran on in the background: all is as it was */
		s_looking = false;
		s_view = V_HOME;
		s_drawn = 0;
		s_redraw = true;
		return;
	}
	W = 0;
	s_on = false;
	s_looking = false;
	s_view = V_HOME;
	s_drawn = s_row = 0;
	s_redraw = true;
	s_classic = (BT_Caps() & BT_CAP_CLASSIC) != 0;
	if (!s_classic)                      /* and BT_Raw is not to be called: it would take the phone's link */
		return;
	W = &s_work;
	memset(W, 0, sizeof *W);
	W->wire.d = W->d_fm;
	W->wire.size = FM_RING;
	W->fm.d = W->d_fm;
	W->fm.size = FM_RING;
	W->voice.d = W->d_fm;
	W->voice.size = FM_RING;
	W->beep.d = W->d_beep;
	W->beep.size = BEEP_RING;
	cfg_load();
	if (W->cfg.n && (APP_AtBoot(-1) & 2)) {   /* at power-on only: the last one; opening the app connects nothing */
		Dev_t d;

		from_pair(&d, &W->cfg.d[0]);
		call_device(&d);
	}
}

/* Classic Bluetooth takes the radio's one Bluetooth from the phone, so it starts only when headphones are picked or looked for: a
 * phone that listens keeps its link while the app is open. */
static bool bt_begin(void)
{
	if (s_live)
		return true;
	s_redraw = true;
	s_busy_bt = gBtRaw.acl != 0;
	if (!W || s_busy_bt)
		return false;
	gBtRaw.ver = 2;
	gBtRaw.acl = hook_acl;
	gBtRaw.evt = hook_evt;
	gBtRaw.own = W;
	s_on = BT_Raw(true);
	if (!s_on) {
		gBtRaw.acl = 0;
		gBtRaw.evt = 0;
		gBtRaw.ver = 0;
		gBtRaw.own = 0;
		s_busy_bt = true;
		return false;
	}
	s_live = true;
	gBtRaw.spare[0] = BT_KIND_PHONES;    /* the top bar shows headphones */
	gBtRaw.spare[1] = 1;                 /* and they get an app's decoded voice */
	BT_ClassicLink(0, pump);
	BTC_Init(&HOST, gRadioName, 0x001F00u);
	BTC_Start();
	BTC_Pairable(true);                  /* a PC or phone can pair from its side too */
	radio_src(s_tone == 2u);
	return true;
}

static void teardown(void)
{
	bool live = s_live;

	s_live = false;
	s_want = false;
	if (!live) {                         /* headphones were never asked for, but the app's RAM came from Bluetooth, which stopped for it */
		W = 0;
		BT_ClassicLink(0, 0);            /* the RAM goes back */
		if (BT_Raw(true))                /* and it starts again: the phone's link stays if it is wanted, else it ends here */
			BT_Raw(false);
		return;
	}
	gBtRaw.spare[0] = gBtRaw.spare[1] = 0;
	gBtRaw.links = 0;
	if (!W)
		return;
	if (s_fm)
		FMRX_Close();
	s_fm = false;
	radio_src(false);
	BT_ClassicLink(0, 0);
	gBtRaw.acl = 0;
	gBtRaw.evt = 0;
	BT_Raw(false);
	gBtRaw.ver = 0;
	gBtRaw.own = 0;
	W = 0;
	s_on = false;
}

static void source_tick(void);

static void background(bool run)         /* each tick after the app was left; the sound itself is fed by pump */
{
	if (!run && s_live)
		teardown();                      /* something else needs Bluetooth or the memory */
	else if (run && s_live)
		source_tick();
}

/* EXIT with a headset connected (or being called): the sound goes on, and the radio is the radio again */
static void leave(void)
{
	if (s_looking)
		BTC_Search(false);
	s_looking = false;
	s_view = V_HOME;
	if (W)
		cfg_save();                      /* the last chance: nothing is kept from the background */
	if (s_live && (BTC_Linked() || s_want) && APP_Background(background))
		return;
	teardown();
}


static int pair_of(const uint8_t *addr)
{
	for (unsigned i = 0; i < W->cfg.n; i++) {
		unsigned k = 0;

		while (k < 6u && W->cfg.d[i].addr[k] == addr[k])
			k++;
		if (k == 6u)
			return (int)i;
	}
	return -1;
}

static void key_for(const uint8_t *addr)
{
	int i = pair_of(addr);

	if (i >= 0)
		BTC_SetKey(addr, W->cfg.d[i].key);
}

static void drain(void)
{
	if (s_in_drain)
		return;
	s_in_drain = true;
	if (W) {
		uint16_t r = W->rr;
		uint8_t *b = W->tmp;

		while (r != W->rw) {
			uint8_t kind = W->ring[r++ & (RING - 1u)];
			unsigned n = W->ring[r++ & (RING - 1u)];
			unsigned i;

			n |= (unsigned)W->ring[r++ & (RING - 1u)] << 8;
			if (n > sizeof W->tmp) {
				r = (uint16_t)(r + n);
				continue;
			}
			for (i = 0; i < n; i++)
				b[i] = W->ring[r++ & (RING - 1u)];
			W->rr = r;
			if (kind == 4) {
				if (b[0] == 0x17 && n >= 8u)
					key_for(b + 2);          /* a paired device asks for its key: give the host stack that one */
				if (b[0] == 0x2F)
					found(b, n);
				else if (b[0] == 0x01) {
					s_looking = false;
					s_redraw = true;
				} else {
					if (b[0] == 0x16 || b[0] == 0x18 || b[0] == 0x31 || b[0] == 0x33 || b[0] == 0x36)
						s_last_call = SYSTEM_Ms();   /* it pairs: no new call into the middle of that */
					BTC_Event(b, (uint16_t)n);
				}
			}
			else
				BTC_Acl(b, (uint16_t)n);
		}
		W->rr = r;
	}
	s_in_drain = false;
}


/* ---- the radio's own sound: the wire (the receiver's audio, if the radio has the wire), the FM radio and the key beeps, mixed */
static bool s_wire_on, s_mir_on;
static volatile uint32_t s_fm_ms;        /* when the FM radio was last heard */
static volatile uint32_t s_voice_ms;     /* and an app's voice */

static void ring_put(SRing_t *q, int16_t v)
{
	uint16_t w = q->w;

	if ((uint16_t)(w - q->r) >= q->size)
		return;                          /* full: the mixer is behind, the sample is lost */
	q->d[w & (q->size - 1u)] = v;
	q->w = (uint16_t)(w + 1u);
}

static void wire_tap(const int16_t *x, uint32_t n)       /* 24 000 a second, in the interrupt */
{
	if (!W)
		return;
	for (uint32_t i = 0; i < n; i++)
		ring_put(&W->wire, x[i]);
}

static void mirror_cb(uint8_t src, const int16_t *x, uint32_t n)
{
	if (!W)
		return;
	if (src == FMRX_MIRROR_FM && s_wire_on)
		s_fm_ms = SYSTEM_Ms();           /* the FM RADIO app plays: input_tick gives it the ring */
	else if (src == FMRX_MIRROR_FM) {    /* left, right at 41 667 a second: one channel. In the FM interrupt: kept short */
		uint16_t w = W->fm.w;
		uint32_t room = (uint32_t)FM_RING - (uint16_t)(w - W->fm.r);

		if (n > room)
			n = room;                    /* full: the mixer is behind, these are lost */
		for (uint32_t i = 0; i < n; i++, w++)
			W->d_fm[w & (FM_RING - 1u)] = x[2u * i];
		W->fm.w = w;
		s_fm_ms = SYSTEM_Ms();
	} else if (src != FMRX_MIRROR_BEEP) {
		if (s_wire_on)                   /* the ring is not free yet: input_tick sees to it */
			n = 0;
		s_voice_ms = SYSTEM_Ms();
		for (uint32_t i = 0; i < n; i++)
			ring_put(&W->voice, x[i]);
	} else {                             /* a key beep, 48 000 a second */
		for (uint32_t i = 0; i < n; i += 2u)   /* every other one is enough for a tone */
			ring_put(&W->beep, x[i]);
	}
}

#ifndef SYS_FEATURE_RX_AUDIO             /* an older system: the wire mod only */
#define APP_RxStart WIRE_Start
#define APP_RxInternal() false
#endif

/* What the receiver hears, by the wire mod or the internal input (RX AUDIO). The internal input uses the DAC, which the key beeps
 * and the FM radio want too, so it runs only while a station is heard; the wire too, as an app that decodes wants it for itself. Not while our FM radio
 * plays (ours, or the FM RADIO app), nor while the phone gets the sound: the input is one. */
static void input_tick(void)
{
	bool want = s_mir_on && !s_fm && SYSTEM_Ms() - s_fm_ms > 300u && SYSTEM_Ms() - s_voice_ms > 300u && !AUDIO_On() && RADIO_State() == RADIO_RX_OPEN;

	if (want == s_wire_on)
		return;
	if (want) {
		W->fm.r = W->fm.w;               /* one ring: what the other left is not this one's */
		W->wire.r = W->wire.w;
		s_wire_on = APP_RxStart(wire_tap);
	} else {
		WIRE_Stop();
		W->wire.r = W->wire.w;
		s_wire_on = false;
	}
}

static void radio_src(bool on)
{
	if (on && s_live && W) {
		FMRX_Mirror(mirror_cb);
		s_mir_on = true;
		input_tick();
	} else {
		if (s_wire_on)
			WIRE_Stop();
		s_wire_on = false;
		if (s_mir_on)
			FMRX_Mirror(0);
		s_mir_on = false;
	}
}

typedef struct {                         /* one source at the stream's rate: a curve through four samples (a straight line dulls the FM radio's highs), the rest of a DC level taken off */
	uint32_t ph, step;                   /* position between a and b (16 bits), and the step an output sample */
	int32_t  z, a, b, c, dc;             /* the samples: the one before, the two around, the next */
} Rs_t;
static Rs_t s_rs[4];

/* a source, added into a block of the stream's samples (half: at half level). The FM radio on keeps the main loop short of
 * time, so this is one tight loop a source, and a source with nothing to say costs nothing */
static void rs_add(Rs_t *r, SRing_t *q, bool dcoff, unsigned half, int16_t *out)
{
	uint32_t ph = r->ph, step = r->step;
	uint16_t qr = q->r, qw = q->w, mask = (uint16_t)(q->size - 1u);
	const int16_t *d = q->d;
	int32_t vz = r->z, va = r->a, vb = r->b, vc = r->c, dc = r->dc;

	if (qr == qw && !va && !vb && !vc)
		return;
	for (unsigned i = 0; i < 128u; i++) {
		int32_t v;

		ph += step;
		while (ph >= 65536u) {
			int32_t x = 0;

			ph -= 65536u;
			vz = va;
			va = vb;
			vb = vc;
			if (qr != qw) {
				x = d[qr & mask];
				qr++;
				if (dcoff) {
					dc += (x * 256 - dc) >> 8;
					x -= dc >> 8;
					x = x > 32767 ? 32767 : x < -32767 ? -32767 : x;
				}
			}
			vc = x;
		}
		{
			int32_t t = (int32_t)(ph >> 4);      /* 12 bits */
			int32_t c3 = (3 * (va - vb) + vc - vz) >> 1, c2 = vz + 2 * vb - ((5 * va + vc) >> 1), c1 = (vb - vz) >> 1;

			v = va + (((((((c3 * t) >> 12) + c2) * t) >> 12) + c1) * t >> 12);
			v = out[i] + (v >> half);
		}
		out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
	}
	q->r = qr;
	r->ph = ph;
	r->z = vz;
	r->a = va;
	r->b = vb;
	r->c = vc;
	r->dc = dc;
}

static void rs_start(uint32_t fs)
{
	static const uint32_t SRC[4] = { WIRE_RATE, FM_RATE, 24000u, 8000u };

	for (unsigned i = 0; i < 4u; i++) {
		s_rs[i].ph = 0;
		s_rs[i].z = s_rs[i].a = s_rs[i].b = s_rs[i].c = 0;
		s_rs[i].step = (uint32_t)(((uint64_t)SRC[i] << 16) / fs);
	}
	s_rs[0].dc = s_rs[1].dc = 0;
	if (W) {                             /* start from what is there now, not from what piled up */
		W->wire.r = W->wire.w;
		W->fm.r = W->fm.w;
		W->beep.r = W->beep.w;
	}
}

#define WIRE_GAIN 10
static int32_t s_top;                    /* the receiver's loudest of the last second or two */
static bool s_wire_run, s_beep_run, s_voice_run;      /* they have their lead, and are played */

static bool ready(const SRing_t *q, bool run, uint16_t lead)
{
	uint16_t have = (uint16_t)(q->w - q->r);

	return have >= lead || (run && have >= 80u);   /* less than a frame takes: it has ended, or the lead is used up */
}

static void radio_block(int16_t *out)
{
	bool was_run = s_wire_run;

	s_wire_run = ready(&W->wire, s_wire_run, WIRE_LEAD);
	s_beep_run = ready(&W->beep, s_beep_run, BEEP_LEAD);
	for (unsigned i = 0; i < 128u; i++)
		out[i] = 0;
	rs_add(&s_rs[1], &W->fm, true, 1u, out);            /* the FM radio's noise reaches full scale: half of it */
	if (s_wire_run) {
		int32_t top = 0, gain;

		if (!was_run) {                  /* a station comes on: its rest level is known from what waits, so it starts without a thump */
			int32_t sum = 0;

			for (unsigned i = 0; i < 512u; i++)
				sum += W->d_fm[(W->wire.r + i) & (FM_RING - 1u)];
			s_rs[0].dc = sum / 2;            /* the mean, 8 bits up */
		}
		rs_add(&s_rs[0], &W->wire, true, 0u, out);
		/* the receiver's sound is some 20 dB under a broadcast station's: raised, less for a loud one, so nothing is clipped */
		for (unsigned i = 0; i < 128u; i++)
			top = out[i] > top ? out[i] : -out[i] > top ? -out[i] : top;
		s_top = top > s_top ? top : s_top - (s_top >> 9);
		gain = s_top > 2600 ? 26000 * 16 / s_top : WIRE_GAIN * 16;
		for (unsigned i = 0; i < 128u; i++)
			out[i] = (int16_t)(out[i] * gain / 16);
	}
	s_voice_run = !s_wire_on && ready(&W->voice, s_voice_run, VOICE_LEAD);
	if (s_voice_run)
		rs_add(&s_rs[3], &W->voice, false, 0u, out);
	if (s_beep_run)
		rs_add(&s_rs[2], &W->beep, false, 0u, out);
}

/* ---- the sound: a tone, in real time */
static uint32_t s_t0, s_sent;            /* when streaming began, and the frames sent since */
static uint32_t s_phase;
static const uint16_t TUNE[] = { 262, 294, 330, 349, 392, 440, 494, 523, 494, 440, 392, 349, 330, 294 };   /* a C major scale up and down, 300 ms a note */
static uint8_t  s_freq_seen;
static bool     s_by_fm;                 /* the FM radio's samples set the pace, not the clock */
#define LATE_MAX 64u                     /* frames, 186 ms: further behind, the sound goes on from now */

static const int16_t SINE[32] = { 0, 3196, 6270, 9102, 11585, 13623, 15137, 16069, 16384, 16069, 15137, 13623, 11585, 9102, 6270, 3196,
	0, -3196, -6270, -9102, -11585, -13623, -15137, -16069, -16384, -16069, -15137, -13623, -11585, -9102, -6270, -3196 };

static uint32_t s_calls, s_fail;
static uint8_t s_have;                   /* frames of the next packet that are encoded */
static uint8_t s_pend;                   /* a whole packet of them, waiting for room in the controller */

/* A weak link (a hand around the radio, the speaker behind a body) sends every packet several times. What waits then grows, and the
 * sound would be late and lost: fewer bits at once, and back up slowly. */
static uint8_t  s_pool;                  /* the bitpool now */
static uint32_t s_pool_t;                /* when it last changed */

static void adapt(bool refused)
{
	uint8_t top = A2DP_Bitpool(), low = A2DP_BitpoolLow(), wait = gBtRaw.spare[2];   /* in 16 bytes; 0 on a system without it */
	uint32_t t = SYSTEM_Ms();

	if (low < 8u)
		low = 8u;
	if (low > top)
		low = top;
	if (refused || wait > 190u) {
		s_pool = low;
		s_pool_t = t + 2000u;
	} else if (wait > 110u) {
		if ((int32_t)(t - s_pool_t) + 2000 > 80) {
			s_pool = (uint8_t)(s_pool * 3u / 4u);
			if (s_pool < low)
				s_pool = low;
			s_pool_t = t + 2000u;
		}
	} else if (wait > 60u) {
		if ((int32_t)(t - s_pool_t) > -500)
			s_pool_t = t + 500u;         /* not yet */
	} else if (s_pool < top && (int32_t)(t - s_pool_t) > 0) {
		s_pool = (uint8_t)(s_pool + 2u > top ? top : s_pool + 2u);
		s_pool_t = t + 300u;
	}
}

static void stream(void)
{
	uint32_t fs, due;
	int each;

	if (!W || !A2DP_CanSend()) {
		s_freq_seen = 0;
		s_have = s_pend = 0;
		return;
	}
	if (!s_freq_seen) {
		SBC_Init(&W->enc, A2DP_Freq(), A2DP_Bitpool());
		SBC_SetStereo(&W->enc, A2DP_Stereo());
		SBC_SetJoint(&W->enc, A2DP_Joint());
		s_pool = A2DP_Bitpool();
		s_pool_t = SYSTEM_Ms();
		s_freq_seen = 1;
		s_phase = 0;
		rs_start(A2DP_Freq() == 3u ? 48000u : 44100u);
		s_t0 = SYSTEM_Ms();
		s_sent = 0;
		s_have = s_pend = 0;
	}
	s_calls++;
	adapt(false);
	each = SBC_FrameSize(&W->enc);
	fs = A2DP_Freq() == 3u ? 48000u : 44100u;
	for (unsigned round = 0; round < 100u; round++) {     /* the main loop pass can be slow: send all that is due, as long as the controller takes it */
		if (!s_pend) {
			unsigned count;
			bool by_fm = s_tone == 2u && (s_fm || (!s_wire_on && SYSTEM_Ms() - s_fm_ms < 300u));

			if (by_fm != s_by_fm) {      /* the clock counts from here again */
				s_by_fm = by_fm;
				s_t0 = SYSTEM_Ms();
				s_sent = 0;
			}
			if (by_fm)                   /* the FM radio sets the pace: a frame for each frame's worth of its samples, however the clocks differ */
				due = s_sent + s_have + (uint16_t)(W->fm.w - W->fm.r) / ((128u * FM_RATE) / fs + 1u);
			else
				due = (uint32_t)((uint64_t)(SYSTEM_Ms() - s_t0) * fs / 1000u / 128u);
			if (due <= s_sent + s_have)
				return;
			if (!by_fm && due - s_sent > LATE_MAX)
				s_sent = due - LATE_MAX; /* sent late it only keeps the link full, and the speaker drops it */
			/* 8 frames a packet: the link sends it in pieces of 27 bytes, and at 35 bytes a frame 8 fill 11 pieces exactly.
			 * Fewer frames a packet left pieces mostly empty, and with the FM radio on the link had no more to give. Each frame is
			 * encoded as soon as its sound is there: waiting for all 8 kept the FM radio's buffer half full, and it ran over. */
			if (!s_have) {               /* a packet's frames are all of one size */
				W->enc.bitpool = s_pool;
				each = SBC_FrameSize(&W->enc);
			}
			count = 8u;
			if (count * (unsigned)each > sizeof W->frames)
				count = sizeof W->frames / (unsigned)each;
			if (s_tone == 2u)            /* the radio's sound */
				radio_block(W->pcm);
			else {
				uint32_t hz = s_tone == 1u ? TUNE[(((s_sent + s_have) * 128u) / (fs * 3u / 10u)) % (sizeof TUNE / sizeof TUNE[0])] : s_tone;

				for (unsigned i = 0; i < 128; i++) {
					s_phase += hz * 32u * 65536u / fs;
					W->pcm[i] = s_tone ? (int16_t)(SINE[(s_phase >> 16) & 31u] / 2) : 0;
				}
			}
			SBC_Encode(&W->enc, W->pcm, W->frames + s_have * (unsigned)each);
			if (++s_have < count)
				continue;
			s_have = 0;
			s_pend = (uint8_t)count;
		}
		if (A2DP_Send(W->frames, s_pend, (uint16_t)each) != 0) {
			drain();                     /* the controller's word that it took the last ones waits here: 4 packets a pass were too few */
			if (A2DP_Send(W->frames, s_pend, (uint16_t)each) == 0)
				goto sent;
			adapt(true);
			s_fail++;
			return;
		}
sent:
		s_sent += s_pend;
		s_pend = 0;
	}
}

/* the system's main loop calls this on every pass (BT_ClassicLink): the app's own tick is slower than the audio needs */

/* the sound is up: the device goes to the top of the paired ones, with its key */
static void remember(void)
{
	uint8_t addr[6], key[16];
	Pair_t p;
	int i;
	unsigned at;

	if (!BTC_GetKey(addr, key))
		return;
	for (unsigned k = 0; k < 6u; k++)
		if (addr[k] != W->cur.addr[k])
			return;
	memset(&p, 0, sizeof p);
	memcpy(p.addr, addr, 6);
	memcpy(p.key, key, 16);
	memcpy(p.name, W->cur.name, sizeof p.name - 1u);
	i = pair_of(addr);
	if (i == 0) {
		unsigned same = 1;

		for (unsigned k = 0; k < sizeof p; k++)
			if (((const uint8_t *)&p)[k] != ((const uint8_t *)&W->cfg.d[0])[k])
				same = 0;
		if (same)
			return;
	}
	at = i >= 0 ? (unsigned)i : W->cfg.n < NPAIR ? W->cfg.n++ : NPAIR - 1u;
	while (at) {
		W->cfg.d[at] = W->cfg.d[at - 1u];
		at--;
	}
	W->cfg.d[0] = p;
	W->dirty = true;
	s_redraw = true;
}

/* the FM receiver runs only while there is somebody to hear it */
static void source_apply(void)
{
	bool want = W && W->cfg.src == SRC_FM && A2DP_CanSend();

	if (want == s_fm)
		return;
	if (want)
		s_fm = FMRX_Open((uint32_t)W->cfg.fm10 * 100u, FMRX_RX | FMRX_FAST);
	else {
		FMRX_Close();
		s_fm = false;
	}
	radio_src(false);                    /* the wire: on or off with the FM radio, by the choice */
	radio_src(true);
	s_freq_seen = 0;                     /* the pacing changes: the stream's clock starts again */
}

/* Starting and stopping the FM receiver: only from the app's own tick. pump() runs inside the system's Bluetooth tick, and
 * the radio froze when the receiver was started from there (seen on a radio). */
static void source_tick(void)
{
	input_tick();
	if (A2DP_State() == A2DP_STREAM || (s_fm && !BTC_Linked()))
		source_apply();
}

static void source_set(unsigned src)
{
	W->cfg.src = (uint8_t)src;
	W->dirty = true;
	s_tone = src == SRC_TUNE ? 1u : 2u;
	radio_src(false);
	radio_src(s_tone == 2u);
	s_freq_seen = 0;
}

/* a new bitrate is agreed when the sound is set up: an open one is closed, and called again at once */
static void rate_set(unsigned rate)
{
	W->cfg.rate = (uint8_t)rate;
	W->dirty = true;
	A2DP_SetWanted(BITPOOL[rate]);
	if (BTC_Linked()) {
		BTC_Drop();
		s_want = true;
		s_last_call = SYSTEM_Ms() - 5000u;
	}
}

static void pump(void)
{
	static uint8_t was;
	uint8_t st;

	gBtRaw.links = BTC_Linked();
	drain();
	stream();
	st = A2DP_State();
	if (st == A2DP_STREAM && was != A2DP_STREAM && W)
		remember();
	if (st != was)
		s_redraw = true;
	was = st;
	if (BTC_Linked())
		s_last_call = SYSTEM_Ms() - 6500u;   /* a link that drops is called again 1.5 s later, then every 8 s */
	else if (s_want && SYSTEM_Ms() - s_last_call > 8000u) {
		s_last_call = SYSTEM_Ms();
		if (pair_of(W->cur.addr) < 0 && ++s_tries >= NEW_TRIES) {
			s_want = false;
			s_failed = s_redraw = true;
			return;
		}
		key_for(W->cur.addr);
		A2DP_Go();
		BTC_Call(W->cur.addr);
	}
}


static char hexd(unsigned v) { return (char)(v < 10u ? '0' + v : 'A' + v - 10u); }

static void addr_text(char *o, const uint8_t *a)   /* the address as the person writes it: most significant byte first */
{
	for (int i = 5; i >= 0; i--) {
		*o++ = hexd(a[i] >> 4);
		*o++ = hexd(a[i] & 15u);
		if (i)
			*o++ = ':';
	}
	*o = 0;
}

#define CFG_KEY 2u

static const StorageFeature_t *store(void)
{
	const StorageFeature_t *st = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);

	return st && st->size >= 16u ? st : 0;
}

static void cfg_load(void)
{
	const StorageFeature_t *st = store();

	if (!st || st->load(CFG_KEY, &W->cfg, sizeof W->cfg) != sizeof W->cfg || W->cfg.n > NPAIR || W->cfg.src >= SRC_COUNT || W->cfg.rate >= RATES) {
		memset(&W->cfg, 0, sizeof W->cfg);
		W->cfg.src = SRC_ALL;
		W->cfg.rate = 1;
		W->cfg.fm10 = 999;
	}
	s_tone = W->cfg.src == SRC_TUNE ? 1u : 2u;
	radio_src(s_tone == 2u);
	W->saved_at = SYSTEM_Ms() - 6000u;
}

static void cfg_save(void)               /* only from the foreground, and not more than once in 5 s (app/appdata.h) */
{
	const StorageFeature_t *st = store();

	if (W && W->dirty && st && SYSTEM_Ms() - W->saved_at > 5000u && st->save(CFG_KEY, &W->cfg, sizeof W->cfg) == sizeof W->cfg) {
		W->dirty = false;
		W->saved_at = SYSTEM_Ms();
	}
}

static void from_pair(Dev_t *d, const Pair_t *p)
{
	memset(d, 0, sizeof *d);
	memcpy(d->addr, p->addr, 6);
	memcpy(d->name, p->name, sizeof p->name);
	d->audio = true;
}

static void call_device(const Dev_t *d)
{
	if (!bt_begin())
		return;
	W->cur = *d;
	A2DP_SetMediaBuffer(W->media, sizeof W->media);
	A2DP_SetWanted(BITPOOL[W->cfg.rate]);
	s_want = true;
	s_failed = false;
	s_tries = 0;
	s_last_call = SYSTEM_Ms();
	if (pair_of(d->addr) >= 0)
		key_for(d->addr);
	else
		BTC_SetKey(d->addr, 0);
	A2DP_Go();
	BTC_Call(W->cur.addr);
	s_redraw = true;
}

static void disconnect(void)
{
	s_want = false;
	BTC_Drop();
	s_redraw = true;
}

static bool is_cur(const uint8_t *addr)
{
	for (unsigned i = 0; i < 6u; i++)
		if (W->cur.addr[i] != addr[i])
			return false;
	return true;
}

static void search(void)
{
	if (!bt_begin())
		return;
	s_want = false;                      /* a search needs the radio to itself */
	s_ndev = s_sel = 0;
	s_view = V_PAIR;
	s_looking = true;
	s_look_t = SYSTEM_Ms();
	BTC_Search(true);
	s_redraw = true;
}

static void search_close(void)
{
	if (s_looking)
		BTC_Search(false);
	s_looking = false;
	s_view = V_HOME;
	s_row = 0;
	s_redraw = true;
}

/* the lines of the home screen that can be picked: the paired devices, pair new, the sound, the station */
static bool has_station(void) { return W->cfg.src == SRC_FM; }
static unsigned rows(void) { return W->cfg.n + 5u + has_station(); }   /* pair, sound, [station], bitrate, phone, boot */

static void phone_toggle(void)
{
	radio_src(false);                    /* the wire goes to whoever needs it now */
	if (AUDIO_On())
		AUDIO_Stop();
	else
		AUDIO_Start();
	radio_src(s_tone == 2u);
}

static void forget(unsigned at)
{
	if (is_cur(W->cfg.d[at].addr))
		disconnect();
	for (unsigned i = at; i + 1u < W->cfg.n; i++)
		W->cfg.d[i] = W->cfg.d[i + 1u];
	W->cfg.n--;
	W->dirty = true;
}

static AppsResult_t key(KEY_Code_t k)
{
	s_redraw = true;
	if (!s_classic) {
		if (k == KEY_MENU)
			phone_toggle();
		return k == KEY_ACT_EXIT ? APPS_EXIT : APPS_STAY;
	}
	if (!W)
		return k == KEY_ACT_EXIT ? APPS_EXIT : APPS_STAY;
	if (s_busy_bt) {                     /* any key: back to the list */
		s_busy_bt = false;
		s_drawn = 0;
		return k == KEY_ACT_EXIT ? APPS_EXIT : APPS_STAY;
	}
	if (s_view == V_PAIR) {
		if (k == KEY_ACT_EXIT)
			search_close();
		else if (k == KEY_STAR)
			search();
		else if (k == KEY_UP && s_ndev)
			s_sel = (uint8_t)(s_sel ? s_sel - 1u : s_ndev - 1u);
		else if (k == KEY_DOWN && s_ndev)
			s_sel = (uint8_t)(s_sel + 1u < s_ndev ? s_sel + 1u : 0u);
		else if (k == KEY_MENU && s_ndev) {
			Dev_t d = W->dev[s_sel];

			search_close();
			call_device(&d);
		}
		return APPS_STAY;
	}
	if (s_view == V_FORGET) {
		if (k == KEY_MENU)
			forget(s_row);
		if (k == KEY_MENU || k == KEY_ACT_EXIT)
			s_view = V_HOME;
		return APPS_STAY;
	}
	if (s_view == V_TUNE) {
		if (k == KEY_UP || k == KEY_DOWN) {
			unsigned f = W->cfg.fm10;

			f = k == KEY_UP ? (f >= 1080u ? 875u : f + 1u) : (f <= 875u ? 1080u : f - 1u);
			W->cfg.fm10 = (uint16_t)f;
			W->dirty = true;
			if (s_fm)
				FMRX_Tune(f * 100u);
		} else if (k == KEY_MENU || k == KEY_ACT_EXIT)
			s_view = V_HOME;
		return APPS_STAY;
	}
	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (k == KEY_UP)
		s_row = (uint8_t)(s_row ? s_row - 1u : rows() - 1u);
	else if (k == KEY_DOWN)
		s_row = (uint8_t)(s_row + 1u < rows() ? s_row + 1u : 0u);
	else if (k == KEY_STAR && s_row < W->cfg.n)
		s_view = V_FORGET;
	else if (k == KEY_MENU) {
		if (s_row < W->cfg.n) {
			if (s_want && is_cur(W->cfg.d[s_row].addr))
				disconnect();
			else {
				Dev_t d;

				from_pair(&d, &W->cfg.d[s_row]);
				call_device(&d);
			}
		} else if (s_row == W->cfg.n)
			search();
		else if (s_row == W->cfg.n + 1u)
			source_set((W->cfg.src + 1u) % SRC_COUNT);
		else if (s_row == rows() - 3u)
			rate_set((W->cfg.rate + 1u) % RATES);
		else if (s_row == rows() - 2u)
			phone_toggle();
		else if (s_row == rows() - 1u)
			(void)APP_AtBoot(!(APP_AtBoot(-1) & 1));
		else
			s_view = V_TUNE;
	}
	return APPS_STAY;
}

/* a line of the screen; the one picked is shown the other way round, as a phone highlights it */
static void line(unsigned row, const char *text, uint16_t color, bool picked)
{
	UI_PrintPadded(text, 2, (uint8_t)(16 + 11 * row), picked ? COLOR_BG : color, picked ? COLOR_ACCENT : COLOR_BG, 21);
}

static void two(char *to, const char *left, const char *right)   /* left, and right at the line's end */
{
	unsigned n = 0, r = 0;

	while (right[r])
		r++;
	while (left[n] && n < 20u - r) {
		to[n] = left[n];
		n++;
	}
	while (n < 21u - r)
		to[n++] = ' ';
	while (*right && n < 21u)
		to[n++] = *right++;
	to[n] = 0;
}

static void label(char *to, const Dev_t *d)
{
	if (d->name[0])
		Put(to, d->name);
	else
		addr_text(to, d->addr);
}

static void freq_text(char *o, unsigned f10)
{
	o = PutInt(o, (int)(f10 / 10u));
	*o++ = '.';
	o = PutInt(o, (int)(f10 % 10u));
	*o = 0;
}

static void draw_home(void)
{
	static const char *const SRC_NAME[SRC_COUNT] = { "ALL", "FM RADIO", "TEST TUNE" };
	char l[24], t[20];
	unsigned row = 0, n = W->cfg.n;
	uint8_t st = A2DP_State();

	if (n < 3u)                          /* the heading gives way when the list is long */
		line(row++, n ? "MY DEVICES" : "NO DEVICES YET", COLOR_DIM, false);
	for (unsigned i = 0; i < n; i++) {
		Dev_t d;
		const char *state = "";

		from_pair(&d, &W->cfg.d[i]);
		label(t, &d);
		if (s_want && is_cur(d.addr))
			state = st == A2DP_STREAM ? "CONNECTED" : "CONNECTING";
		two(l, t, state);
		line(row++, l, state[0] ? COLOR_INFO : COLOR_TEXT, s_row == i);
	}
	if ((s_want || s_failed) && pair_of(W->cur.addr) < 0) {     /* a new one on its way */
		label(t, &W->cur);
		two(l, t, s_want ? "CONNECTING" : "NOT PAIRED");
		line(row++, l, s_want ? COLOR_INFO : COLOR_WARN, false);
	}
	line(row++, "+ PAIR NEW DEVICE", COLOR_TEXT, s_row == n);
	two(l, "SOUND", SRC_NAME[W->cfg.src]);
	line(row++, l, COLOR_TEXT, s_row == n + 1u);
	if (has_station()) {
		freq_text(t, W->cfg.fm10);
		two(l, "FM STATION", t);
		line(row++, l, COLOR_TEXT, s_row == n + 2u);
	}
	two(l, "BITRATE", RATE_NAME[W->cfg.rate]);
	line(row++, l, COLOR_TEXT, s_row == rows() - 3u);
	two(l, "TO PHONE", !AUDIO_On() ? "OFF" : BT_IsConnected() ? "SENDING" : "NO PHONE");
	line(row++, l, AUDIO_On() ? COLOR_INFO : COLOR_TEXT, s_row == rows() - 2u);
	two(l, "CONNECT ON BOOT", APP_AtBoot(-1) & 1 ? "ON" : "OFF");
	line(row++, l, COLOR_TEXT, s_row == rows() - 1u);
	while (row < 9u)
		line(row++, "", COLOR_TEXT, false);
	line(9, s_row >= n ? "MENU: SELECT" : s_want && is_cur(W->cfg.d[s_row].addr) ? "MENU:DISCONNECT *:DEL" : "MENU: CONNECT  *: DEL", COLOR_DIM, false);
}

static void draw_pair(void)
{
	char l[24], t[20];
	unsigned top = s_sel > 4u ? s_sel - 4u : 0u;

	line(0, "PUT YOUR HEADPHONES", COLOR_INFO, false);
	line(1, "IN PAIRING MODE", COLOR_INFO, false);
	line(2, s_looking ? "SEARCHING..." : s_ndev ? "" : "NOTHING FOUND", COLOR_DIM, false);
	for (unsigned i = 0; i < 5u; i++) {
		if (top + i < s_ndev) {
			const Dev_t *d = &W->dev[top + i];

			label(t, d);
			two(l, t, "");
			line(3u + i, l, d->audio ? COLOR_TEXT : COLOR_DIM, top + i == s_sel);
		} else
			line(3u + i, "", COLOR_TEXT, false);
	}
	line(8, "", COLOR_TEXT, false);
	line(9, "MENU: PAIR  *: AGAIN", COLOR_DIM, false);
}

/* the screen of a system built without classic Bluetooth */
static void draw_phone(void)
{
	char l[24];

	line(0, "BLUETOOTH HEADPHONES", COLOR_WARN, false);
	line(1, "UNAVAILABLE: SYSTEM", COLOR_WARN, false);
	line(2, "HAS NO CLASSIC BT", COLOR_WARN, false);
	two(l, "TO PHONE", !AUDIO_On() ? "OFF" : BT_IsConnected() ? "SENDING" : "NO PHONE");
	line(4, l, AUDIO_On() ? COLOR_INFO : COLOR_TEXT, true);
	line(6, "PRESS LISTEN ON THE", COLOR_DIM, false);
	line(7, "REMOTE PAGE", COLOR_DIM, false);
	line(9, "MENU: ON/OFF", COLOR_DIM, false);
}

static AppsResult_t tick(bool full)
{
	if (!s_classic) {
		static uint32_t t;

		if (full || s_redraw || SYSTEM_Ms() - t > 1000u) {   /* the phone comes and goes */
			if (full)
				Clear("AUDIO LINK", "");
			draw_phone();
			s_redraw = false;
			t = SYSTEM_Ms();
		}
		return APPS_STAY;
	}
	if (s_live) {
		pump();
		source_tick();
	}
	if (s_view == V_PAIR && s_looking && SYSTEM_Ms() - s_look_t > 13000u) {   /* the search was refused or its end was lost */
		s_looking = false;
		s_redraw = true;
	}
	cfg_save();
	if (!(full || s_redraw))             /* drawing holds the sound up: only when something changed */
		return APPS_STAY;
	s_redraw = false;
	if (full || s_drawn != s_view) {     /* a wipe only when the screen changes: at every refresh it flickers */
		Clear(s_view == V_PAIR ? "PAIR NEW" : "AUDIO LINK", "");
		s_drawn = s_view;
	}
	if (!W || s_busy_bt) {
		line(2, "NO BLUETOOTH", COLOR_WARN, false);
		line(3, "ON THIS RADIO NOW", COLOR_WARN, false);
	} else if (s_view == V_HOME)
		draw_home();
	else if (s_view == V_PAIR)
		draw_pair();
	else if (s_view == V_FORGET) {
		char t[20];
		Dev_t d;

		from_pair(&d, &W->cfg.d[s_row]);
		label(t, &d);
		line(2, "FORGET THIS DEVICE?", COLOR_TEXT, false);
		line(4, t, COLOR_INFO, false);
		line(9, "MENU: YES   EXIT: NO", COLOR_DIM, false);
	} else {
		char t[20];

		freq_text(t, W->cfg.fm10);
		line(2, "FM STATION", COLOR_DIM, false);
		PrintBig(52, t, COLOR_INFO);
		line(9, "UP/DOWN  MENU: DONE", COLOR_DIM, false);
	}
	return APPS_STAY;
}
USER_APP("AUDIO LINK", enter, key, tick, leave,
         "UP/DOWN  PICK A LINE\n"
         "MENU     CONNECT, PAIR\n"
         "*        FORGET\n"
         "EXIT     LEAVE; SOUND\n"
         "         PLAYS ON");
