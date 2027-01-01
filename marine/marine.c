/* Open-UV5R-Mini: MARINE (ENABLE_APP_MARINE): the VHF marine channels (ITU Radio Regulations, appendix 18), receive
 * only. The receiver is held by RADIO_Probe*.
 *
 * Opens scanning from channel 16: the scan is silent, stops where the squelch opens, and goes on
 * SCAN_STAY_MS after the signal went. It listens on the side chosen with = (ship or coast), and leaves out the data
 * channels: 70 (digital calling) and, on the coast side, 87 and 88 (AIS).
 *
 * Squelch: the radio's own setting (the selected side's, 0 to 9; 0 is always open, so it can't scan). RADIO_Apply() is
 * run once at 156.8 MHz, FM and wide, so the system works out its thresholds and the filter; the chip's squelch result
 * (REG_0C bit 1) then decides, and the app only mutes the chip's audio (REG_47).
 *
 * Channel n is 156.050 MHz + 50 kHz a channel (1-28) or 156.025 + 50 kHz (60-88): the ship's side. On the two-way
 * (duplex) channels the coast station is 4.6 MHz higher; = changes the side.
 *
 * Keys: 0-9 a channel (two digits, or one and a moment's wait), UP / DOWN the next one, or which way the scan goes (and
 * on from a signal it holds), * scan, stop, or on from a signal, MENU skip, V/M channel 16, = tapped ship or coast (two-way
 * channels only), = held 1 s the monitor (squelch open until it is let go), EXIT back. PTT leaves and transmits on the
 * selected side as ever.
 *
 * Skipping: the scan leaves a marked channel out; it can still be tuned by hand. MENU marks the channel it
 * is on, or takes the mark off; from a signal the scan holds, the scan then goes on. MENU held 1 s: every mark off if there
 * is one, else all marked (to unmark the few wanted). The marks are kept in the app's own storage (app/appdata.h): written
 * SAVE_IDLE_MS after the last change, or when the app is left. */
#define APP_VERSION "1.5"
#define APP_SYSTEM  "1.0.22"   /* the lights table (green LED); the input table (= held) */
#define APP_NEEDS   "SYS_Feature"
#include "app/userapp.h"
#include "app/app.h"
#include "app/keys.h"
#include "driver/bk4819.h"
#include "driver/st7735s.h"
#include "radio/radio.h"
#include "ui/helper.h"
#include "ui/screen_main.h"
#include "ui/status.h"
#include "ui/theme.h"

#define FREQ_MID     15680000u     /* where the system works out its squelch thresholds (channel 16) */

#define SQ_SETTLE_MS 40u           /* after tuning: the chip's answer is not believed yet */
#define SQ_WAIT_MS   100u          /* the scan: strong enough, but the squelch is not open yet: up to this long */
#define SQ_HANG_MS   100u          /* closed this long before the audio is muted */
#define EQ_HOLD_MS   1000u         /* = down this long: monitor; let go sooner: ship or coast */
#define SCAN_STAY_MS 3000u         /* after a signal: the answer comes on the same channel */
#define SCAN_MISS_MS 250u          /* the squelch opened for the scan and not again: a click, go on */
#define TYPE_MS      1500u         /* one digit typed and no more: that is the channel */
#define ALL_HOLD_MS  1000u         /* MENU down this long: all channels */
#define NOTE_MS      1500u         /* what MENU or = did, on the screen */
#define SAVE_IDLE_MS 5000u         /* the system takes one save in 5 s, so not at each change */
#define SKIP_KEY     0x314B534Du   /* "MSK1": the stored marks' layout */
#define CH_LAST      88u

static uint8_t  s_ch, s_typed, s_typed_n;
static bool     s_coast;
static uint16_t s_level, s_ms;
static uint8_t  s_sq;              /* the radio's squelch level the chip is set to */
static uint16_t s_thr, s_bw, s_af; /* REG_78 and REG_43 as the system set them, REG_47 with the audio on */
static uint32_t s_tuned, s_heard, s_eq_at, s_typed_at, s_note_at;   /* gAppsUptimeMs */
static bool     s_open, s_eq, s_mon;     /* audio on; = is down; held long enough, monitoring */
static bool     s_scan, s_hop, s_got;    /* scanning; between channels, silent; a signal was heard on this one */
static bool     s_down, s_shore;         /* the scan goes down; "no shore frequency" is up */
static const StorageFeature_t *s_store;
static uint8_t  s_skip[CH_LAST / 8u + 1u];   /* a bit for each channel number: the scan leaves it out */
static bool     s_menu, s_dirty;         /* MENU is down; marks not written yet */
static uint8_t  s_menu_ch;               /* the channel it was on when MENU went down; 0: between channels */
static uint32_t s_menu_at, s_dirty_at;
static char     s_note[12];
static const LightFeature_t *s_light;
static const InputFeature_t *s_in;

