// 2.4G SCOPE: what is on the air from 2400 to 2483 MHz, heard with the radio's own Bluetooth receiver. Receive only.
// JieLi's controller library trims its receiver at every Bluetooth start (btrx_dctrim in btctrler.a, br23): a recorder in the baseband
// puts a run of ADC samples into RAM. This app asks for such runs itself, on a frequency it sets in the PLL, and puts every register
// back after each one. Interrupts are off meanwhile (0.6 ms for one frequency of the picture).
// The recorder: 12 million real samples a second, two to a word, written from the end of the run to its start (so in memory the last
// is first), what is above and what is below the tuning folded onto each other.
// The picture: for each MHz the receiver is tuned to it and the power below 1 MHz is taken. The loudest of some sweeps make a row.
#include "app/userapp.h"
#include "app/monitor.h"
#include "app/scratch.h"
#include "bt/bt.h"
#include "driver/irq.h"
#include "driver/st7735s.h"
#include "ui/helper.h"
#include "ui/theme.h"

#define R(a)      (*(volatile uint32_t *)(uintptr_t)(a))
#define A(n)      R(0x1E1900u + (n))       // the analog block, WLA_CON0 on
#define B(n)      R(0x1CFC00u + (n))       // the baseband
#define DUMP_CON  B(0xB4)                  // samples << 16 to start (busy while the high half is not 0)
#define DUMP_ADR  B(0xB8)
#define NMAX      s_nmax

static uint32_t *s_buf;                     // the system's scratch memory
static uint32_t s_nmax;
static bool     s_on;
static uint8_t  s_bank[128];               // 2390 + i: the VCO's bank, 0xFF not looked for yet
static uint32_t s_lock, s_done;             // recordings so far
// the picture. Its rows are at the end of the scratch memory: a long recording for the PC writes over them
#define COLS      84u                       // 2400 to 2483
#define ROWS      60u
#define MAP       (ROWS * COLS / 2u)
#define BARS      24u
#define BAR_H     32u
#define FALL      58u
#define SWEEPS    4u                        // the loudest of so many make a row
#define PER_TICK  14u
static uint8_t  *s_map, s_top, s_floor, s_mark = 37, s_pos, s_sweep;
static uint8_t  s_peak[COLS], s_seen[COLS];
static bool     s_hold;                    // the picture stands still
static bool     s_new;                     // the rows were written over
static const uint16_t SHADE[16] = {
	RGB565(0, 0, 0), RGB565(0, 0, 40), RGB565(0, 0, 80), RGB565(0, 0, 120), RGB565(0, 20, 170), RGB565(0, 60, 200),
	RGB565(0, 110, 220), RGB565(0, 160, 200), RGB565(0, 200, 150), RGB565(0, 220, 80), RGB565(120, 230, 0),
	RGB565(200, 220, 0), RGB565(255, 190, 0), RGB565(255, 130, 0), RGB565(255, 60, 0), RGB565(255, 255, 255),
};
static int      s_reps, s_rssi = -128;     // advertisements the controller heard, and the strongest

static const uint8_t SAVE_A[] = { 0x00, 0x04, 0x08, 0x0C, 0x10, 0x14, 0x18, 0x1C, 0x24, 0x28, 0x2C, 0x30, 0x34, 0x50, 0x54 };
static const uint8_t SAVE_B[] = { 0x00, 0x24, 0x7C, 0xA0, 0xB8 };

// bits 1-2 of 0x1E1978: 0 the bank holds this frequency, 1 it is too low, 2 too high
static unsigned pll_try(unsigned bank)
{
	A(0x2C) = (A(0x2C) & ~0x1FC00000u) | bank << 22;
	A(0x24) &= ~128u;
	SYSTEM_DelayUs(8);
	A(0x24) |= 128u;
	SYSTEM_DelayUs(110);
	return ((A(0x78) | A(0x78) | A(0x78)) >> 1) & 3u;
}

