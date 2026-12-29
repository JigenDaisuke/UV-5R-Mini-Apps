/* CALC RPN: a scientific calculator in reverse Polish notation, with a stack of three levels: X (the lowest, in large
 * digits), Y and Z.
 *
 *   0 to 9      tapped: the digit; held half a second: a function of X (the table s_hold below)
 *   UP DOWN     + and -          V/M A/B     x and /          *    the decimal point
 *   MENU        ENTER            =           +/-, held: DEG or RAD
 *   #           X and Y change places, held: clear everything
 *   EXIT        the last digit, then X, then the app; held: X dropped, Y and Z come down
 *
 *   0 to 9 twice   quickly, and then nothing: that many decimals (FIX); the same again: as many as there are
 *
 * The system gives an app a key when it goes down. A key with a second job waits here (s_pend) until it is let go or has
 * been down for KEY_LONG_MS, which the input feature's down() tells. # is the system's F key in an app, so it is claimed.
 *
 * The compiler (clang for the pi32v2) brings double arithmetic in software and no math library: the square root, the
 * trigonometry and the number formatting are here. Shown to ten digits; double has about sixteen. */
#include "app/userapp.h"

#define APP_VERSION "1.1"
#define APP_SYSTEM  "1.0.22"             /* the input table: keys held */

/* ---------------------------------------------------------------- the mathematics */

#define PI      3.14159265358979323846
#define PI_2    1.57079632679489661923
#define PI_6    0.52359877559829887308
#define SQRT3   1.73205080756887729353
#define BIGGEST 1e100                    /* two digits of exponent */
#define LEAST   1e-99

static double mabs(double v) { return v < 0 ? -v : v; }

/* Newton's method; the first guess is half the exponent, within 4 % */
static double msqrt(double v)
{
	union { double d; uint64_t u; } g;

	if (!(v > 0))
		return 0;
	g.d = v;
	g.u = (g.u >> 1) + ((uint64_t)0x1FF80000u << 32);
	for (int i = 0; i < 5; i++)
		g.d = 0.5 * (g.d + v / g.d);
	return g.d;
}

/* sine and cosine of r radians, -PI/4 to PI/4: Taylor's series to r^19 and r^18, below the last bit of a double */
static double sin_part(double r)
{
	double z = r * r, s = 0;

	for (int n = 19; n > 1; n -= 2)
		s = (1.0 + s) * -z / (double)(n * (n - 1));
	return r + r * s;
}
static double cos_part(double r)
{
	double z = r * r, s = 0;

	for (int n = 18; n > 0; n -= 2)
		s = (1.0 + s) * -z / (double)(n * (n - 1));
	return 1.0 + s;
}

/* Both at once. False: so large that the angle's place in the circle is lost. Degrees are brought into one eighth of the
 * circle before they become radians, so SIN 180 and COS 90 are 0 exactly. */
static bool sin_cos(double v, bool rad, double *sn, double *cs)
{
	double r, s, c;
	int32_t q;

	if (rad) {
		if (mabs(v) > 1e6)
			return false;
		q = (int32_t)(v / PI_2 + (v < 0 ? -0.5 : 0.5));
		/* PI/2 in two parts: the first has 33 bits, so q times it is exact */
		r = v - q * 1.57079632673412561417;
		r -= q * 6.07710050650619224932e-11;
		if (q && mabs(r) < 4e-16 * mabs(v))
			r = 0;                       /* a multiple of PI as near as a double can be */
	} else {
		int64_t n;

		if (mabs(v) > 1e12)
			return false;
		n = (int64_t)(v / 90.0 + (v < 0 ? -0.5 : 0.5));
		q = (int32_t)(n & 3);
		r = (v - (double)n * 90.0) * (PI / 180.0);
	}
	s = sin_part(r);
	c = cos_part(r);
	if (q & 1) {
		double t = s;
		s = c;
		c = -t;
	}
	if (q & 2) {
		s = -s;
		c = -c;
	}
	*sn = s;
	*cs = c;
	return true;
}

