/* Open-UV5R-Mini: RAILROAD: the analog VHF channels of the Association of American Railroads (AAR), receive only.
 * Made after WEATHER (src/app/weather.c); the receiver is held by RADIO_Probe* in the same way.
 *
 * Channels, by the numbers railroads use, always three digits:
 *   001-006  159.570 to 160.200 MHz, no even steps (Canada, and some railroad trucking in the US)
 *   007-097  160.215 to 161.565 MHz, 15 kHz apart: the road and yard channels
 *   107-196  160.2225 to 161.5575 MHz, 15 kHz apart: the "splinter" channels half way between those, little used
 * 307 and up are the same frequencies with NXDN, a digital mode this app can't play.
 *
 * Opens scanning 001-097: a train talks now and then, so there is no strongest channel to look for, as WEATHER does. The
 * scan is silent, stops where the squelch opens, and goes on SCAN_STAY_MS after the signal went. From a splinter channel
 * * scans 107-196.
 *
 * Squelch, as in WEATHER: the radio's own setting (the selected side's, 0 to 9; 0 is always open, so it can't scan).
 * RADIO_Apply() is run once at 160.8 MHz, FM and narrow, so the system works out its thresholds and the filter; the chip's
 * squelch result (REG_0C bit 1) then decides, and the app only mutes the chip's audio (REG_47).
 *
 * Keys: 0-9 a channel (three digits, or fewer and a moment's wait), UP / DOWN the next one, or which way the scan goes (and
 * on from a signal it holds), * scan, stop, or on from a
 * signal, = held 1 s the monitor (squelch open until it is let go), MENU skip, V/M the data screen, EXIT back. PTT leaves and transmits on the
 * selected side as ever.
 *
 * Skipping: the scan leaves a marked channel out; it can still be tuned by hand. MENU marks the channel it is on, or takes
 * the mark off; from a signal the scan holds, the scan then goes on. MENU held 1 s: every mark off if there is one, else all
 * 187 marked (to unmark the few wanted). The marks are kept in the app's own storage (app/appdata.h): written
 * SAVE_IDLE_MS after the last change, or when the app is left. */
#include "app/userapp.h"
#include "driver/bk4819.h"

#define APP_VERSION "1.2"
#define APP_NEEDS   "SYS_Feature"

#define CH_FIRST  1u
#define CH_MAIN   97u                    /* the last of the main ones */
#define CH_SPLIT  107u                   /* the splinter ones: first, last */
#define CH_LAST   196u
#define FREQ_MID  16080000u              /* where the system works out its squelch thresholds */

static const uint32_t LOW[6] = { 15957000u, 15981000u, 15993000u, 16005000u, 16018500u, 16020000u };   /* 001-006 */

static uint8_t  s_ch;
static uint16_t s_level, s_ms;

#define SQ_SETTLE_MS 40u                 /* after tuning: the chip's answer is not believed yet */
#define SQ_WAIT_MS   100u                /* the scan: strong enough, but the squelch is not open yet: up to this long */
#define SQ_HANG_MS   100u                /* closed this long before the audio is muted */
#define EQ_HOLD_MS   1000u               /* = down this long: monitor */
#define SCAN_STAY_MS 3000u               /* after a signal: the answer comes on the same channel */
#define SCAN_MISS_MS 250u                /* the squelch opened for the scan and not again: a click, go on */
#define TYPE_MS      1500u               /* one or two digits typed and no more: that is the channel */
#define ALL_HOLD_MS  1000u               /* MENU down this long: all channels */
#define NOTE_MS      1500u               /* what MENU did, on the screen */
#define SAVE_IDLE_MS 5000u               /* the system takes one save in 5 s, so not at each change */
#define SKIP_KEY     0x314B5352u         /* "RSK1": the stored marks' layout */

static uint8_t  s_sq;                    /* the radio's squelch level the chip is set to */
static uint16_t s_thr, s_bw, s_af;       /* REG_78 and REG_43 as the system set them, REG_47 with the audio on */
static uint32_t s_tuned, s_heard, s_eq_at;   /* gAppsUptimeMs: when tuned, when a signal was last there, when = went down */
static bool     s_open, s_eq, s_mon;     /* audio on; = is down; held long enough, monitoring */
static bool     s_scan, s_hop, s_got;    /* scanning; between channels, silent; a signal was heard on this one */
static bool     s_down;                  /* the scan goes down */
static uint8_t  s_typed[3], s_typed_n;
static uint32_t s_typed_at;
static const LightFeature_t *s_light;
static const InputFeature_t *s_input;
static const StorageFeature_t *s_store;
static uint8_t  s_skip[25];              /* a bit for each channel number, 0 to 199: the scan leaves it out */
static bool     s_menu, s_dirty;         /* MENU is down; marks not written yet */
static uint8_t  s_menu_ch;               /* the channel it was on when MENU went down; 0: between channels */
static uint32_t s_menu_at, s_dirty_at, s_note_at;
static char     s_note[12];
static uint8_t  s_mode;                  /* the data screen's channel, D_EOT and on: kept with the marks */

