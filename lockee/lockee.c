/* Open-UV5R-Mini: LOCKEE, a radio locked to a few channels, for children, a company or an event: whoever holds it can
 * only step through the channels its owner chose, transmit, turn the volume knob and turn it off and on.
 *
 * It is a home screen (APP_HOME, docs/HOME-APPS.md): set as HOME APP it opens at power-on and never leaves by itself.
 * No VFO, no A/B, no dual watch (an app with the receiver to itself: dual watch waits while it is open), no menu.
 * The owner's PIN (4 digits, MENU on the main screen) opens its settings: the zone, the first and the last channel, a
 * new PIN, and the radio's own menu (leaving that menu comes back here, locked).
 *
 * ZONE: all the memories, or one zone of the table the CPS or Codeplug Studio writes (store/zones.h; read here with the
 * rules of ZONES_Check, as the ZONES app does, and never written). In a zone FIRST CH and LAST CH, and the number below
 * the name, count the zone's filled channels: 1 is its first, whatever memory that is in. Each of the two, the memories
 * and the zone, keeps a range of its own. The zone is known by its name and its place: moved in the table it is found by
 * its name; renamed or taken out, the app says NO ZONE and steps nowhere until the owner picks another: it never opens up
 * to all the memories by itself. The side's own zone (MENU, SCAN, ZONE) is not read and not changed.
 *
 * It guards against fingers, not against someone who knows the radio: EXIT held at power-on starts the normal screen
 * for that run, and the web page and CHIRP can program the radio over the cable as before.
 *
 * Keys: UP / DOWN the next channel in the range (empty memories skipped), PTT transmits on the channel shown, MENU
 * asks for the PIN; the volume is the knob's. The radio's own key lock (* held) works as everywhere: only PTT
 * then. In the settings UP / DOWN choose, digits type a channel, MENU changes, EXIT locks. BELOW NAME: nothing, the
 * channel's number, or LINE 1 and LINE 2, the owner's text typed here as on a phone. The bottom line has our PTT-ID
 * while transmitting and the other station's while it is heard (MenuFeature_t revision 2, a newer system). ABOUT there (the
 * owner's only) says how it behaves, what to do with a forgotten PIN, and its limits. Wrong PIN three times: a
 * minute's wait. The settings lock themselves after a minute alone. */
#include "app/userapp.h"
#include "app/app.h"
#include "app/keys.h"
#include "app/appdata.h"
#include "module/feature.h"
#include "radio/radio.h"
#include "driver/st7735s.h"
#include "ui/helper.h"
#include "ui/screen_apps.h"
#include "ui/textentry.h"
#include "driver/extflash.h"

#define APP_HOME    1
#define APP_VERSION "1.4"
#define APP_AUTHOR  "@michalsiman"
#define APP_SYSTEM  "1.0.26"
#define APP_WARN    "Guards against fingers only: EXIT held at power-on starts the normal screen. Keep the PIN."

#define CHAR_W 6                         /* a letter of UI_PrintString at size 1 */

/* ---- what is kept: the PIN, the range of channels (0-based), what shows below the name, the zone and its range */
#define KEY_REC 0x4C4B4533u              /* "LKE3" */
#define KEY_13  0x4C4B4532u              /* "LKE2", 1.2 and 1.3: Rec_t up to its text, spare where zone is (0) */
#define KEY_OLD 0x4C4B4531u              /* "LKE1", 1.0 and 1.1: the PIN and the range only (Old_t) */
#define TEXT_MAX 21u                     /* a line of the owner's text: a row of the screen */
#define ZNAME_LEN 12u                    /* a zone's name */
#define ZLAST_END (CHANNEL_COUNT - 1u)   /* zlast: up to the zone's last channel, also when the zone grows */
enum { BELOW_NONE, BELOW_NUMBER, BELOW_TEXT, BELOWS };
typedef struct {
	uint8_t  pin[4];                     /* digits */
	uint16_t first, last;                /* memories: the range while no zone is chosen */
	uint8_t  below;                      /* BELOW_*: under the channel's name */
	uint8_t  zone;                       /* 0 all channels, else the zone's place in the table, from 1 */
	char     text[2][TEXT_MAX + 1u];     /* BELOW_TEXT: two lines, centered */
	char     zname[ZNAME_LEN + 1u];      /* the zone's name when it was chosen */
	uint16_t zfirst, zlast;              /* the range in the zone: its filled channels counted from 0; ZLAST_END its end */
} Rec_t;
#define LEN_13 offsetof(Rec_t, zname)
_Static_assert(LEN_13 == 54u, "the start of Rec_t is 1.3's record");
typedef struct {
	uint8_t  pin[4];
	uint16_t first, last;
	uint8_t  spare[2];
} Old_t;

static const StorageFeature_t *s_store;
static Rec_t s_rec;
static bool  s_dirty;

enum { ST_MAIN, ST_PIN, ST_ADMIN, ST_NEWPIN, ST_AGAIN, ST_ABOUT, ST_EDIT, ST_ZONES };
static int      s_st;
static uint8_t  s_in[4], s_in_n;         /* the digits typed */
static uint8_t  s_new[4];                /* a new PIN, until it is typed again */
static uint8_t  s_wrong;                 /* wrong PINs in a row */
static uint32_t s_wait_ms;               /* after three: no PIN until this is 0 */
static uint32_t s_idle_ms;               /* since the last key, in the PIN and the settings */
static uint16_t s_look_ms, s_save_ms;
static bool     s_have;                  /* a PIN was chosen: the app is locked */
static int      s_sel, s_num, s_num_n;   /* the settings' row; a channel number being typed */
static int      s_state = -1;            /* receiving / sending, as drawn */
static bool     s_full, s_draw, s_none;  /* s_none: no channel in the range has anything in it */
static int      s_lo, s_hi;              /* the range as memories: from use_range(); s_hi < s_lo: none */
static uint8_t  s_map[125];              /* in a zone: its filled channels, a bit each */
static int      s_zn;                    /* and how many they are */
static bool     s_gone;                  /* the zone chosen is not in the table any more */
static char     s_big[14], s_small[2][TEXT_MAX + 1u];   /* as drawn */
static TextEntry_t s_te;                 /* ST_EDIT: line s_line of the text, typed into s_ebuf */
static char     s_ebuf[TEXT_MAX + 1u];
static int      s_line;

