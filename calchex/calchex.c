/* CALC HEX: a programmer's calculator in reverse Polish notation, the sister of CALC RPN: the same stack of three levels,
 * X (the lowest, in large digits), Y and Z, and the same keys. X is shown in all four bases at once.
 *
 *   0 to 9      tapped: the digit; held half a second: a function (the table s_hold below)
 *   UP DOWN     + and -          V/M A/B     x and /
 *   MENU        ENTER            =           +/-, held: the next base, HEX DEC OCT BIN
 *   #           X and Y change places, held: clear everything
 *   EXIT        the last digit, then X, then the app; held: X dropped, Y and Z come down
 *   *           the next key's other job: 1 to 6 are A to F, 7 8 9 NAND NOR XNOR, 0 the word size, = signed or not,
 *               UP DOWN X shifted by one bit. * twice: 1 to 6 stay A to F, until * again
 *
 * The system gives an app a key when it goes down. A key with a second job waits here (s_pend) until it is let go or has
 * been down for KEY_LONG_MS, which the input feature's down() tells. # is the system's F key in an app, so it is claimed.
 * * comes when it is let go: held, it is the system's key lock.
 *
 * A number is its bits, in a word of 8, 16 or 32; what is above the word is always 0. Signed is two's complement. */
#include "app/userapp.h"

#define APP_VERSION "1.0"
#define APP_SYSTEM  "1.0.22"             /* the input table: keys held */

/* ---------------------------------------------------------------- the calculator */

#define KEEP_KEY 0x31584548u             /* "HEX1": our record in the app's own flash (app/appdata.h) */
#define KEEP_MS  10000u                  /* a new setting is written when the app closes, or after this long */
#define GAP_MS   100u                    /* no tick for this long: a call or the help page was over the app */

enum { HEX, DEC, OCT, BIN };
static const uint8_t     s_radix[4] = { 16, 10, 8, 2 };
static const char *const s_name[4] = { "HEX", "DEC", "OCT", "BIN" };

static uint32_t    s_x, s_y, s_z;
static uint8_t     s_base, s_bits;       /* HEX to BIN; 8, 16 or 32 */
static bool        s_unsigned;
static bool        s_typing, s_lift;     /* X is being typed; the next number pushes the stack up */
static uint32_t    s_typed;              /* ... it without its sign */
static bool        s_minus;              /* ... its sign: only in signed decimal */
static const char *s_err;                /* why the last one could not be done, or 0 */
static const char *s_did;                /* the last function */
static const char *s_note;               /* what happened to its result: OVERFLOW, CARRY, CUT, or 0 */
static char        s_text[16];           /* for s_err and s_did */
static struct { uint32_t x, y, z; uint8_t bits; } s_full;   /* the stack before the word size was changed */
static bool        s_sized;              /* ... and nothing else since: another size starts from it */
static bool        s_redraw, s_full_screen;

static uint8_t     s_star;               /* 1: * was tapped, 2: twice */
static const InputFeature_t *s_keys;     /* 0: an older system, a digit acts at once and there are no functions */
static KEY_Code_t  s_pend;               /* waits: a tap or held */
static uint32_t    s_pend_ms, s_tick_ms;
static KEY_Code_t  s_rep;                /* + or - still down: the system repeats it, a sum doesn't */
static bool        s_hash, s_claimed;
static bool        s_quit;               /* EXIT with nothing left to clear */

static const StorageFeature_t *s_store;  /* 0: an older system, the settings are not kept */
static int32_t     s_kept;               /* what the flash has */
static uint32_t    s_keep_ms;            /* the last change, or the last try */

enum { F_MOD, F_AND, F_OR, F_XOR, F_NOT, F_SHL, F_SHR, F_ASR, F_ROL, F_ROR, F_NAND, F_NOR, F_XNOR, F_ADD, F_SUB, F_MUL, F_DIV };
static const char *const s_hold[13] = { "MOD", "AND", "OR", "XOR", "NOT", "SHL", "SHR", "ASR", "ROL", "ROR",
                                        "NAND", "NOR", "XNOR" };

