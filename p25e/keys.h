// The keys of the apps with -E in their name, the same file in each: kept in the app's own bytes with the wire's volume, put in on the keypad or from the
// app's web page. Before it: cipher.h. The keys lie in the radio's flash
// as they are: who has the radio can read them. Nothing here gives a key out again, to the page or to the screen of the list.
#ifndef KEYS_H
#define KEYS_H
#include "app/appdata.h"
#include "ui/textentry.h"
#ifdef __clang__                                         // not in a hurry: as small as it gets
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)
#endif

#define K_MAX   16u
#define K_KEY   0x3159454Bu                              // "KEY1"
typedef struct { uint8_t alg, spare; uint16_t kid; char name[8]; uint8_t key[32]; } Key_t;
typedef struct { uint8_t wv, n, spare[2]; Key_t k[K_MAX]; } Keys_t;
_Static_assert(sizeof(Key_t) == 44 && sizeof(Keys_t) == 4 + 44 * K_MAX, "the kept bytes changed: another K_KEY");

static Keys_t  *s_kp;                                    // on the heap: an app has little room of its own. 0: no memory, and nothing below may be called
#define s_ks (*s_kp)
#define s_new (s_kp[1].k[0])                             // the one being typed, behind them
void *malloc(size_t n);
void free(void *p);
#define s_wv s_ks.wv
static uint8_t  s_dirty;                                 // saves to do. The radio keeps the last two: after a key goes, both are written over
static uint8_t  s_unkept;                                // 1: this system or the flash does not take them
static bool     s_quit;                                  // EXIT, once they are saved
static uint32_t s_save_at, s_quit_at;

static const uint8_t K_ALG[] = { K_ALGS };
#define K_NOID(alg) (!K_KID_MAX || (!((alg) & 0x80u) && (alg) != CIPH_SCR15))   // a call does not say which of its keys it wants: there is one

static void k_wipe(void *p, unsigned n)
{
	volatile uint8_t *b = p;
	while (n--)
		*b++ = 0;
}

static bool k_load(void)
{
	const StorageFeature_t *st = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);
	uint32_t got;

	s_dirty = 0;
	s_quit = false;
	s_kp = malloc(sizeof *s_kp + 4u + sizeof(Key_t));
	if (!s_kp)
		return false;
	k_wipe(s_kp, sizeof *s_kp + 4u + sizeof(Key_t));
	got = st ? st->load(K_KEY, &s_ks, sizeof s_ks) : 0;
	if (got < 4u || s_ks.n > K_MAX || got < 4u + 44u * s_ks.n)
		k_wipe(&s_ks, sizeof s_ks);
	if (s_ks.wv - 1u >= 9u)
		s_ks.wv = 5;
	s_unkept = st == 0;
	return true;
}

static void k_free(void)
{
	if (s_kp)
		k_wipe(s_kp, sizeof *s_kp + 4u + sizeof(Key_t));
	free(s_kp);
	s_kp = 0;
}

static void k_changed(bool gone)
{
	if (s_dirty < (gone ? 2u : 1u))
		s_dirty = gone ? 2 : 1;
	s_save_at = gAppsUptimeMs;
}

// in the app's tick. The radio takes one save in 5 s, so it is asked again until it does. true: something to draw
static bool k_save(void)
{
	const StorageFeature_t *st;

	if (!s_dirty || (int32_t)(gAppsUptimeMs - s_save_at) < 0)
		return false;
	s_save_at = gAppsUptimeMs + 500u;
	st = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);
	if (!st || (s_ks.n > 5u && (st->rev < 2u || st->capacity() < sizeof s_ks))) {   // five fit in the 256 bytes of an older system
		s_unkept = 1;
		s_dirty = 0;
	} else if (st->save(K_KEY, &s_ks, 4u + 44u * s_ks.n) == 4u + 44u * s_ks.n) {
		s_unkept = 0;
		s_dirty--;
	} else
		return false;
	if (!s_dirty)
		MON_Event("msg", s_unkept ? "unkept" : "saved");
	return true;
}