static void copy(char *d, const char *s, unsigned n)
{
	while (n-- > 1 && *s)
		*d++ = *s++;
	*d = 0;
}

static unsigned len(const char *s)
{
	unsigned n = 0;

	while (s[n])
		n++;
	return n;
}

static bool same(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return *a == *b;
}

/* "007" */
static char *put3(char *o, int v)
{
	o[0] = (char)('0' + v / 100 % 10);
	o[1] = (char)('0' + v / 10 % 10);
	o[2] = (char)('0' + v % 10);
	o[3] = 0;
	return o + 3;
}

/* ---- drawing: each line has a slot that remembers where it was, so a new text clears only what the old one covered */
enum { SLOT_NAME, SLOT_SMALL, SLOT_SMALL2, SLOT_STATE, SLOT_NOTE, SLOT_PTTID, SLOTS };
typedef struct { int x, y, w, h; } Spot_t;
static Spot_t s_old[SLOTS];

static void wipe(const char *title)
{
	ST7735S_FillRect(0, 0, 128, 128, COLOR_BG);
	UI_TitleBar(title, "");
	for (int i = 0; i < SLOTS; i++)
		s_old[i].w = 0;
}

/* centered, as large as the width lets it be (most at most); "" clears the slot */
static void line(const char *t, int y, int most, uint16_t color, int slot)
{
	int n = (int)len(t), size = most, x = 0, w = 0, h = 8;
	Spot_t o = s_old[slot];

	if (n) {
		while (size > 1 && n * CHAR_W * size > 128)
			size--;
		w = n * CHAR_W * size;
		x = (128 - w) / 2;
		h = 8 * size;
	}
	if (o.w && (o.y != y || o.h != h || !n)) {
		ST7735S_FillRect((uint8_t)o.x, (uint8_t)o.y, (uint8_t)o.w, (uint8_t)o.h, COLOR_BG);
		o.w = 0;
	}
	if (n)
		UI_PrintString(t, (uint8_t)x, (uint8_t)y, color, COLOR_BG, (uint8_t)size);
	if (o.w && o.x < x)
		ST7735S_FillRect((uint8_t)o.x, (uint8_t)y, (uint8_t)(x - o.x), (uint8_t)h, COLOR_BG);
	if (o.w && o.x + o.w > x + w)
		ST7735S_FillRect((uint8_t)(x + w), (uint8_t)y, (uint8_t)(o.x + o.w - x - w), (uint8_t)h, COLOR_BG);
	s_old[slot].x = x;
	s_old[slot].y = y;
	s_old[slot].w = w;
	s_old[slot].h = h;
}

/* ---- keeping it */
static void save(void)
{
	s_dirty = !s_store || s_store->save(KEY_REC, &s_rec, sizeof s_rec) != sizeof s_rec;
	if (!s_store)
		s_dirty = false;                 /* an older system: it lasts until the radio is turned off */
}

static bool valid(const uint8_t pin[4], uint16_t first, uint16_t last)
{
	return first <= last && last < CHANNEL_COUNT && pin[0] <= 9 && pin[1] <= 9 && pin[2] <= 9 && pin[3] <= 9;
}

/* a record read: nothing in it out of bounds */
static void tidy(void)
{
	s_rec.text[0][TEXT_MAX] = s_rec.text[1][TEXT_MAX] = 0;
	s_rec.zname[ZNAME_LEN] = 0;
	if (s_rec.below >= BELOWS)
		s_rec.below = BELOW_NUMBER;
	if (s_rec.zfirst > s_rec.zlast || s_rec.zlast > ZLAST_END) {
		s_rec.zfirst = 0;
		s_rec.zlast = ZLAST_END;
	}
}

static bool load(void)
{
	Rec_t r;
	Old_t o;

	if (s_store && s_store->load(KEY_REC, &r, sizeof r) == sizeof r && valid(r.pin, r.first, r.last)) {
		s_rec = r;
		tidy();
		return true;
	}
	memset(&r, 0, sizeof r);             /* 1.2 and 1.3: no zone; kept, and saved the new way */
	if (s_store && s_store->load(KEY_13, &r, LEN_13) == LEN_13 && valid(r.pin, r.first, r.last)) {
		s_rec = r;
		s_rec.zone = 0;
		tidy();
		s_dirty = true;
		return true;
	}
	memset(&s_rec, 0, sizeof s_rec);
	s_rec.below = BELOW_NUMBER;          /* as 1.0 and 1.1 showed it */
	if (s_store && s_store->load(KEY_OLD, &o, sizeof o) == sizeof o && valid(o.pin, o.first, o.last)) {
		memcpy(s_rec.pin, o.pin, sizeof o.pin);   /* an older version's: kept, and saved the new way */
		s_rec.first = o.first;
		s_rec.last = o.last;
		s_dirty = true;
		return true;
	}
	s_rec.first = 0;                     /* PMR446's 16 channels in memories 1 to 16 is the usual case */
	s_rec.last = 15;
	return false;
}

/* ---- the zones: the table at external 0xC000 (store/zones.h), with the rules of ZONES_Check */
#define ZONES_ADDR  0xC000u
#define ZONES_NAMES (ZONES_ADDR + 0x200u)
#define ZONES_BITS  (ZONES_ADDR + 0x400u)
#define ZONES_MAX   24u

static uint16_t crc16(uint16_t crc, const uint8_t *p, unsigned n)
{
	while (n--) {
		crc ^= (uint16_t)(*p++ << 8);
		for (int i = 0; i < 8; i++)
			crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
	}
	return crc;
}

