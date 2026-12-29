// REVERSI: 8 x 8 board against the radio (3 levels) or a friend. 2 4 6 8 move, MENU places a disc.
#include "app/userapp.h"

#define APP_VERSION "1.0"

/* ---- rules ---- */

#define BLACK 1
#define WHITE 2
#define OTHER(c) (3 - (c))

/* Flips of a disc of colour c at sq: how many; do_it turns them and places the disc. 0: not a legal move. */
static int flips(uint8_t *b, int sq, int c, bool do_it)
{
	static const int8_t DX[8] = { -1, 0, 1, -1, 1, -1, 0, 1 };
	static const int8_t DY[8] = { -1, -1, -1, 0, 0, 1, 1, 1 };
	int total = 0;

	if (b[sq])
		return 0;
	for (int d = 0; d < 8; d++) {
		int x = (sq & 7) + DX[d], y = (sq >> 3) + DY[d], n = 0;
		while (x >= 0 && x < 8 && y >= 0 && y < 8 && b[y * 8 + x] == OTHER(c)) {
			x += DX[d];
			y += DY[d];
			n++;
		}
		if (!n || x < 0 || x > 7 || y < 0 || y > 7 || b[y * 8 + x] != c)
			continue;
		total += n;
		if (do_it)
			for (int i = 1; i <= n; i++)
				b[((sq >> 3) + i * DY[d]) * 8 + (sq & 7) + i * DX[d]] = (uint8_t)c;
	}
	if (do_it && total)
		b[sq] = (uint8_t)c;
	return total;
}

static int mobility(uint8_t *b, int c)
{
	int n = 0;
	for (int i = 0; i < 64; i++)
		if (flips(b, i, c, false))
			n++;
	return n;
}

static int discs(const uint8_t *b, int c)
{
	int n = 0;
	for (int i = 0; i < 64; i++)
		if (b[i] == c)
			n++;
	return n;
}

/* ---- the radio's player ----
 * Alpha-beta search with its own stack, a few positions each tick, so the radio never waits for it. */

#define INF        30000
#define WON        10000
#define DEPTH_MAX  8
#define PER_TICK   60          /* positions looked at in one tick */
#define PER_MOVE   24000u      /* then the last finished depth decides */

typedef struct {
	uint8_t b[64];
	int16_t alpha, beta, best;
	uint8_t next, side, depth, moved, passed;
} Node_t;

static Node_t   s_node[DEPTH_MAX + 1];
static int      s_sp;                      /* -1: between two moves of the root */
static int      s_depth, s_max;            /* this round's depth, the last round's */
static int      s_i, s_first, s_move;      /* root: squares tried, where it starts, the one being searched */
static int      s_best, s_bestv, s_done;   /* this round's best and its value; the finished round's best */
static uint32_t s_count;
static bool     s_think;

static int final_score(const uint8_t *b, int c)
{
	int d = discs(b, c) - discs(b, OTHER(c));
	return d > 0 ? WON + d : d < 0 ? -WON + d : 0;
}

static int evaluate(uint8_t *b, int c)
{
	static const int8_t W[16] = {          /* one quarter of the board, mirrored */
		100, -20, 10,  5,
		-20, -40, -2, -2,
		 10,  -2,  5,  1,
		  5,  -2,  1,  1,
	};
	int v = 0, empty = 0;

	for (int i = 0; i < 64; i++) {
		int x = i & 7, y = i >> 3;
		if (!b[i]) {
			empty++;
			continue;
		}
		if (x > 3)
			x = 7 - x;
		if (y > 3)
			y = 7 - y;
		v += b[i] == c ? W[y * 4 + x] : -W[y * 4 + x];
	}
	if (!empty)
		return final_score(b, c);
	return v + 8 * (mobility(b, c) - mobility(b, OTHER(c)));
}

static void take(Node_t *n, int v)         /* a child's value, seen from n's side */
{
	if (v > n->best)
		n->best = (int16_t)v;
	if (v > n->alpha)
		n->alpha = (int16_t)v;
}

static void root_value(int v)
{
	if (v > s_bestv) {
		s_bestv = v;
		s_best = s_move;
	}
}

static void node_new(Node_t *n, int side, int depth, int alpha, int beta)
{
	n->side = (uint8_t)side;
	n->depth = (uint8_t)depth;
	n->alpha = (int16_t)alpha;
	n->beta = (int16_t)beta;
	n->best = -INF;
	n->next = n->moved = n->passed = 0;
}