static unsigned find_bank(unsigned mhz)
{
	unsigned lo = 0, hi = 127, m = 64, r;

	A(0x2C) = 0x0DD527FDu;
	A(0x30) = 0xD100u | ((mhz - 2321u) & 255u);
	A(0x28) |= 32u;
	A(0x54) = (A(0x54) & ~0x380u) | 128u;
	while (lo < hi) {
		m = (lo + hi) / 2u;
		r = pll_try(m);
		if (!r)
			break;
		if (r == 1u) {                       // as JieLi's scan: 1 ends the range at its top, higher frequencies are lower banks
			if (!m)
				break;
			hi = m - 1u;
		} else
			lo = m + 1u;
		m = lo;
	}
	A(0x28) &= ~32u;
	return m;
}

// true: recorded. The controller's own listening has to be over first (bit 1 of BLE_BUSY): cut off in the middle it never ends, and
// closing Bluetooth waits for it until the watchdog restarts the radio. No use to wait here: the main loop ends it. Ask again
#define BLE_BUSY  R(0x1C8038u)
static bool capture(unsigned mhz, unsigned n)
{
	uint32_t sa[sizeof SAVE_A], sb[sizeof SAVE_B], w;
	unsigned i, bank;

	w = IRQ_Save();
	if (BLE_BUSY & 2u) {
		IRQ_Restore(w);
		return false;
	}
	for (i = 0; i < sizeof SAVE_A; i++)
		sa[i] = A(SAVE_A[i]);
	for (i = 0; i < sizeof SAVE_B; i++)
		sb[i] = B(SAVE_B[i]);
	A(0x50) = 0;                         // the analog part by these registers, not by the baseband's timing
	A(0x54) = 128u;
	A(0x00) = 0x448725u;
	A(0x04) = 0x0C1C0000u;
	A(0x08) = 0x0F717A80u;
	A(0x0C) = 0x3A3A4B25u;
	A(0x10) = 0x219u;
	A(0x14) = 0x8B60BCEu;
	A(0x18) = 0x1FFFF4E0u;
	A(0x1C) = 0;
	A(0x24) |= 0xA1BA0E0u;
	A(0x28) = 0x24FC000Au;
	SYSTEM_DelayUs(150);                     // between two windows this part sleeps: with no wait half the tunings do not lock
	bank = mhz >= 2390u && mhz < 2518u ? s_bank[mhz - 2390u] : 255u;
	if (bank == 255u) {
		bank = find_bank(mhz);
		if (mhz >= 2390u && mhz < 2518u)
			s_bank[mhz - 2390u] = (uint8_t)bank;
	}
	// whole MHz, as the search for the bank has it: with the settings of JieLi's own receiver the frequency byte does nothing
	A(0x2C) = bank << 22 | 0x1527FDu;
	A(0x30) = 0xD100u | ((mhz - 2321u) & 255u);
	A(0x24) &= ~128u;
	SYSTEM_DelayUs(8);
	A(0x24) |= 128u;
	// the receiver on, its samples to the recorder
	A(0x04) = (sa[1] & 0x3FFFFu) | 0xC1C0000u;   // the DC trim stays the controller's; bit 19: the antenna's amplifier
	B(0x7C) |= 2u;
	B(0xA0) |= 0x10000u;
	B(0x7C) |= 16u;
	B(0x00) &= ~0xC000000u;
	A(0x28) |= 32u;                          // the lock detector
	SYSTEM_DelayUs(300);
	s_lock = A(0x78) >> 1 & 3u;              // 0: locked
	A(0x28) &= ~32u;
	if (s_lock && mhz >= 2390u && mhz < 2518u)
		s_bank[mhz - 2390u] = 255u;          // look for it again the next time
	DUMP_ADR = (uint32_t)(uintptr_t)s_buf;
	DUMP_CON = (uint32_t)n << 16;
	for (i = 0; i < 200000u && DUMP_CON > 0xFFFFu; i++)
		;
	for (i = 0; i < sizeof SAVE_B; i++)
		B(SAVE_B[i]) = sb[i];
	for (i = sizeof SAVE_A; i--; )           // the switch between registers and timing last but one
		A(SAVE_A[i]) = sa[i];
	IRQ_Restore(w);
	s_done++;
	return true;
}