/* 1 to 12 characters 0x20-0x7E, then only 00 */
static bool name_good(const uint8_t *p)
{
	unsigned n = 0;

	while (n < ZNAME_LEN && p[n] >= 0x20 && p[n] <= 0x7E)
		n++;
	if (!n)
		return false;
	for (; n < ZNAME_LEN; n++)
		if (p[n])
			return false;
	return true;
}

/* how many zones there are; 0: no table, or one that fails a check */
static unsigned zones_check(void)
{
	uint8_t b[64];
	uint16_t crc, want;
	unsigned count;

	EXTFLASH_Read(ZONES_ADDR, b, sizeof b);
	count = b[5];
	if (b[0] != 'M' || b[1] != 'M' || b[2] != 'Z' || b[3] != '1' || b[4] != 1 || count > ZONES_MAX || b[6]
	    || (unsigned)(b[8] | b[9] << 8) != CHANNEL_COUNT)
		return 0;
	want = (uint16_t)(b[62] | b[63] << 8);
	crc = crc16(0, b, 62);
	for (unsigned z = 0; z < count; z++) {
		EXTFLASH_Read(ZONES_NAMES + 16u * z, b, 16);
		if (!name_good(b))
			return 0;
		crc = crc16(crc, b, 16);
	}
	for (unsigned at = 0; at < 128u * count; at += sizeof b) {
		EXTFLASH_Read(ZONES_BITS + at, b, sizeof b);
		if ((at & 64u) && ((b[60] & 0x80u) || b[61] || b[62] || b[63]))
			return 0;                    /* past channel 999 */
		crc = crc16(crc, b, sizeof b);
	}
	return crc == want ? count : 0;
}

/* zone z's name (z from 1) */
static void zone_name(unsigned z, char name[ZNAME_LEN + 1u])
{
	EXTFLASH_Read(ZONES_NAMES + 16u * (z - 1u), (uint8_t *)name, ZNAME_LEN);
	name[ZNAME_LEN] = 0;
}

/* zone z's channels (z from 1) that have something in them, into map; how many */
static int zone_map(unsigned z, uint8_t map[125])
{
	int n = 0;

	EXTFLASH_Read(ZONES_BITS + 128u * (z - 1u), map, 125);
	for (unsigned ch = 0; ch < CHANNEL_COUNT; ch++) {
		Channel_t c;
		uint8_t bit = (uint8_t)(1u << (ch & 7u));

		if (!(map[ch >> 3] & bit))
			continue;
		if (CHANNEL_Load((uint16_t)ch, &c))
			n++;
		else
			map[ch >> 3] &= (uint8_t)~bit;
	}
	return n;
}

/* where the owner's zone is now, from 1: at its place, or moved, under its name; 0: gone */
static unsigned zone_find(void)
{
	unsigned count = zones_check();
	char name[ZNAME_LEN + 1u];

	if (s_rec.zone <= count) {
		zone_name(s_rec.zone, name);
		if (same(name, s_rec.zname))
			return s_rec.zone;
	}
	for (unsigned z = 1; z <= count; z++) {
		zone_name(z, name);
		if (same(name, s_rec.zname))
			return z;
	}
	return 0;
}

static bool in_map(int ch) { return s_map[ch >> 3] >> (ch & 7) & 1u; }

/* the zone's filled channel number i (from 0), as a memory; i is below s_zn */
static int zone_at(int i)
{
	int ch = 0;

	while (ch < (int)CHANNEL_COUNT - 1 && (!in_map(ch) || i-- > 0))
		ch++;
	return ch;
}

/* the range as memories, s_lo to s_hi, from what is kept: at the start, and after each change of the zone or the range.
 * The table and the memories are written by programming only, and the radio restarts after it. */
static void use_range(void)
{
	unsigned z;

	s_zn = 0;
	s_gone = false;
	if (!s_rec.zone) {
		s_lo = s_rec.first;
		s_hi = s_rec.last;
		return;
	}
	s_lo = 0;
	s_hi = -1;                           /* none, until the zone is found with a channel in the range */
	if (!(z = zone_find())) {
		s_gone = true;
		return;
	}
	s_rec.zone = (uint8_t)z;
	s_zn = zone_map(z, s_map);
	if ((int)s_rec.zfirst < s_zn) {
		s_lo = zone_at(s_rec.zfirst);
		s_hi = zone_at((int)s_rec.zlast < s_zn ? (int)s_rec.zlast : s_zn - 1);
	}
}

/* a memory's number as the owner counts it, from 1: in a zone, its place among the zone's filled channels */
static int number(int ch)
{
	int n = 1;

	if (!s_rec.zone)
		return ch + 1;
	for (int i = 0; i < ch; i++)
		n += in_map(i);
	return n;
}

/* ---- the channel: always a memory in the range, and in the zone if one is chosen */
static bool in_range(int ch) { return ch >= s_lo && ch <= s_hi && (!s_rec.zone || in_map(ch)); }

/* the next memory with something in it from ch in dir, round the range; false: none */
static bool step(int ch, int dir)
{
	int n = s_hi - s_lo + 1;

	if (!in_range(ch))
		ch = dir > 0 ? s_lo - 1 : s_hi + 1;
	for (int i = 0; i < n; i++) {
		ch += dir;
		if (ch > s_hi)
			ch = s_lo;
		if (ch < s_lo)
			ch = s_hi;
		if (in_range(ch) && APP_TuneChannel(ch))
			return true;
	}
	return false;
}

/* back into the range if anything (the web page, CHIRP, the radio's menu) took it out */
static void hold(void)
{
	if (RADIO_State() == RADIO_TX)
		return;
	if (!APP_ChannelMode())
		APP_SetChannelMode(true);
	if (!APP_ChannelMode() || !in_range(APP_Channel()))
		s_none = !step(-1, 1);
	else
		s_none = false;
}