static void node_done(int v)
{
	if (s_node[s_sp].passed)               /* it was searched for the other side */
		v = -v;
	if (--s_sp < 0)
		root_value(-v);
	else
		take(&s_node[s_sp], -v);
}

static void round_start(int depth)
{
	s_depth = depth;
	s_i = 0;
	s_bestv = -INF;
	s_best = -1;
	s_sp = -1;
}

static void think_start(const uint8_t *b, int level)
{
	int empty = discs(b, 0);

	s_max = level == 0 ? 1 : level == 1 ? 3 : empty <= DEPTH_MAX ? empty : 6;
	s_first = Random(64);
	s_done = -1;
	s_count = 0;
	s_think = true;
	round_start(1);
}

/* One step. true: s_done is the move to play. */
static bool think_step(uint8_t *board, int me, int level)
{
	s_count++;
	if (s_done >= 0 && s_count > PER_MOVE)
		return true;
	if (s_sp < 0) {                        /* the next move of the root */
		while (s_i < 65) {                 /* the last round's best first: it cuts off the most */
			int sq = s_i ? (s_first + s_i - 1) & 63 : s_done;
			bool again = s_i && sq == s_done;
			s_i++;
			if (sq < 0 || again || !flips(board, sq, me, false))
				continue;
			s_move = sq;
			memcpy(s_node[0].b, board, 64);
			flips(s_node[0].b, sq, me, true);
			if (s_depth == 1) {
				int v = -evaluate(s_node[0].b, OTHER(me));
				if (level == 0)
					v += Random(60);       /* EASY: not always the best */
				root_value(v);
			} else {
				node_new(&s_node[0], OTHER(me), s_depth - 1, -INF, s_bestv == -INF ? INF : -s_bestv);
				s_sp = 0;
			}
			return false;
		}
		s_done = s_best;
		if (s_depth >= s_max)
			return true;
		round_start(s_depth + 1);
		return false;
	}

	Node_t *n = &s_node[s_sp];
	if (n->alpha >= n->beta) {
		node_done(n->best);
		return false;
	}
	while (n->next < 64) {
		int sq = n->next++;
		if (!flips(n->b, sq, n->side, false))
			continue;
		n->moved = 1;
		Node_t *child = &s_node[s_sp + 1];
		memcpy(child->b, n->b, 64);
		flips(child->b, sq, n->side, true);
		if (n->depth == 1)
			take(n, -evaluate(child->b, OTHER(n->side)));
		else {
			node_new(child, OTHER(n->side), n->depth - 1, -n->beta, -n->alpha);
			s_sp++;
		}
		return false;
	}
	if (n->moved)
		node_done(n->best);
	else if (!n->passed) {                 /* no move: the other side goes on, in the same node */
		int16_t a = n->alpha;
		n->alpha = (int16_t)-n->beta;
		n->beta = (int16_t)-a;
		n->side = (uint8_t)OTHER(n->side);
		n->passed = 1;
		n->next = 0;
	} else
		node_done(final_score(n->b, n->side));   /* neither can move */
	return false;
}

/* ---- the game ---- */

#define MODES 4                /* EASY, NORMAL, HARD, 2 PLAYERS */
#define TWO   3
#define KEPT  0x52455631u      /* "REV1" */

typedef struct {
	uint8_t board[64];
	uint8_t turn, mode, human, cursor, last;   /* turn 0: over; last 64: none */
} Game_t;

static Game_t   g;
static uint8_t  s_shown[64];               /* what each square shows now */
static uint8_t  s_pass;                    /* the colour that just had to pass */
static bool     s_redraw, s_unsaved;
static uint32_t s_wait, s_confirm, s_save_at;

static const StorageFeature_t *storage(void)
{
	const StorageFeature_t *s = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);
	return s && s->size >= offsetof(StorageFeature_t, save) + sizeof s->save ? s : 0;
}

static void save(void)
{
	const StorageFeature_t *st = storage();

	if (st && s_unsaved && st->save(KEPT, &g, sizeof g) == sizeof g)
		s_unsaved = false;
	s_save_at = gAppsUptimeMs + 5100;
}

