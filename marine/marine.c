/* Open-UV5R-Mini: MARINE (ENABLE_APP_MARINE): the VHF marine channels (ITU Radio Regulations, appendix 18), receive
 * only. The receiver is held by RADIO_Probe*.
 *
 * Squelch: the radio's own setting (the selected side's, 0 to 9; 0 is always open). RADIO_Apply() is run once for each
 * marine frequency so the system writes its thresholds, calibration included, into the chip; the chip's squelch result
 * (REG_0C bit 1) then decides, and the app only mutes the chip's audio (REG_47).
 *
 * Channel n is 156.050 MHz + 50 kHz a channel (1-28) or 156.025 + 50 kHz (60-88): the ship's side. On the two-way
 * (duplex) channels the coast station is 4.6 MHz higher; = changes the side.
 *
 * Keys: two digits a channel, UP / DOWN the next, * channel 16, = tapped ship or coast (two-way
 * channels only), = held 1 s monitor (squelch open until it is let go), EXIT back. PTT leaves and transmits
 * on the selected side as ever. */
#define APP_VERSION "1.3"
#define APP_SYSTEM  "1.0.22"   /* the lights table (green LED); the input table (= held) */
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

static uint8_t  s_ch, s_typed, s_typed_n;
static bool     s_coast;
static uint16_t s_level, s_ms;

#define SQ_SETTLE_MS 40u           /* after tuning: the chip's answer is not believed yet */
#define SQ_HANG_MS   100u          /* closed this long before the audio is muted */

static uint8_t  s_sq;              /* the radio's squelch level the chip is set to */
static bool     s_open;            /* audio on */
static uint16_t s_settle, s_hang;
static uint16_t s_thr, s_af;       /* REG_78 as the system set it, REG_47 with the audio on */
static const LightFeature_t *s_light;

#define EQ_HOLD_MS   1000u         /* = down this long: monitor; let go sooner: ship or coast */
#define NOTE_MS      1500u         /* how long "no shore frequency" stays */

static bool     s_eq, s_mon;       /* = is down; held long enough, monitoring */
static uint16_t s_eq_ms, s_note_ms;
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

/* The system's thresholds for f, into the chip: gVfo is borrowed for one RADIO_Apply() and put back. FM, no receive
 * tone: a selected side on AM or USB would leave the chip set up for that. */
static void system_squelch(uint32_t f)
{
	Vfo_t keep = gVfo;

	gVfo.freq = f;
	gVfo.mod = MOD_FM;
	gVfo.rx_tone = 0;
	RADIO_Apply();
	s_thr = BK4819_ReadRegister(0x78);
	s_sq = gVfo.squelch;
	RADIO_ProbeListen(f);            /* still as FM */
	s_af = BK4819_ReadRegister(0x47);
	gVfo = keep;
}

/* puts the chip and the green LED where s_open says; writes only what differs */
static void apply(void)
{
	uint16_t af = s_open ? s_af : (uint16_t)(s_af & ~0x0F00u);   /* bits 8-11: the audio source, 0 = mute */

	if (BK4819_ReadRegister(0x78) != s_thr)
		BK4819_WriteRegister(0x78, s_thr);
	if (BK4819_ReadRegister(0x47) != af)
		BK4819_WriteRegister(0x47, af);
	if (s_light)
		s_light->led(false, s_open);
}

static void squelch_tick(void)
{
	if (!s_sq || s_mon) {
		s_open = true;
	} else if (s_settle) {
		s_settle = s_settle > APP_TICK_MS ? (uint16_t)(s_settle - APP_TICK_MS) : 0;
	} else if (BK4819_ReadRegister(0x0C) & 0x0002u) {
		s_open = true;
		s_hang = 0;
	} else if (s_open && (s_hang = (uint16_t)(s_hang + APP_TICK_MS)) >= SQ_HANG_MS) {
		s_open = false;
	}
	apply();
}