static bool valid(unsigned c) { return (c >= CH_FIRST && c <= CH_MAIN) || (c >= CH_SPLIT && c <= CH_LAST); }

static uint32_t freq(unsigned c)
{
	if (c <= 6u)
		return LOW[c - 1u];
	return c <= CH_MAIN ? 16021500u + (c - 7u) * 1500u : 16022250u + (c - CH_SPLIT) * 1500u;
}

/* the next one, round the ends */
static uint8_t step(unsigned c, bool up)
{
	do
		c = up ? (c >= CH_LAST ? CH_FIRST : c + 1u) : (c <= CH_FIRST ? CH_LAST : c - 1u);
	while (!valid(c));
	return (uint8_t)c;
}

static bool skipped(unsigned c) { return (s_skip[c / 8u] >> c % 8u & 1u) != 0; }

/* three digits, as railroads write a channel */
static char *put_ch(char *o, unsigned c)
{
	for (unsigned d = 100; d; d /= 10u)
		*o++ = (char)('0' + c / d % 10u);
	*o = 0;
	return o;
}

static void note(const char *text)
{
	Put(s_note, text);
	s_note_at = gAppsUptimeMs;
}

/* the channel and its frequency: all that changes from one channel of the scan to the next */
static void draw_ch(void)
{
	char b[22], *o = Put(b, "AAR ");

	if (!s_typed_n)
		put_ch(o, s_ch);
	else {
		for (unsigned i = 0; i < 3u; i++)
			*o++ = i < s_typed_n ? (char)('0' + s_typed[i]) : '_';
		*o = 0;
	}
	UI_PrintString(b, 22, 20, s_typed_n ? COLOR_WARN : skipped(s_ch) ? COLOR_DIM : COLOR_ACCENT, COLOR_BG, 2);
	UI_FormatFreq(b, freq(s_ch));
	UI_PrintString(b, 10, 44, COLOR_TEXT, COLOR_BG, 2);
}

/* right of = MONITOR: what MENU just did, or the channel is skipped, or the scan */
static void draw_state(void)
{
	const char *t = "";
	uint16_t c = COLOR_RX;

	if (s_note[0]) {
		t = s_note;
		c = COLOR_WARN;
	} else if (!s_scan && skipped(s_ch)) {
		t = "SKIPPED";
		c = COLOR_WARN;
	} else if (!s_sq) {
		t = "SQ0 NO SCAN";
		c = COLOR_DIM;
	} else if (s_scan && !s_hop)
		t = "SCAN HOLDS";
	else if (s_scan) {
		t = s_down ? "SCAN DOWN" : "SCAN UP";
		c = COLOR_ACCENT;
	}
	UI_PrintPadded(t, 62, 93, c, COLOR_BG, 11);
}

static void draw(bool full)
{
	char b[22], *o;
	int bars;

	if (full) {
		Clear("RAILROAD", "RX");         /* RX ONLY does not fit beside it */
		UI_PrintString("MENU SKIP, HOLD: ALL", 2, 104, COLOR_DIM, COLOR_BG, 1);
		UI_PrintString("* SCAN  V/M HOTD/EOTD", 2, 116, COLOR_DIM, COLOR_BG, 1);
	}
	draw_ch();
	o = APPS_PutInt(b, (int)s_level / 2 - 160);
	Put(o, " DBM");
	UI_PrintPadded(b, 2, 70, COLOR_DIM, COLOR_BG, 13);
	UI_PrintString("SQ", 92, 70, COLOR_DIM, COLOR_BG, 1);
	APPS_PutInt(b, s_sq);
	UI_PrintString(b, 110, 70, COLOR_DIM, COLOR_BG, 1);
	bars = ((int)s_level / 2 - 160 + 130) * 124 / 90;
	bars = bars < 0 ? 0 : bars > 124 ? 124 : bars;
	if (bars)
		ST7735S_FillRect(2, 82, (uint8_t)bars, 8, s_open ? COLOR_RX : COLOR_DIM);
	if (bars < 124)
		ST7735S_FillRect((uint8_t)(2 + bars), 82, (uint8_t)(124 - bars), 8, COLOR_FAINT);
	UI_PrintString("= MONITOR", 2, 93, s_mon ? COLOR_RX : COLOR_DIM, COLOR_BG, 1);
	draw_state();
}

/* the audio and the green LED where s_open says */
static void apply(void)
{
	BK4819_WriteRegister(0x47, s_open ? s_af : (uint16_t)(s_af & ~0x0F00u));   /* bits 8-11: the source, 0 = mute */
	if (s_light)
		s_light->led(false, s_open);
}