static uint32_t mask(void) { return 0xFFFFFFFFu >> (32 - s_bits); }
static uint32_t top(void) { return 1u << (s_bits - 1); }
/* a word of so many bits as a signed number */
static int32_t extended(uint32_t v, int bits) { return (int32_t)(v << (32 - bits)) >> (32 - bits); }
static bool below_0(uint32_t v) { return !s_unsigned && (v & top()); }
/* v without its sign */
static uint32_t size_of(uint32_t v) { return below_0(v) ? (0u - v) & mask() : v; }
/* the largest number, or the smallest without its sign */
static uint32_t limit(bool minus) { return s_unsigned ? mask() : minus ? top() : top() - 1; }

static void push(void)
{
	s_z = s_y;
	s_y = s_x;
}
static void end_typing(void)
{
	if (s_typing)
		s_lift = true;
	s_typing = s_minus = false;
}

static void digit(int d)
{
	uint64_t v;

	if (d >= s_radix[s_base]) {
		char *o = Put(s_text, "NO ");

		*o++ = "0123456789ABCDEF"[d];
		Put(Put(o, " IN "), s_name[s_base]);
		s_err = s_text;
		return;
	}
	v = s_typing ? (uint64_t)s_typed * s_radix[s_base] + (uint32_t)d : (uint32_t)d;
	if (v > (s_base == DEC ? limit(s_minus) : mask())) {
		s_err = "TOO LARGE";             /* the word is full: what was typed stays */
		return;
	}
	if (!s_typing && s_lift)
		push();
	s_typing = true;
	s_sized = false;
	s_typed = (uint32_t)v;
	s_x = (s_minus ? 0u - s_typed : s_typed) & mask();
}

static void sign(void)
{
	if (s_typing && s_base == DEC && !s_unsigned) {
		if (s_minus && s_typed > limit(false)) {
			s_err = "TOO LARGE";
			return;
		}
		s_minus = !s_minus;              /* and more digits can follow */
		s_x = (0u - s_x) & mask();
	} else {
		end_typing();
		if (s_x == 0)
			return;
		if (!s_unsigned && s_x == top())
			s_note = "OVERFLOW";         /* the smallest one has no other side */
		s_x = (0u - s_x) & mask();
		s_lift = true;
	}
	s_sized = false;
}

/* v moved by n bits; the last one that left it is the carry */
static uint32_t moved(int f, uint32_t v, uint32_t n)
{
	uint32_t r = v, bits = s_bits, k = n > 32 ? 32 : n;
	bool c = false;

	if (!n)
		return v;
	switch (f) {
	case F_SHL:
		r = k < bits ? v << k : 0;
		c = n <= bits && (v >> (bits - k) & 1);
		break;
	case F_SHR:
		r = k < bits ? v >> k : 0;
		c = n <= bits && (v >> (k - 1) & 1);
		break;
	case F_ASR:                          /* the top bit comes in, also when the word is unsigned */
		r = (uint32_t)(extended(v, s_bits) >> (k > 31 ? 31 : k));
		c = (extended(v, s_bits) >> (k - 1)) & 1;
		break;
	case F_ROL:
		k = n % bits;
		r = k ? v << k | v >> (bits - k) : v;
		c = r & 1;
		break;
	case F_ROR:
		k = n % bits;
		r = k ? v >> k | v << (bits - k) : v;
		c = (r & top()) != 0;
		break;
	}
	if (c)
		s_note = "CARRY";
	return r & mask();
}