static bool valid(int c) { return (c >= 1 && c <= 28) || (c >= 60 && c <= 88); }
static bool duplex(int c) { return c <= 5 || c == 7 || (c >= 18 && c <= 66) || c >= 78; }

static uint32_t freq(void)
{
	uint32_t f = s_ch < 60u ? 15605000u + (s_ch - 1u) * 5000u : 15602500u + (s_ch - 60u) * 5000u;

	return s_coast && duplex(s_ch) ? f + 460000u : f;
}

static const char *what(void)
{
	switch (s_ch) {
	case 6:  return "SHIP TO SHIP, SAFETY";
	case 9:  return "CALLING (US)";
	case 13: return "BRIDGE TO BRIDGE";
	case 16: return "DISTRESS AND CALLING";
	case 22: return "COAST GUARD (US)";
	case 70: return "DIGITAL CALLING";
	case 75:
	case 76: return "GUARD FOR 16";
	case 87:
	case 88: return s_coast ? "SHIP AIS DATA" : "";
	default: return duplex(s_ch) ? "SHIP AND COAST" : "ONE FREQUENCY";
	}
}

/* the channel, its side, frequency and use: all that changes from one channel of the scan to the next */
static bool skipped(unsigned c) { return (s_skip[c / 8u] >> c % 8u & 1u) != 0; }