/* ---- PTT-ID on the bottom line: ours while transmitting, if the radio sends one (app.c ptt_id_start), and the other
 * station's while it is heard, for the system's hang time after (3 to 10 s); else nothing. Ours is sent when the channel asks for it (channel byte 13: bit 0 at the start, bit 1 at the end) and the ANI
 * block lets it (external 0xA000 byte 6, the same bits); the codes are at 0xA180 (start) and 0xA190 (end), 0-15
 * each (0-9, A-D, *, #), 0xFF ends (store/settings.h). Read again every few seconds: the web page or CHIRP can change
 * them. */
#define FLASH_ANI     0xA000u
#define FLASH_UP_CODE 0xA180u
#define FLASH_DN_CODE 0xA190u
static uint8_t  s_ani6, s_code[2][16];
static uint16_t s_id_ms;
static char     s_pttid[22];
#if defined(MENU_FEATURE_REV) && MENU_FEATURE_REV >= 2
static const MenuFeature_t *s_heard;     /* a system that gives the DTMF heard (MenuFeature_t revision 2), or 0 */
#endif

static void read_pttid(void)
{
	uint8_t ani[7];

	EXTFLASH_Read(FLASH_ANI, ani, sizeof ani);
	s_ani6 = ani[6];
	EXTFLASH_Read(FLASH_UP_CODE, s_code[0], sizeof s_code[0]);
	EXTFLASH_Read(FLASH_DN_CODE, s_code[1], sizeof s_code[1]);
}

/* the bottom line: "TX ID 123" while we transmit with a PTT-ID (the start's code, the end's if only that is sent),
 * "RX ID 456" while the DTMF heard lasts, else "" */
static void pttid_text(char *t)
{
	static const char DIGITS[] = "0123456789ABCD*#";
	const Vfo_t *v = APP_Vfo();
	unsigned on = (v ? v->ptt_id : 0u) & s_ani6 & 3u, w = (on & 1u) ? 0u : 1u;
	char *o;

	t[0] = 0;
	if (s_none)
		return;
	if (RADIO_State() == RADIO_TX) {
		if (!on || s_code[w][0] > 15u)
			return;
		o = Put(t, "TX ID ");
		for (unsigned i = 0; i < 14u && s_code[w][i] <= 15u; i++)
			*o++ = DIGITS[s_code[w][i]];
		*o = 0;
		return;
	}
#if defined(MENU_FEATURE_REV) && MENU_FEATURE_REV >= 2
	if (s_heard && s_heard->dtmf) {
		const char *h = s_heard->dtmf();
		if (h && h[0])
			copy(Put(t, "RX ID "), h, 16);
	}
#endif
}

/* ---- the screens */
static const char *const ROWS[] = { "ZONE", "FIRST CH", "LAST CH", "BELOW NAME", "LINE 1", "LINE 2", "CHANGE PIN", "ABOUT",
	"RADIO MENU", "LOCK" };
enum { ROW_ZONE, ROW_FIRST, ROW_LAST, ROW_BELOW, ROW_LINE1, ROW_LINE2, ROW_PIN, ROW_ABOUT, ROW_MENU, ROW_LOCK, NROWS };
static const char *const BELOW[] = { "NONE", "NUMBER", "TEXT" };

/* ABOUT, for the owner only (behind the PIN: it says how to get past the lock): pages of 10 lines, "*" a heading */
static const char *const ABOUT[] = {
	"*HOW IT WORKS",
	"UP/DN: THE CHANNELS",
	" OF THE RANGE ONLY,",
	" EMPTY ONES SKIPPED",
	"BOTH PTT SEND ON THE",
	" CHANNEL SHOWN",
	"NO VFO, A/B, DUAL",
	" WATCH OR MENU",
	"VOLUME: THE KNOB",
	"HOLD *: KEY LOCK",
	"*ZONES",
	"PICK ONE IN SETTINGS:",
	" ONLY ITS CHANNELS",
	"FIRST/LAST CH THEN",
	" COUNT IN THE ZONE:",
	" 1 IS ITS FIRST",
	"NO ZONE: IT IS GONE",
	" OR RENAMED, PICK ONE",
	" AGAIN",
	"",
	"*HOME SCREEN",
	"SET AS HOME APP, IT",
	" OPENS AT POWER-ON",
	"RADIO MENU HERE: THE",
	" RADIO'S OWN, THEN",
	" BACK HERE, LOCKED",
	"TO TURN IT OFF:",
	" SYSTEM, HOME APP,",
	" NORMAL",
	"",
	"*THE PIN",
	"3 WRONG: 1 MIN WAIT",
	"SETTINGS LOCK AFTER",
	" 1 MIN WITH NO KEY",
	"FORGOT IT: HOLD EXIT",
	" AT POWER-ON, SET",
	" HOME APP NORMAL,",
	" DELETE LOCKEE AND",
	" INSTALL IT AGAIN",
	"",
	"*ITS LIMITS",
	"EXIT HELD AT POWER-ON",
	" SKIPS LOCKEE ONCE",
	"CABLE PROGRAMMING",
	" STILL WORKS",
	"KEEP THESE PAGES AND",
	" THE PIN TO YOURSELF",
	"",
	"",
	"",
	"*BELOW THE NAME",
	"NONE, THE CHANNEL'S",
	" NUMBER, OR TEXT:",
	" LINE 1 AND LINE 2,",
	" UP TO 21 CHARACTERS",
	" EACH, CENTERED",
	"TYPED AS ON A PHONE:",
	" # LETTERS/DIGITS,",
	" * DELETES",
	"",
	"*PTT ID",
	"BOTTOM LINE:",
	"TX ID: OURS, WHILE",
	" SENDING, IF THE",
	" CHANNEL SENDS ONE",
	"RX ID: THE OTHER",
	" STATION'S, A FEW",
	" SECONDS AFTER IT",
	" (A NEWER SYSTEM)",
	"SET IT IN CHIRP",
	"*MISTAKES",
	"GITHUB ISSUES:",
	"MICHALSIMAN/",
	" UV-5R-MINI-APPS",
};
#define ABOUT_N    (int)(sizeof ABOUT / sizeof ABOUT[0])
#define ABOUT_PAGES ((ABOUT_N + 9) / 10)
static int s_page;

