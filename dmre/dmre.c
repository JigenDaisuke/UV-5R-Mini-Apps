// DMR-E: the DMR app with keys: an encrypted call plays when its key has been put in (key 0, or the app's web page), and stays silent when it
// has not. No key is guessed. Both time slots, read from the receive-audio wire (PC6, pin 34; the system's sampler, WIRE_Start) and decoded here: the
// color code, who talks to which talkgroup in each slot, and the voice (AMBE+2, by
// mbelib, ISC: MBELIB-COPYRIGHT) on the speaker. Receive only. The facts of ETSI TS 102 361 as
// MMDVMHost's and DSD's sources describe it; nothing of their GPL code is here.
// On the radio: MENU listens on the side's frequency until MENU again; UP / DOWN tune (the next channel or step, as on the main
// screen); 1 scans the memory channels, staying where someone talks; 2 picks the slot to hear (either, 1, 2); 0 the keys.
// The DMR app follows trunked systems and reads text messages and names: here the keys have their room.
// From the PC (radiomon `!app ...`):  f F  tune to F (10 Hz units)    x  stop    s  the totals    k ...  the keys (keys.h)    e  the call's
// encryption: @e CIPHER ID STATE
// The screen says how long ago the last call in each slot was, and of the last voice (a test line): BAD, how many percent of its protected
// bits were wrong, CUT, the frames not read, GAP, how often the speaker ran out of sound (its end counts), L, samples come too late.
#define APP_VERSION "0.2"
#define APP_MODES "DMR-E"                                       // MODULATION offers it (system 1.0.28)
#define APP_NEEDS "SYS_Feature"                          // the kept keys (and who talks: APP_ModeSay, 1.0.12)
#include "app/userapp.h"
#include "app/monitor.h"
#include "driver/bk4819.h"
#include "driver/system.h"
#include "platform/jl_sdk/fmrx.h"
#include "store/channels.h"
#include "dmr.h"
#include "avoice.h"
#include "cipher.h"
#include "keys.h"

#ifdef __clang__                                         // not in a hurry: as small as it gets
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)
#endif
#define WC_SMALL                                         // no room for a check of its own: the system does it
#include "wirecheck.h"

// voice: frames queued as they come, made into sound one at a time between the decoder's turns, the sound kept here and handed
// to the system's DAC queue (64 ms) as it empties
#define VQ      48u                                      // almost a second
#define PCMN    2048u                                    // samples kept, 256 ms
#define LEAD    1360u                                     // 170 ms made before the speaker starts
#define LINE    (-112)                                   // dBm: the scan waits to decode only on channels over this
#define NONE    2u


static void    *s_rx, *s_vroom;
static uint8_t (*s_vq)[AVOICE_BITS];
static int16_t  *s_pcm;
static volatile uint32_t s_pin, s_pout;                   // the sound made, and gone on to the DAC (feed(), in the interrupt)
static volatile bool s_feed;
static uint32_t s_vin, s_vout, s_nvoice, s_vus_max, s_vus_sum, s_vlost;
static bool     s_sound, s_hold;
static uint8_t  s_want;                                  // the slot to hear: 0 either, 1, 2
static uint8_t  s_cur = NONE;                            // the decoder's track now heard
static uint32_t s_cur_ms, s_got_ms;                      // the last frame of the slot heard; of any it queued

static uint16_t s_keep2b, s_keep43, s_keep48;
static bool     s_on, s_run, s_scan, s_vmode;
static uint32_t s_freq, s_next, s_since, s_talk;
static int      s_chan;
static uint8_t  s_row;

static uint32_t ms(void)                                 // the app's clock stands still while it holds the radio: this one runs
{
	static uint32_t last, rest, total;
	uint32_t now = SYSTEM_Raw(), per = SYSTEM_TicksPerSec() / 1000u;

	if (!per)
		return total;
	rest += now - last;
	last = now;
	total += rest / per;
	rest %= per;
	return total;
}

static uint16_t s_cut, s_gap;                            // of this call: voice frames not read; times the speaker ran out of sound, its end too
static bool     s_ran;

// ---- what the decoder hands over ----
const uint8_t *DMR_Key(uint8_t alg, uint8_t kid)
{
	int i = s_kp ? k_find(alg, kid) : -1;
	return i < 0 ? 0 : s_ks.k[i].key;
}