/* Y and X become one, in X */
static void two(int f)
{
	uint32_t a = s_y, b = s_x, r = 0;
	uint64_t v;
	bool minus = below_0(a) != below_0(b);

	end_typing();
	switch (f) {
	case F_ADD:
	case F_SUB: {
		int64_t t = s_unsigned ? (int64_t)a : extended(a, s_bits), u = s_unsigned ? (int64_t)b : extended(b, s_bits);

		t = f == F_ADD ? t + u : t - u;
		if (t > (int64_t)limit(false) || t < (s_unsigned ? 0 : -(int64_t)top()))
			s_note = "OVERFLOW";
		r = (uint32_t)t;
		break;
	}
	case F_MUL:
	case F_DIV:
	case F_MOD:
		if (f != F_MUL && !b) {
			s_err = "DIVIDE BY 0";
			return;
		}
		if (f == F_MUL)
			v = (uint64_t)size_of(a) * size_of(b);
		else if (f == F_DIV)
			v = size_of(a) / size_of(b);
		else {
			v = size_of(a) % size_of(b);
			minus = below_0(a);          /* the sign of Y, as in C */
		}
		if (v > limit(minus))
			s_note = "OVERFLOW";
		r = minus ? 0u - (uint32_t)v : (uint32_t)v;
		break;
	case F_AND:  r = a & b;    break;
	case F_OR:   r = a | b;    break;
	case F_XOR:  r = a ^ b;    break;
	case F_NAND: r = ~(a & b); break;
	case F_NOR:  r = ~(a | b); break;
	case F_XNOR: r = ~(a ^ b); break;
	default:
		if (below_0(b)) {
			s_err = "COUNT BELOW 0";
			return;
		}
		r = moved(f, a, b);
		break;
	}
	s_x = r & mask();
	s_y = s_z;                           /* the top stays: Z is copied down */
	s_lift = true;
	s_sized = false;
	if (f < F_ADD)
		s_did = s_hold[f];
}

/* X alone: NOT, or one bit to the left or right */
static void one(int f)
{
	end_typing();
	s_x = f == F_NOT ? ~s_x & mask() : moved(f, s_x, 1);
	s_did = f == F_NOT ? "NOT" : f == F_SHL ? "SHL 1" : "SHR 1";
	s_lift = true;
	s_sized = false;
}

static void clear_all(void)
{
	s_x = s_y = s_z = 0;
	s_typing = s_minus = s_lift = s_sized = false;
	s_err = s_did = s_note = 0;
}

/* X goes, also one being typed; Y and Z come down one level */
static void drop(void)
{
	s_typing = s_minus = s_sized = false;
	s_x = s_y;
	s_y = s_z;
	s_z = 0;
	s_lift = true;
	s_did = "DROP";
}

/* the last digit, then X; false: neither is there */
static bool rub_out(void)
{
	if (s_typing && s_typed >= s_radix[s_base]) {
		s_typed /= s_radix[s_base];
		s_x = (s_minus ? 0u - s_typed : s_typed) & mask();
	} else if (s_typing || s_x) {
		s_typing = s_minus = s_lift = false;
		s_x = 0;
	} else
		return false;
	s_sized = false;
	return true;
}

/* ---------------------------------------------------------------- the settings */

static int32_t settings(void) { return s_base | s_bits << 8 | s_unsigned << 16; }

static void load(void)
{
	int32_t v;

	s_base = HEX;
	s_bits = 32;
	s_unsigned = false;
	s_store = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);
	if (s_store && s_store->size < offsetof(StorageFeature_t, save) + sizeof s_store->save)
		s_store = 0;
	if (s_store && s_store->load(KEEP_KEY, &v, sizeof v) == sizeof v) {
		int bits = v >> 8 & 0xFF;

		if (!(v & ~0x13F03) && (bits == 8 || bits == 16 || bits == 32)) {
			s_base = (uint8_t)(v & 3);
			s_bits = (uint8_t)bits;
			s_unsigned = v >> 16;
		}
	}
	s_kept = settings();
}
/* only when they changed: the flash wears, and the system takes one save in 5 s */
static void save(void)
{
	int32_t v = settings();

	if (s_store && v != s_kept && s_store->save(KEEP_KEY, &v, sizeof v) == sizeof v)
		s_kept = v;
	s_keep_ms = gAppsUptimeMs;
}

static void title(void)
{
	char b[8], *o = Put(b, s_name[s_base]);

	*o++ = ' ';
	PutInt(o, s_bits);
	UI_TitleRight(b, COLOR_ACCENT);
}
static void changed(void)
{
	s_keep_ms = gAppsUptimeMs;
	title();
}