/* the angle whose tangent is v, in radians: brought below tan(PI/12), then the series */
static double matan(double v)
{
	double a = mabs(v), z, s = 0;
	bool inv = a > 1.0, third;

	if (inv)
		a = 1.0 / a;
	third = a > 0.26794919243112270647;
	if (third)
		a = (a * SQRT3 - 1.0) / (a + SQRT3);
	z = a * a;
	for (int n = 27; n > 1; n -= 2)
		s = z * (1.0 / n - s);
	a -= a * s;
	if (third)
		a += PI_6;
	if (inv)
		a = PI_2 - a;
	return v < 0 ? -a : a;
}

/* 10 to the n, 0 to 127 */
static double ten_to(int n)
{
	double p = 1.0, b = 10.0;

	for (; n; n >>= 1, b *= b)
		if (n & 1)
			p *= b;
	return p;
}
static double scaled(double v, int n) { return n < 0 ? v / ten_to(-n) : v * ten_to(n); }

/* v with `fix` decimals, zeros at the end too; fewer when `width` or a double's digits have no room for them. False: it
 * needs an exponent, being too large, or not 0 and shown as 0 */
static bool fixed(char *o, double v, int width, int fix)
{
	int sign = v < 0, whole = 1, dec;
	uint64_t m;

	v = mabs(v);
	if (v >= 1e10)
		return false;
	while (v >= ten_to(whole))
		whole++;
	for (;; whole++) {                   /* once more when 9.99 became 10.0 */
		if (whole > 10 || sign + whole > width)
			return false;
		dec = width - sign - whole - 1;
		if (dec > fix)
			dec = fix;
		if (dec > 14 - whole)
			dec = 14 - whole;
		if (dec < 0)
			dec = 0;
		/* the next double after v: 1.005 is just under it in a double, and is 1.01 to a person */
		m = (uint64_t)(scaled(v, dec) * (1.0 + 2.220446049250313e-16) + 0.5);
		if (m < (uint64_t)(ten_to(whole + dec) + 0.5))
			break;
	}
	if (!m && v != 0)
		return false;
	if (sign)
		*o++ = '-';
	o += whole + dec + (dec > 0);
	*o = 0;
	for (int i = 0; i < whole + dec; i++, m /= 10) {
		if (dec && i == dec)
			*--o = '.';
		*--o = (char)('0' + (int)(m % 10));
	}
	return true;
}

/* v in at most `width` characters and ten digits: 1234.5678, or 1.2345E-12 when it has to be. fix: the decimals, or -1
 * for as many as there are. o needs width + 1. */
static void format(char *o, double v, int width, int fix)
{
	char d[12];
	uint64_t m;
	int e = 0, digits, last, sign = v < 0, sci, tail;

	if (fix >= 0 && fixed(o, v, width, fix))
		return;
	if (v == 0) {
		Put(o, "0");
		return;
	}
	v = mabs(v);
	for (int b = 64; b; b >>= 1) {       /* the exponent: 1 <= v / 10^e < 10 */
		if (v >= ten_to(e + b))
			e += b;
	}
	if (v < 1.0) {
		int n = 0;
		for (int b = 64; b; b >>= 1)
			if (v * ten_to(n + b) < 10.0)
				n += b;
		e = -n;
	}
	for (;;) {
		sci = fix >= 0 || e < -3 || e > 9 || e + 1 + sign > width;
		if (sci) {
			tail = (e < 0) + (mabs(e) >= 10 ? 2 : 1) + 1;     /* E-12 */
			digits = width - sign - tail - 1;
		} else if (e < 0)
			digits = width - sign - 1 + e;                    /* 0.00123 */
		else
			digits = e + 1 >= width - sign - 1 ? e + 1 : width - sign - 1;
		if (digits > 10)
			digits = 10;
		if (fix >= 0 && digits > fix + 1)
			digits = fix + 1;
		m = (uint64_t)(scaled(v, digits - 1 - e) + 0.5);
		if (m < (uint64_t)(ten_to(digits) + 0.5))
			break;
		e++;                             /* 9.99... became 10 */
		v = scaled(1.0, e);
	}
	for (int i = digits; i--; m /= 10)
		d[i] = (char)('0' + (int)(m % 10));
	for (last = digits; fix < 0 && last > 1 && d[last - 1] == '0'; last--)
		;
	if (sign)
		*o++ = '-';
	if (!sci && e < 0) {
		*o++ = '0';
		*o++ = '.';
		for (int i = -1; i > e; i--)
			*o++ = '0';
		for (int i = 0; i < last; i++)
			*o++ = d[i];
	} else {
		int whole = sci ? 1 : e + 1;

		for (int i = 0; i < whole || i < last; i++) {
			if (i == whole)
				*o++ = '.';
			*o++ = i < digits ? d[i] : '0';
		}
		if (sci) {
			*o++ = 'E';
			o = PutInt(o, e);
		}
	}
	*o = 0;
}