static void seal_look(void)                              // the encryption shown: of the slot heard, else of one that has some
{
	const DmrSlot_t *o = &gDmr.t[s_cur < 2u && gDmr.t[s_cur].voice ? s_cur : gDmr.t[1].voice && gDmr.t[1].alg ? 1u : 0u];

	if (!gDmr.t[0].voice && !gDmr.t[1].voice)
		seal_reset();
	else if (o->alg)
		seal_is(o->alg, o->kid);
}

void DMR_Voice(unsigned t, const uint8_t *bits)
{
	const DmrSlot_t *o = &gDmr.t[t];

	if (wv_mute() || !s_vq || o->enc)
		return;
	if (s_want && o->slot && o->slot != s_want)
		return;
	if (ms() - s_cur_ms > 2000u)                         // another call
		s_cut = s_gap = 0;
	if (s_cur != t) {                                    // one slot at a time: the other waits until this one is over
		if (s_cur != NONE && gDmr.t[s_cur].voice && !gDmr.t[s_cur].enc && ms() - s_cur_ms < 300u)
			return;
		s_cur = (uint8_t)t;
		AVOICE_Reset(s_vroom);
	}
	s_cur_ms = ms();
	if (s_vin - s_vout < VQ) {
		for (unsigned i = 0; i < AVOICE_BITS; i++)
			s_vq[s_vin % VQ][i] = bits[i];
		s_vin++;
		s_got_ms = s_cur_ms;
	} else
		s_vlost++;
}

// The sound on to the system's DAC queue, in the wire's interrupt: that queue is 64 ms, and a turn of the main loop is longer in a
// busy call (the speaker ran dry and frames were dropped: one NRF radio, 2026-12-26). play() says when.
static void feed(void)
{
	bool dry = s_pout == s_pin && !FMRX_PcmQueued();

	s_gap += dry && !s_ran;
	s_ran = dry;
	while (s_pout != s_pin) {
		uint32_t k = s_pin - s_pout, at = s_pout % PCMN, n;
		if (k > PCMN - at)
			k = PCMN - at;
		n = FMRX_PcmPut(s_pcm + at, k);
		s_pout += n;
		if (n < k)
			break;
	}
}

// The sound on to the DAC, with a head start: frames come in bunches (three every 60 ms), so without some in hand
// the speaker runs dry before each bunch and the voice is chopped. LEAD samples are made first, and again whenever it ran dry.
static void play(void)
{
	uint32_t have = s_pin - s_pout;

	if (!s_sound || (!have && FMRX_PcmQueued() == 0u))
		s_hold = true, s_feed = false;
	if (s_hold) {
		if (!have || (have < LEAD && (s_vout != s_vin || ms() - s_got_ms < 150u)))
			return;                                      // more of the call is still to come
		if (!s_sound)
			s_sound = FMRX_PcmStart();
		if (!s_sound)
			return;
		s_hold = s_ran = false;
	}
	s_feed = WIRE_On();
	if (!s_feed)                                         // no interrupt to do it
		feed();
}

// Voice frames into sound while there is room: up to three a turn, eight once more than six wait (in a busy call a turn takes
// 60 ms and more; one a turn was too few once it took longer than a frame's 20 ms). The sound then on to the DAC.
static void sound(void)
{
	for (unsigned done = 0; done < (s_vin - s_vout > 6u ? 8u : 3u) && s_vout != s_vin && s_vroom && s_pcm && PCMN - (s_pin - s_pout) >= 160u; done++) {
		int16_t out[160];
		uint32_t t = SYSTEM_Raw(), us;

		s_cut += AVOICE_Frame(s_vq[s_vout++ % VQ], out) != 0;
		us = (uint32_t)(((uint64_t)(SYSTEM_Raw() - t) * 1000000u) / SYSTEM_TicksPerSec());
		s_vus_sum += us;
		if (us > s_vus_max)
			s_vus_max = us;
		s_nvoice++;
		for (unsigned i = 0; i < 160u; i++)
			s_pcm[(s_pin + i) % PCMN] = out[i];
		s_pin += 160u;
		DMR_Poll();                                      // the signal read between: a frame takes 10 ms
	}
	play();
}

