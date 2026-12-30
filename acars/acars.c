/* ACARS for the UV-5R Mini: listens on the airband AM ACARS channels, decodes
 * 2400 bps MSK blocks and shows the last messages. Receive only.
 *
 * Audio comes from the system's receive-audio input (RX AUDIO feature 0xD519 rev 2:
 * internal on newer firmware, or the PC6 wire), 24 kHz. On systems before that
 * feature (the radio's v1.0.26) only the PC6 wire input exists. Without audio the
 * app still opens and says what is missing.
 */
#include "app/userapp.h"
#include "bt/bt.h"                 /* malloc / free */
#include "acars_core.h"

#define APP_VERSION "1.0"

#define RING_MASK (ACARS_RING_SIZE - 1u)
#define RX_AUDIO_ID 0xD519u

typedef struct {
	uint16_t size, rev;
	bool (*start)(WireTap_t tap);
	bool (*internal)(void);
	bool (*open)(const char *name, bool voice);
} RxAudioApi;

typedef struct {
	const char *label;             /* e.g. "EU 131.725", up to 10 chars */
	uint32_t freq;                 /* 10 Hz units */
} Preset;

static const Preset s_presets[] = {
	{ "EU 131.725", 13172500UL },
	{ "EU 131.525", 13152500UL },
	{ "EU 131.825", 13182500UL },
	{ "US 131.550", 13155000UL },
	{ "US 130.025", 13002500UL },
	{ "US 129.125", 12912500UL },
	{ "US 131.475", 13147500UL },
	{ "US 131.450", 13145000UL },
	{ "US 130.450", 13045000UL },
	{ "US 131.125", 13112500UL },
	{ "EU 131.850", 13185000UL },
};
#define PRESET_COUNT ((uint8_t)(sizeof s_presets / sizeof s_presets[0]))

#define VIEW_LIST 0u
#define VIEW_MSG  1u
#define LIST_ROWS 6u             /* message rows in the list view */
#define TEXT_BASE_ROW 2u         /* first body row in the message view */
#define TEXT_AREA_ROWS 7u        /* rows 2..8: body text plus any H1 help notes */
#define TEXT_LINES_MAX 20u       /* enough for 220 chars even with the worst word wrap */
#define NOTES_MAX 2u             /* prefix note and IMI note */

static AcarsDecoder *s_dec;
static const InputFeature_t *s_in;
static const RxAudioApi *s_rx;
static uint8_t s_started;        /* WIRE_Start / rx->start succeeded */
static uint8_t s_has_rx_feature; /* feature table found (1.0.29+) */
static uint8_t s_internal;       /* samples come from the internal input */
static uint8_t s_preset;
static uint8_t s_tune_ok;
static uint8_t s_view;
static uint32_t s_sel_seq;       /* seq of the selected message */
static uint8_t s_page;           /* first wrapped line shown in the message view */
static uint8_t s_dirty;

static unsigned str_len(const char *s)
{
	unsigned n = 0;
	while (s[n]) n++;
	return n;
}