/* ---------------------------------------------------------------- the calculator */

#define ENTRY 10                         /* digits typed */
#define TWICE_MS 300u                    /* two taps of a digit, press to press, faster than most people type 55 */
#define ALONE_MS 700u                    /* ... and no key after them */
#define KEEP_KEY 0x314E5052u             /* "RPN1": our record in the app's own flash (app/appdata.h) */
#define KEEP_MS  10000u                  /* a new FIX is written when the app closes, or after this long */
#define GAP_MS 100u                      /* no tick for this long: a call or the help page was over the app */

static double      s_x, s_y, s_z;
static char        s_in[ENTRY + 4];      /* what is being typed, without its sign */
static uint8_t     s_n;
static bool        s_minus, s_lift;      /* its sign; the next number pushes the stack up */
static bool        s_rad;
static const char *s_err;                /* why the last one could not be done, or 0 */
static const char *s_did;                /* the last function */
static bool        s_redraw;
static int8_t      s_fix;                /* the decimals shown, or -1: as many as there are */
static char        s_fix_text[8];
static const StorageFeature_t *s_store;  /* 0: an older system, FIX is not kept */
static int8_t      s_kept;               /* what the flash has */
static uint32_t    s_keep_ms;            /* the last change, or the last try */

static const InputFeature_t *s_keys;     /* 0: an older system, a digit acts at once and there are no functions */
static KEY_Code_t  s_pend;               /* waits: a tap or held */
static uint32_t    s_pend_ms, s_tick_ms;
static KEY_Code_t  s_rep;                /* + or - still down: the system repeats it, a sum doesn't */
static bool        s_hash, s_claimed;
static int8_t      s_two;                /* ... the digit that came twice */
static int8_t      s_first;              /* the digit that began a number with the last key, or -1 */
static uint32_t    s_first_ms;
static bool        s_twice;              /* it came twice: FIX, unless another key follows */
static uint32_t    s_twice_ms;
static struct { double x, y, z; bool lift; } s_was;   /* the stack before that number */
static bool        s_quit;               /* EXIT with nothing left to clear */

enum { F_PI, F_SIN, F_COS, F_TAN, F_ASIN, F_ACOS, F_ATAN, F_SQUARE, F_ROOT, F_INVERSE };
static const char *const s_hold[10] = { "PI", "SIN", "COS", "TAN", "ASIN", "ACOS", "ATAN", "X^2", "SQRT", "1/X" };

static void push(void)
{
	s_z = s_y;
	s_y = s_x;
}

/* X is what is typed */
static void typed(void)
{
	uint64_t v = 0;
	int places = -1;

	for (int i = 0; i < s_n; i++) {
		if (s_in[i] == '.')
			places = 0;
		else {
			v = v * 10u + (uint64_t)(s_in[i] - '0');
			places += places >= 0;
		}
	}
	s_x = places > 0 ? (double)v / ten_to(places) : (double)v;
	if (s_minus)
		s_x = -s_x;
}
static void end_typing(void)
{
	if (s_n)
		s_lift = true;
	s_n = 0;
	s_minus = false;
}

static void digit(char c)
{
	int digits = 0;
	bool dot = false;

	for (int i = 0; i < s_n; i++) {
		dot |= s_in[i] == '.';
		digits += s_in[i] != '.';
	}
	if (c == '.' ? dot : digits >= ENTRY)
		return;
	if (!s_n) {
		s_was.x = s_x;
		s_was.y = s_y;
		s_was.z = s_z;
		s_was.lift = s_lift;
		if (s_lift)
			push();
		if (c == '.')
			s_in[s_n++] = '0';
	} else if (s_n == 1 && s_in[0] == '0' && c != '.')
		s_n = 0;                         /* 05 is 5 */
	s_in[s_n++] = c;
	s_in[s_n] = 0;
	typed();
}