/* on a channel, to hear it */
static void tune(unsigned ch)
{
	uint8_t mod = gVfo.mod;

	s_ch = (uint8_t)ch;
	s_hop = s_got = false;
	gVfo.mod = MOD_FM;                   /* a selected side on AM would be heard as AM here */
	RADIO_ProbeListen(freq(s_ch));
	gVfo.mod = mod;
	s_af = BK4819_ReadRegister(0x47);
	s_tuned = s_heard = gAppsUptimeMs;
	s_open = !s_sq || s_mon;             /* muted until the chip says there is a signal */
	apply();
	BK4819_WriteRegister(0x43, s_bw);    /* ProbeListen's filter is the wide one: too wide for channels 7.5 kHz apart */
	BK4819_WriteRegister(0x78, s_thr);
	s_level = RADIO_ProbeLevel();
}

/* the scan's next channel that is not skipped, round the ends of 001-097 or 107-196; 0: they all are */
static uint8_t scan_next(void)
{
	bool split = s_ch >= CH_SPLIT;
	unsigned lo = split ? CH_SPLIT : CH_FIRST, hi = split ? CH_LAST : CH_MAIN, c = s_ch;

	for (unsigned n = hi - lo + 1u; n; n--) {
		c = s_down ? (c == lo ? hi : c - 1u) : (c == hi ? lo : c + 1u);
		if (!skipped(c))
			return (uint8_t)c;
	}
	return 0;
}

/* on to it, with the audio path off (RADIO_ProbeRssi); scan_tick looks at the squelch when it has settled */
static void hop(void)
{
	uint8_t c = scan_next();

	if (!c) {                            /* nothing to scan: stay here, heard */
		s_scan = false;
		if (s_hop)
			tune(s_ch);
		note("ALL SKIPPED");
		return;
	}
	s_ch = c;
	if (s_open && s_light)
		s_light->led(false, false);      /* * pressed on a signal */
	s_hop = true;
	s_got = s_open = false;
	s_level = RADIO_ProbeRssi(freq(s_ch), 1000);
	BK4819_WriteRegister(0x43, s_bw);
	BK4819_WriteRegister(0x78, s_thr);
	s_tuned = gAppsUptimeMs;
}

/* The receiver, and the system's thresholds and narrow filter for these channels: gVfo is borrowed for one RADIO_Apply()
 * and put back. That comes before ProbeBegin, which sets the chip to FM again whatever the side is on. With squelch 0 it
 * also leaves the radio "receiving", which would keep the screen lit. */
static void begin(void)
{
	uint32_t f = gVfo.freq;
	uint8_t mod = gVfo.mod;
	bool narrow = gVfo.narrow;

	RADIO_ProbeEnd();
	gVfo.freq = FREQ_MID;
	gVfo.mod = MOD_FM;
	gVfo.narrow = true;
	RADIO_Apply();
	gVfo.freq = f;
	gVfo.mod = mod;
	gVfo.narrow = narrow;
	s_thr = BK4819_ReadRegister(0x78);
	s_bw = BK4819_ReadRegister(0x43);
	s_sq = gVfo.squelch;
	RADIO_ProbeBegin();
}

static void squelch_tick(void)
{
	uint32_t now = gAppsUptimeMs;

	if (s_eq) {
		s_eq = (s_input->down() & INPUT_BIT(KEY_EQUALS)) != 0;
		if (s_eq)
			s_mon = now - s_eq_at >= EQ_HOLD_MS;
		else if (s_mon)
			s_mon = s_open = false;      /* the squelch decides again, at once */
	}
	if (!s_sq || s_mon)
		s_open = true;
	else if (now - s_tuned >= SQ_SETTLE_MS) {
		if (BK4819_ReadRegister(0x0C) & 0x0002u) {
			s_open = s_got = true;
			s_heard = now;
		} else if (now - s_heard >= SQ_HANG_MS)
			s_open = false;
	}
}

static void scan_tick(void)
{
	uint32_t now = gAppsUptimeMs;

	if (!s_hop) {                        /* on a signal, or it just went */
		if (now - s_heard >= (s_got ? SCAN_STAY_MS : SCAN_MISS_MS))
			hop();
	} else if (now - s_tuned >= SQ_SETTLE_MS) {
		if (BK4819_ReadRegister(0x0C) & 0x0002u)
			tune(s_ch);
		else if (now - s_tuned >= SQ_WAIT_MS || (BK4819_ReadRegister(0x67) & 0x01FFu) < s_thr >> 8)
			hop();                       /* REG_67 the level, REG_78's high byte the one that opens, both in half dB */
	}
}

/* no more scanning: on this channel, heard */
static void stay(void)
{
	bool was = s_hop;

	s_scan = false;
	if (was)
		tune(s_ch);
}

static void scan(void)
{
	if (!s_sq)                           /* always open: it would stop at the first one */
		return;
	s_scan = true;
	hop();
}

/* MENU tapped on channel c */
static void skip_one(unsigned c)
{
	char b[12];

	if (!c) {                            /* 25 channels a second: nobody can mean one of them */
		note("STOP FIRST");
		return;
	}
	s_skip[c / 8u] ^= (uint8_t)(1u << c % 8u);
	Put(put_ch(b, c), skipped(c) ? " SKIPPED" : " IN SCAN");
	note(b);
	s_dirty = true;
	s_dirty_at = gAppsUptimeMs;
	if (s_scan && !s_hop && c == s_ch && skipped(c))
		hop();                           /* that signal is not wanted: on */
}