static void next_base(void)
{
	end_typing();
	s_base = (s_base + 1) & 3;
	s_star = 0;
	changed();
}

/* a number for the new word; what it was is in s_full */
static uint32_t resized(uint32_t v)
{
	uint32_t r;

	if (!s_unsigned)
		v = (uint32_t)extended(v, s_full.bits);
	r = v & mask();
	if ((s_unsigned ? r : (uint32_t)extended(r, s_bits)) != v)
		s_note = "CUT";
	return r;
}
static void next_size(void)
{
	end_typing();
	if (!s_sized) {
		s_full.x = s_x;
		s_full.y = s_y;
		s_full.z = s_z;
		s_full.bits = s_bits;
		s_sized = true;
	}
	s_bits = s_bits == 8 ? 32 : s_bits / 2;
	s_x = resized(s_full.x);
	s_y = resized(s_full.y);
	s_z = resized(s_full.z);
	Put(PutInt(s_text, s_bits), " BITS");
	s_did = s_text;
	changed();
}

/* ---------------------------------------------------------------- the keys */

static void tap(KEY_Code_t k)
{
	int d = KEY_Digit(k);
	bool seen = s_err != 0, star = s_star == 1;

	s_redraw = true;
	s_err = s_did = s_note = 0;
	if (star)
		s_star = 0;
	if (d >= 0) {
		if (s_star == 2 || star)
			d += d >= 1 && d <= 6 ? 9 : 0;
		if (!star || d > 9)
			digit(d);
		else if (d)
			two(F_NAND + d - 7);
		else
			next_size();
	} else if (k == KEY_EQUALS) {
		if (star) {
			end_typing();
			s_unsigned = !s_unsigned;
			changed();
		} else
			sign();
	} else if (k == KEY_HASH) {
		uint32_t t = s_x;

		end_typing();
		s_x = s_y;
		s_y = t;
		s_lift = true;
		s_sized = false;
	} else if (k == KEY_ACT_EXIT && !seen && !star)   /* after an error or * it only takes that away */
		s_quit = !rub_out();
}
static void held(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	s_redraw = true;
	s_err = s_did = s_note = 0;
	if (s_star == 1)
		s_star = 0;
	if (d == F_NOT)
		one(F_NOT);
	else if (d >= 0)
		two(d);
	else if (k == KEY_EQUALS)
		next_base();
	else if (k == KEY_HASH)
		clear_all();
	else if (k == KEY_ACT_EXIT)
		drop();
}

/* the one that waits is let go, or another key came */
static void settle(void)
{
	KEY_Code_t k = s_pend;

	s_pend = KEY_INVALID;
	if (k != KEY_INVALID)
		tap(k);
}
static void wait_for(KEY_Code_t k)
{
	settle();
	s_pend = k;
	s_pend_ms = gAppsUptimeMs;
}

static void enter(void)
{
	s_keys = (const InputFeature_t *)SYS_Feature(SYS_FEATURE_INPUT, INPUT_FEATURE_REV);
	if (s_keys && s_keys->size < sizeof *s_keys)
		s_keys = 0;
	s_claimed = s_keys && s_keys->claim(INPUT_BIT(KEY_HASH));
	s_hash = true;                       /* down while the app opens: not a press of ours */
	s_pend = s_rep = KEY_INVALID;
	s_tick_ms = gAppsUptimeMs;
	s_quit = false;
	s_star = 0;
	load();
	clear_all();
	s_redraw = true;
}
static void leave(void)
{
	save();
	if (s_claimed)
		s_keys->release(INPUT_BIT(KEY_HASH));
}