static void draw_about(void)
{
	static char t[8];
	char *o = APPS_PutInt(t, s_page + 1);

	*o++ = '/';
	APPS_PutInt(o, ABOUT_PAGES);
	UI_TitleBar("ABOUT", t);
	for (int i = 0; i < 10; i++) {
		int n = s_page * 10 + i;
		const char *l = n < ABOUT_N ? ABOUT[n] : "";
		Print(i, l[0] == '*' ? l + 1 : l, l[0] == '*' ? COLOR_ACCENT : COLOR_TEXT);
	}
}

/* ---- the list of zones (ST_ZONES): all channels, then each zone with a filled channel in it and how many it has */
#define LIST_ROWS 9
static uint8_t  s_zones, s_zread;        /* how many there are; how many were counted: one a tick when the list opens */
static uint16_t s_count[ZONES_MAX];
static uint8_t  s_row[ZONES_MAX + 1u];   /* the list: 0, then the zones' places */
static int      s_rows, s_zsel, s_ztop;
static int      s_typed;                 /* a 1 or 2 typed, which may become 10 to 24 */
static uint32_t s_typed_at;

static void zones_open(void)
{
	s_zones = (uint8_t)zones_check();
	s_zread = 0;
	s_row[0] = 0;
	s_rows = 1;
	s_zsel = s_ztop = 0;
	s_typed = 0;
	s_st = ST_ZONES;
	s_full = true;
}

static void zones_move(int sel)
{
	s_zsel = sel;
	if (s_zsel < s_ztop)
		s_ztop = s_zsel;
	if (s_zsel >= s_ztop + LIST_ROWS)
		s_ztop = s_zsel - LIST_ROWS + 1;
}

static void zones_go(int zone)
{
	for (int i = 0; i < s_rows; i++)
		if (s_row[i] == zone)
			zones_move(i);
}

/* one zone more counted; after the last the list is there, on the zone in use */
static void zones_count(void)
{
	uint8_t map[125];
	int n = zone_map(s_zread + 1u, map);

	s_count[s_zread++] = (uint16_t)n;
	if (n)
		s_row[s_rows++] = s_zread;
	if (s_zread == s_zones) {
		if (!s_gone)
			zones_go(s_rec.zone);
		s_draw = true;
	}
}

/* the row under the cursor chosen: another zone starts with all of its channels, the same one keeps its range */
static void zones_pick(void)
{
	unsigned z = s_row[s_zsel];

	if (z && (z != s_rec.zone || s_gone)) {
		zone_name(z, s_rec.zname);
		s_rec.zfirst = 0;
		s_rec.zlast = ZLAST_END;
	}
	if (z != s_rec.zone || s_gone)
		s_dirty = true;
	s_rec.zone = (uint8_t)z;
	use_range();
	s_st = ST_ADMIN;
	s_full = true;
}

static void zones_key(KEY_Code_t k, int d)
{
	if (k == KEY_ACT_EXIT) {
		s_st = ST_ADMIN;
		s_full = true;
	} else if (s_zread < s_zones)
		return;                          /* still counting */
	else if (d >= 0) {
		if (s_typed) {
			zones_go(s_typed * 10 + d);
			s_typed = 0;
		} else if ((d == 1 || d == 2) && s_row[s_rows - 1] >= d * 10) {
			s_typed = d;
			s_typed_at = gAppsUptimeMs;
		} else
			zones_go(d);
	} else if (k == KEY_ACT_MENU)
		zones_pick();
	else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		s_typed = 0;
		zones_move((s_zsel + (k == KEY_ACT_UP ? s_rows - 1 : 1)) % s_rows);
	}
}

/* "* 03 HILLS         12": the one in use marked, its filled channels at the right */
static void zones_text(char *b, unsigned z)
{
	char *o = b;

	*o++ = z == s_rec.zone && !s_gone ? '*' : ' ';
	*o++ = ' ';
	*o++ = (char)('0' + z / 10u);
	*o++ = (char)('0' + z % 10u);
	*o++ = ' ';
	if (!z) {
		Put(o, "ALL CHANNELS");
		return;
	}
	zone_name(z, o);
	o += len(o);
	while (o < b + 18)
		*o++ = ' ';
	put3(o, s_count[z - 1u]);
	for (int i = 0; i < 2 && o[i] == '0'; i++)
		o[i] = ' ';
}

static void draw_zones(void)
{
	char b[24];

	if (s_zread < s_zones) {
		Print(2, "READING ZONES", COLOR_DIM);
		return;
	}
	for (int r = 0; r < LIST_ROWS; r++) {
		int i = s_ztop + r;

		b[0] = 0;
		if (i < s_rows)
			zones_text(b, s_row[i]);
		UI_PrintPadded(b, 2, (uint8_t)(16 + 11 * r), b[0] == '*' && i != s_zsel ? COLOR_RX : COLOR_TEXT,
		               i == s_zsel ? COLOR_ACCENT : COLOR_BG, 21);   /* the cursor as in the ZONES app */
	}
	if (s_rows == 1) {
		Print(2, s_zones ? "THE ZONES ARE EMPTY" : "NO ZONES IN THE RADIO", COLOR_DIM);
		Print(3, "WRITE THEM WITH THE", COLOR_DIM);
		Print(4, "CPS, CODEPLUG STUDIO", COLOR_DIM);
	}
	if (s_typed)
		Put(PutInt(Put(b, "GO TO "), s_typed), "_");
	Print(9, s_typed ? b : "MENU USE  EXIT BACK", s_typed ? COLOR_TEXT : COLOR_DIM);
}