/* MENU held: no marks if there are any, else all */
static void skip_all(void)
{
	bool any = false;

	for (unsigned c = CH_FIRST; c <= CH_LAST; c++)
		any = any || (valid(c) && skipped(c));
	memset(s_skip, 0, sizeof s_skip);
	for (unsigned c = CH_FIRST; !any && c <= CH_LAST; c++)
		if (valid(c))
			s_skip[c / 8u] |= (uint8_t)(1u << c % 8u);
	if (!any)
		stay();
	note(any ? "SKIP NONE" : "SKIP ALL");
	s_dirty = true;
	s_dirty_at = gAppsUptimeMs;
}

/* a tap acts when MENU is let go, as it could still become the hold */
static void menu_tick(void)
{
	if (!s_menu)
		return;
	if (!(s_input->down() & INPUT_BIT(KEY_MENU))) {
		s_menu = false;
		skip_one(s_menu_ch);
	} else if (gAppsUptimeMs - s_menu_at >= ALL_HOLD_MS) {
		s_menu = false;
		skip_all();
	}
}

/* the marks, then the data screen's channel (a record from before that has only the marks) */
static void save(void)
{
	uint8_t b[sizeof s_skip + 1u];

	memcpy(b, s_skip, sizeof s_skip);
	b[sizeof s_skip] = s_mode;
	s_dirty = s_store && s_store->save(SKIP_KEY, b, sizeof b) != sizeof b;
	s_dirty_at = gAppsUptimeMs;          /* refused: again after the same wait */
}

static void typed_end(void)
{
	unsigned c = 0;

	for (unsigned i = 0; i < s_typed_n; i++)
		c = c * 10u + s_typed[i];
	s_typed_n = 0;
	if (valid(c))
		tune(c);
}

/* ------------------------------------------------------------------------------------------------ HOTD / EOTD data
 * The end-of-train unit (EOTD, on the last car) reports to the locomotive on 457.9375 MHz; the head-of-train unit (HOTD)
 * asks for a report, or for an emergency brake application, on 452.9375 MHz. Both: 1200 bit/s, 1200 / 1800 Hz (FFSK).
 *
 * On the air, first bit left:
 *   EOTD  69 bits 0101.., 11100010010, 45 bits of data, 18 check bits, 1 more; all of it twice
 *   HOTD  456 bits 0101.., 100011110001000100101001, then three times: 30 bits of data, 33 check bits, a parity bit
 * A data field's lowest bit is first, the check bits' highest. The check is a BCH code of 63 bits; EOTD's is XORed with a
 * fixed key. One wrong bit is put right.
 *
 * The chip's own FSK modem receives it, no wire (as MPT 1327 and PAGER do). Its sync word is 16 bits of the preamble, which
 * are the same in either polarity and bit order; the rest is found in software, read all eight ways, as the way this chip
 * gives its bits is not known for sure. The sound is off: the modem does not need it.
 *
 * HOTD+EOTD: EOTD is short and often, HOTD rare with 0.38 s of preamble. So it stays on EOTD and looks at HOTD's level four
 * times a second, a few ms each; a signal there is listened to. */
#define F_EOT       45793750u
#define F_HOT       45293750u
#define SYNC_EOT    0x15712u             /* 101010 of the preamble and the 11 bits */
#define SYNC_HOT    0x8F1129u
#define BCH_EOT     0x79A0Full           /* degree 18 */
#define KEY_EOT     0x2B770ull
#define BCH_HOT     0x39B5C2CFBull       /* degree 33 */
#define LEN_EOT     40u                  /* bytes after the sync: both copies */
#define LEN_HOT     88u
#define D_WORDS     44u
#define FIFO_WORDS  4u
#define D_TAIL_MS   300u                 /* no more words this long: the carrier went and the chip will not say so */
#define LOOK_MS     250u
#define LOOK_STAY   700u                 /* a whole HOTD message is 560 ms */
#define LOOK_ABOVE  16u                  /* half dB over that channel's noise: a signal */

enum { D_EOT, D_HOT, D_BOTH, D_MODES };

typedef struct {
	uint32_t at, unit;                   /* gAppsUptimeMs when heard; 0 at the start of a field: see have */
	uint8_t  psi, charge, batt, type, cmd;
	bool     have, conf, turbine, moving, light;
} Train_t;

static bool     s_data, s_back;          /* the data screen is up; the scan was on before it */
static bool     s_hot;                   /* the receiver is on HOTD's frequency */
static bool     s_in;                    /* words are coming */
static uint16_t s_w[D_WORDS];
static uint8_t  s_nw;
static uint32_t s_word_at, s_look_at;
static uint16_t s_floor_e, s_floor_h, s_syncs, s_good;
static Train_t  s_eot, s_hotd;