// the run in the order of time, the first sample in the low half
static void forward(unsigned n)
{
	for (unsigned i = 0, j = n - 1u; i <= j && j < n; i++, j--) {
		uint32_t a = s_buf[i], b = s_buf[j];
		s_buf[j] = a << 16 | a >> 16;
		s_buf[i] = b << 16 | b >> 16;
	}
}

// a whole burst of a narrow signal 3 MHz above the tuning, 8 * least to 400 us long: the word it starts at, or 0.
// 12 million samples a second: by 3 MHz the mixer is 1, -j, -1, j
static unsigned burst(unsigned n, uint32_t thr, unsigned least)
{
	unsigned from = 0, len = 0, k = 0, b = 0;

	for (; k + 48u <= n; k += 48u, b++) {
		uint32_t p = 0, all = 0;
		int32_t dc = 0;
		for (unsigned i = k; i < k + 48u; i++)
			dc += (int16_t)(s_buf[i] >> 16) + (int16_t)s_buf[i];
		dc /= 96;
		for (unsigned i = k; i < k + 48u; i += 3u) {   // half a us each
			int32_t re = 0, im = 0;
			for (unsigned j = 0; j < 3u; j++) {
				int32_t a = (int16_t)s_buf[i + j] - dc, c = (int16_t)(s_buf[i + j] >> 16) - dc;
				all += (uint32_t)(a * a + c * c);
				if (j & 1u) {
					re -= a;
					im += c;
				} else {
					re += a;
					im -= c;
				}
			}
			p += (uint32_t)((re * re + im * im) / 9);
		}
		if (p / 16u > thr && p / 16u > all / 96u) {   // Wi-Fi fills the whole width: two thirds of that
			if (!len++)
				from = b;
		} else {
			if (len >= least && len <= 50u && from >= 2u)
				return from * 48u;
			len = 0;
		}
	}
	return 0;
}

static char *hex(char *o, uint32_t v)
{
	for (int i = 28; i >= 0; i -= 4)
		*o++ = "0123456789ABCDEF"[v >> i & 15u];
	*o = 0;
	return o;
}

static uint32_t num(const char **s, unsigned base)
{
	uint32_t v = 0;

	while (**s == ' ')
		(*s)++;
	for (;; (*s)++) {
		char c = **s;
		unsigned d = c >= '0' && c <= '9' ? (unsigned)(c - '0') : c >= 'A' && c <= 'F' ? (unsigned)(c - 'A' + 10) : 99u;
		if (d >= base)
			return v;
		v = v * base + d;
	}
}

// for a PC on the cable. c MHZ N: record. d FROM COUNT: the words in hex. n: what the controller itself heard since the last n.
// b MHZ POWER TRIES LEAST: record until a run has a whole burst in it. c fails and b stops early while the controller listens itself
static bool command(const char *s)
{
	char b[180], *o, c = *s++;

	if (!s_on)
		return false;
	if (c == 'c') {
		unsigned mhz = num(&s, 10), n = num(&s, 10);
		if (mhz < 2390u || mhz > 2510u || !n || n > NMAX)
			return false;
		if (!capture(mhz, n))
			return false;
		forward(n);
		s_new = true;
		o = PutInt(Put(b, "@c "), (int)mhz);
		o = PutInt(Put(o, " lock "), (int)s_lock);
		PutInt(Put(o, " bank "), s_bank[mhz - 2390u]);
		MON_Line(b);
		return true;
	}
	if (c == 'd') {
		unsigned at = num(&s, 10), n = num(&s, 10);
		while (n && at < NMAX) {
			o = Put(b, "@");
			for (unsigned i = 0; i < 16u && n && at < NMAX; i++, n--)
				o = hex(o, s_buf[at++]);
			MON_Line(b);
		}
		return true;
	}
	if (c == 'b') {
		unsigned mhz = num(&s, 10), thr = num(&s, 10), tries = num(&s, 10), least = num(&s, 10), i, at = 0;
		if (mhz < 2390u || mhz > 2510u)
			return false;
		for (i = 0; i < tries && i < 200u && !at; i++) {
			if (!capture(mhz, NMAX))
				break;
			forward(NMAX);
			SYSTEM_WatchdogClear();
			at = burst(NMAX, thr, least ? least : 13u);
		}
		s_new = true;
		o = PutInt(Put(b, "@b "), (int)i);
		PutInt(Put(o, " at "), (int)at);
		MON_Line(b);
		return true;
	}
	if (c == 'n') {
		o = PutInt(Put(b, "@n "), s_reps);
		o = PutInt(Put(o, " strongest "), s_rssi);
		PutInt(Put(o, " recordings "), (int)s_done);
		MON_Line(b);
		s_reps = 0;
		s_rssi = -128;
		return true;
	}
	if (c == 'p') {                          // the picture's last sweeps: a level for each MHz, half dB, up to 99
		o = Put(b, "@");
		for (unsigned i = 0; i < COLS; i++) {
			unsigned v = s_seen[i] < 99u ? s_seen[i] : 99u;
			*o++ = (char)('0' + v / 10u);
			*o++ = (char)('0' + v % 10u);
		}
		*o = 0;
		MON_Line(b);
		return true;
	}
	return false;
}