static int k_find(uint8_t alg, uint16_t kid)
{
	for (unsigned i = 0; i < s_ks.n; i++)
		if (s_ks.k[i].alg == alg && s_ks.k[i].kid == kid)
			return (int)i;
	return -1;
}

static void k_del(unsigned i)
{
	for (; i + 1u < s_ks.n; i++)
		s_ks.k[i] = s_ks.k[i + 1u];
	k_wipe(&s_ks.k[--s_ks.n], sizeof(Key_t));
	k_changed(true);
}

static void k_clear(void)
{
	k_wipe(s_ks.k, sizeof s_ks.k);
	s_ks.n = 0;
	k_changed(true);
}

static bool k_put(const Key_t *k)                        // false: no room. One of the same cipher and ID is replaced
{
	int i = k_find(k->alg, k->kid);
	bool old = i >= 0;

	if (!old) {
		if (s_ks.n >= K_MAX)
			return false;
		i = s_ks.n++;
	}
	s_ks.k[i] = *k;
	k_changed(old);
	return true;
}

static int k_hexd(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static const char *k_hex(const char *s, uint32_t *v, unsigned *digits)
{
	while (*s == ' ')
		s++;
	for (*v = 0, *digits = 0; k_hexd(*s) >= 0; s++, ++*digits)
		*v = *v << 4 | (uint32_t)k_hexd(*s);
	return s;
}

static char *k_puthex(char *o, uint32_t v, unsigned digits)
{
	while (digits--)
		*o++ = "0123456789ABCDEF"[v >> 4u * digits & 15u];
	*o = 0;
	return o;
}

static bool k_good(const Key_t *k)
{
	bool any = false;

	for (unsigned i = 0; i < CIPH_Len(k->alg); i++)
		any |= k->key[i] != 0;
	return any && k->kid <= K_KID_MAX && !(k->alg == CIPH_SCR15 && k->key[0] > 0x7Fu) && !(k->kid && K_NOID(k->alg));
}

// The page's lines (!app k...):  k   the list, "@key NUMBER CIPHER ID NAME" each and "@keys N ROOM saved|saving|unkept", never a key
//   k+ CIPHER ID KEY [NAME]   put one in (cipher and ID in hex)     k- CIPHER ID   take it out     k! all   take all out
static bool k_command(const char *s)
{
	char b[60], *o;
	uint32_t v;
	unsigned n, len;
	Key_t k;

	if (!*s) {
		for (unsigned i = 0; i < s_ks.n; i++) {
			o = PutInt(Put(b, "@key "), (int)i);
			*o++ = ' ';
			o = k_puthex(o, s_ks.k[i].alg, 2);
			*o++ = ' ';
			o = k_puthex(o, s_ks.k[i].kid, 4);
			*o++ = ' ';
			for (unsigned j = 0; j < 8u && s_ks.k[i].name[j]; j++)
				*o++ = s_ks.k[i].name[j];
			*o = 0;
			MON_Line(b);
		}
		o = PutInt(Put(b, "@keys "), (int)s_ks.n);
		o = PutInt(Put(o, " "), (int)K_MAX);
		Put(o, s_dirty ? " saving" : s_unkept ? " unkept" : " saved");
		MON_Line(b);
		return true;
	}
	if (*s == '!') {
		if (s[1] != ' ' || s[2] != 'a' || s[3] != 'l' || s[4] != 'l' || s[5])
			return false;
		k_clear();
		MON_Line("@gone");
		return true;
	}
	if (*s != '+' && *s != '-')
		return false;
	k_wipe(&k, sizeof k);
	bool add = *s == '+';
	s = k_hex(s + 1, &v, &n);
	k.alg = (uint8_t)v;
	len = CIPH_Len(k.alg);
	for (n = n && v <= 255u ? 0u : sizeof K_ALG; n < sizeof K_ALG && K_ALG[n] != k.alg; n++)
		;
	if (n == sizeof K_ALG)                               // not one of this app's
		return false;
	s = k_hex(s, &v, &n);
	if (!n || n > 4u || v > K_KID_MAX)
		return false;
	k.kid = (uint16_t)v;
	if (!add) {
		int i = k_find(k.alg, k.kid);
		if (i < 0 || *s)
			return false;
		k_del((unsigned)i);
		MON_Line("@gone");
		return true;
	}
	while (*s == ' ')
		s++;
	for (n = 0; k_hexd(*s) >= 0 && n < 2u * len; s++, n++)
		k.key[n >> 1] = (uint8_t)(k.key[n >> 1] << 4 | k_hexd(*s));
	if (n == 2u * len && (*s == ' ' || !*s)) {
		while (*s == ' ')
			s++;
		for (n = 0; n < 8u && *s >= ' ' && *s <= '~'; s++)
			k.name[n++] = *s >= 'a' && *s <= 'z' ? (char)(*s - 32) : *s;
		if (k_good(&k)) {
			MON_Line(k_put(&k) ? "@kept" : "@full");
			k_wipe(&k, sizeof k);
			return true;
		}
	}
	k_wipe(&k, sizeof k);
	return false;
}

// ---- the call's encryption, as the app's decoder finds it ----
enum { SEAL_UNKNOWN, SEAL_CLEAR, SEAL_KEY, SEAL_NOKEY };
static uint8_t  s_seal, s_alg, *s_ksb;                   // s_ksb: the key stream made last, CIPH_BYTES
static uint16_t s_kid;
static bool     s_stream_ok, s_seal_said;

static void seal_reset(void)
{
	s_seal = SEAL_UNKNOWN;
	s_alg = 0;
	s_kid = 0;
	s_stream_ok = false;
}

static void seal_is(uint8_t alg, uint16_t kid)           // CIPH_CLEAR: not encrypted
{
	uint8_t was = s_seal;

	if (alg == CIPH_CLEAR) {
		kid = 0;
		s_seal = SEAL_CLEAR;
	} else
		s_seal = s_kp && k_find(alg, kid) >= 0 ? SEAL_KEY : SEAL_NOKEY;
	if (s_seal != was || alg != s_alg || kid != s_kid) {
		s_seal_said = false;                             // tell the page
		if (alg != s_alg || kid != s_kid || s_seal != SEAL_KEY)
			s_stream_ok = false;
	}
	s_alg = alg;
	s_kid = kid;
}

static void seal_stream(const uint8_t mi[9])             // the key stream from the call's key and its indicator
{
	uint8_t room[CIPH_ROOM] __attribute__((aligned(4)));
	int i = s_seal == SEAL_KEY ? k_find(s_alg, s_kid) : -1;

	if (!s_ksb)
		s_ksb = malloc(CIPH_BYTES);
	s_stream_ok = i >= 0 && s_ksb && CIPH_Stream(s_alg, s_ks.k[i].key, mi, s_ksb, room);
	k_wipe(room, sizeof room);
}

static void seal_free(void)                              // on leaving: nothing of the keys stays behind
{
	if (s_ksb)
		k_wipe(s_ksb, CIPH_BYTES);
	free(s_ksb);
	s_ksb = 0;
	k_free();
}

static char *seal_text(char *o)                          // "AES-256 1A2B NO KEY"
{
	const char *n = CIPH_Name(s_alg);

	if (s_seal == SEAL_UNKNOWN)
		return o;
	if (n)
		o = Put(o, n);
	else
		o = k_puthex(Put(o, "TYPE "), s_alg, 2);
	if (s_seal == SEAL_CLEAR)
		return o;
	if (!K_NOID(s_alg)) {
		*o++ = ' ';
		o = k_puthex(o, s_kid, 4);
	}
	return Put(o, s_seal == SEAL_KEY ? " KEY" : " NO KEY");
}

static void seal_say(bool ask)                           // to the page: @e as an answer, or by itself when it changes
{
	static const char *const ST[] = { "unknown", "clear", "key", "nokey" };
	char b[48], *o;

	if (!ask && s_seal_said)
		return;
	s_seal_said = true;
	o = k_puthex(Put(b, ask ? "@e " : "e "), s_alg, 2);
	*o++ = ' ';
	o = k_puthex(o, s_kid, 4);
	*o++ = ' ';
	Put(o, ST[s_seal]);
	if (ask)
		MON_Line(b);
	else
		MON_Event("msg", b);
}

// ---- on the radio: 0 opens the list ----
enum { KU_OFF, KU_LIST, KU_ALG, KU_ID, KU_KEY };
static uint8_t s_ku, s_ku_at, s_ku_n, s_ku_sure, s_ku_say;   // the screen; the row or the digit; the digits so far; which key asks twice; a word below
static bool    s_ku_f, s_ku_draw;                        // F: 1 to 6 are A to F

static void ku_go(uint8_t ui)
{
	s_ku = ui;
	s_ku_at = s_ku_n = s_ku_sure = s_ku_say = 0;
	s_ku_f = false;
	s_ku_draw = true;
	gTextActive = ui >= KU_ID;                           // the F key to us
	if (ui < KU_ALG)
		k_wipe(&s_new, sizeof s_new);
}

static unsigned ku_digits(void) { return s_ku == KU_ID ? 4u : CIPH_Max(s_new.alg) ? CIPH_Len(s_new.alg) * 2u + 1u : 2u * CIPH_Len(s_new.alg); }   // a number: three digits or five
static unsigned ku_get(unsigned i) { return s_ku == KU_ID ? s_new.kid >> (12u - 4u * i) & 15u : s_new.key[i >> 1] >> (i & 1u ? 0u : 4u) & 15u; }
static void ku_set(unsigned i, unsigned v)
{
	if (s_ku == KU_ID)
		s_new.kid = (uint16_t)((s_new.kid & ~(15u << (12u - 4u * i))) | v << (12u - 4u * i));
	else
		s_new.key[i >> 1] = (uint8_t)(i & 1u ? (s_new.key[i >> 1] & 0xF0u) | v : (s_new.key[i >> 1] & 15u) | v << 4);
}

static void ku_key(KEY_Code_t k)
{
	static const uint8_t DIG[10] = { KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9 };
	int d = -1;

	for (int i = 0; i < 10; i++)
		if (k == DIG[i])
			d = i;
	s_ku_draw = true;
	s_ku_say = 0;
	if (s_ku == KU_LIST) {
		uint8_t sure = s_ku_sure;
		s_ku_sure = 0;
		if (k == KEY_ACT_EXIT)
			ku_go(KU_OFF);
		else if (k == KEY_ACT_MENU) {
			if (s_ks.n < K_MAX)
				ku_go(KU_ALG);
			else
				s_ku_say = 1;
		} else if (k == KEY_UP && s_ku_at)
			s_ku_at--;
		else if (k == KEY_DOWN && s_ku_at + 1u < s_ks.n)
			s_ku_at++;
		else if ((k == KEY_STAR || d == 0) && s_ks.n) {  // twice: this one, or all
			if (sure != (uint8_t)k)
				s_ku_sure = (uint8_t)k;
			else if (d == 0)
				k_clear(), s_ku_at = 0;
			else {
				k_del(s_ku_at);
				if (s_ku_at && s_ku_at >= s_ks.n)
					s_ku_at--;
			}
		}
		return;
	}
	if (k == KEY_ACT_EXIT) {
		ku_go(KU_LIST);
		return;
	}
	if (s_ku == KU_ALG) {
		if (k == KEY_UP && s_ku_at)
			s_ku_at--;
		else if (k == KEY_DOWN && s_ku_at + 1u < sizeof K_ALG)
			s_ku_at++;
		else if (k == KEY_ACT_MENU) {
			uint8_t alg = K_ALG[s_ku_at];
			ku_go(K_NOID(alg) ? KU_KEY : KU_ID);
			s_new.alg = alg;
		}
		return;
	}
	if (k == KEY_HASH)
		s_ku_f = !s_ku_f;
	else if (k == KEY_STAR && s_ku_n)
		ku_set(--s_ku_n, 0);
	else if ((k == KEY_UP || k == KEY_DOWN) && s_ku_n)
		ku_set(s_ku_n - 1u, (ku_get(s_ku_n - 1u) + (k == KEY_UP ? 1u : 15u)) & 15u);
	else if (d >= 0 && s_ku_n < ku_digits()) {
		if (!s_ku_f)
			ku_set(s_ku_n++, (unsigned)d);
		else if (d >= 1 && d <= 6)
			ku_set(s_ku_n++, 9u + (unsigned)d);
	} else if (k == KEY_ACT_MENU) {
		if (s_ku_n < ku_digits() || (s_ku == KU_ID && s_new.kid > K_KID_MAX))
			s_ku_say = 2;
		else if (s_ku == KU_ID)
			ku_go(KU_KEY);
		else if (CIPH_Max(s_new.alg)) {
			uint32_t v = 0;
			for (unsigned i = 0; i < s_ku_n; i++)
				v = v * 10u + ku_get(i) + (ku_get(i) > 9u ? 100000u : 0u);
			if (!v || v > CIPH_Max(s_new.alg))
				s_ku_say = 3;
			else {
				k_wipe(s_new.key, sizeof s_new.key);
				if (CIPH_Len(s_new.alg) > 1u)
					s_new.key[0] = (uint8_t)(v >> 8);
				s_new.key[CIPH_Len(s_new.alg) - 1u] = (uint8_t)v;
				k_put(&s_new);
				ku_go(KU_LIST);
			}
		}
		else if (!k_good(&s_new))
			s_ku_say = 3;
		else {
			k_put(&s_new);
			ku_go(KU_LIST);
		}
	}
}

static void ku_row(const Key_t *k, char *b)              // "AES-256 1A2B NAME"
{
	char *o = Put(b, CIPH_Name(k->alg));

	*o++ = ' ';
	if (!K_NOID(k->alg)) {
		o = k_puthex(o, k->kid, 4);
		*o++ = ' ';
	}
	for (unsigned j = 0; j < 8u && k->name[j]; j++)
		*o++ = k->name[j];
	*o = 0;
}

static void ku_draw(void)
{
	static const char *const SAY[] = { "", "NO ROOM FOR MORE", "NOT ALL THERE YET", "NOT A KEY" };
	char b[40];

	Clear("KEYS", s_dirty ? "SAVING" : s_unkept ? "NOT KEPT" : "");
	if (s_ku == KU_LIST) {
		unsigned top = s_ku_at > 6u ? s_ku_at - 6u : 0u;
		if (!s_ks.n)
			Print(0, "NONE YET", COLOR_DIM);
		for (unsigned i = top; i < s_ks.n && i < top + 7u; i++) {
			ku_row(&s_ks.k[i], b);
			Print((int)(i - top), b, i == s_ku_at ? COLOR_TEXT : COLOR_DIM);
		}
		Print(8, s_ku_sure == KEY_STAR ? "* AGAIN: DELETE" : s_ku_sure ? "0 AGAIN: DELETE ALL" : SAY[s_ku_say], COLOR_WARN);
		Print(9, "MENU ADD *DEL 0ALL", COLOR_DIM);
		return;
	}
	if (s_ku == KU_ALG) {
		Print(0, "WHICH CIPHER", COLOR_DIM);
		for (unsigned i = 0; i < sizeof K_ALG; i++)
			Print((int)i + 1, CIPH_Name(K_ALG[i]), i == s_ku_at ? COLOR_TEXT : COLOR_DIM);
		Print(9, "UP/DOWN, MENU", COLOR_DIM);
		return;
	}
	Print(0, s_ku == KU_ID ? "KEY ID, 4 DIGITS" : CIPH_Max(s_new.alg) ? "A NUMBER, ALL DIGITS" : CIPH_Name(s_new.alg), COLOR_DIM);
	for (unsigned r = 0; r < 4u && r * 16u < ku_digits(); r++) {   // 16 a row in fours
		char *o = b;
		for (unsigned i = r * 16u; i < r * 16u + 16u && i < ku_digits(); i++) {
			*o++ = i < s_ku_n ? "0123456789ABCDEF"[ku_get(i)] : i == s_ku_n ? '_' : '.';
			if (i % 4u == 3u)
				*o++ = ' ';
		}
		*o = 0;
		Print((int)r + 2, b, COLOR_TEXT);
	}
	Print(7, SAY[s_ku_say], COLOR_WARN);
	Print(8, s_ku_f ? "F ON: 1-6 = A-F" : "F: LETTERS A-F", s_ku_f ? COLOR_INFO : COLOR_DIM);
	Print(9, "*BACK  MENU OK", COLOR_DIM);
}

// ---- the input, and the wire's volume: keys 7 and 8, as in the other voice apps (wirevol.h) ----
#include "app/audiolink.h"
#include "bt/bt.h"
#ifndef SYS_FEATURE_RX_AUDIO                             // headers from before RX AUDIO: the wire
#define APP_RxStart WIRE_Start
#define APP_RxInternal() false
#endif
static bool s_wv_internal, s_wv_busy;

// No voice can come: the internal input has the speaker's converter. With Listen on (the web page) it goes to the phone.
// Or to a Bluetooth speaker or headphones, with AUDIO LINK (spare[1] is 0 on a system that does not send the voice there).
static bool wv_speaker(void) { return gBtRaw.links && gBtRaw.spare[1]; }
static bool wv_mute(void) { return s_wv_internal && !AUDIO_On() && !wv_speaker(); }

static void wv_open(void)                                // after wc_open: what it found
{
	s_wv_busy = false;
	s_wv_internal = APP_RxInternal();
}

static bool wv_start(WireTap_t tap)
{
	s_wv_busy = !APP_RxStart(tap);
	if (s_wv_busy) {
		if (gAppMode)
			APP_ModeSay("RX AUDIO BUSY", COLOR_WARN);
		return false;
	}
	s_wv_internal = APP_RxInternal();
	if (s_wv_internal && gAppMode)
		APP_ModeSay(AUDIO_On() ? "VOICE TO THE PHONE" : wv_speaker() ? "VOICE TO BLUETOOTH" : "NO WIRE MOD: NO VOICE", COLOR_WARN);
	return true;
}

static void wv_set(void)                                 // the internal input is weak: always the loudest
{
	uint16_t r = s_wv_internal ? 0xB3BFu : (uint16_t)(s_wv > 5u ? 0xB3AFu + (s_wv - 5u) * 4u : 0xB3B0u - (5u - s_wv) * 0x60u);

	if (BK4819_ReadRegister(0x48) != r)
		BK4819_WriteRegister(0x48, r);
}

static char *wv_line(char *o)                            // the end of the keys' row; on the internal input the row is all this
{
	return s_wv_internal ? Put(o, AUDIO_On() ? "VOICE TO THE PHONE" : wv_speaker() ? "VOICE TO BLUETOOTH" : "VOICE NEEDS WIRE MOD") : PutInt(Put(o, "7/8 IN "), s_wv);
}

static bool wv_key(KEY_Code_t k, bool on)
{
	if ((k != KEY_7 && k != KEY_8) || !s_kp)
		return false;
	if (s_wv_internal)
		return true;
	if (k == KEY_8 ? s_wv < 9u : s_wv > 1u) {
		s_wv += k == KEY_8 ? 1u : 0xFFu;
		k_changed(false);
	}
	if (on)
		wv_set();
	return true;
}
#ifdef __clang__
#pragma clang attribute pop
#endif
#endif