static void changed(void)
{
	s_unsaved = true;
	s_redraw = true;
	s_think = false;
	s_wait = gAppsUptimeMs + 600;          /* the radio waits, so your move is seen */
}

static void new_game(void)
{
	memset(g.board, 0, 64);
	g.board[27] = g.board[36] = WHITE;
	g.board[28] = g.board[35] = BLACK;
	g.turn = BLACK;
	g.human = WHITE;                       /* every new game: the radio is black and moves first */
	g.cursor = 19;                         /* D3 */
	g.last = 64;
	s_pass = 0;
	changed();
}

static void play(int sq)
{
	int c = g.turn;

	if (!flips(g.board, sq, c, true)) {
		RADIO_Beep(300, 80);
		return;
	}
	g.last = (uint8_t)sq;
	s_pass = 0;
	if (mobility(g.board, OTHER(c)))
		g.turn = (uint8_t)OTHER(c);
	else if (mobility(g.board, c))
		s_pass = (uint8_t)OTHER(c);
	else
		g.turn = 0;
	RADIO_Beep(g.turn ? 1200 : 1800, g.turn ? 30 : 250);
	changed();
}

static bool radios_turn(void) { return g.turn && g.mode != TWO && g.turn != g.human; }

static void next_legal(int step)
{
	for (int i = 1; i <= 64; i++) {
		int sq = (g.cursor + step * i) & 63;
		if (flips(g.board, sq, g.turn, false)) {
			g.cursor = (uint8_t)sq;
			return;
		}
	}
}

/* ---- screen ---- */

#define CELL 13
#define BX   11
#define BY   12

#define C_BOARD RGB565(0, 120, 64)
#define C_GRID  RGB565(0, 56, 32)
#define C_BLACK RGB565(0, 0, 0)
#define C_WHITE RGB565(255, 255, 255)
#define C_HINT  RGB565(120, 210, 150)
#define C_CUR   RGB565(255, 220, 0)
#define C_LAST  RGB565(230, 40, 40)

static void box(int x, int y, int w, int h, uint16_t c)
{
	ST7735S_FillRect((uint8_t)x, (uint8_t)y, (uint8_t)w, (uint8_t)h, c);
}

static void square(int sq, int what)       /* bits 0-1 disc, 2 hint, 3 cursor, 4 last move */
{
	static const uint8_t ROUND[10] = { 4, 8, 8, 10, 10, 10, 10, 8, 8, 4 };
	int x = BX + 1 + (sq & 7) * CELL, y = BY + 1 + (sq >> 3) * CELL;

	box(x, y, CELL - 1, CELL - 1, C_BOARD);
	if (what & 3)
		for (int r = 0; r < 10; r++)
			box(x + 6 - ROUND[r] / 2, y + 1 + r, ROUND[r], 1, (what & 3) == BLACK ? C_BLACK : C_WHITE);
	if (what & 4)
		box(x + 5, y + 5, 2, 2, C_HINT);
	if (what & 16)
		box(x + 4, y + 4, 4, 4, C_LAST);
	if (what & 8) {
		box(x, y, 12, 2, C_CUR);
		box(x, y + 10, 12, 2, C_CUR);
		box(x, y + 2, 2, 8, C_CUR);
		box(x + 10, y + 2, 2, 8, C_CUR);
	}
}

static void status(void)
{
	static const char *const MODE[MODES] = { "EASY", "NORMAL", "HARD", "2 PLAYER" };
	int bl = discs(g.board, BLACK), wh = discs(g.board, WHITE);
	uint16_t color = COLOR_TEXT;
	char line[24], *o;

	PutInt(Put(PutInt(Put(line, "B"), bl), " W"), wh);
	UI_TitleRight(line, COLOR_ACCENT);

	if (s_confirm) {
		o = Put(line, "0 AGAIN: NEW GAME");
		color = COLOR_WARN;
	} else if (!g.turn) {
		color = COLOR_ACCENT;
		if (bl == wh)
			o = Put(line, "DRAW");
		else if (g.mode == TWO)
			o = Put(line, bl > wh ? "BLACK WINS" : "WHITE WINS");
		else
			o = Put(line, (bl > wh) == (g.human == BLACK) ? "YOU WIN!" : "RADIO WINS");
		Put(o, "  0 NEW");
	} else {
		if (s_pass)
			o = Put(line, s_pass == BLACK ? "B PASSES " : "W PASSES ");
		else if (radios_turn())
			o = Put(line, "THINKING ");
		else if (g.mode == TWO)
			o = Put(line, g.turn == BLACK ? "BLACK " : "WHITE ");
		else
			o = Put(line, g.turn == BLACK ? "YOU:B " : "YOU:W ");
		*o++ = (char)('A' + (g.cursor & 7));
		*o++ = (char)('1' + (g.cursor >> 3));
		*o++ = ' ';
		Put(o, MODE[g.mode]);
	}
	UI_PrintPadded(line, 2, 119, color, COLOR_BG, 21);
}