static void draw(bool full)
{
	char b[24], *o;
	int bars;

	if (full) {
		ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
		UI_TitleBar("MARINE", "RX ONLY");
		UI_PrintString("0-9 UP DN   CHANNEL", 2, 106, COLOR_DIM, COLOR_BG, 1);
		UI_PrintString("*16 =SIDE HOLD=MON", 2, 117, COLOR_DIM, COLOR_BG, 1);
	}
	b[0] = 'C';
	b[1] = 'H';
	b[2] = ' ';
	b[3] = s_typed_n ? (char)('0' + s_typed) : (char)('0' + s_ch / 10u);
	b[4] = s_typed_n ? '_' : (char)('0' + s_ch % 10u);
	b[5] = 0;
	UI_PrintString(b, 2, 17, s_typed_n ? COLOR_WARN : COLOR_ACCENT, COLOR_BG, 2);
	UI_PrintPadded(!duplex(s_ch) ? "" : s_coast ? "COAST" : "SHIP", 80, 22, COLOR_INFO, COLOR_BG, 6);
	UI_FormatFreq(b, freq());
	UI_PrintString(b, 10, 40, COLOR_TEXT, COLOR_BG, 2);
	UI_PrintPadded(s_note_ms ? "NO SHORE FREQUENCY" : what(), 2, 62, s_note_ms ? COLOR_WARN : COLOR_DIM, COLOR_BG, 21);
	o = APPS_PutInt(b, (int)s_level / 2 - 160);
	for (const char *p = " DBM"; *p; )
		*o++ = *p++;
	*o = 0;
	UI_PrintPadded(b, 2, 78, COLOR_DIM, COLOR_BG, 13);
	o = Put(b, "SQ ");
	APPS_PutInt(o, s_sq)[0] = 0;
	UI_PrintPadded(b, 92, 78, COLOR_DIM, COLOR_BG, 5);
	bars = ((int)s_level / 2 - 30) * 124 / 90;
	bars = bars < 0 ? 0 : bars > 124 ? 124 : bars;
	if (bars)
		ST7735S_FillRect(2, 90, (uint8_t)bars, 8, s_open ? COLOR_RX : COLOR_DIM);
	if (bars < 124)
		ST7735S_FillRect((uint8_t)(2 + bars), 90, (uint8_t)(124 - bars), 8, COLOR_FAINT);
}

static void tune(void)
{
	s_typed_n = 0;
	s_note_ms = 0;
	system_squelch(freq());
	s_settle = SQ_SETTLE_MS;
	s_hang = 0;
	s_open = !s_sq || s_mon;         /* muted until the chip says there is a signal */
	apply();
	s_level = RADIO_ProbeLevel();
}

static void enter(void)
{
	s_light = (const LightFeature_t *)SYS_Feature(SYS_FEATURE_LIGHT, 1);
	s_in = (const InputFeature_t *)SYS_Feature(SYS_FEATURE_INPUT, INPUT_FEATURE_REV);
	RADIO_ProbeBegin();
	s_ch = 16;
	tune();
}

static void leave(void)
{
	RADIO_ProbeListen(0);
	RADIO_ProbeEnd();
}

/* = tapped: the other side, where there is one */
static void side(void)
{
	if (duplex(s_ch)) {
		s_coast = !s_coast;
		tune();
	} else
		s_note_ms = NOTE_MS;
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	if (k != KEY_EQUALS)
		s_eq = s_mon = false;        /* another key: the monitor ends, and it was not a tap */
	if (d >= 0) {
		if (!s_typed_n) {
			s_typed = (uint8_t)d;
			s_typed_n = 1;
		} else {
			d += s_typed * 10;
			if (valid(d))
				s_ch = (uint8_t)d;
			tune();
		}
	} else if (k == KEY_ACT_EXIT) {
		if (!s_typed_n)
			return APPS_EXIT;
		s_typed_n = 0;
	} else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		do
			s_ch = (uint8_t)((s_ch + (k == KEY_ACT_UP ? 1u : 88u)) % 89u);
		while (!valid(s_ch));
		tune();
	} else if (k == KEY_STAR) {
		s_ch = 16;
		tune();
	} else if (k == KEY_EQUALS) {
		if (s_in) {                  /* eq_tick tells a tap from a hold */
			s_eq = true;
			s_eq_ms = 0;
		} else
			side();
	}
	draw(false);
	return APPS_STAY;
}

/* = held: the key's level says when it is let go */
static void eq_tick(void)
{
	if (!s_eq)
		return;
	if (s_in->down() & INPUT_BIT(KEY_EQUALS)) {
		if (!s_mon && (s_eq_ms = (uint16_t)(s_eq_ms + APP_TICK_MS)) >= EQ_HOLD_MS)
			s_mon = true;
		return;
	}
	s_eq = false;
	if (!s_mon) {
		side();
		draw(false);
	} else {
		s_mon = false;
		s_open = !s_sq;              /* the squelch decides again, at once */
		s_hang = 0;
	}
}

static AppsResult_t tick(bool full)
{
	bool was = s_open;
	bool now = (s_ms = (uint16_t)(s_ms + APP_TICK_MS)) >= 250u;

	if (gVfo.squelch != s_sq)        /* changed while the app is open */
		tune();
	eq_tick();
	squelch_tick();
	if (s_note_ms) {
		s_note_ms = s_note_ms > APP_TICK_MS ? (uint16_t)(s_note_ms - APP_TICK_MS) : 0;
		now = now || !s_note_ms;
	}
	if (now) {
		s_ms = 0;
		s_level = RADIO_ProbeLevel();
	}
	if (now || full || was != s_open)
		draw(full);
	return APPS_STAY;
}

USER_APP_FULL("MARINE", enter, key, tick, leave, false, false,
	"0-9  CHANNEL\nUP/DN  NEXT ONE\n*  CHANNEL 16\nTAP =  SHIP/COAST\nHOLD =  MONITOR\nEXIT  LEAVE", 0);
