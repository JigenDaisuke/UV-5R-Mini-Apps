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
 * signal, = held 1 s the monitor (squelch open until it is let go), EXIT back. PTT leaves and transmits on the selected
 * side as ever. */
#include "app/userapp.h"
#include "driver/bk4819.h"

#define APP_VERSION "1.0"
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

static uint8_t  s_sq;                    /* the radio's squelch level the chip is set to */
static uint16_t s_thr, s_bw, s_af;       /* REG_78 and REG_43 as the system set them, REG_47 with the audio on */
static uint32_t s_tuned, s_heard, s_eq_at;   /* gAppsUptimeMs: when tuned, when a signal was last there, when = went down */
static bool     s_open, s_eq, s_mon;     /* audio on; = is down; held long enough, monitoring */
static bool     s_scan, s_hop, s_got;    /* scanning; between channels, silent; a signal was heard on this one */
static bool     s_down;                  /* the scan goes down */
static uint8_t  s_typed[3], s_typed_n;
static uint32_t s_typed_at;
static const LightFeature_t *s_light;
static const InputFeature_t *s_in;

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

/* the channel and its frequency: all that changes from one channel of the scan to the next */
static void draw_ch(void)
{
	char b[22], *o = Put(b, "AAR ");

	for (unsigned i = 0, d = 100; i < 3u; i++, d /= 10u)
		*o++ = !s_typed_n ? (char)('0' + s_ch / d % 10u) : i < s_typed_n ? (char)('0' + s_typed[i]) : '_';
	*o = 0;
	UI_PrintString(b, 22, 20, s_typed_n ? COLOR_WARN : COLOR_ACCENT, COLOR_BG, 2);
	UI_FormatFreq(b, freq(s_ch));
	UI_PrintString(b, 10, 44, COLOR_TEXT, COLOR_BG, 2);
}

static void draw(bool full)
{
	char b[22], *o;
	int bars;

	if (full) {
		Clear("RAILROAD", "RX");         /* RX ONLY does not fit beside it */
		UI_PrintString("0-9 UP DN   CHANNEL", 2, 104, COLOR_DIM, COLOR_BG, 1);
		UI_PrintString("* SCAN / GO ON  EXIT", 2, 116, COLOR_DIM, COLOR_BG, 1);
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
	UI_PrintPadded(!s_sq ? "SQ0 NO SCAN" : !s_scan ? "" : !s_hop ? "SCAN HOLDS" : s_down ? "SCAN DOWN" : "SCAN UP", 62, 93,
	               !s_sq ? COLOR_DIM : s_hop ? COLOR_ACCENT : COLOR_RX, COLOR_BG, 11);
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

/* the scan's next channel, with the audio path off (RADIO_ProbeRssi); scan_tick looks at the squelch when it has settled */
static void hop(void)
{
	bool split = s_ch >= CH_SPLIT;
	uint8_t lo = split ? CH_SPLIT : CH_FIRST, hi = split ? CH_LAST : CH_MAIN;

	if (s_down)
		s_ch = s_ch == lo ? hi : (uint8_t)(s_ch - 1u);
	else
		s_ch = s_ch == hi ? lo : (uint8_t)(s_ch + 1u);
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
		s_eq = (s_in->down() & INPUT_BIT(KEY_EQUALS)) != 0;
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

static void typed_end(void)
{
	unsigned c = 0;

	for (unsigned i = 0; i < s_typed_n; i++)
		c = c * 10u + s_typed[i];
	s_typed_n = 0;
	if (valid(c))
		tune(c);
}

static void enter(void)
{
	s_light = (const LightFeature_t *)SYS_Feature(SYS_FEATURE_LIGHT, 1);
	s_in = (const InputFeature_t *)SYS_Feature(SYS_FEATURE_INPUT, INPUT_FEATURE_REV);
	s_ms = 0;
	s_eq = s_mon = s_scan = s_down = false;
	s_typed_n = 0;
	begin();
	tune(7);
	scan();
}

static void leave(void)
{
	RADIO_ProbeListen(0);
	RADIO_ProbeEnd();
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	s_eq = s_mon = false;                /* another key ends the monitor */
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
	else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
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
	} else if (k == KEY_EQUALS && s_in) {   /* squelch_tick sees how long it is held */
		stay();
		s_eq = true;
		s_eq_at = gAppsUptimeMs;
	}
	draw(false);
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	bool was = s_open, mon = s_mon, hopping = s_hop, typing = s_typed_n != 0;
	uint8_t ch = s_ch;
	bool now = (s_ms = (uint16_t)(s_ms + APP_TICK_MS)) >= 250u;

	if (gVfo.squelch != s_sq) {          /* changed while the app is open */
		begin();
		if (!s_sq)
			s_scan = false;
		tune(s_ch);
	}
	if (typing && gAppsUptimeMs - s_typed_at >= TYPE_MS)
		typed_end();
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
	if (now || full || was != s_open || mon != s_mon || hopping != s_hop || typing != (s_typed_n != 0))
		draw(full);
	else if (ch != s_ch)                 /* the scan went on: every channel is shown, while the next one settles */
		draw_ch();
	return APPS_STAY;
}

/* _RX: a call on the selected side doesn't come over it. The scan needs that: the system's look at that side once a second
 * (RADIO_ProbePeek) would tune the chip away between two channels. */
USER_APP_RX("RAILROAD", enter, key, tick, leave,
	"0-9  CHANNEL\nUP/DN  NEXT, SCAN WAY\n*  SCAN / GO ON\nHOLD =  MONITOR\nEXIT  LEAVE\nAAR 001-097, 107-196");