/* the result can be shown; else X stays and the reason is on the screen */
static bool fits(double *r)
{
	if (!(mabs(*r) < BIGGEST)) {
		s_err = "OVERFLOW";
		return false;
	}
	if (mabs(*r) < LEAST)
		*r = 0;
	return true;
}

static void two(char op)
{
	double r = 0;

	end_typing();
	if (op == '+' || op == '-') {
		r = op == '+' ? s_y + s_x : s_y - s_x;
		if (mabs(r) < 1e-14 * mabs(s_y))
			r = 0;                       /* 0.1 + 0.2 - 0.3: only what a double could not hold */
	} else if (op == '*')
		r = s_y * s_x;
	else if (s_x == 0) {
		s_err = "DIVIDE BY 0";
		return;
	} else
		r = s_y / s_x;
	if (!fits(&r))
		return;
	s_x = r;
	s_y = s_z;                           /* the top stays: Z is copied down */
	s_lift = true;
}

static void function(int f)
{
	double v = s_x, r = 0, sn, cs;
	const char *no = 0;

	end_typing();
	switch (f) {
	case F_PI:
		if (s_lift)
			push();
		r = PI;
		break;
	case F_SIN:
	case F_COS:
	case F_TAN:
		if (!sin_cos(v, s_rad, &sn, &cs))
			no = "ANGLE TOO LARGE";
		else if (f == F_SIN)
			r = sn;
		else if (f == F_COS)
			r = cs;
		else if (cs == 0)
			no = "NO TANGENT";
		else
			r = sn / cs;
		break;
	case F_ASIN:
	case F_ACOS:
		if (mabs(v) > 1.0)
			no = "ONLY -1 TO 1";
		else if (f == F_ASIN)
			r = mabs(v) == 1.0 ? v * PI_2 : matan(v / msqrt((1.0 - v) * (1.0 + v)));
		else
			r = v == -1.0 ? PI : 2.0 * matan(msqrt((1.0 - v) / (1.0 + v)));
		break;
	case F_ATAN:
		r = matan(v);
		break;
	case F_SQUARE:
		r = v * v;
		break;
	case F_ROOT:
		if (v < 0)
			no = "ROOT OF MINUS";
		else
			r = msqrt(v);
		break;
	case F_INVERSE:
		if (v == 0)
			no = "DIVIDE BY 0";
		else
			r = 1.0 / v;
		break;
	}
	if (no) {
		s_err = no;
		return;
	}
	if (f >= F_ASIN && f <= F_ATAN && !s_rad)
		r *= 180.0 / PI;
	if (!fits(&r))
		return;
	s_x = r;
	s_lift = true;
	s_did = s_hold[f];
}

static void clear_all(void)
{
	s_x = s_y = s_z = 0;
	s_n = 0;
	s_minus = s_lift = false;
	s_err = s_did = 0;
}

/* X goes, also one being typed; Y and Z come down one level */
static void drop(void)
{
	s_n = 0;
	s_minus = false;
	s_x = s_y;
	s_y = s_z;
	s_z = 0;
	s_lift = true;
	s_did = "DROP";
}

/* the last digit, then X; false: neither is there */
static bool rub_out(void)
{
	if (s_n > 1) {
		s_in[--s_n] = 0;
		typed();
	} else if (s_n || s_x != 0) {
		s_n = 0;
		s_minus = s_lift = false;
		s_x = 0;
	} else
		return false;
	return true;
}

/* ---------------------------------------------------------------- the keys */

static void load_fix(void)
{
	int32_t v;

	s_fix = -1;
	s_store = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);
	if (s_store && s_store->size < offsetof(StorageFeature_t, save) + sizeof s_store->save)
		s_store = 0;
	if (s_store && s_store->load(KEEP_KEY, &v, sizeof v) == sizeof v && v >= 0 && v <= 9)
		s_fix = (int8_t)v;
	s_kept = s_fix;
}
/* only when it changed: the flash wears, and the system takes one save in 5 s */
static void save_fix(void)
{
	int32_t v = s_fix;

	if (s_store && s_fix != s_kept && s_store->save(KEEP_KEY, &v, sizeof v) == sizeof v)
		s_kept = s_fix;
	s_keep_ms = gAppsUptimeMs;
}

