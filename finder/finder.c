// 2.4G FINDER: how strong one frequency around 2.4 GHz is, big, to walk toward what sends there (a camera, a bug, a lost gadget).
// Heard with the radio's own Bluetooth receiver (rx24.h). Receive only. It opens on the strongest frequency from 2400 to 2483 MHz.
// One MHz is not enough: a Wi-Fi signal is 20 MHz wide, and parts of it read 0 to 18 dB in one place and others in the next (reflections,
// and its own shape). So a reading looks at seven frequencies around the chosen one and takes the power of the best three together.
// Of each it takes the third loudest of some eighty short recordings: Bluetooth devices hop through a frequency for a moment, and with
// the loudest recording they made the number jump. A signal on one frequency only reads 5 dB less, everywhere the same.
#include "app/userapp.h"
#include "app/monitor.h"
#include "app/scratch.h"
#include "bt/bt.h"
#include "driver/irq.h"
#include "driver/st7735s.h"
#include "radio/radio.h"
#include "ui/helper.h"
#include "ui/theme.h"
#include "rx24.h"

#define COLS      84u                       // 2400 to 2483
#define LOOK      (1u + 4u * 192u)          // words of a recording
#define PER_TICK  14u
#define SWEEPS    40u                       // of the search: two seconds or three
#define ROUND     4u                        // the loudest of so many sweeps is one round
#define READ_MS   400u
#define SIDES     7u                        // 6 MHz below to 6 above, in steps of 2
#define FULL      50                        // dB over the noise: the end of the bar
#define HIST      124u
#define GRAPH_Y   82u
#define GRAPH_H   36u

static bool     s_on, s_sound, s_draw;
static uint8_t  s_max[COLS], s_hist[HIST];  // the search: the loudest of each MHz in this round. The graph: dB, newest last
static uint16_t s_sum[COLS];                // the rounds together: what is there all the time wins over one loud burst
static uint8_t  s_mhz, s_pos, s_sweep;      // 2400 + s_mhz; the search runs while s_sweep is not 0
static uint8_t  s_floor;                    // half dB: the noise
static uint8_t  s_best[SIDES][3];           // this reading so far: the three loudest of each frequency, loudest first
static uint16_t s_avg;                      // half dB over the noise, times 8
static uint8_t  s_peak;                     // dB
static uint16_t s_looks;
static uint32_t s_read_at, s_beep_at;

static int now_db(void) { return (int)(s_avg + 8u) / 16; }

static void clear(void)
{
	for (unsigned i = 0; i < SIDES; i++)
		s_best[i][0] = s_best[i][1] = s_best[i][2] = 0;
	s_looks = 0;
}

static void fresh(void)
{
	for (unsigned i = 0; i < HIST; i++)
		s_hist[i] = 0;
	s_avg = 0;
	s_peak = 0;
	clear();
	s_read_at = SYSTEM_Ms();
	s_draw = true;
}

static void search(void)
{
	for (unsigned i = 0; i < COLS; i++)
		s_sum[i] = s_max[i] = 0;
	s_pos = 0;
	s_sweep = SWEEPS;
	fresh();
}

static void found(void)
{
	uint8_t n[128];
	unsigned i, sum = 0, best = 0;

	for (i = 0; i < sizeof n; i++)
		n[i] = 0;
	for (i = 0; i < COLS; i++) {
		unsigned v = s_sum[i] / (SWEEPS / ROUND);

		n[v < 127u ? v : 127u]++;
		if (s_sum[i] > s_sum[best])
			best = i;
	}
	for (i = 0; i < 127u && (sum += n[i]) < COLS / 5u; i++)
		;
	s_floor = (uint8_t)(i + 3u);             // the quietest fifth is the noise
	s_mhz = (uint8_t)best;
	fresh();
}

static bool command(const char *s)          // over the cable: m, the reading
{
	char b[80], *o;

	if (!s_on || *s != 'm')
		return false;
	o = PutInt(Put(b, "@m "), (int)(2400u + s_mhz));
	o = PutInt(Put(o, " db "), now_db());
	o = PutInt(Put(o, " peak "), s_peak);
	o = PutInt(Put(o, " noise "), s_floor);
	o = PutInt(Put(o, " search "), s_sweep);
	PutInt(Put(o, " recordings "), (int)s_done);
	MON_Line(b);
	return true;
}

static void enter(void)
{
	uint32_t len = 0;

	for (unsigned i = 0; i < sizeof s_bank; i++)
		s_bank[i] = 255;
	s_buf = (uint32_t *)(void *)SCRATCH_Get(&len);
	s_sound = false;
	s_done = 0;
	s_on = len >= LOOK * 4u && !BT_IsConnected() && (BT_Caps() & BT_CAP_LE_SCAN) && BT_LeScanStart(false);
	search();
	gMonApp = command;
}

static void leave(void)
{
	gMonApp = 0;
	if (s_on)
		BT_LeScanStop();
	s_on = false;
}

static AppsResult_t key(KEY_Code_t k)
{
	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (!s_on)
		return APPS_STAY;
	if (k == KEY_ACT_MENU)
		search();
	if (k == KEY_STAR) {
		s_sound = !s_sound;
		s_draw = true;
	}
	if ((k == KEY_ACT_UP || k == KEY_ACT_DOWN) && !s_sweep) {
		s_mhz = (uint8_t)((s_mhz + (k == KEY_ACT_UP ? 1u : COLS - 1u)) % COLS);
		fresh();
	}
	return APPS_STAY;
}