// the power below 1 MHz of a run, in half dB: averages of 6 samples, the loudest quarter of the run
static unsigned level(void)
{
	uint32_t best = 0;
	unsigned v = 0;

	for (unsigned q = 0; q < 4u; q++) {
		int32_t sum = 0;
		uint32_t sq = 0;
		for (unsigned i = 0; i < 64u; i++) {
			const uint32_t *w = &s_buf[1u + q * 192u + i * 3u];
			int32_t a = ((int16_t)w[0] + (int16_t)(w[0] >> 16) + (int16_t)w[1] + (int16_t)(w[1] >> 16) + (int16_t)w[2] + (int16_t)(w[2] >> 16)) / 3;
			sum += a;
			sq += (uint32_t)(a * a) / 16u;
		}
		int32_t m = sum / 64;
		uint32_t dc = (uint32_t)(m * m) / 16u * 64u;
		sq = sq > dc ? sq - dc : 0;
		if (sq > best)
			best = sq;
	}
	while (best >= 16u) {                    // 6 half dB for each doubling
		best >>= 1;
		v += 6u;
	}
	return v + (best >= 14u ? 5u : best >= 12u ? 3u : best >= 10u ? 2u : 0u);
}

static void put(unsigned x, uint16_t c)
{
	ST7735S_PushPixel(c);
	if (!(x & 1u))                           // 84 MHz on 126 dots
		ST7735S_PushPixel(c);
}

static unsigned cell(const uint8_t *r, unsigned x) { return x & 1u ? r[x / 2u] >> 4 : r[x / 2u] & 15u; }

static void paint(void)
{
	ST7735S_SetWindow(1, BARS, 126, BAR_H);
	for (unsigned y = BAR_H; y--; )
		for (unsigned x = 0; x < COLS; x++) {
			unsigned h = s_seen[x] > s_floor ? (s_seen[x] - s_floor) / 3u : 0;
			put(x, x == s_mark && !(y & 1u) ? COLOR_WARN : h > y ? COLOR_TEXT : COLOR_BG);
		}
	ST7735S_End();
	ST7735S_SetWindow(1, FALL, 126, ROWS);
	for (unsigned y = 0; y < ROWS; y++) {
		const uint8_t *r = s_map + (s_top + y) % ROWS * (COLS / 2u);
		for (unsigned x = 0; x < COLS; x++)
			put(x, SHADE[cell(r, x)]);
	}
	ST7735S_End();
}

static void label(void)
{
	char b[24], *o = PutInt(b, (int)(2400u + s_mark));

	Put(o, " MHZ");
	UI_PrintPadded(b, 2, 13, COLOR_TEXT, COLOR_BG, 10);
	o = PutInt(b, s_seen[s_mark] > s_floor ? (int)(s_seen[s_mark] - s_floor) / 2 : 0);
	Put(o, " DB");
	UI_PrintPadded(b, 80, 13, COLOR_DIM, COLOR_BG, 7);
}