static void draw(bool full)
{
	if (full) {
		Clear("REVERSI", "");
		box(BX, BY, 8 * CELL + 1, 8 * CELL + 1, C_GRID);
		memset(s_shown, 0xFF, 64);
	}
	for (int i = 0; i < 64; i++) {
		int what = g.board[i];
		if (!what && g.turn && !radios_turn() && flips(g.board, i, g.turn, false))
			what = 4;
		if (i == g.cursor && g.turn)
			what |= 8;
		if (i == g.last)
			what |= 16;
		if (what != s_shown[i]) {
			square(i, what);
			s_shown[i] = (uint8_t)what;
		}
	}
	status();
}

/* ---- the app ---- */

static void enter(void)
{
	const StorageFeature_t *st = storage();

	if (!(st && st->load(KEPT, &g, sizeof g) == sizeof g && g.turn <= WHITE && g.mode < MODES
	      && (g.human == BLACK || g.human == WHITE) && g.cursor < 64 && g.last <= 64)) {
		g.mode = 1;
		new_game();
		s_unsaved = false;
	}
	s_wait = gAppsUptimeMs + 600;
	s_redraw = true;
}

static void leave(void) { save(); }

static AppsResult_t key(KEY_Code_t k)
{
	int x = g.cursor & 7, y = g.cursor >> 3, d = KEY_Digit(k);

	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (d != 0)
		s_confirm = 0;

	if (d == 2)
		y = (y + 7) & 7;
	else if (d == 8)
		y = (y + 1) & 7;
	else if (d == 4)
		x = (x + 7) & 7;
	else if (d == 6)
		x = (x + 1) & 7;
	g.cursor = (uint8_t)(y * 8 + x);

	if (k == KEY_ACT_UP && g.turn)
		next_legal(-1);
	else if (k == KEY_ACT_DOWN && g.turn)
		next_legal(1);
	else if ((k == KEY_ACT_MENU || d == 5) && g.turn && !radios_turn())
		play(g.cursor);
	else if (d == 0) {
		if (!g.turn || s_confirm)
			new_game();
		s_confirm = g.turn && !s_confirm && g.last < 64 ? gAppsUptimeMs + 3000 : 0;
	} else if (k == KEY_ACT_VM) {
		g.mode = (uint8_t)((g.mode + 1) % MODES);
		changed();
	} else if (k == KEY_ACT_AB && g.mode != TWO) {
		g.human = (uint8_t)OTHER(g.human);
		changed();
	}
	s_redraw = true;
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if (s_confirm && gAppsUptimeMs >= s_confirm) {
		s_confirm = 0;
		s_redraw = true;
	}
	if (full || s_redraw) {
		s_redraw = false;
		draw(full);
		return APPS_STAY;
	}
	if (radios_turn() && gAppsUptimeMs >= s_wait) {
		if (!s_think)
			think_start(g.board, g.mode);
		for (int i = 0; i < PER_TICK; i++)
			if (think_step(g.board, g.turn, g.mode)) {
				s_think = false;
				g.cursor = (uint8_t)s_done;
				play(s_done);
				break;
			}
	}
	if (s_unsaved && gAppsUptimeMs >= s_save_at)
		save();
	return APPS_STAY;
}

USER_APP("REVERSI", enter, key, tick, leave,
         "2 8  UP / DOWN\n"
         "4 6  LEFT / RIGHT\n"
         "UP/DN  LEGAL MOVES\n"
         "MENU  PLACE DISC\n"
         "5  PLACE DISC\n"
         "0 X2  NEW GAME\n"
         "V/M  LEVEL, 2 PLAYER\n"
         "A/B  SWAP COLOR\n"
         "EXIT  LEAVE");