static void sound_end(void)                              // the amplifier off once what was made has played, and nothing new came
{
	if (s_sound && s_vout == s_vin && s_pout == s_pin && FMRX_PcmQueued() == 0u && ms() - s_cur_ms > 300u) {
		s_feed = false, FMRX_PcmStop();
		s_sound = false;
	}
}

static void tap(const int16_t *x, uint32_t n)            // in the wire's interrupt
{
	DMR_Push(x, n);
	if (s_feed)
		feed();
}

static bool buffers(void)
{
	s_rx = malloc(DMR_ROOM);
	s_vroom = malloc(AVOICE_ROOM);
	s_vq = malloc(VQ * AVOICE_BITS);
	s_pcm = malloc(PCMN * 2u);
	s_feed = false;
	s_vin = s_vout = s_pin = s_pout = 0;
	s_nvoice = s_vus_max = s_vus_sum = s_vlost = 0;
	s_sound = false;
	s_cur = NONE;
	if (!s_kp || !s_rx || !s_vroom || !s_vq || !s_pcm)   // no room for the keys: nothing starts
		return false;
	DMR_Reset(s_rx);
	AVOICE_Reset(s_vroom);
	return true;
}

static void buffers_free(void)
{
	DMR_Reset(0);
	if (s_sound)
		s_feed = false, FMRX_PcmStop();
	s_sound = false;
	AVOICE_Reset(0);
	s_feed = false;
	free(s_pcm);
	free(s_vq);
	free(s_vroom);
	free(s_rx);
	seal_free();
	s_pcm = 0;
	s_vq = 0;
	s_vroom = 0;
	s_rx = 0;
}

static void fresh(void)                                  // another frequency: nothing of the last one
{
	DMR_Reset(s_rx);
	s_vin = s_vout;
	s_feed = false;
	s_pin = s_pout;
	s_cur = NONE;
}

// ---- the receiver, held by the app ----
// The wire hears the chip's audio output, which lies before the speaker's amplifier. So the amplifier stays off until there is a voice
// (FMRX_PcmStart turns it on, FMRX_PcmStop off): no hiss between the calls. RADIO_ProbeListen turns both on, with 0 both off again.
static void hear(uint32_t f)
{
	RADIO_ProbeListen(f);
	uint16_t af = BK4819_ReadRegister(0x47);
	RADIO_ProbeListen(0);
	BK4819_WriteRegister(0x47, af);
}

// 12.5 kHz. On a weak signal the chip narrows its filter by bits 9-11: the usual 0x4048 to 1.7 kHz, less than DMR swings (1.9 kHz).
// To 2.5 kHz a base station at -130 to -126 dBm came with a fifth fewer wrong bits (one NRF radio, 2026-12-26).
#define FILTER 0x4448u
static void listen(uint32_t f)
{
	if (!s_on) {
		RADIO_ProbeBegin();
		s_keep2b = BK4819_ReadRegister(0x2B);
		s_keep43 = BK4819_ReadRegister(0x43);
		s_keep48 = BK4819_ReadRegister(0x48);
	}
	s_on = true;
	s_freq = f;
	hear(f);
	BK4819_WriteRegister(0x2B, (uint16_t)(s_keep2b | 0x0700u));   // the receive filters off
	BK4819_WriteRegister(0x43, FILTER);
	wv_set();                                            // the chip's own sound down, to the level of keys 7 and 8 (wirevol.h)
}                                                        // the decoded voice over it; the wire still decodes

static void quiet(void)
{
	if (!s_on)
		return;
	BK4819_WriteRegister(0x2B, s_keep2b);
	BK4819_WriteRegister(0x43, s_keep43);
	BK4819_WriteRegister(0x48, s_keep48);
	RADIO_ProbeEnd();
	s_on = false;
}

static int16_t dbm(void)
{
	return (int16_t)((int)(BK4819_ReadRegister(0x67) & 0x1FFu) / 2 - 160);
}

static void stop(void)
{
	if (s_run) {
		WIRE_Stop();
		quiet();
		s_run = false;
	}
	s_scan = false;
	if (s_sound)
		s_feed = false, FMRX_PcmStop();
	s_sound = false;
}