static uint16_t rssi(void) { return BK4819_ReadRegister(0x67) & 0x01FFu; }

static void modem_on(void)
{
	BK4819_WriteRegister(0x59, 0);
	BK4819_WriteRegister(0x58, 0);       /* its clock is read when it is turned on */
	BK4819_WriteRegister(0x70, 0x80E0);
	BK4819_WriteRegister(0x71, 18584);   /* 1800 Hz (x 10.32444) */
	BK4819_WriteRegister(0x72, 12389);   /* 1200 Hz, and the bits */
	BK4819_WriteRegister(0x58, (uint16_t)(1u << 13 | 7u << 10 | 3u << 8 | 3u << 6 | 1u << 1 | 1u));   /* FFSK 1200/1800 */
	BK4819_WriteRegister(0x5A, 0xAAAA);
	BK4819_WriteRegister(0x5B, 0xAAAA);
	BK4819_WriteRegister(0x5C, 0xAA30);  /* no CRC of the chip's own */
	BK4819_WriteRegister(0x5D, (uint16_t)(((s_hot ? LEN_HOT : LEN_EOT) - 1u) << 8));
	BK4819_WriteRegister(0x5E, (uint16_t)(64u << 3 | FIFO_WORDS));
	BK4819_WriteRegister(0x59, 0x4000);  /* FIFO empty */
	BK4819_WriteRegister(0x59, 0x1000);  /* receive, a 16-bit sync word */
	BK4819_WriteRegister(0x3F, (uint16_t)(BK4819_ReadRegister(0x3F) | BK4819_INT_FSK_RX));
	BK4819_TakeFlags(BK4819_INT_FSK_RX);
	s_in = false;
	s_nw = 0;
}

static void modem_off(void)
{
	BK4819_WriteRegister(0x59, 0x4000);
	BK4819_WriteRegister(0x58, 0);
	BK4819_WriteRegister(0x70, 0);
	BK4819_WriteRegister(0x3F, (uint16_t)(BK4819_ReadRegister(0x3F) & ~BK4819_INT_FSK_RX));
	BK4819_TakeFlags(BK4819_INT_FSK_RX);
}

/* bit i of what came: way bit 0: the low byte first, bit 1: a byte's low bit first, bit 2: inverted */
static unsigned bit_at(unsigned i, unsigned way)
{
	unsigned byte = i / 8u % 2u ^ (way & 1u), b = i % 8u;

	return (s_w[i / 16u] >> (byte ? 0u : 8u) >> (way & 2u ? b : 7u - b) & 1u) ^ (way >> 2);
}

/* the 63 bits, bit flip turned round (63: none), divided by the code's polynomial, the highest power first */
static bool check(const uint8_t *b, bool hot, unsigned flip)
{
	unsigned n = hot ? 30u : 45u;
	uint64_t g = hot ? BCH_HOT : BCH_EOT, top = hot ? 1ull << 33 : 1ull << 18, r = 0;

	for (unsigned i = 0; i < 63u; i++) {
		unsigned k = i < n ? n - 1u - i : i;

		r = r << 1 | (uint64_t)(b[k] ^ (k == flip));
		if (r & top)
			r ^= g;
	}
	return r == (hot ? 0 : KEY_EOT);
}

static uint32_t field(const uint8_t *b, unsigned at, unsigned n)
{
	uint32_t v = 0;

	while (n--)
		v = v << 1 | b[at + n];
	return v;
}

static void take(const uint8_t *b)
{
	Train_t *t = s_hot ? &s_hotd : &s_eot;

	t->at = gAppsUptimeMs;
	t->have = true;
	if (s_hot) {
		t->unit = field(b, 5, 17);
		t->cmd = (uint8_t)field(b, 22, 8);
	} else {
		t->batt = (uint8_t)field(b, 2, 2);
		t->type = (uint8_t)field(b, 4, 3);
		t->unit = field(b, 7, 17);
		t->psi = (uint8_t)field(b, 24, 7);
		t->charge = (uint8_t)(field(b, 31, 7) * 100u / 127u);
		t->conf = b[40];
		t->turbine = b[41];
		t->moving = b[42];
		t->light = b[44];
	}
	if (s_good < 9999u)
		s_good++;
}

/* the first message in the words that checks, one with no wrong bit before one put right */
static bool decode(void)
{
	uint32_t want = s_hot ? SYNC_HOT : SYNC_EOT, mask = s_hot ? 0xFFFFFFu : 0x1FFFFu;
	unsigned bits = s_nw * 16u;
	uint8_t b[63];

	for (unsigned fix = 0; fix < 2u; fix++)
		for (unsigned way = 0; way < 8u; way++) {
			uint32_t sr = 0;

			for (unsigned i = 0; i + 63u < bits; i++) {
				sr = sr << 1 | bit_at(i, way);
				if ((sr & mask) != want)
					continue;
				for (unsigned at = i + 1u; at + 63u <= bits && at <= i + 1u + (s_hot ? 128u : 0u); at += 64u) {
					for (unsigned k = 0; k < 63u; k++)
						b[k] = (uint8_t)bit_at(at + k, way);
					for (unsigned flip = fix ? 0u : 63u; flip < (fix ? 63u : 64u); flip++)
						if (check(b, s_hot, flip)) {
							if (flip < 63u)
								b[flip] ^= 1u;
							take(b);
							return true;
						}
				}
			}
		}
	return false;
}