static void title(void)
{
	char b[8], *o = b;

	if (s_fix >= 0) {
		*o++ = 'F';
		*o++ = (char)('0' + s_fix);
		*o++ = ' ';
	}
	Put(o, s_rad ? "RAD" : "DEG");
	UI_TitleRight(b, COLOR_ACCENT);
}

/* The digit came twice and nothing after it: it was no number. The stack is what it was before. */
static void fix_tick(void)
{
	if (!s_twice || gAppsUptimeMs - s_twice_ms < ALONE_MS)
		return;
	s_twice = false;
	s_x = s_was.x;
	s_y = s_was.y;
	s_z = s_was.z;
	s_lift = s_was.lift;
	s_n = 0;
	s_minus = false;
	s_fix = s_fix == s_two ? -1 : s_two;
	s_keep_ms = gAppsUptimeMs;
	if (s_fix < 0)
		s_did = "FIX OFF";
	else {
		char *o = Put(s_fix_text, "FIX ");
		PutInt(o, s_fix);
		s_did = s_fix_text;
	}
	title();
	s_redraw = true;
}

static void tap(KEY_Code_t k)
{
	int d = KEY_Digit(k);
	bool seen = s_err != 0;
	bool begins = d >= 0 && !s_n, twice = d >= 0 && d == s_first && s_pend_ms - s_first_ms <= TWICE_MS;

	s_twice = twice;                     /* a third one is a number: 555 */
	s_two = (int8_t)d;
	s_twice_ms = gAppsUptimeMs;
	s_first = begins ? (int8_t)d : -1;
	s_first_ms = s_pend_ms;

	s_redraw = true;
	s_err = s_did = 0;
	if (d >= 0)
		digit((char)('0' + d));
	else if (k == KEY_EQUALS) {
		if (s_n) {
			s_minus = !s_minus;
			typed();
		} else if (s_x != 0) {
			s_x = -s_x;
			s_lift = true;
		}
	} else if (k == KEY_HASH) {
		double t = s_x;

		end_typing();
		s_x = s_y;
		s_y = t;
		s_lift = true;
	} else if (k == KEY_ACT_EXIT && !seen)   /* after an error it only takes the message away */
		s_quit = !rub_out();
}
static void held(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	s_first = -1;
	s_redraw = true;
	s_err = s_did = 0;
	if (d >= 0)
		function(d);
	else if (k == KEY_EQUALS) {
		s_rad = !s_rad;
		title();
	} else if (k == KEY_HASH)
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
	s_twice = false;                     /* more is typed: it was a number */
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
	s_rad = s_quit = s_twice = false;
	s_first = -1;
	load_fix();
	clear_all();
	s_redraw = true;
}
static void leave(void)
{
	save_fix();
	if (s_claimed)
		s_keys->release(INPUT_BIT(KEY_HASH));
}