static bool start(uint32_t f)
{
	stop();
	if (!s_rx)
		return false;
	listen(f);
	fresh();
	if (!wv_start(tap)) {
		quiet();
		return false;
	}
	s_run = true;
	return true;
}

// the memory channels in DMR's usual bands, one after the other; 0: none
static uint32_t chan_next(void)
{
	Channel_t c;

	for (unsigned k = 0; k < CHANNEL_COUNT; k++) {
		int m = CHANNEL_Next(s_chan, 1);
		if (m < 0)
			return 0;
		s_chan = m;
		if (CHANNEL_Load((uint16_t)m, &c) && ((c.rx >= 13600000u && c.rx <= 17400000u) || (c.rx >= 40000000u && c.rx <= 48000000u)))
			return c.rx;
	}
	return 0;
}

static bool scan_go(void)                                // on to the next channel
{
	uint32_t f = chan_next();

	if (!f)
		return false;
	listen(f);
	fresh();
	s_since = ms();
	s_talk = 0;
	return true;
}

static void scan_step(void)
{
	uint32_t now = ms(), t = now - s_since;

	if (gDmr.t[0].voice || gDmr.t[1].voice) {            // someone talks: stay, and 4 s after
		s_talk = now ? now : 1u;
		return;
	}
	if (s_talk) {
		if (now - s_talk > 4000u)
			scan_go();
		return;
	}
	if ((t > 120u && dbm() < LINE) || (t > 500u && !gDmr.syncs) || t > 1500u)
		scan_go();
}

// ---- from the PC ----
static const char *num(const char *s, uint32_t *v)
{
	while (*s == ' ')
		s++;
	for (*v = 0; *s >= '0' && *s <= '9'; s++)
		*v = *v * 10u + (uint32_t)(*s - '0');
	return s;
}

static void line(const char *f, const int *v)            // to the PC, a number for each #
{
	char b[320], *o = b;                                 // counts that run on pass 130 characters

	for (; *f; f++)
		if (*f == '#')
			o = PutInt(o, *v++);
		else
			*o++ = *f;
	*o = 0;
	MON_Line(b);
}

static void totals(void)
{

	for (unsigned t = 0; t < 2u; t++) {
		const DmrSlot_t *s = &gDmr.t[t];
		{
			const int v[] = { (int)s->slot, (int)s->src, (int)s->dst, (int)s->group, (int)s->alg, (int)s->calls };
			line("@t slot # from # to # group # alg # calls #", v);
		}
	}
	{
		const int v[] = { (int)s_nvoice, (int)(s_nvoice ? (int)(s_vus_sum / s_nvoice) : 0), (int)s_vus_max, (int)s_vlost, (int)gDmr.errs - 1, (int)gDmr.lost };
		line("@o frames # us # max # vlost # bad # late #", v);
	}
}

static bool command(const char *c)
{
	char b[40];
	uint32_t v;

	switch (*c) {
	case 'f':
		num(c + 1, &v);
		if (v < 1800000u || v > 130000000u || !s_rx)
			return false;
		stop();
		listen(v);
		PutInt(Put(b, "@f "), (int)v);
		MON_Line(b);
		return true;
	case 'x':
		stop();
		quiet();
		MON_Line("@x");
		return true;
	case 's':
		totals();
		return true;
	case 'k':
		if (!k_command(c + 1))
			return false;
		s_ku_draw = true;
		return true;
	case 'e':
		seal_say(true);
		return true;
	}
	return false;
}

// ---- as a mode of the main screen (MODULATION: this app's name) ----
// The system enters the app with gAppMode set (the main screen's frequency, already tuned) and leaves it at once; it then goes on
// here in the background: the wire's samples through the decoder, the voice on the speaker. Ended (tick(false)) when another app
// opens or the side, its mode or frequency changes; the radio's own settings back with RADIO_Apply.
static uint32_t s_vm_ms, s_said[2];

static void vm_say(char *b, uint16_t color)
{
	b[21] = 0;                                           // the line holds 21
	APP_ModeSay(b, color);
}