/* a message was taken: draw it */
static bool modem_tick(void)
{
	uint16_t f;
	unsigned all = (s_hot ? LEN_HOT : LEN_EOT) / 2u;
	bool got;

	if ((BK4819_ReadRegister(0x3F) & BK4819_INT_FSK_RX) != BK4819_INT_FSK_RX || !(BK4819_ReadRegister(0x58) & 1u)) {
		modem_on();                      /* the system took the chip back */
		return false;
	}
	f = BK4819_TakeFlags(BK4819_INT_FSK_RX);
	if (f & BK4819_INT_FSK_SYNC) {
		if (s_syncs < 9999u)
			s_syncs++;
		s_in = true;
		s_nw = 0;
		s_word_at = gAppsUptimeMs;
	}
	if (f & BK4819_INT_FSK_FULL) {
		s_word_at = gAppsUptimeMs;
		for (unsigned i = 0; i < FIFO_WORDS && s_nw < all; i++)
			s_w[s_nw++] = BK4819_ReadRegister(0x5F);
	}
	if (!(f & BK4819_INT_FSK_RX_DONE) && !(s_in && (s_nw >= all || gAppsUptimeMs - s_word_at >= D_TAIL_MS)))
		return false;
	while (s_nw < all)                   /* what is still in the FIFO */
		s_w[s_nw++] = BK4819_ReadRegister(0x5F);
	got = decode();
	modem_on();
	return got;
}

/* on HOTD's or EOTD's frequency; hear: with the sound, for the monitor */
static void data_tune(bool hot, bool hear)
{
	uint8_t mod = gVfo.mod;

	s_hot = hot;
	if (hear) {
		gVfo.mod = MOD_FM;
		RADIO_ProbeListen(hot ? F_HOT : F_EOT);
		gVfo.mod = mod;
	} else
		RADIO_ProbeRssi(hot ? F_HOT : F_EOT, 1000);
	if (s_light)
		s_light->led(false, hear);
	BK4819_WriteRegister(0x43, s_bw);
	modem_on();
	s_look_at = gAppsUptimeMs;
}

/* a channel's noise: down at once, up slowly. true: this level is a signal */
static bool over_noise(uint16_t *noise, uint16_t level)
{
	if (level < *noise)
		*noise = level;
	else if (level >= *noise + LOOK_ABOVE) {
		if (!(gAppsUptimeMs / 10u % 8u))
			(*noise)++;                  /* a carrier that stays is noise in the end */
		return true;
	} else if (!(gAppsUptimeMs / 10u % 4u))
		(*noise)++;
	return false;
}

static void look_tick(void)
{
	if (s_mode != D_BOTH || s_in || s_mon)
		return;
	if (s_hot) {
		if (gAppsUptimeMs - s_look_at >= LOOK_STAY)
			data_tune(false, false);
	} else if (gAppsUptimeMs - s_look_at >= LOOK_MS) {
		s_look_at = gAppsUptimeMs;
		if (over_noise(&s_floor_e, rssi()))
			return;                      /* EOTD is on: not now */
		if (over_noise(&s_floor_h, RADIO_ProbeRssi(F_HOT, 3000)))
			data_tune(true, false);
		else
			data_tune(false, false);
	}
}

static char *put_age(char *o, const Train_t *t)
{
	uint32_t s = (gAppsUptimeMs - t->at) / 1000u;

	if (!t->have)
		return Put(o, "-");
	return s < 100u ? Put(PutInt(o, (int)s), "S") : Put(PutInt(o, s < 5940u ? (int)(s / 60u) : 99), "M");
}