static AppsResult_t key(KEY_Code_t k)
{
	bool star;

	if (KEY_Digit(k) >= 0 || k == KEY_EQUALS || k == KEY_HASH || k == KEY_ACT_EXIT) {
		if (s_keys && k != KEY_HASH)
			wait_for(k);
		else {
			settle();
			tap(k);
		}
		return s_quit ? APPS_EXIT : APPS_STAY;
	}
	settle();
	if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		if (k == s_rep)
			return APPS_STAY;
		s_rep = s_keys ? k : KEY_INVALID;
	}
	s_redraw = true;
	s_err = s_did = s_note = 0;
	star = s_star == 1;
	if (star)
		s_star = 0;
	switch (k) {
	case KEY_STAR:                       /* the next key's other job, A to F until the next *, neither */
		if (star)
			s_star = s_base == HEX ? 2 : 0;
		else
			s_star = !s_star;
		break;
	case KEY_ACT_UP:   if (star) one(F_SHL); else two(F_ADD); break;
	case KEY_ACT_DOWN: if (star) one(F_SHR); else two(F_SUB); break;
	case KEY_VM:       two(F_MUL); break;
	case KEY_AB:       two(F_DIV); break;
	case KEY_ACT_MENU:
		end_typing();
		push();
		s_lift = false;                  /* the next number goes over the copy */
		s_sized = false;
		break;
	default:
		break;
	}
	return s_quit ? APPS_EXIT : APPS_STAY;
}

static bool locked(void)
{
	const MenuFeature_t *m = (const MenuFeature_t *)SYS_Feature(SYS_FEATURE_MENU, MENU_FEATURE_REV);

	return m && m->size >= offsetof(MenuFeature_t, keylock) + sizeof m->keylock && m->keylock(-1);
}

static void keys_tick(void)
{
	uint32_t now = gAppsUptimeMs, down;

	if (!s_keys)
		return;
	down = s_keys->down();
	if (now - s_tick_ms > GAP_MS) {      /* something was over the app: what waited is forgotten */
		s_pend = KEY_INVALID;
		s_hash = true;
	}
	s_tick_ms = now;
	if (s_rep != KEY_INVALID && !(down & INPUT_BIT(s_rep)))
		s_rep = KEY_INVALID;
	if (s_claimed) {
		bool h = (down & INPUT_BIT(KEY_HASH)) != 0;

		if (h && !s_hash && !locked())
			wait_for(KEY_HASH);
		s_hash = h;
	}
	if (s_pend == KEY_INVALID)
		return;
	if (!(down & INPUT_BIT(s_pend)))
		settle();
	else if (now - s_pend_ms >= KEY_LONG_MS) {
		KEY_Code_t k = s_pend;

		s_pend = KEY_INVALID;
		held(k);
	}
}

/* ---------------------------------------------------------------- the screen */

#define X_Y      32                      /* the large number */
#define STATUS_Y 51
#define BASES_Y  62                      /* X in the other bases, four rows */
#define LEGEND_Y 96                      /* the keys, four rows */

/* a small line: `left`, and `right` at the right edge */
static void line(int y, const char *left, const char *right, uint16_t color)
{
	char b[22];
	int n = 0, r = 0;

	while (right[r])
		r++;
	while (left[n] && n < 21 - r) {
		b[n] = left[n];
		n++;
	}
	while (n < 21 - r)
		b[n++] = ' ';
	Put(b + n, right);
	UI_PrintPadded(b, 1, (uint8_t)y, color, COLOR_BG, 21);
}

/* v in a base, without zeros in front; its length. o needs 33. */
static int format(char *o, uint32_t v, int base)
{
	char d[32];
	int n = 0, len = 0;

	if (base == DEC && below_0(v)) {
		o[len++] = '-';
		v = size_of(v);
	}
	do
		d[n++] = "0123456789ABCDEF"[v % s_radix[base]];
	while (v /= s_radix[base]);
	while (n)
		o[len++] = d[--n];
	o[len] = 0;
	return len;
}