static void vm_who(void)                                 // who talks, on the main screen once a call
{
	char b[64], *p;

	for (unsigned t = 0; t < 2u; t++) {
		const DmrSlot_t *o = &gDmr.t[t];
		if (!o->voice || !o->known)
			continue;
		uint32_t now = (o->dst * 2654435761u) ^ o->src ^ (o->enc ? 0x80000000u : 0u);
		if (now == s_said[t])
			continue;
		s_said[t] = now;
		p = PutInt(Put(b, o->group ? "TG " : "TO "), (int)o->dst);
		if (o->enc)
			Put(p, " NO KEY");
		else
			PutInt(Put(p, " BY "), (int)o->src);
		vm_say(b, o->enc ? COLOR_WARN : COLOR_INFO);
	}
}

static void vm_regs(void)                                // the receive filters off, 12.5 kHz, the chip's own sound down; again after the radio
{
	uint16_t r = BK4819_ReadRegister(0x2B);

	if ((r & 0x0700u) != 0x0700u)
		BK4819_WriteRegister(0x2B, (uint16_t)(r | 0x0700u));
	if (BK4819_ReadRegister(0x43) != FILTER)
		BK4819_WriteRegister(0x43, FILTER);
	wv_set();
}

// The wire hears what the chip's audio output gives, and the squelch mutes that: a digital signal sounds like noise to it, so it closed
// in the middle of a call, and the tail cut did on every fade. The output stays open (REG_47 bits 8-11: 1, FM); the speaker's
// amplifier is still the squelch's and the voice's.
static void vm_open(void)
{
	uint16_t r = BK4819_ReadRegister(0x47);

	if ((r & 0x0F00u) != 0x0100u)
		BK4819_WriteRegister(0x47, (uint16_t)((r & ~0x0F00u) | 0x0100u));
}

static void vm_end(void)
{
	if (!s_vmode)
		return;
	WIRE_Stop();
	buffers_free();
	RADIO_Apply();
	s_vmode = false;
}

static void vm_tick(bool run)
{
	if (!run) {
		vm_end();
		return;
	}
	vm_open();
	DMR_Poll();
	sound();
	vm_who();
	if (ms() - s_vm_ms >= 250u) {
		s_vm_ms = ms();
		vm_regs();
		sound_end();
		for (unsigned t = 0; t < 2u; t++)
			if (!gDmr.t[t].voice)
				s_said[t] = 0;                           // the call is over: the next one is said again
	}
}

static void vm_start(void)
{
	s_want = 0;
	if (!buffers()) {
		buffers_free();
		return;
	}
	vm_regs();
	vm_open();
	if (!wv_start(tap)) {
		buffers_free();
		RADIO_Apply();
		return;
	}
	s_vm_ms = ms();
	s_said[0] = s_said[1] = 0;
	s_vmode = true;
}

// the last call heard in each slot, and when
static struct { uint32_t at, src, dst; bool any, group; } s_last[2];

static void remember(void)
{
	for (unsigned t = 0; t < 2u; t++) {
		const DmrSlot_t *o = &gDmr.t[t];
		unsigned n = o->slot - 1u;
		if (n > 1u || !o->voice)
			continue;
		if (o->known)
			s_last[n].src = o->src, s_last[n].dst = o->dst, s_last[n].group = o->group;
		else if (!s_last[n].any || ms() - s_last[n].at > 2000u)
			s_last[n].src = 0;                           // another call, and not known yet whose
		s_last[n].any = true;
		s_last[n].at = ms();
	}
}

static void ago(char *b, uint32_t at)
{
	int t = (int)((ms() - at) / 1000u);

	b = Put(b, "  ");
	if (t >= 3600)
		b = Put(PutInt(b, t / 3600), " H "), t %= 3600;
	Put(t < 60 && b[-2] != 'H' ? Put(PutInt(b, t), " SEC") : Put(PutInt(b, t / 60), " MIN"), " AGO");
}

// ---- on the radio ----
static void enter(void)
{
	if (!gAppMode)
		wc_open("DMR-E", true);
	k_load();
	wv_open();
	seal_reset();
	s_ku = KU_OFF;
	s_last[0].any = s_last[1].any = false;
	s_on = s_run = s_scan = s_vmode = false;
	s_want = 0;
	s_chan = -1;
	s_row = 0;
	s_next = 0;
	if (gAppMode) {                                      // as the main screen's mode
		vm_start();
		return;
	}
	APP_HoldSaves(true);
	APP_OwnSide();
	if (!buffers())
		buffers_free();
	gMonApp = command;
}