static void data_draw(bool full)
{
	static const char *const BATT[4] = { "N/A", "VLOW", "LOW", "OK" };
	const Train_t *t = &s_eot;
	char b[32], *o;

	if (full) {
		Clear("HOTD/EOTD", "RX");
		UI_PrintString("UNIT", 2, 33, COLOR_DIM, COLOR_BG, 1);
		UI_PrintString("PSI", 2, 51, COLOR_DIM, COLOR_BG, 1);
		UI_PrintString("UP/DN CH  V/M VOICE", 2, 117, COLOR_DIM, COLOR_BG, 1);
	}
	o = Put(b, s_mode == D_EOT ? "EOTD 457.9375" : s_mode == D_HOT ? "HOTD 452.9375" : "HOTD+EOTD");
	UI_PrintPadded(b, 2, 18, COLOR_ACCENT, COLOR_BG, 14);
	APPS_PutInt(b, (int)rssi() / 2 - 160);
	UI_PrintPadded(b, 92, 18, s_mon ? COLOR_RX : COLOR_DIM, COLOR_BG, 5);

	b[0] = '-';
	b[1] = 0;
	if (t->have)
		APPS_PutInt(b, (int)t->unit);
	for (o = b; *o; )
		o++;
	while (o < b + 6)
		*o++ = ' ';
	*o = 0;
	UI_PrintString(b, 34, 30, t->have ? COLOR_TEXT : COLOR_DIM, COLOR_BG, 2);
	b[0] = '-';
	b[1] = 0;
	if (t->have)
		APPS_PutInt(b, t->psi);
	for (o = b; *o; )
		o++;
	while (o < b + 3)
		*o++ = ' ';
	*o = 0;
	UI_PrintString(b, 34, 48, t->have ? COLOR_TEXT : COLOR_DIM, COLOR_BG, 2);
	UI_PrintPadded(!t->have ? "" : t->moving ? "MOVING" : "STOPPED", 80, 51, t->moving ? COLOR_RX : COLOR_WARN, COLOR_BG, 7);

	b[0] = 0;
	if (t->have) {
		o = Put(b, t->light ? "LIGHT ON   " : "LIGHT OFF  ");
		Put(o, t->type != 7u ? "NORMAL" : t->conf ? "ARMED" : "ARMING");
	}
	UI_PrintPadded(b, 2, 66, COLOR_TEXT, COLOR_BG, 21);
	b[0] = 0;
	if (t->have) {
		o = Put(Put(b, "BATT "), BATT[t->batt]);
		o = Put(PutInt(Put(o, " "), t->charge), "%");
		Put(o, t->turbine ? " TURB" : "");
	}
	UI_PrintPadded(b, 2, 76, t->batt == 1u || t->batt == 2u ? COLOR_WARN : COLOR_TEXT, COLOR_BG, 21);

	t = &s_hotd;
	o = Put(b, "HOT ");
	if (!t->have)
		Put(o, "-");
	else {
		o = Put(PutInt(o, (int)t->unit), " ");
		if (t->cmd == 0x55u)
			Put(o, "STATUS REQ");
		else if (t->cmd == 0xAAu)
			Put(o, "EMERGENCY");
		else
			PutInt(Put(o, "CMD "), t->cmd);
	}
	UI_PrintPadded(b, 2, 87, !t->have ? COLOR_DIM : t->cmd == 0xAAu ? COLOR_WARN : COLOR_INFO, COLOR_BG, 21);
	o = put_age(Put(b, "AGO  EOT "), &s_eot);
	put_age(Put(o, "  HOT "), &s_hotd);
	UI_PrintPadded(b, 2, 97, COLOR_DIM, COLOR_BG, 21);
	o = PutInt(Put(b, "SYNC "), s_syncs);
	PutInt(Put(o, "  GOOD "), s_good);
	UI_PrintPadded(b, 2, 107, COLOR_DIM, COLOR_BG, 21);
}

static void data_open(void)
{
	s_back = s_scan;
	s_scan = s_hop = s_open = false;
	s_data = true;
	s_floor_e = s_floor_h = 0x1FF;
	data_tune(s_mode == D_HOT, false);
	data_draw(true);
}

static void data_close(void)
{
	modem_off();
	s_data = s_mon = s_eq = false;
	tune(s_ch);
	if (s_back)
		scan();
	draw(true);
}

static void data_key(KEY_Code_t k)
{
	if (s_mon) {                         /* another key ends the monitor */
		s_mon = false;
		data_tune(s_hot, false);
	}
	s_eq = false;
	if (k == KEY_ACT_EXIT || k == KEY_ACT_VM) {
		data_close();
		return;
	}
	if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		s_mode = (uint8_t)((s_mode + (k == KEY_ACT_UP ? 1u : D_MODES - 1u)) % D_MODES);
		s_dirty = true;
		s_dirty_at = gAppsUptimeMs;
		data_tune(s_mode == D_HOT, false);
	} else if (k == KEY_EQUALS && s_input) {
		s_eq = true;
		s_eq_at = gAppsUptimeMs;
	}
	data_draw(false);
}

static void data_tick(bool full)
{
	bool now = (s_ms = (uint16_t)(s_ms + APP_TICK_MS)) >= 250u, got;

	if (s_eq) {
		if (!(s_input->down() & INPUT_BIT(KEY_EQUALS))) {
			s_eq = false;
			if (s_mon) {
				s_mon = false;
				data_tune(s_hot, false);
			}
		} else if (!s_mon && gAppsUptimeMs - s_eq_at >= EQ_HOLD_MS) {
			s_mon = true;
			data_tune(s_hot, true);
		}
	}
	got = modem_tick();
	look_tick();
	if (s_dirty && !s_in && gAppsUptimeMs - s_dirty_at >= SAVE_IDLE_MS)
		save();
	if (full || got || (now && !s_in)) { /* not while words come: the chip holds few of them */
		if (now)
			s_ms = 0;
		data_draw(full);
	}
}