static AppsResult_t key(KEY_Code_t k)
{
	if (KEY_Digit(k) >= 0 || k == KEY_EQUALS || k == KEY_HASH || k == KEY_ACT_EXIT) {
		if (s_keys && k != KEY_HASH)
			wait_for(k);
		else {
			settle();
			s_pend_ms = gAppsUptimeMs;
			tap(k);
		}
		return s_quit ? APPS_EXIT : APPS_STAY;
	}
	settle();
	s_twice = false;
	s_first = -1;
	if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		if (k == s_rep)
			return APPS_STAY;
		s_rep = s_keys ? k : KEY_INVALID;
	}
	s_redraw = true;
	s_err = s_did = 0;
	switch (k) {
	case KEY_STAR:     digit('.'); break;
	case KEY_ACT_UP:   two('+');   break;
	case KEY_ACT_DOWN: two('-');   break;
	case KEY_VM:       two('*');   break;
	case KEY_AB:       two('/');   break;
	case KEY_ACT_MENU:
		end_typing();
		push();
		s_lift = false;                  /* the next number goes over the copy */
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
		s_twice = false;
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

static void legend(void)
{
	char b[2] = { 0, 0 };

	ST7735S_FillRect(0, 68, LCD_WIDTH, 1, COLOR_FAINT);
	UI_PrintString("HOLD", 1, 71, COLOR_DIM, COLOR_BG, 1);
	UI_PrintString("=", 31, 71, COLOR_ACCENT, COLOR_BG, 1);
	UI_PrintString("DEG/RAD", 39, 71, COLOR_DIM, COLOR_BG, 1);
	UI_PrintString("#", 87, 71, COLOR_ACCENT, COLOR_BG, 1);
	UI_PrintString("CLEAR", 95, 71, COLOR_DIM, COLOR_BG, 1);
	for (int i = 1; i <= 10; i++) {
		int d = i % 10;
		uint8_t x = (uint8_t)(1 + 43 * ((i - 1) % 3)), y = (uint8_t)(79 + 8 * ((i - 1) / 3));

		b[0] = (char)('0' + d);
		UI_PrintString(b, x, y, COLOR_ACCENT, COLOR_BG, 1);
		UI_PrintString(s_hold[d], (uint8_t)(x + 8), y, COLOR_DIM, COLOR_BG, 1);
	}
	UI_PrintString("EXIT", 44, 103, COLOR_ACCENT, COLOR_BG, 1);
	UI_PrintString("DROP", 71, 103, COLOR_DIM, COLOR_BG, 1);
	UI_PrintString("=+/- #X<>Y TAP22 FIX2", 1, 111, COLOR_DIM, COLOR_BG, 1);
	UI_PrintString("UP+ DN- V/M* A/B/", 1, 119, COLOR_DIM, COLOR_BG, 1);
}

static void draw(void)
{
	char big[24], all[24], b[11];
	int n = 0, w;

	format(all, s_z, 17, s_fix);
	line(14, "Z", all, COLOR_DIM);
	format(all, s_y, 17, s_fix);
	line(25, "Y", all, COLOR_TEXT);
	if (s_n) {
		Put(s_minus ? Put(big, "-") : big, s_in);
		all[0] = 0;
	} else {
		format(big, s_x, 10, s_fix);
		format(all, s_x, 16, s_fix);
	}
	while (big[n])
		n++;
	if (n > 10) {                        /* a long number being typed */
		ST7735S_FillRect(0, 38, LCD_WIDTH, 16, COLOR_BG);
		UI_PrintString(big, (uint8_t)(127 - 6 * n), 42, COLOR_TEXT, COLOR_BG, 1);
	} else {
		for (w = 0; w < 10 - n; w++)
			b[w] = ' ';
		Put(b + w, big);
		ST7735S_FillRect(0, 38, 7, 16, COLOR_BG);
		UI_PrintString(b, 7, 38, COLOR_TEXT, COLOR_BG, 2);
		for (w = 0; all[w] && all[w] == big[w]; w++)
			;
		if (all[w] == big[w])
			all[0] = 0;                  /* nothing was rounded */
	}
	if (s_err)
		line(57, s_err, "", COLOR_TX);
	else
		line(57, s_did ? s_did : "X", all, COLOR_INFO);
}

static AppsResult_t tick(bool full)
{
	if (full) {
		Clear("CALC RPN", "");
		title();
		legend();
	}
	keys_tick();
	fix_tick();
	if (s_fix != s_kept && s_pend == KEY_INVALID && gAppsUptimeMs - s_keep_ms >= KEEP_MS)
		save_fix();
	if (full || s_redraw) {
		s_redraw = false;
		draw();
	}
	return s_quit ? APPS_EXIT : APPS_STAY;
}

USER_APP("CALC RPN", enter, key, tick, leave,
         "MENU  ENTER\n"
         "UP  +\n"
         "DOWN  -\n"
         "V/M  X\n"
         "A/B  /\n"
         "*  POINT\n"
         "=  +/-\n"
         "#  SWAP X Y\n"
         "EXIT  BACK/LEAVE\n"
         "0-9 X2  FIX 0-9\n"
         "HOLD 1  SIN\n"
         "HOLD 2  COS\n"
         "HOLD 3  TAN\n"
         "HOLD 4  ASIN\n"
         "HOLD 5  ACOS\n"
         "HOLD 6  ATAN\n"
         "HOLD 7  X^2\n"
         "HOLD 8  SQRT\n"
         "HOLD 9  1/X\n"
         "HOLD 0  PI\n"
         "HOLD =  DEG/RAD\n"
         "HOLD #  CLEAR ALL\n"
         "HOLD EXIT  DROP X\n"
         "THE SAME FIX AGAIN\n"
         "TURNS IT OFF");