/* FIRST CH and LAST CH as shown, from 1: in a zone, its own; the last no further than the zone's end */
static int range_no(int row)
{
	int n;

	if (!s_rec.zone)
		return (row == ROW_FIRST ? s_rec.first : s_rec.last) + 1;
	n = (row == ROW_FIRST ? s_rec.zfirst : s_rec.zlast) + 1;
	return row == ROW_LAST && s_zn && n > s_zn ? s_zn : n;
}

static void draw_admin(void)
{
	for (int i = 0; i < NROWS; i++) {
		char v[14] = "";
		uint16_t c = i == s_sel ? COLOR_ACCENT : COLOR_TEXT;
		int y = 17 + i * 10;
		bool warn = (i == s_sel && s_num_n) || (i == ROW_ZONE && s_rec.zone && s_gone);

		if (i == ROW_ZONE)
			copy(v, !s_rec.zone ? "ALL" : s_gone ? "NOT FOUND" : s_rec.zname, sizeof v);
		else if (i == ROW_BELOW)
			copy(v, BELOW[s_rec.below], sizeof v);
		else if (i == ROW_LINE1 || i == ROW_LINE2) {   /* its start: 12 characters, "." if there is more */
			const char *t = s_rec.text[i - ROW_LINE1];
			copy(v, t[0] ? t : "-", 13);
			if (len(t) > 12u)
				v[11] = '.';
		} else if (i == ROW_FIRST || i == ROW_LAST) {
			if (i == s_sel && s_num_n) {         /* the digits typed so far, at the right: "_12" */
				put3(v, s_num);
				for (int k = 0; k < 3 - s_num_n; k++)
					v[k] = '_';
			} else
				put3(v, range_no(i));
		}
		ST7735S_FillRect(0, (uint8_t)(y - 1), 128, 10, i == s_sel ? COLOR_BAR : COLOR_BG);
		UI_PrintString(ROWS[i], 4, (uint8_t)y, c, i == s_sel ? COLOR_BAR : COLOR_BG, 1);
		if (v[0])
			UI_PrintString(v, (uint8_t)(124 - (int)len(v) * CHAR_W), (uint8_t)y, warn ? COLOR_WARN : COLOR_DIM,
			               i == s_sel ? COLOR_BAR : COLOR_BG, 1);
	}
	UI_PrintString("EXIT LOCKS", 34, 118, COLOR_DIM, COLOR_BG, 1);
}

static void draw_pin(void)
{
	char t[8];
	const char *ask = s_st == ST_NEWPIN ? "NEW PIN" : s_st == ST_AGAIN ? "PIN AGAIN" : "PIN";

	for (int i = 0; i < 4; i++)
		t[i] = i < s_in_n ? '*' : '_';
	t[4] = 0;
	line(ask, 30, 2, COLOR_TEXT, SLOT_SMALL);
	if (s_wait_ms) {
		static char w[12];
		char *o = Put(w, "WAIT ");
		o = APPS_PutInt(o, (int)((s_wait_ms + 999u) / 1000u));
		Put(o, " S");
		line(w, 60, 2, COLOR_WARN, SLOT_NAME);
	} else
		line(t, 56, 4, COLOR_ACCENT, SLOT_NAME);
	line(s_st == ST_PIN ? "EXIT BACK" : s_st == ST_NEWPIN ? "4 DIGITS" : "", 104, 1, COLOR_DIM, SLOT_NOTE);
}

/* typing a line: the system's typing service (ui/textentry.h), as on a phone */
static void draw_edit(void)
{
	char t[TEXT_MAX + 2u], m[12];

	TEXT_Line(&s_te, t, TEXT_MAX);
	Print(1, t, COLOR_ACCENT);
	Put(Put(m, "TYPING "), TEXT_ModeName(&s_te));
	Print(3, m, COLOR_DIM);
	Print(6, "# LETTERS/DIGITS", COLOR_TEXT);
	Print(7, "* DELETE", COLOR_TEXT);
	Print(8, "UP/DN  THE LETTER", COLOR_TEXT);
	Print(9, "MENU OK  EXIT CANCEL", COLOR_TEXT);
}

static void edit_end(void)
{
	if (s_st == ST_EDIT)
		TEXT_End();
}

/* the main screen: what to show now; true: it changed */
static bool look(void)
{
	char big[14] = "", small[2][TEXT_MAX + 1u] = { "", "" }, num[4];
	int ch = APP_Channel();

	if (s_none && s_gone) {
		copy(big, "NO ZONE", sizeof big);
		copy(small[0], s_rec.zname, sizeof small[0]);
	} else if (s_none) {
		copy(big, "EMPTY", sizeof big);
		copy(small[0], "NO CHANNEL", sizeof small[0]);
	} else if (ch >= 0) {
		const char *name = APP_ChannelName();

		put3(num, number(ch));
		if (s_rec.below == BELOW_NUMBER)
			Put(Put(small[0], "CH "), num);
		else if (s_rec.below == BELOW_TEXT) {
			copy(small[0], s_rec.text[0], sizeof small[0]);
			copy(small[1], s_rec.text[1], sizeof small[1]);
		}
		if (name && name[0] && name[0] != ' ')
			copy(big, name, sizeof big);
		else
			copy(big, num, sizeof big);
	}
	if (same(big, s_big) && same(small[0], s_small[0]) && same(small[1], s_small[1]))
		return false;
	copy(s_big, big, sizeof s_big);
	copy(s_small[0], small[0], sizeof s_small[0]);
	copy(s_small[1], small[1], sizeof s_small[1]);
	return true;
}

/* the name, and below it the number (size 2) or the owner's two lines (large if they fit), or nothing: then the name
 * a little lower */