static void leave(void)
{
	if (s_vmode) {
		if (!APP_Background(vm_tick))
			vm_end();
		return;
	}
	s_ku = KU_OFF;
	stop();
	gMonApp = 0;
	gTextActive = false;
	quiet();
	buffers_free();
	APP_HoldSaves(false);
}

static bool s_redraw;

static AppsResult_t key(KEY_Code_t k)
{
	if (s_ku) {
		ku_key(k);
		if (!s_ku)
			s_redraw = true;
		return APPS_STAY;
	}
	if (k != KEY_ACT_EXIT)
		wc_look(!s_on && !s_wv_internal);
	s_row = 0;
	if (wv_key(k, s_on))
		return APPS_STAY;
	if (k == KEY_0 && s_kp) {
		stop();
		ku_go(KU_LIST);
	} else if (k == KEY_ACT_EXIT) {
		if (s_run)
			stop();
		else if (!s_dirty || s_quit)                     // again: out at once
			return APPS_EXIT;
		else {
			s_quit = true;                               // the keys first
			s_quit_at = gAppsUptimeMs;
		}
	} else if (k == KEY_ACT_MENU) {
		if (s_run)
			stop();
		else
			start(gVfo.freq);
	} else if (k == KEY_UP || k == KEY_DOWN) {           // tune: the next channel or frequency step, as on the main screen
		bool was = s_run && !s_scan;
		stop();
		s_last[0].any = s_last[1].any = false;
		APP_Step(k == KEY_UP ? 1 : -1);
		if (was)
			start(gVfo.freq);
	} else if (k == KEY_1) {
		if (s_scan)
			stop();
		else if (start(gVfo.freq)) {
			s_chan = -1;
			s_scan = scan_go();
			if (!s_scan)
				stop();                                  // no memory channels to scan
		}
	} else if (k == KEY_2) {
		s_want = (uint8_t)((s_want + 1u) % 3u);
		s_cur = NONE;
		s_vin = s_vout;
	}
	return APPS_STAY;
}

static char *fq(char *o, uint32_t f)                     // 45012500 -> "450.12500"
{
	uint32_t r = f % 100000u, d = 10000u;

	o = PutInt(o, (int)(f / 100000u));
	*o++ = '.';
	for (; d; d /= 10u)
		*o++ = (char)('0' + r / d % 10u);
	*o = 0;
	return o;
}

// the decoder's track that is slot n; before the slot numbers are known, the tracks in turn
static const DmrSlot_t *slot(unsigned n)
{
	for (unsigned t = 0; t < 2u; t++)
		if (gDmr.t[t].slot == n)
			return &gDmr.t[t];
	const DmrSlot_t *o = &gDmr.t[n - 1u];
	return o->slot ? 0 : o;
}

static void quality(char *b)
{
	char *p;

	if (s_run && gDmr.errs) {                       // how well the last voice came in, to find a better place by
		unsigned e = gDmr.errs - 1u;
		p = PutInt(Put(b, "BAD"), (int)e);
		p = PutInt(Put(p, " CUT"), s_cut);
		p = PutInt(Put(p, " GAP"), s_gap);
		PutInt(Put(p, " L"), (int)gDmr.lost);
	} else if (s_run)
		PutInt(Put(PutInt(Put(b, "SYNC "), (int)gDmr.syncs), " VOICE "), (int)gDmr.voice);
}