static void draw(void)
{
	char b[24], *o;
	int db = now_db(), w = (db > FULL ? FULL : db) * 124 / FULL, p = (s_peak > FULL ? FULL : s_peak) * 123 / FULL;

	if (s_sweep)
		Put(b, "SEARCHING");
	else
		Put(PutInt(b, (int)(2400u + s_mhz)), " MHZ");
	UI_PrintPadded(b, 2, 14, COLOR_TEXT, COLOR_BG, 11);
	UI_PrintPadded(s_sound ? "SOUND" : "", 90, 14, COLOR_DIM, COLOR_BG, 5);
	o = b;
	if (db < 100)
		*o++ = ' ';
	if (db < 10)
		*o++ = ' ';
	PutInt(o, db);
	UI_PrintString(b, 2, 26, s_sweep ? COLOR_DIM : COLOR_TEXT, COLOR_BG, 4);
	UI_PrintString("DB", 84, 40, COLOR_DIM, COLOR_BG, 2);
	ST7735S_SetWindow(2, 64, 124, 10);
	for (unsigned y = 0; y < 10u; y++)
		for (int x = 0; x < 124; x++)
			ST7735S_PushPixel(s_peak && x == p ? COLOR_WARN : x < w ? COLOR_RX : COLOR_FAINT);
	ST7735S_End();
	ST7735S_SetWindow(2, GRAPH_Y, HIST, GRAPH_H);
	for (unsigned y = GRAPH_H; y--; )
		for (unsigned x = 0; x < HIST; x++)
			ST7735S_PushPixel((unsigned)s_hist[x] * GRAPH_H / FULL > y ? COLOR_INFO : COLOR_BG);
	ST7735S_End();
	PutInt(Put(b, "PEAK "), s_peak);
	UI_PrintPadded(b, 2, 120, COLOR_DIM, COLOR_BG, 9);
	UI_PrintString("MENU SEARCH", 60, 120, COLOR_DIM, COLOR_BG, 1);
}

static void frame(void)
{
	ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
	UI_TitleBar("2.4G FINDER", "");
	if (!s_on)
		UI_PrintString(BT_IsConnected() ? "PHONE CONNECTED" : "NO BLUETOOTH", 2, 30, COLOR_WARN, COLOR_BG, 1);
}

static void put3(uint8_t *b, unsigned v)     // into the three loudest
{
	for (unsigned i = 0; i < 3u; i++)
		if (v > b[i]) {
			unsigned was = b[i];
			b[i] = (uint8_t)v;
			v = was;
		}
}

static void reading(void)                    // the time of a reading is over
{
	uint8_t top[3] = { 0, 0, 0 };
	uint32_t sum = 0;
	unsigned v = 0, db;

	for (unsigned i = 0; i < SIDES; i++)
		put3(top, s_best[i][2]);
	for (unsigned i = 0; i < 3u; i++) {      // half dB to power, 6 a doubling, and back
		unsigned l = top[i] < 120u ? top[i] : 120u;
		sum += ((6u + l % 6u) << (l / 6u)) * 16u / 6u;
	}
	sum /= 3u;
	while (sum >= 32u) {
		sum >>= 1;
		v += 6u;
	}
	v += sum > 16u ? (sum - 16u) * 6u / 16u : 0;
	v = v > s_floor ? v - s_floor : 0;
	s_avg = (uint16_t)((s_avg + v * 8u + 1u) / 2u);
	db = (unsigned)now_db();
	if (db > s_peak)
		s_peak = (uint8_t)db;
	for (unsigned i = 1; i < HIST; i++)
		s_hist[i - 1u] = s_hist[i];
	s_hist[HIST - 1u] = (uint8_t)db;
	clear();
	s_draw = true;
}

static AppsResult_t tick(bool full)
{
	BT_LeReport_t r;
	uint32_t t = SYSTEM_Ms();
	int db;

	while (s_on && BT_LePoll(&r))
		;
	if (full) {
		frame();
		s_draw = true;
	}
	if (!s_on)
		return APPS_STAY;
	for (unsigned i = 0; i < PER_TICK; i++) {
		unsigned at = s_sweep ? s_pos : s_mhz + s_looks % SIDES * 2u - 6u, v;   // the receiver tunes past both ends of the band

		if (!capture(2400u + at, LOOK))
			break;
		v = s_lock ? 0 : level();
		if (!s_sweep) {
			put3(s_best[s_looks++ % SIDES], v < 127u ? v : 127u);
			continue;
		}
		if (v > s_max[at])
			s_max[at] = (uint8_t)v;
		if (++s_pos >= COLS) {
			s_pos = 0;
			s_sweep--;
			if (s_sweep % ROUND == 0)
				for (unsigned c = 0; c < COLS; c++) {
					s_sum[c] = (uint16_t)(s_sum[c] + s_max[c]);
					s_max[c] = 0;
				}
			if (!s_sweep)
				found();
		}
	}
	if (!s_sweep && t - s_read_at >= READ_MS && s_looks >= 200u) {
		s_read_at = t;
		reading();
	}
	if (s_draw) {
		s_draw = false;
		draw();
	}
	// a tick from once a second to 12 times a second
	db = now_db();
	if (s_sound && !s_sweep && db >= 3 && t - s_beep_at >= (db >= 40 ? 80u : 1000u - (unsigned)db * 23u)) {
		s_beep_at = t;
		RADIO_Beep((uint16_t)(900 + (db > FULL ? FULL : db) * 24), 15);
	}
	return APPS_STAY;
}

USER_APP("2.4G FINDER", enter, key, tick, leave, "UP DN  FREQUENCY\nMENU  FIND STRONGEST\n*  SOUND\nEXIT  LEAVE");