static void frame(void)
{
	ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
	UI_TitleBar("2.4G SCOPE", "");
	if (!s_on) {
		UI_PrintString(BT_IsConnected() ? "PHONE CONNECTED" : "NO BLUETOOTH", 2, 30, COLOR_WARN, COLOR_BG, 1);
		return;
	}
	// Wi-Fi's three channels that do not overlap, 20 MHz wide at 2412, 2437 and 2462
	for (unsigned i = 0; i < 3u; i++) {
		unsigned x = 1u + (12u + i * 25u) * 3u / 2u;
		ST7735S_FillRect((uint8_t)(x - 14u), 119, 28, 1, COLOR_DIM);
		UI_PrintString(i == 0 ? "1" : i == 1u ? "6" : "11", (uint8_t)(x - (i == 2u ? 6u : 3u)), 121, COLOR_DIM, COLOR_BG, 1);
	}
	label();
	paint();
}

static void row(void)
{
	uint8_t n[100];
	unsigned i, sum = 0;

	for (i = 0; i < sizeof n; i++)
		n[i] = 0;
	for (i = 0; i < COLS; i++) {
		s_seen[i] = s_peak[i];
		n[s_seen[i] < 99u ? s_seen[i] : 99u]++;
		s_peak[i] = 0;
	}
	for (i = 0; i < 99u && (sum += n[i]) < COLS / 5u; i++)
		;
	// the quietest fifth is the noise: at once down, slowly up
	s_floor = (uint8_t)(!s_floor || i + 2u < s_floor ? i + 2u : i + 2u > s_floor ? s_floor + 1u : s_floor);
	s_top = (uint8_t)((s_top + ROWS - 1u) % ROWS);
	for (i = 0; i < COLS; i++) {
		int v = ((int)s_seen[i] - s_floor) / 5;
		uint8_t *p = s_map + s_top * (COLS / 2u) + i / 2u;
		v = v < 0 ? 0 : v > 15 ? 15 : v;
		*p = (uint8_t)(i & 1u ? (*p & 15u) | v << 4 : (*p & 0xF0u) | v);
	}
	label();
	paint();
}

static void wipe(void)
{
	for (unsigned i = 0; i < MAP; i++)
		s_map[i] = 0;
	s_new = false;
}

static void enter(void)
{
	uint32_t len = 0;

	for (unsigned i = 0; i < sizeof s_bank; i++)
		s_bank[i] = 255;
	s_buf = (uint32_t *)(void *)SCRATCH_Get(&len);
	s_nmax = len / 4u;
	s_map = (uint8_t *)s_buf + len - MAP;
	wipe();
	s_on = len >= 8192u && !BT_IsConnected() && (BT_Caps() & BT_CAP_LE_SCAN) && BT_LeScanStart(false);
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
	if (k == KEY_ACT_MENU)
		s_hold = !s_hold;
	if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		s_mark = (uint8_t)((s_mark + (k == KEY_ACT_UP ? 1u : COLS - 1u)) % COLS);
		if (s_on)
			label();
	}
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	BT_LeReport_t r;

	while (s_on && BT_LePoll(&r)) {
		s_reps++;
		if (r.rssi > s_rssi)
			s_rssi = r.rssi;
	}
	if (s_new)
		wipe();
	if (full)
		frame();
	for (unsigned i = 0; s_on && !s_hold && i < PER_TICK; i++) {
		if (!capture(2400u + s_pos, 1u + 4u * 192u))
			break;
		unsigned v = level();
		if (v > s_peak[s_pos])
			s_peak[s_pos] = (uint8_t)v;
		if (++s_pos >= COLS) {
			s_pos = 0;
			if (++s_sweep >= SWEEPS) {
				s_sweep = 0;
				row();
			}
		}
	}
	return APPS_STAY;
}

USER_APP("2.4G SCOPE", enter, key, tick, leave, "UP DN  MARKER\nMENU  HOLD\nEXIT  LEAVE");