static void draw_main(void)
{
	bool text = s_rec.below == BELOW_TEXT && !s_none;
	bool empty = !s_small[0][0] && !s_small[1][0];

	line(s_big, empty ? 40 : text ? 24 : 30, 4, COLOR_TEXT, SLOT_NAME);
	line(s_small[0], text ? 62 : 72, s_none ? 1 : 2, text ? COLOR_TEXT : COLOR_DIM, SLOT_SMALL);
	line(s_small[1], 80, 2, COLOR_TEXT, SLOT_SMALL2);
}

static void to_main(void)
{
	edit_end();
	s_st = ST_MAIN;
	s_in_n = 0;
	s_num_n = 0;
	s_big[0] = s_small[0][0] = s_small[1][0] = 0;
	s_state = -1;
	s_full = true;
	s_look_ms = 500u;                    /* into the range (a new one, perhaps) before anything is shown */
	if (s_dirty)
		save();
}

static void enter(void)
{
	s_store = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);
	read_pttid();
	s_id_ms = 0;
#if defined(MENU_FEATURE_REV) && MENU_FEATURE_REV >= 2
	s_heard = (const MenuFeature_t *)SYS_Feature(SYS_FEATURE_MENU, 2);
#endif
	s_dirty = false;
	s_wrong = 0;
	s_wait_ms = s_idle_ms = 0;
	s_look_ms = 0;
	s_sel = 0;
	s_save_ms = 0;
	s_have = load();
	use_range();
	if (s_have) {
		to_main();
		hold();
	} else {
		s_st = ST_NEWPIN;                /* the first time: the owner chooses a PIN before anything else */
		s_in_n = 0;
		s_full = true;
	}
}

static void leave(void)
{
	edit_end();
	s_st = ST_MAIN;
	if (s_dirty)
		save();
}

static bool pin_ok(void)
{
	for (int i = 0; i < 4; i++)
		if (s_in[i] != s_rec.pin[i])
			return false;
	return true;
}

/* a whole PIN typed */
static void pin_done(void)
{
	s_in_n = 0;
	if (s_st == ST_NEWPIN) {
		for (int i = 0; i < 4; i++)
			s_new[i] = s_in[i];
		s_st = ST_AGAIN;
	} else if (s_st == ST_AGAIN) {
		bool ok = true;
		for (int i = 0; i < 4; i++)
			ok = ok && s_new[i] == s_in[i];
		if (ok) {
			for (int i = 0; i < 4; i++)
				s_rec.pin[i] = s_new[i];
			s_have = true;
			save();
			s_st = ST_ADMIN;
			s_sel = 0;
		} else {
			RADIO_Beep(400, 200);
			s_st = ST_NEWPIN;
		}
	} else if (pin_ok()) {
		s_wrong = 0;
		s_st = ST_ADMIN;
		s_sel = 0;
	} else {
		RADIO_Beep(400, 200);
		if (++s_wrong >= 3) {
			s_wrong = 0;
			s_wait_ms = 60000u;
		}
	}
	s_full = true;
}

/* a channel number typed in the settings (1-based on the screen): a memory's, or in a zone the zone's own */
static void num_set(void)
{
	int ch = s_num - 1;
	uint16_t *first = s_rec.zone ? &s_rec.zfirst : &s_rec.first, *last = s_rec.zone ? &s_rec.zlast : &s_rec.last;

	s_num_n = 0;
	if (ch < 0 || ch >= (s_rec.zone ? s_zn : (int)CHANNEL_COUNT)) {
		RADIO_Beep(400, 120);
		return;
	}
	if (s_sel == ROW_FIRST) {
		*first = (uint16_t)ch;
		if (*last < *first)
			*last = *first;
	} else {
		*last = (uint16_t)ch;
		if (*first > *last)
			*first = *last;
	}
	use_range();
	s_dirty = true;
}

static AppsResult_t admin_key(KEY_Code_t k, int d)
{
	if (d >= 0 && (s_sel == ROW_FIRST || s_sel == ROW_LAST)) {
		s_num = s_num_n ? s_num * 10 + d : d;
		if (++s_num_n == 3)
			num_set();
	} else if (k == KEY_ACT_MENU && s_num_n)
		num_set();
	else if (k == KEY_ACT_EXIT && s_num_n)
		s_num_n = 0;
	else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		s_num_n = 0;
		s_sel = (s_sel + (k == KEY_ACT_UP ? NROWS - 1 : 1)) % NROWS;   /* UP is the row above */
	} else if (k == KEY_ACT_MENU) {
		if (s_sel == ROW_ZONE)
			zones_open();
		else if (s_sel == ROW_BELOW) {
			s_rec.below = (uint8_t)((s_rec.below + 1u) % BELOWS);
			s_dirty = true;
		} else if (s_sel == ROW_LINE1 || s_sel == ROW_LINE2) {
			s_line = s_sel - ROW_LINE1;
			copy(s_ebuf, s_rec.text[s_line], sizeof s_ebuf);
			TEXT_Start(&s_te, s_ebuf, TEXT_MAX, TEXT_FREE);
			s_st = ST_EDIT;
			s_full = true;
		} else if (s_sel == ROW_PIN) {
			s_st = ST_NEWPIN;
			s_in_n = 0;
			s_full = true;
		} else if (s_sel == ROW_ABOUT) {
			s_st = ST_ABOUT;
			s_page = 0;
			s_full = true;
		} else if (s_sel == ROW_MENU) {
			to_main();                   /* coming back from the radio's menu, it is locked */
			return APPS_EXIT;            /* the home app: the radio's menu; opened from APPS: back there */
		} else if (s_sel == ROW_LOCK)
			to_main();
	} else if (k == KEY_ACT_EXIT)
		to_main();
	return APPS_STAY;
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	s_draw = true;
	s_idle_ms = 0;
	switch (s_st) {
	case ST_MAIN:
		if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
			if (!step(APP_Channel(), k == KEY_ACT_UP ? 1 : -1))
				RADIO_Beep(400, 120);
		} else if (k == KEY_ACT_MENU) {
			s_st = ST_PIN;
			s_in_n = 0;
			s_full = true;
		}
		return APPS_STAY;                /* everything else does nothing: no EXIT, no VFO, no A/B */
	case ST_PIN:
	case ST_NEWPIN:
	case ST_AGAIN:
		if (k == KEY_ACT_EXIT) {
			if (s_in_n)
				s_in_n = 0;
			else if (s_st == ST_PIN)
				to_main();
			else if (s_st == ST_AGAIN)
				s_st = ST_NEWPIN;
			else if (s_have)             /* a new PIN given up: the settings again, the old PIN stays */
				s_st = ST_ADMIN, s_full = true;
		} else if (d >= 0 && !s_wait_ms) {
			s_in[s_in_n++] = (uint8_t)d;
			if (s_in_n == 4)
				pin_done();
		}
		return APPS_STAY;
	case ST_EDIT: {
		TextResult_t r = TEXT_Key(&s_te, k, gAppsUptimeMs);
		if (r == TEXT_DONE) {
			copy(s_rec.text[s_line], s_ebuf, sizeof s_rec.text[s_line]);
			s_dirty = true;
		}
		if (r != TEXT_EDITING) {
			s_st = ST_ADMIN;             /* TEXT_Key ended the typing */
			s_full = true;
		}
		return APPS_STAY;
	}
	case ST_ABOUT:
		if (k == KEY_ACT_UP || k == KEY_ACT_DOWN)
			s_page = (s_page + (k == KEY_ACT_UP ? ABOUT_PAGES - 1 : 1)) % ABOUT_PAGES;
		else if (k == KEY_ACT_EXIT || k == KEY_ACT_MENU)
			s_st = ST_ADMIN, s_full = true;
		return APPS_STAY;
	case ST_ZONES:
		zones_key(k, d);
		return APPS_STAY;
	default:
		return admin_key(k, d);
	}
}