/* the lowest n bits of v, 16 at most, in fours up to the right edge */
static void bits(int y, uint32_t v, int n)
{
	char b[5];
	int x = 22;

	b[4] = 0;
	for (int i = 15; i >= 0; i--) {
		b[3 - (i & 3)] = i < n ? (char)('0' + (v >> i & 1)) : ' ';
		if (i & 3)
			continue;
		UI_PrintString(b, (uint8_t)x, (uint8_t)y, COLOR_TEXT, COLOR_BG, 1);
		if (i)
			ST7735S_FillRect((uint8_t)(x + 24), (uint8_t)y, 3, 8, COLOR_BG);
		x += 27;
	}
}

/* a level of the stack; binary has room for 16 digits here, a longer one is in hex, with an H */
static void level(int y, const char *name, uint32_t v, uint16_t color)
{
	char b[36];

	if (s_base == BIN && v > 0xFFFF)
		Put(b + format(b, v, HEX), " H");
	else
		format(b, v, s_base);
	line(y, name, b, color);
}

static void draw_x(void)
{
	char b[36], big[11];
	int n, w;

	if (s_typing && s_minus) {           /* also -0, before its digits */
		b[0] = '-';
		n = 1 + format(b + 1, s_typed, DEC);
	} else
		n = format(b, s_x, s_base);
	if (n > 10) {                        /* too long for the large digits */
		if (s_base == BIN && n > 16) {
			ST7735S_FillRect(0, X_Y, 22, 16, COLOR_BG);
			bits(X_Y, s_x >> 16, n - 16);
			bits(X_Y + 8, s_x, 16);
			return;
		}
		ST7735S_FillRect(0, X_Y, LCD_WIDTH, 16, COLOR_BG);
		if (s_base == BIN)
			bits(X_Y + 4, s_x, n);
		else
			UI_PrintString(b, (uint8_t)(127 - 6 * n), X_Y + 4, COLOR_TEXT, COLOR_BG, 1);
		return;
	}
	for (w = 0; w < 10 - n; w++)
		big[w] = ' ';
	Put(big + w, b);
	ST7735S_FillRect(0, X_Y, 7, 16, COLOR_BG);
	UI_PrintString(big, 7, X_Y, COLOR_TEXT, COLOR_BG, 2);
	ST7735S_FillRect(127, X_Y, 1, 16, COLOR_BG);
}

/* X in the three bases that the large number is not in */
static void draw_bases(void)
{
	int y = BASES_Y;

	for (int i = HEX; i <= BIN; i++) {
		char b[36], r[19];
		int n, w;

		if (i == s_base)
			continue;
		UI_PrintString(s_name[i], 1, (uint8_t)y, COLOR_DIM, COLOR_BG, 1);
		if (i == BIN) {
			ST7735S_FillRect(19, (uint8_t)y, 3, 8, COLOR_BG);
			if (s_bits == 32) {
				bits(y, s_x >> 16, 16);
				y += 8;
				ST7735S_FillRect(0, (uint8_t)y, 22, 8, COLOR_BG);
			}
			bits(y, s_x, s_bits < 16 ? s_bits : 16);
		} else {
			n = format(b, s_x, i);
			for (w = 0; w < 18 - n; w++)
				r[w] = ' ';
			Put(r + w, b);
			UI_PrintString(r, 19, (uint8_t)y, COLOR_TEXT, COLOR_BG, 1);
		}
		y += 8;
	}
	if (y < BASES_Y + 32)
		ST7735S_FillRect(0, (uint8_t)y, LCD_WIDTH, (uint8_t)(BASES_Y + 32 - y), COLOR_BG);
}