static void enter(void)
{
	uint8_t b[sizeof s_skip + 1u];

	s_light = (const LightFeature_t *)SYS_Feature(SYS_FEATURE_LIGHT, 1);
	s_input = (const InputFeature_t *)SYS_Feature(SYS_FEATURE_INPUT, INPUT_FEATURE_REV);
	s_store = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);
	memset(b, 0, sizeof b);
	if (s_store && s_store->load(SKIP_KEY, b, sizeof b) < sizeof s_skip)
		memset(b, 0, sizeof b);
	memcpy(s_skip, b, sizeof s_skip);
	s_mode = b[sizeof s_skip] < D_MODES ? b[sizeof s_skip] : D_EOT;
	s_data = s_eot.have = s_hotd.have = false;
	s_syncs = s_good = 0;
	s_ms = 0;
	s_eq = s_mon = s_scan = s_down = s_hop = s_menu = s_dirty = false;
	s_note[0] = 0;
	s_typed_n = 0;
	begin();
	tune(7);
	scan();
}

static void leave(void)
{
	if (s_data)
		modem_off();
	if (s_dirty)
		save();
	RADIO_ProbeListen(0);
	RADIO_ProbeEnd();
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	if (s_data) {
		data_key(k);
		return APPS_STAY;
	}
	s_eq = s_mon = s_menu = false;       /* another key ends the monitor */
	s_note[0] = 0;
	if (d >= 0) {
		stay();
		s_typed[s_typed_n++] = (uint8_t)d;
		s_typed_at = gAppsUptimeMs;
		if (s_typed_n == 3u)
			typed_end();
	} else if (s_typed_n) {              /* any other key: not that channel after all */
		s_typed_n = 0;
	} else if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	else if (k == KEY_ACT_VM) {
		data_open();
		return APPS_STAY;
	} else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		if (!s_scan)
			tune(step(s_ch, k == KEY_ACT_UP));
		else {
			s_down = k == KEY_ACT_DOWN;
			if (!s_hop)                  /* between channels: the one it is on is looked at first, so none is left out */
				hop();
		}
	} else if (k == KEY_STAR) {
		if (s_scan && s_hop)
			stay();
		else
			scan();                      /* also on from a signal the scan is on */
	} else if (k == KEY_EQUALS && s_input) {   /* squelch_tick sees how long it is held */
		stay();
		s_eq = true;
		s_eq_at = gAppsUptimeMs;
	} else if (k == KEY_ACT_MENU) {
		s_menu_ch = s_hop ? 0 : s_ch;    /* the scan may be gone from it when MENU is let go */
		s_menu_at = gAppsUptimeMs;
		s_menu = s_input != 0;              /* menu_tick sees how long it is held */
		if (!s_menu)
			skip_one(s_menu_ch);
	}
	draw(false);
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	bool menu = s_menu, was = s_open, mon = s_mon, hopping = s_hop, typing = s_typed_n != 0;
	uint8_t ch = s_ch;
	bool now = (s_ms = (uint16_t)(s_ms + APP_TICK_MS)) >= 250u;

	if (s_data) {
		data_tick(full);
		return APPS_STAY;
	}
	if (gVfo.squelch != s_sq) {          /* changed while the app is open */
		begin();
		if (!s_sq)
			s_scan = false;
		tune(s_ch);
	}
	if (typing && gAppsUptimeMs - s_typed_at >= TYPE_MS)
		typed_end();
	menu_tick();
	if (s_note[0] && gAppsUptimeMs - s_note_at >= NOTE_MS)
		s_note[0] = 0;
	if (s_dirty && !s_open && gAppsUptimeMs - s_dirty_at >= SAVE_IDLE_MS)
		save();                          /* erasing the sector takes a moment: not while a train talks */
	if (!s_hop) {
		bool o = s_open;

		squelch_tick();
		if (o != s_open)
			apply();
	}
	if (s_scan)
		scan_tick();
	if (now) {
		s_ms = 0;
		if (!s_hop)
			s_level = RADIO_ProbeLevel();
	}
	if (now || full || menu != s_menu || was != s_open || mon != s_mon || hopping != s_hop || typing != (s_typed_n != 0))
		draw(full);
	else if (ch != s_ch)                 /* the scan went on: every channel is shown, while the next one settles */
		draw_ch();
	return APPS_STAY;
}

/* _RX: a call on the selected side doesn't come over it. The scan needs that: the system's look at that side once a second
 * (RADIO_ProbePeek) would tune the chip away between two channels. */
USER_APP_RX("RAILROAD", enter, key, tick, leave,
	"0-9  CHANNEL\nUP/DN  NEXT, SCAN WAY\n*  SCAN / GO ON\nMENU  SKIP / UNSKIP\nHOLD MENU  ALL\nHOLD =  MONITOR\nV/M  HOTD/EOTD DATA\nEXIT  LEAVE\nAAR 001-097, 107-196");