static void main_row(char *b, uint16_t *color)
{
	char *p;

	switch (s_row) {
	case 0:
		Put(fq(b, s_run ? s_freq : gVfo.freq), s_scan ? " SCAN" : s_run ? " RX" : "");
		break;
	case 1:
		if (!s_rx) {
			Put(b, "NO ROOM");
			*color = COLOR_WARN;
		} else if (s_run) {
			p = gDmr.cc == 0xFF ? Put(b, "CC -") : PutInt(Put(b, "CC "), gDmr.cc);
			p = PutInt(Put(p, "  "), dbm());
			Put(p, s_want == 0u ? "DBM  BOTH" : s_want == 1u ? "DBM  SL 1" : "DBM  SL 2");
		} else
			Put(b, s_quit ? "SAVING THE KEYS" : "MENU: LISTEN");
		break;
	case 2: case 5: {
		unsigned n = s_row == 2u ? 1u : 2u;
		const DmrSlot_t *o = slot(n);
		p = Put(PutInt(b, (int)n), " ");
		if (!s_run || !o || !o->on) {
			Put(p, "-");
			*color = COLOR_DIM;
		} else if (o->voice) {
			p = Put(p, o->enc ? "NOKEY" : o->emerg ? "EMRG " : "VOICE");
			*color = o->enc || o->emerg ? COLOR_WARN : COLOR_RX;
		} else {
			p = Put(p, "IDLE ");
			*color = COLOR_DIM;
		}
		if (s_run && o && o->known)
			PutInt(Put(p, o->group ? " TG " : " TO "), (int)o->dst);
		break;
	}
	case 3: case 4: case 6: case 7: {
		unsigned n = s_row < 5u ? 0u : 1u;
		bool who = s_row == 3u || s_row == 6u;
		const DmrSlot_t *o = slot(n + 1u);
		if (s_last[n].any && !(s_run && o && (o->voice || (who && o->known)))) {   // no call now: the last one
			*color = COLOR_DIM;
			if (!who)
				ago(b, s_last[n].at);
			else if (s_last[n].src)
				PutInt(Put(PutInt(Put(b, s_last[n].group ? "TG " : "TO "), (int)s_last[n].dst), " FROM "), (int)s_last[n].src);
			break;
		}
		if (!s_run || !o || !o->known)
			break;
		if (who)
			PutInt(Put(b, "  FROM "), (int)o->src);
		else if (o->voice && o->alg) {                   // its cipher and key ID
			p = CIPH_Name(o->alg) ? Put(Put(b, "  "), CIPH_Name(o->alg)) : Put(b, "  TYPE UNKNOWN");
			if (!K_NOID(o->alg)) {
				*p++ = ' ';
				k_puthex(p, o->kid, 2);
			}
		}
		*color = o->voice ? COLOR_TEXT : COLOR_DIM;      // dim: the last call
		break;
	}
	case 8:
		quality(b);
		*color = COLOR_INFO;
		break;
	case 9:
		if (!s_run)
			Put(b, "1SCAN 2SLOT 0KEYS ");
		else
			wv_line(b);
		*color = COLOR_DIM;
		break;
	}
}

static AppsResult_t tick(bool full)
{
	char b[48];
	uint16_t color = COLOR_TEXT;

	if (!s_sound && k_save())
		s_ku_draw = true;
	seal_look();
	seal_say(false);
	if (s_quit && (!s_dirty || gAppsUptimeMs - s_quit_at > 15000u))
		return APPS_EXIT;
	if (s_ku) {
		if (full || s_ku_draw)
			ku_draw();
		s_ku_draw = false;
		return APPS_STAY;
	}
	if (wc_tick(!s_on && !s_wv_internal) || s_redraw)
		full = true;
	s_redraw = false;
	if (full) {
		Clear("DMR-E", s_wv_busy ? "BUSY" : s_wv_internal ? (AUDIO_On() ? "TO PHONE" : wv_speaker() ? "TO BT" : "NO VOICE") : s_wc == WC_NONE ? wc_title() : "WIRE RX");
		s_row = 0;
	}
	if (s_run) {                                         // listening: what came since the last tick, the voice made
		DMR_Poll();
		sound();
		sound_end();
		remember();
		if (s_scan)
			scan_step();
	}
	if (s_row >= 10u) {                                  // a row a tick, the screen round again every 400 ms
		if (ms() - s_next < 400u)
			return APPS_STAY;
		s_next = ms();
		s_row = 0;
	}
	b[0] = 0;
	main_row(b, &color);
	b[21] = 0;
	Print(s_row, b, color);
	s_row++;
	return APPS_STAY;
}

USER_APP_RX("DMR-E", enter, key, tick, leave,
            "MENU  LISTEN/STOP\nUP/DN  TUNE\n1  SCAN CHANNELS\n2  SLOT TO HEAR\n0  KEYS\n7/8  WIRE LEVEL\nEXIT  STOP/LEAVE\nVOICE ON THE SPEAKER\nNEEDS THE WIRE MOD");

#ifdef __clang__
#pragma clang attribute pop
#endif