/* a key and what it does */
static void cell(int x, int row, const char *key, const char *what)
{
	uint8_t y = (uint8_t)(LEGEND_Y + 8 * row);

	x = UI_PrintString(key, (uint8_t)x, y, COLOR_ACCENT, COLOR_BG, 1);
	UI_PrintString(what, (uint8_t)x, y, COLOR_DIM, COLOR_BG, 1);
}
static void legend(void)
{
	char b[2] = { 0, 0 }, c[2] = { 0, 0 };

	ST7735S_FillRect(0, LEGEND_Y, LCD_WIDTH, 32, COLOR_BG);
	if (s_star == 1) {
		cell(1, 0, "", "NOW");
		cell(25, 0, "=", s_unsigned ? "SIGNED" : "UNSIGN");
		if (s_base == HEX)
			cell(79, 0, "*", "A-F ON");
		for (int i = 1; i <= 6 && s_base == HEX; i++) {
			b[0] = (char)('0' + i);
			c[0] = (char)('A' + i - 1);
			cell(1 + 22 * (i - 1), 1, b, c);
		}
		cell(1, 2, "7", "NAND");
		cell(45, 2, "8", "NOR");
		cell(89, 2, "9", "XNOR");
		cell(1, 3, "0", "SIZE");
		cell(45, 3, "UP", "<<1");
		cell(89, 3, "DN", ">>1");
		return;
	}
	cell(1, 0, "", "HOLD");
	cell(28, 0, "=", "BASE");
	cell(61, 0, "#", "CLEAR");
	cell(103, 0, "*", s_star ? "123" : s_base == HEX ? "A-F" : "...");
	for (int i = 1; i <= 10; i++) {
		b[0] = (char)('0' + i % 10);
		cell(1 + 32 * ((i - 1) & 3), 1 + (i - 1) / 4, b, s_hold[i % 10]);
	}
	cell(65, 3, "EXIT", "");
	cell(92, 3, "", "DROP");
}

static void draw(void)
{
	static uint8_t shown;                /* which legend is on the screen */
	uint8_t want = (uint8_t)(1 + s_star + 3 * (s_base == HEX) + 6 * s_unsigned);

	level(13, "Z", s_z, COLOR_DIM);
	level(22, "Y", s_y, COLOR_TEXT);
	draw_x();
	if (s_err)
		line(STATUS_Y, s_err, "", COLOR_TX);
	else
		line(STATUS_Y, s_did ? s_did : "X", s_note ? s_note : s_unsigned ? "UNSIGNED" : "SIGNED", s_note ? COLOR_WARN : COLOR_INFO);
	draw_bases();
	if (shown != want || s_full_screen) {
		s_full_screen = false;
		shown = want;
		legend();
	}
}

static AppsResult_t tick(bool full)
{
	if (full) {
		Clear("CALC HEX", "");
		title();
		ST7735S_FillRect(0, 60, LCD_WIDTH, 1, COLOR_FAINT);
		ST7735S_FillRect(0, 94, LCD_WIDTH, 1, COLOR_FAINT);
		s_full_screen = true;
	}
	keys_tick();
	if (settings() != s_kept && s_pend == KEY_INVALID && gAppsUptimeMs - s_keep_ms >= KEEP_MS)
		save();
	if (full || s_redraw) {
		s_redraw = false;
		draw();
	}
	return s_quit ? APPS_EXIT : APPS_STAY;
}

USER_APP("CALC HEX", enter, key, tick, leave,
         "MENU  ENTER\n"
         "UP  +\n"
         "DOWN  -\n"
         "V/M  X\n"
         "A/B  /\n"
         "=  +/-\n"
         "#  SWAP X Y\n"
         "EXIT  BACK/LEAVE\n"
         "HOLD 1  AND\n"
         "HOLD 2  OR\n"
         "HOLD 3  XOR\n"
         "HOLD 4  NOT\n"
         "HOLD 5  SHL: Y << X\n"
         "HOLD 6  SHR: Y >> X\n"
         "HOLD 7  ASR: SHR, SIGN KEPT\n"
         "HOLD 8  ROL: ROTATE\n"
         "HOLD 9  ROR: ROTATE\n"
         "HOLD 0  MOD\n"
         "HOLD =  HEX DEC OCT BIN\n"
         "HOLD #  CLEAR ALL\n"
         "HOLD EXIT  DROP X\n"
         "* 1-6  A TO F\n"
         "* *  KEEP A-F ON/OFF\n"
         "* 7  NAND\n"
         "* 8  NOR\n"
         "* 9  XNOR\n"
         "* 0  32 16 8 BITS\n"
         "* =  SIGNED OR NOT\n"
         "* UP  X << 1\n"
         "* DOWN  X >> 1");