static AppsResult_t tick(bool full)
{
	RadioState_t r = RADIO_State();
	int state = r == RADIO_TX ? 2 : r == RADIO_RX_OPEN ? 1 : 0;

	if (s_wait_ms) {
		uint32_t was = s_wait_ms;
		s_wait_ms = s_wait_ms > APP_TICK_MS ? s_wait_ms - APP_TICK_MS : 0;
		if (s_st == ST_PIN && (was + 999u) / 1000u != (s_wait_ms + 999u) / 1000u)
			s_draw = true;
	}
	if (s_st != ST_MAIN && s_have && (s_idle_ms += APP_TICK_MS) >= 60000u)
		to_main();                       /* the PIN or the settings left alone: locked again */
	if (s_dirty && s_st == ST_MAIN && (s_save_ms += APP_TICK_MS) >= 1000u) {
		s_save_ms = 0;
		save();                          /* a save refused (at most one in 5 s): tried again */
	}
	full = full || s_full;
	s_full = false;
	if (s_st == ST_ADMIN) {
		if (full)
			wipe("LOCKEE");
		if (full || s_draw)
			draw_admin();
		s_draw = false;
		return APPS_STAY;
	}
	if (s_st == ST_EDIT) {
		if (full)
			wipe(s_line ? "LINE 2" : "LINE 1");
		if (full || s_draw)
			draw_edit();
		s_draw = false;
		return APPS_STAY;
	}
	if (s_st == ST_ZONES) {
		if (full)
			wipe("ZONE");
		else if (s_zread < s_zones)
			zones_count();               /* from the second tick on: READING ZONES is on the screen */
		if (s_typed && gAppsUptimeMs - s_typed_at > 1500u) {
			zones_go(s_typed);
			s_typed = 0;
			s_draw = true;
		}
		if (full || s_draw)
			draw_zones();
		s_draw = false;
		return APPS_STAY;
	}
	if (s_st == ST_ABOUT) {
		if (full || s_draw) {
			if (full)
				wipe("ABOUT");
			draw_about();
		}
		s_draw = false;
		return APPS_STAY;
	}
	if (s_st != ST_MAIN) {
		if (full)
			wipe("LOCKEE");
		if (full || s_draw)
			draw_pin();
		s_draw = false;
		return APPS_STAY;
	}
	if (full) {
		wipe("");
		s_big[0] = s_small[0][0] = s_small[1][0] = s_pttid[0] = 0;
		s_state = -1;
	}
	s_look_ms = (uint16_t)(s_look_ms + APP_TICK_MS);
	if (full || s_draw || s_look_ms >= 500u) {
		if (s_look_ms >= 500u) {
			s_look_ms = 0;
			hold();
			if ((s_id_ms = (uint16_t)(s_id_ms + 500u)) >= 5000u) {
				s_id_ms = 0;
				read_pttid();
			}
		}
		if (look() || full)
			draw_main();
		s_draw = false;
	}
	if (state != s_state) {
		s_state = state;
		line(state == 2 ? "SENDING" : state == 1 ? "RECEIVING" : "", 100, 2, state == 2 ? COLOR_WARN : COLOR_RX, SLOT_STATE);
	}
	{
		char id[22];
		pttid_text(id);                  /* every tick: the codes come in while it is heard */
		if (!same(id, s_pttid)) {
			copy(s_pttid, id, sizeof s_pttid);
			line(s_pttid, 119, 1, id[0] == 'T' ? COLOR_WARN : COLOR_INFO, SLOT_PTTID);
		}
	}
	return APPS_STAY;
}

static bool own_rx(void) { return true; }          /* dual watch waits, and a call does not cover it */

USER_APP_FULL("LOCKEE", enter, key, tick, leave, false, true,
              "UP/DN  CHANNEL\nPTT  TRANSMIT\nKNOB  VOLUME\nHOLD *  KEY LOCK\nMENU  OWNER PIN\n\nSETTINGS:\nUP/DN  ROW\n0-9  CHANNEL NUMBER\nMENU  CHANGE\nEXIT  LOCK",
              own_rx);