static char upchar(char c)
{
	return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static void copy_upper(char *to, const char *from, unsigned max)
{
	unsigned i = 0;
	if (max) {
		for (; i + 1u < max && from[i]; i++)
			to[i] = upchar(from[i]);
		to[i] = 0;
	}
}

/* ---- audio input ---- */

static void tap(const int16_t *x, uint32_t n)
{
	AcarsDecoder *d = s_dec;
	if (!d)
		return;
	uint16_t h = d->ring_head, t = d->ring_tail;
	uint32_t room = ACARS_RING_SIZE - (uint16_t)(h - t);
	if (room < n)
		n = room;
	for (uint32_t i = 0; i < n; i++) {
		d->ring[(uint16_t)(h & RING_MASK)] = x[i];
		h++;
	}
	d->ring_head = h;
}

static void on_message(void *user, const AcarsMsg *m)
{
	(void)user;
	if (s_view == VIEW_LIST)
		s_sel_seq = m->seq;      /* newest in the list; reading a message keeps the one shown */
	s_dirty = 1;
	RADIO_Beep(1200, 40);
}

/* ---- tuning ---- */

static void tune_preset(void)
{
	s_tune_ok = APP_TuneFreq(s_presets[s_preset].freq) ? 1u : 0u;
}

static void change_preset(int dir)
{
	unsigned n = PRESET_COUNT;
	s_preset = (uint8_t)((s_preset + (dir > 0 ? 1u : n - 1u)) % n);
	tune_preset();
	if (s_dec)
		acars_decoder_flush(s_dec);
	s_dirty = 1;
}

/* ---- message selection ---- */

static unsigned sel_back(void)
{
	if (!s_dec || s_dec->nmsg == 0u)
		return 0;
	for (unsigned i = 0; i < s_dec->nmsg; i++) {
		const AcarsMsg *m = acars_msg(s_dec, i);
		if (m && m->seq == s_sel_seq)
			return i;
	}
	/* selected message was evicted: take the newest */
	const AcarsMsg *m = acars_msg(s_dec, 0);
	if (m)
		s_sel_seq = m->seq;
	return 0;
}

static void move_sel(int dir)          /* dir < 0: older, dir > 0: newer */
{
	if (!s_dec || s_dec->nmsg == 0u)
		return;
	unsigned back = sel_back();
	if (dir > 0) {
		if (back > 0u)
			back--;
	} else if (back + 1u < s_dec->nmsg) {
		back++;
	}
	const AcarsMsg *m = acars_msg(s_dec, back);
	if (m) {
		s_sel_seq = m->seq;
		s_page = 0;
		s_dirty = 1;
	}
}

/* ---- text layout ---- */

static void summary(char *b, const AcarsMsg *m, bool selected)
{
	unsigned n = 0;
	b[n++] = selected ? '>' : ' ';
	const char *id = m->flight[0] ? m->flight : m->reg;
	for (unsigned i = 0; id[i] && i < 7u && n < 21u; i++)
		b[n++] = upchar(id[i]);
	while (n < 9u)
		b[n++] = ' ';
	if (n < 21u) b[n++] = upchar(m->label[0]);
	if (n < 21u) b[n++] = upchar(m->label[1]);
	if (n < 21u) b[n++] = ' ';
	for (unsigned i = 0; m->text[i] && n < 21u; i++) {
		char c = m->text[i];
		b[n++] = (c >= 32 && c < 127) ? upchar(c) : ' ';
	}
	b[n] = 0;
}

/* Left-justified field of fixed width, upper case, spaces after the text. */
static void field_pad(char **po, const char *s, unsigned width)
{
	char *o = *po;
	unsigned i = 0;
	for (; i < width && s[i]; i++)
		*o++ = upchar(s[i]);
	for (; i < width; i++)
		*o++ = ' ';
	*po = o;
}

/* Row 0 of the message view: "REG B-1234  LABEL H1" (21 columns). */
static void meta_reg(char *b, const AcarsMsg *m)
{
	char *o = Put(b, "REG ");
	field_pad(&o, m->reg, 7u);
	o = Put(o, "  LABEL ");
	field_pad(&o, m->label, 2u);
	*o = 0;
}

/* Row 1: flight id and message sequence number for downlinks, block id and
 * acknowledgement for uplinks. A trailing " +" means ETB: more blocks follow. */
static void meta_dir(char *b, const AcarsMsg *m)
{
	char *o;
	if (m->dir == 0u) {
		o = Put(b, "FLT ");
		field_pad(&o, m->flight[0] ? m->flight : "------", 6u);
		o = Put(o, " MSN ");
		field_pad(&o, m->msn[0] ? m->msn : "----", 4u);
	} else {
		o = Put(b, m->dir == 1u ? "UPLINK BID " : "OTHER  BID ");
		*o++ = m->bid ? upchar(m->bid) : '?';
		o = Put(o, " ACK ");
		*o++ = m->ack ? upchar(m->ack) : '?';
		*o = 0;
	}
	if (m->more)
		o = Put(o, " +");
	*o = 0;
}

/* Common H1 message identifiers (IMI) shown at the start of aircraft data. */
static const struct {
	const char *imi;
	const char *help;
} s_imi[] = {
	{ "RESPWI", "RESPWI PRED WIND RSP" },
	{ "REQPWI", "REQPWI PRED WIND REQ" },
	{ "REQPOS", "REQPOS POSITION REQ" },
	{ "PIREP",  "PIREP PILOT REPORT" },
	{ "POSN",   "POSN POSITION REPORT" },
	{ "POS",    "POS POSITION REPORT" },
	{ "PRG",    "PRG PROGRESS REPORT" },
	{ "PWI",    "PWI PREDICTED WINDS" },
	{ "PWD",    "PWD FLIGHT PLAN WIND" },
	{ "LDI",    "LDI TAKEOFF DATA" },
	{ "TKO",    "TKO TAKEOFF PERF DATA" },
	{ "CRZ",    "CRZ CRUISE PERF DATA" },
	{ "WOB",    "WOB WEATHER OBS" },
	{ "EDA",    "EDA ENGINE DATA" },
	{ "ENG",    "ENG ENGINE DATA" },
	{ "AEP",    "AEP POS/WEATHER RPT" },
	{ "FLR",    "FLR EQUIPMENT FAILURE" },
	{ "WRN",    "WRN EQUIPMENT FAILURE" },
};

/* Help notes for H1 messages, e.g. "#M1B FMS1 CONV MODE" and
 * "RESPWI PRED WIND RSP". Returns how many rows were filled (0..2). */
static uint8_t build_notes(const AcarsMsg *m, char notes[][22])
{
	const char *t = m->text;
	if (t[0] != '#' || !t[1] || !t[2] || !t[3])
		return 0;

	char c1 = upchar(t[1]), c2 = upchar(t[2]), c3 = upchar(t[3]);
	const char *sys;
	if (c1 == 'M' && c2 == '1')
		sys = "FMS1";
	else if (c1 == 'M' && c2 == '2')
		sys = "FMS2";
	else if (c1 == 'C' && c2 == 'F')
		sys = "CFDIU";
	else if (c1 == 'D' && c2 == 'F')
		sys = "DFDAU";
	else
		return 0;
	if (c3 != 'A' && c3 != 'B')
		return 0;

	char *o = notes[0];
	o = Put(o, "#");
	*o++ = c1;
	*o++ = c2;
	*o++ = c3;
	o = Put(o, " ");
	o = Put(o, sys);
	Put(o, c3 == 'B' ? " CONV MODE" : " DATA MODE");

	const char *rest = t + 4u;
	if (*rest == '*' || *rest == '/')
		rest++;
	for (unsigned i = 0; i < sizeof s_imi / sizeof s_imi[0]; i++) {
		const char *imi = s_imi[i].imi;
		unsigned j = 0;
		while (imi[j] && rest[j] && upchar(rest[j]) == imi[j])
			j++;
		if (imi[j])
			continue;
		char nxt = upchar(rest[j]);
		if (nxt >= 'A' && nxt <= 'Z')
			continue;              /* a longer identifier, not this one */
		Put(notes[1], s_imi[i].help);
		return 2;
	}
	return 1;
}

/* Greedy word wrap into 21-character rows; returns the number of rows. */
static uint8_t wrap_text(const char *text, char lines[][22], uint8_t max_lines)
{
	uint8_t nl = 0;
	unsigned pos = 0, len = str_len(text);

	while (pos < len && nl < max_lines) {
		while (pos < len && text[pos] == ' ')
			pos++;
		if (pos >= len)
			break;
		unsigned remain = len - pos;
		unsigned take = remain < 21u ? remain : 21u;
		if (remain > 21u) {
			/* break at the last space within the row if there is one */
			unsigned sp = 0;
			for (unsigned i = 0; i < take; i++)
				if (text[pos + i] == ' ')
					sp = i;
			if (sp > 0u)
				take = sp;
		}
		uint8_t n = 0;
		for (unsigned i = 0; i < take && n < 21u; i++) {
			char c = text[pos + i];
			lines[nl][n++] = (c >= 32 && c < 127) ? upchar(c) : ' ';
		}
		lines[nl][n] = 0;
		nl++;
		pos += take;
	}
	return nl;
}

/* ---- drawing ---- */

static void status_line(char *b)
{
	unsigned n = 0;
	b[n++] = s_presets[s_preset].label[0];
	b[n++] = s_presets[s_preset].label[1];
	b[n++] = ' ';
	const char *tag;
	if (!s_started)
		tag = "NO RX";
	else if (s_has_rx_feature)
		tag = s_internal ? "INT" : "WIRE";
	else
		tag = "WIRE?OLD";
	while (*tag && n < 21u)
		b[n++] = *tag++;
	if (!s_tune_ok && n + 6u <= 21u) {
		const char *t = " TUNE?";
		while (*t) b[n++] = *t++;
	}
	unsigned msgs = s_dec ? s_dec->nmsg : 0u;
	if (n + 8u <= 21u) {
		char tmp[12];
		PutInt(Put(tmp, " MSGS "), (int)msgs);
		for (unsigned i = 0; tmp[i]; i++) b[n++] = tmp[i];
	}
	b[n] = 0;
}

static void draw_list(void)
{
	char b[24];
	const uint8_t n = s_dec ? s_dec->nmsg : 0u;

	status_line(b);
	Print(0, b, s_started ? COLOR_DIM : COLOR_WARN);
	if (!s_dec || n == 0u) {
		Print(2, "WAITING FOR AIRCRAFT", COLOR_DIM);
		if (!s_started)
			Print(4, "NO RX AUDIO PATH", COLOR_WARN);
		else if (!s_has_rx_feature)
			Print(4, "NEEDS 1.0.29 OR WIRE", COLOR_WARN);
		else
			Print(4, s_internal ? "INPUT: INTERNAL 2400" : "INPUT: PC6 WIRE 2400", COLOR_DIM);
		Print(6, "AM AIRBAND ACARS 2400", COLOR_DIM);
		Print(8, "UP/DN FREQ EXIT LEAVE", COLOR_DIM);
		return;
	}
	unsigned sb = sel_back();
	for (unsigned r = 0; r < LIST_ROWS; r++) {
		if (r >= n)
			break;
		const AcarsMsg *m = acars_msg(s_dec, r);
		if (!m)
			continue;
		summary(b, m, r == sb);
		Print((int)(1u + r), b, r == sb ? COLOR_ACCENT : COLOR_TEXT);
	}
	Print(8, "* # MSG  MENU READ", COLOR_DIM);
	Print(9, "UP/DN FREQ EXIT LEAVE", COLOR_DIM);
}

/* Body rows left after the H1 help notes: 7 without notes, 6 with one, 5 with two. */
static uint8_t text_rows_of(const AcarsMsg *m)
{
	char notes[NOTES_MAX][22];
	return (uint8_t)(TEXT_AREA_ROWS - build_notes(m, notes));
}

static uint8_t pages_of(const AcarsMsg *m)
{
	char tmp[TEXT_LINES_MAX][22], notes[NOTES_MAX][22];
	uint8_t rows = (uint8_t)(TEXT_AREA_ROWS - build_notes(m, notes));
	uint8_t nl = wrap_text(m->text, tmp, TEXT_LINES_MAX);
	return (uint8_t)(nl ? ((nl + rows - 1u) / rows) : 1u);
}

static void draw_message(void)
{
	char b[24], notes[NOTES_MAX][22], lines[TEXT_LINES_MAX][22];
	const AcarsMsg *m = acars_msg(s_dec, sel_back());
	if (!m) {
		s_view = VIEW_LIST;
		draw_list();
		return;
	}
	uint8_t nn = build_notes(m, notes);
	uint8_t rows = (uint8_t)(TEXT_AREA_ROWS - nn);
	uint8_t nl = wrap_text(m->text, lines, TEXT_LINES_MAX);
	uint8_t pages = (uint8_t)(nl ? ((nl + rows - 1u) / rows) : 1u);
	uint8_t page = (uint8_t)(s_page / rows);
	if (page >= pages)
		page = (uint8_t)(pages - 1u);
	s_page = (uint8_t)(page * rows);

	meta_reg(b, m);
	Print(0, b, COLOR_INFO);
	meta_dir(b, m);
	Print(1, b, COLOR_INFO);

	if (nl == 0u) {
		Print((int)TEXT_BASE_ROW, "(NO TEXT)", COLOR_DIM);
		for (uint8_t r = 1; r < rows; r++)
			Print((int)(TEXT_BASE_ROW + r), "", COLOR_BG);
	} else {
		uint8_t start = (uint8_t)(page * rows);
		for (uint8_t r = 0; r < rows; r++) {
			if (start + r < nl)
				Print((int)(TEXT_BASE_ROW + r), lines[start + r], COLOR_TEXT);
			else
				Print((int)(TEXT_BASE_ROW + r), "", COLOR_BG);
		}
	}
	for (uint8_t i = 0; i < nn; i++)
		Print((int)(TEXT_BASE_ROW + rows + i), notes[i], COLOR_WARN);
	Print(9, pages > 1u ? "MENU * # MSG UP/DN PG" : "MENU LIST  * # MSG", COLOR_DIM);
}

static void redraw(void)
{
	char right[16];
	if (s_view == VIEW_MSG) {
		const AcarsMsg *m = acars_msg(s_dec, sel_back());
		if (m) {
			uint8_t rows = text_rows_of(m);
			uint8_t pages = pages_of(m);
			uint8_t page = (uint8_t)(s_page / rows);
			if (page >= pages)
				page = (uint8_t)(pages - 1u);
			char tmp[12];
			char *o = PutInt(tmp, (int)page + 1);
			o = Put(o, "/");
			PutInt(o, (int)pages);
			(void)o;
			copy_upper(right, tmp, sizeof right);
		} else {
			s_view = VIEW_LIST;
		}
	}
	if (s_view == VIEW_LIST) {
		/* labels are "EU 131.725" / "US 131.550": the title bar's right side shows the number */
		const char *lab = s_presets[s_preset].label;
		const char *num = lab[0] && lab[1] && lab[2] == ' ' ? lab + 3 : lab;
		copy_upper(right, num, sizeof right);
	}
	Clear("ACARS", right);
	if (s_view == VIEW_LIST)
		draw_list();
	else
		draw_message();
}

/* ---- app lifecycle ---- */

static void enter(void)
{
	s_in = 0;
	s_rx = 0;
	s_started = 0;
	s_has_rx_feature = 0;
	s_internal = 0;
	s_preset = 0;
	s_tune_ok = 0;
	s_view = VIEW_LIST;
	s_sel_seq = 0;
	s_page = 0;
	s_dirty = 1;

	/* claim only the PTTs, so an accidental press does not transmit or close the app;
	 * ordinary keys still reach key() */
	const InputFeature_t *in = (const InputFeature_t *)SYS_Feature(SYS_FEATURE_INPUT, INPUT_FEATURE_REV);
	if (in && in->size >= (uint16_t)(offsetof(InputFeature_t, release) + sizeof(in->release)) && in->claim(INPUT_PTT))
		s_in = in;

	s_dec = (AcarsDecoder *)malloc(sizeof(AcarsDecoder));
	if (s_dec)
		acars_decoder_init(s_dec, on_message, 0);

	/* RX AUDIO feature (0xD519 rev 2): internal input on newer firmware, or the wire */
	const RxAudioApi *rx = (const RxAudioApi *)SYS_Feature(RX_AUDIO_ID, 2u);
	if (rx && rx->size >= (uint16_t)(offsetof(RxAudioApi, open) + sizeof(rx->open))) {
		s_rx = rx;
		s_has_rx_feature = 1;
		if (rx->open)
			(void)rx->open("ACARS", false);
		s_started = (rx->start && rx->start(tap)) ? 1u : 0u;
		s_internal = (s_started && rx->internal && rx->internal()) ? 1u : 0u;
	} else {
		s_started = WIRE_Start(tap) ? 1u : 0u;   /* old firmware: PC6 wire input */
	}
	tune_preset();
}

static void leave(void)
{
	if (s_started || s_rx) {
		WIRE_Stop();
		s_started = 0;
	}
	if (s_in) {
		s_in->release(INPUT_PTT);
		s_in = 0;
	}
	s_rx = 0;
	if (s_dec) {
		free(s_dec);
		s_dec = 0;
	}
}

static AppsResult_t key(KEY_Code_t k)
{
	k = (KEY_Code_t)KEY_BASE(k);
	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (!s_dec)
		return APPS_STAY;

	if (s_view == VIEW_LIST) {
		if (k == KEY_ACT_UP) {
			change_preset(-1);
		} else if (k == KEY_ACT_DOWN) {
			change_preset(1);
		} else if (k == KEY_ACT_MENU) {
			if (s_dec->nmsg) {
				(void)sel_back();
				s_view = VIEW_MSG;
				s_page = 0;
				s_dirty = 1;
			}
		} else if (k == KEY_STAR) {
			move_sel(-1);               /* older */
		} else if (k == KEY_HASH) {
			move_sel(1);                /* newer */
		}
	} else {
		if (k == KEY_ACT_MENU) {
			s_view = VIEW_LIST;
			s_dirty = 1;
		} else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
			const AcarsMsg *m = acars_msg(s_dec, sel_back());
			if (m) {
				uint8_t rows = text_rows_of(m);
				uint8_t pages = pages_of(m);
				uint8_t page = (uint8_t)(s_page / rows);
				if (k == KEY_ACT_UP) {
					if (page > 0u) {
						page--;
						s_page = (uint8_t)(page * rows);
						s_dirty = 1;
					}
				} else if (page + 1u < pages) {
					page++;
					s_page = (uint8_t)(page * rows);
					s_dirty = 1;
				}
			}
		} else if (k == KEY_STAR) {
			move_sel(-1);
		} else if (k == KEY_HASH) {
			move_sel(1);
		}
	}
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if (full)
		s_dirty = 1;
	if (s_dec) {
		/* Decode at most about 60 ms of audio a tick; 10 ms normally brings 240 samples. */
		acars_decoder_ring_process(s_dec, 1440u);
	}
	if (s_dirty) {
		s_dirty = 0;
		redraw();
	}
	return APPS_STAY;
}

USER_APP("ACARS", enter, key, tick, leave,
         "UP/DN  CHANGE PRESET\n"
         "MENU   OPEN / BACK\n"
         "* #  PREV/NEXT MSG\n"
         "UP/DN  PAGE MESSAGE\n"
         "EXIT   LEAVE\n"
         "AM 2400 MSK RX ONLY\n"
         "MSG: REG/FLT/MSN/LBL\n"
         "YELLOW = H1 CODE HELP\n"
         "+ = ETB MORE BLOCKS\n"
         "EU 131.725 131.525\n"
         "131.825 131.850\n"
         "US 131.550 130.025\n"
         "129.125 131.475\n"
         "131.450 130.450\n"
         "131.125\n"
         "NEEDS 1.0.29+ OR WIRE\n");