static void note(const char *text)
{
	Put(s_note, text);
	s_note_at = gAppsUptimeMs;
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

static void draw_ch(void)
{
	char b[24];

	b[0] = 'C';
	b[1] = 'H';
	b[2] = ' ';
	b[3] = s_typed_n ? (char)('0' + s_typed) : (char)('0' + s_ch / 10u);
	b[4] = s_typed_n ? '_' : (char)('0' + s_ch % 10u);
	b[5] = 0;
	UI_PrintString(b, 2, 17, s_typed_n ? COLOR_WARN : skipped(s_ch) ? COLOR_DIM : COLOR_ACCENT, COLOR_BG, 2);
	UI_PrintPadded(!duplex(s_ch) ? "" : s_coast ? "COAST" : "SHIP", 80, 22, COLOR_INFO, COLOR_BG, 6);
	UI_FormatFreq(b, freq());
	UI_PrintString(b, 10, 40, COLOR_TEXT, COLOR_BG, 2);
	UI_PrintPadded(s_shore ? "NO SHORE FREQUENCY" : what(), 2, 61, s_shore ? COLOR_WARN : COLOR_DIM, COLOR_BG, 21);
}

static void draw(bool full)
{
	char b[22], *o;
	int bars;

	if (full) {
		Clear("MARINE", "RX ONLY");
		UI_PrintString("MENU SKIP, HOLD: ALL", 2, 104, COLOR_DIM, COLOR_BG, 1);
		UI_PrintString("* SCAN  V/M 16 =SIDE", 2, 116, COLOR_DIM, COLOR_BG, 1);
	}
	draw_ch();
	o = APPS_PutInt(b, (int)s_level / 2 - 160);
	Put(o, " DBM");
	UI_PrintPadded(b, 2, 71, COLOR_DIM, COLOR_BG, 13);
	UI_PrintString("SQ", 92, 71, COLOR_DIM, COLOR_BG, 1);
	APPS_PutInt(b, s_sq);
	UI_PrintString(b, 110, 71, COLOR_DIM, COLOR_BG, 1);
	bars = ((int)s_level / 2 - 30) * 124 / 90;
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

/* on the channel s_ch, to hear it */
static void tune(void)
{
	Modulation_t mod = gVfo.mod;

	s_typed_n = 0;
	s_shore = false;
	s_hop = s_got = false;
	gVfo.mod = MOD_FM;                   /* a selected side on AM would be heard as AM here */
	RADIO_ProbeListen(freq());
	gVfo.mod = mod;
	s_af = BK4819_ReadRegister(0x47);
	s_tuned = s_heard = gAppsUptimeMs;
	s_open = !s_sq || s_mon;             /* muted until the chip says there is a signal */
	apply();
	BK4819_WriteRegister(0x43, s_bw);
	BK4819_WriteRegister(0x78, s_thr);
	s_level = RADIO_ProbeLevel();
}

/* the next channel up or down, round the ends */
static void step(bool up)
{
	do
		s_ch = (uint8_t)((s_ch + (up ? 1u : 88u)) % 89u);
	while (!valid(s_ch));
}

/* data only: nothing to listen to, and its bursts would stop the scan */
static bool data(unsigned c) { return c == 70u || (s_coast && (c == 87u || c == 88u)); }

/* the scan's next channel that is not skipped and not data only, round the ends; 0: there is none */
static uint8_t scan_next(void)
{
	unsigned c = s_ch;

	for (unsigned n = CH_LAST; n; n--) {
		c = s_down ? (c <= 1u ? CH_LAST : c - 1u) : (c >= CH_LAST ? 1u : c + 1u);
		if (valid((int)c) && !skipped(c) && !data(c))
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
			tune();
		note("ALL SKIPPED");
		return;
	}
	s_ch = c;
	if (s_open && s_light)
		s_light->led(false, false);      /* * pressed on a signal */
	s_hop = true;
	s_got = s_open = s_shore = false;
	s_level = RADIO_ProbeRssi(freq(), 1000);
	BK4819_WriteRegister(0x43, s_bw);
	BK4819_WriteRegister(0x78, s_thr);
	s_tuned = gAppsUptimeMs;
}

/* The receiver, and the system's thresholds and wide filter for these channels: gVfo is borrowed for one RADIO_Apply()
 * and put back. That comes before ProbeBegin, which sets the chip to FM again whatever the side is on. With squelch 0 it
 * also leaves the radio "receiving", which would keep the screen lit. */
static void begin(void)
{
	Vfo_t keep = gVfo;

	RADIO_ProbeEnd();
	gVfo.freq = FREQ_MID;
	gVfo.mod = MOD_FM;
	gVfo.narrow = false;                 /* marine channels are 25 kHz apart */
	gVfo.rx_tone = 0;
	RADIO_Apply();
	s_thr = BK4819_ReadRegister(0x78);
	s_bw = BK4819_ReadRegister(0x43);
	s_sq = gVfo.squelch;
	gVfo = keep;
	RADIO_ProbeBegin();
}

/* = tapped: the other side, where there is one */
static void side(void)
{
	if (duplex(s_ch)) {
		s_coast = !s_coast;
		tune();
	} else {
		s_shore = true;
		s_note_at = gAppsUptimeMs;
	}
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
		else {
			side();                      /* let go early: a tap */
			draw(false);
		}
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
			tune();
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
		tune();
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
	if (data(c)) {                       /* the scan never goes there */
		note("DATA CHAN");
		return;
	}
	s_skip[c / 8u] ^= (uint8_t)(1u << c % 8u);
	b[0] = (char)('0' + c / 10u);
	b[1] = (char)('0' + c % 10u);
	Put(b + 2, skipped(c) ? " SKIPPED" : " IN SCAN");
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

	for (unsigned c = 1; c <= CH_LAST; c++)
		any = any || (valid((int)c) && skipped(c));
	memset(s_skip, 0, sizeof s_skip);
	for (unsigned c = 1; !any && c <= CH_LAST; c++)
		if (valid((int)c))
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
	if (!(s_in->down() & INPUT_BIT(KEY_MENU))) {
		s_menu = false;
		skip_one(s_menu_ch);
	} else if (gAppsUptimeMs - s_menu_at >= ALL_HOLD_MS) {
		s_menu = false;
		skip_all();
	}
}

static void save(void)
{
	s_dirty = s_store && s_store->save(SKIP_KEY, s_skip, sizeof s_skip) != sizeof s_skip;
	s_dirty_at = gAppsUptimeMs;          /* refused: again after the same wait */
}

static void typed_end(void)
{
	int c = s_typed_n ? s_typed : 0;

	if (valid(c))
		s_ch = (uint8_t)c;
	tune();
}

static void enter(void)
{
	s_light = (const LightFeature_t *)SYS_Feature(SYS_FEATURE_LIGHT, 1);
	s_in = (const InputFeature_t *)SYS_Feature(SYS_FEATURE_INPUT, INPUT_FEATURE_REV);
	s_store = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);
	memset(s_skip, 0, sizeof s_skip);
	if (s_store && s_store->load(SKIP_KEY, s_skip, sizeof s_skip) != sizeof s_skip)
		memset(s_skip, 0, sizeof s_skip);
	s_ms = 0;
	s_eq = s_mon = s_scan = s_down = s_hop = s_menu = s_dirty = false;
	s_note[0] = 0;
	begin();
	s_ch = 16;
	tune();
	if (s_sq) {
		s_ch = 15;                       /* so that 16 is the first one the scan looks at */
		if (scan_next())
			scan();
		else {
			s_ch = 16;
			note("ALL SKIPPED");
		}
	}
}

static void leave(void)
{
	if (s_dirty)
		save();
	RADIO_ProbeListen(0);
	RADIO_ProbeEnd();
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	s_eq = s_mon = s_menu = false;       /* another key ends the monitor */
	s_note[0] = 0;
	if (d >= 0) {
		stay();
		if (!s_typed_n) {
			s_typed = (uint8_t)d;
			s_typed_n = 1;
			s_typed_at = gAppsUptimeMs;
		} else {
			d += s_typed * 10;
			if (valid(d))
				s_ch = (uint8_t)d;
			tune();
		}
	} else if (s_typed_n) {              /* any other key: not that channel after all */
		s_typed_n = 0;
	} else if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		if (!s_scan) {
			step(k == KEY_ACT_UP);
			tune();
		} else {
			s_down = k == KEY_ACT_DOWN;
			if (!s_hop)                  /* holding on a signal: on from it */
				hop();
		}
	} else if (k == KEY_STAR) {
		if (s_scan && s_hop)
			stay();
		else
			scan();                      /* also on from a signal the scan is on */
	} else if (k == KEY_ACT_VM) {
		s_scan = false;
		s_ch = 16;
		tune();
	} else if (k == KEY_ACT_MENU) {
		s_menu_ch = s_hop ? 0 : s_ch;    /* the scan may be gone from it when MENU is let go */
		s_menu_at = gAppsUptimeMs;
		s_menu = s_in != 0;              /* menu_tick sees how long it is held */
		if (!s_menu)
			skip_one(s_menu_ch);
	} else if (k == KEY_EQUALS) {
		stay();
		if (s_in) {                      /* squelch_tick tells a tap from a hold */
			s_eq = true;
			s_eq_at = gAppsUptimeMs;
		} else
			side();
	}
	draw(false);
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	bool was = s_open, mon = s_mon, hopping = s_hop, typing = s_typed_n != 0, shore = s_shore, menu = s_menu;
	uint8_t ch = s_ch;
	bool now = (s_ms = (uint16_t)(s_ms + APP_TICK_MS)) >= 250u;

	if (gVfo.squelch != s_sq) {          /* changed while the app is open */
		begin();
		if (!s_sq)
			s_scan = false;
		tune();
	}
	if (s_typed_n && gAppsUptimeMs - s_typed_at >= TYPE_MS)
		typed_end();
	menu_tick();
	if (gAppsUptimeMs - s_note_at >= NOTE_MS && (s_shore || s_note[0])) {
		s_shore = false;
		s_note[0] = 0;
		now = true;
	}
	if (s_dirty && !s_open && gAppsUptimeMs - s_dirty_at >= SAVE_IDLE_MS)
		save();                          /* erasing the sector takes a moment: not while someone talks */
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
	if (now || full || was != s_open || mon != s_mon || hopping != s_hop || typing != (s_typed_n != 0) || shore != s_shore || menu != s_menu)
		draw(full);
	else if (ch != s_ch)                 /* the scan went on: every channel is shown, while the next one settles */
		draw_ch();
	return APPS_STAY;
}

/* _RX: a call on the selected side doesn't come over it. The scan needs that: the system's look at that side once a second
 * (RADIO_ProbePeek) would tune the chip away between two channels. */
USER_APP_RX("MARINE", enter, key, tick, leave,
	"0-9  CHANNEL\nUP/DN  NEXT, SCAN WAY\n*  SCAN / GO ON\nMENU  SKIP / UNSKIP\nHOLD MENU  ALL\nV/M  CHANNEL 16\nTAP =  SHIP/COAST\nHOLD =  MONITOR\nEXIT  LEAVE");
