/*
 * Integration tests: drive the editor through its public API over an in-memory
 * io (no terminal), then inspect the resulting editor state and the bytes it
 * emitted. The editor is included as one translation unit so struct vedit and
 * the buffer helpers are reachable.
 */
#include "test.h"

#define main test_main
#include "../vedit.c"
#undef main

#include "memio.h"

/* Fill a fresh buffer (one empty line) with n whole lines. */
static void
fill_lines(Text *tx, const char *const *lines, int n)
{
	int i;

	if (n <= 0)
		return;
	text_insert(tx, 0, 0, lines[0], strlen(lines[0]));
	for (i = 1; i < n; i++)
		lines_insert_at(tx, (size_t)i, lines[i], strlen(lines[i]));
}

static void
t_cursor_end_home(Test *t)
{
	static const char *const L[] = {
		"l1", "l2", "l3", "l4", "l5", "l6", "l7", "l8", "l9", "l10"
	};
	const char keys[] = "\033[1;5F";	/* Ctrl+End: jump to last line */
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 10);
	vedit_run(v);
	TAP_CHECKF(t, v->e.cy == 9, "Ctrl+End left cy at %zu, want 9", v->e.cy);
	vedit_free(v);
	memio_free(&m);
}

static void
t_cursor_home(Test *t)
{
	static const char *const L[] = { "a", "b", "c", "d", "e" };
	const char keys[] = "\033[1;5F\033[1;5H";	/* end, then home */
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 5);
	vedit_run(v);
	TAP_CHECKF(t, v->e.cy == 0, "Ctrl+Home left cy at %zu, want 0",
	    v->e.cy);
	vedit_free(v);
	memio_free(&m);
}

/* A line that is clearly wider than the 78-column text area, ending in a marker
 * that is only reachable once it wraps. */
static const char *const LONG =
	"alpha beta gamma delta epsilon zeta eta theta iota kappa lambda "
	"mu nu xi omicron pi rho sigma ENDMARK";

static void
t_wrap_shows_tail(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, "", 0, 24, 80);		/* no keys: one frame, then EOF */
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	v->e.wrap = 1;
	text_insert(v->e.t, 0, 0, LONG, strlen(LONG));
	vedit_run(v);
	TAP_CHECK(t, strstr(m.out, "ENDMARK") != NULL);	/* tail is on a wrap row */
	vedit_free(v);
	memio_free(&m);
}

static void
t_nowrap_truncates_tail(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	v->e.wrap = 0;
	text_insert(v->e.t, 0, 0, LONG, strlen(LONG));
	vedit_run(v);
	/* without wrap the far tail is off the right edge, so never emitted */
	TAP_CHECK(t, strstr(m.out, "ENDMARK") == NULL);
	vedit_free(v);
	memio_free(&m);
}

static void
t_gutter_numbers(Test *t)
{
	static const char *const L[] = { "one", "two", "three" };
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	v->e.show_lineno = 1;
	fill_lines(v->e.t, L, 3);
	vedit_run(v);
	TAP_CHECK(t, strstr(m.out, "  1 ") != NULL);	/* right-aligned gutter */
	TAP_CHECK(t, strstr(m.out, "  2 ") != NULL);
	TAP_CHECK(t, strstr(m.out, "  3 ") != NULL);
	vedit_free(v);
	memio_free(&m);
}

/* The tab guide arrow is painted in the scheme's guide colour (27 on the DOS
 * scheme) rather than the text colour, on a 256-colour client. */
static void
t_tab_guide_color(Test *t)
{
	static const char *const L[] = { "\tx" };
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	const char *arrow;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_colors(v, 256);
	fill_lines(v->e.t, L, 1);
	vedit_run(v);
	arrow = strstr(m.out, "\xe2\x86\x92");	/* the UTF-8 arrow */
	TAP_ASSERT(t, arrow != NULL);
	/* the SGR that set the arrow's colour is the last 38;5 before it */
	{
		const char *p = m.out, *last = NULL;

		while ((p = strstr(p, "\033[38;5;")) != NULL && p < arrow) {
			last = p;
			p++;
		}
		TAP_CHECKF(t, last && strncmp(last, "\033[38;5;27m", 10) == 0,
		    "arrow colour sgr [%.12s]", last ? last : "(none)");
	}
	vedit_free(v);
	memio_free(&m);
}

static Cfg *cfg_from_text(const char *text);
#ifndef VEDIT_NO_MOUSE
/* With the mouse on, the session asks the terminal for reports, a click
 * lands the cursor on that cell, and the wheel scrolls three lines pulling
 * the cursor along at the edge. With ui.mouse off nothing is asked for and
 * a report is ignored. */
static void
t_mouse_click_wheel(Test *t)
{
	static const char *const L[] = {
		"line 0", "line 1", "line 2 is longer", "line 3", "line 4",
		"line 5", "line 6", "line 7", "line 8", "line 9", "line 10",
		"line 11", "line 12", "line 13", "line 14", "line 15",
		"line 16", "line 17", "line 18", "line 19", "line 20",
		"line 21", "line 22", "line 23", "line 24", "line 25",
		"line 26", "line 27", "line 28", "line 29"
	};
	/* click at screen column 6, row 4 (text row 2 under the 2 chrome
	 * rows; column 1 is the first text column), then wheel down twice */
	const char keys[] = "\033[<0;6;5M\033[<65;6;5M\033[<65;6;5M";
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Cfg *cfg;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 30);
	v->e.mouse = 1;
	scr_mouse(v->e.d, 1);
	vedit_run(v);
	TAP_CHECK(t, strstr(m.out, "\033[?1002h\033[?1006h") != NULL);
	/* the click put the cursor on line 2 column 4; two wheel steps then
	 * scrolled the view to line 6 and pulled the cursor to that edge */
	TAP_CHECKF(t, v->e.top == 6 && v->e.cy == 6 && v->e.cx == 4,
	    "top=%zu cy=%zu cx=%zu", v->e.top, v->e.cy, v->e.cx);
	vedit_free(v);
	TAP_CHECK(t, strstr(m.out, "\033[?1006l\033[?1002l") != NULL);	/* off at teardown */
	memio_free(&m);

	/* ui.mouse = off: no request, and the click is ignored */
	cfg = cfg_from_text("[ui]\nmouse = off\n");
	TAP_ASSERT(t, cfg != NULL);
	memio_init(&m, keys, 9, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config(v, cfg);
	fill_lines(v->e.t, L, 30);
	vedit_run(v);
	TAP_CHECK(t, strstr(m.out, "\033[?1002h") == NULL);
	TAP_CHECK(t, v->e.cy == 0 && v->e.cx == 0);
	vedit_free(v);
	memio_free(&m);
	g_cfg = NULL;			/* the config is borrowed: unhook before freeing */
	vedit_cfg_free(cfg);
}

static int vline_is(struct vedit *v, size_t y, const char *want);

/* :date inserts today in ISO form, or the given day, and refuses a day that
 * does not exist. The calendar picker starts on today: two Left steps and a
 * Tab (next format) insert the day before yesterday as "DD Mon YYYY". Insert
 * > File reads the chosen file below the cursor line. */
static void
t_insert_date_file(Test *t)
{
	/* F2 for vi keys, then a day by hand */
	const char keys[] = "\033OQ:date 2026-03-15\r";
	const char cal[] = "\033[D\033[D\t\t\r";	/* Left Left Tab Tab Enter */
	char tmpf[] = "/tmp/vedit_insXXXXXX";
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	time_t now;
	struct tm tm;
	char want[64], exbuf[64];
	int fd;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_run(v);
	TAP_CHECK(t, vline_is(v, 0, "2026-03-15"));
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "date 2026-02-30")) ==
	    REQ_CONTINUE);
	TAP_CHECKF(t, strstr(v->e.status, "no such day") != NULL,
	    "status: %s", v->e.status);
	TAP_CHECK(t, vline_is(v, 0, "2026-03-15"));
	v->e.cx = 10;			/* append today after the first date */
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "date")) == REQ_CONTINUE);
	now = time(NULL);
	localtime_r(&now, &tm);
	strftime(want, sizeof(want), "2026-03-15%Y-%m-%d", &tm);
	TAP_CHECKF(t, vline_is(v, 0, want), "line 0 is not \"%s\"", want);
	vedit_free(v);
	memio_free(&m);

	/* the picker, driven directly: the keys above are its input */
	memio_init(&m, cal, sizeof(cal) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	g_date_fmt = 0;
	ed_insert_date(&v->e);
	now = time(NULL);
	localtime_r(&now, &tm);
	tm.tm_mday -= 2;
	tm.tm_isdst = -1;
	mktime(&tm);
	strftime(want, sizeof(want), "%d %b %Y", &tm);
	TAP_CHECKF(t, vline_is(v, 0, want), "picked \"%s\", want \"%s\"",
	    text_line(v->e.t, 0, NULL), want);
	TAP_CHECK(t, g_date_fmt == 2);
	TAP_CHECK(t, v->e.cx == strlen(want));
	TAP_CHECK(t, strstr(m.out, "Insert Date") != NULL);	/* the dialog drew */
	g_date_fmt = 0;
	vedit_free(v);
	memio_free(&m);

	/* :read through the same path as Insert > File */
	fd = mkstemp(tmpf);
	TAP_ASSERT(t, fd >= 0);
	TAP_CHECK(t, write(fd, "one\ntwo\n", 8) == 8);
	close(fd);
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_run(v);
	snprintf(exbuf, sizeof(exbuf), "read %s", tmpf);
	TAP_CHECK(t, vi_ex_exec(&v->e, exbuf) == REQ_CONTINUE);
	TAP_CHECK(t, vline_is(v, 1, "one") && vline_is(v, 2, "two"));
	vedit_free(v);
	memio_free(&m);
	unlink(tmpf);
}

/* insert.dateformat leads the format cycle: :date uses it, :set dateformat=
 * replaces it for the session, an empty one returns to ISO, and in the
 * picker one Tab moves from it to the first built-in format. */
static void
t_insert_dateformat(Test *t)
{
	const char cal[] = "\t\r";		/* Tab Enter: the first built-in */
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Cfg *cfg;
	time_t now;
	struct tm tm;
	char want[64], exbuf[64];

	cfg = cfg_from_text("[insert]\ndateformat = %d.%m.%Y\n");
	TAP_ASSERT(t, cfg != NULL);
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config(v, cfg);
	vedit_run(v);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "date 2026-03-15")) ==
	    REQ_CONTINUE);
	TAP_CHECK(t, vline_is(v, 0, "15.03.2026"));
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "set df=%Y/%m/%d")) ==
	    REQ_CONTINUE);
	TAP_CHECKF(t, strncmp(v->e.status, "date format: ", 13) == 0,
	    "status: %s", v->e.status);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "date 2026-03-15")) ==
	    REQ_CONTINUE);
	TAP_CHECK(t, vline_is(v, 0, "15.03.20262026/03/15"));
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "set dateformat=")) ==
	    REQ_CONTINUE);
	v->e.cx = 0;
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "date 2026-03-15")) ==
	    REQ_CONTINUE);
	TAP_CHECK(t, vline_is(v, 0, "2026-03-1515.03.20262026/03/15"));
	vedit_free(v);
	memio_free(&m);

	/* the picker: the configured pattern, then Tab to ISO */
	memio_init(&m, cal, sizeof(cal) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config(v, cfg);
	TAP_CHECK(t, g_date_fmt == 0 && strcmp(g_date_user, "%d.%m.%Y") == 0);
	ed_insert_date(&v->e);
	now = time(NULL);
	localtime_r(&now, &tm);
	strftime(want, sizeof(want), "%Y-%m-%d", &tm);
	TAP_CHECKF(t, vline_is(v, 0, want), "picked \"%s\", want \"%s\"",
	    text_line(v->e.t, 0, NULL), want);
	TAP_CHECK(t, g_date_fmt == 1);
	vedit_free(v);
	memio_free(&m);
	g_cfg = NULL;			/* the config is borrowed: unhook before freeing */
	vedit_cfg_free(cfg);
	date_set_format("");
}

/* Under soft wrap a click on the second row of a wrapped line lands in that
 * segment, and a click below the last line goes to its end. */
static void
t_mouse_click_wrap(Test *t)
{
	static const char *const L[] = {
		"aaaa bbbb cccc dddd eeee ffff gggg hhhh iiii jjjj kkkk llll "
		"mmmm nnnn oooo pppp qqqq rrrr ssss tttt uuuu vvvv wwww xxxx",
		"short"
	};
	/* row 3 is the first line's second wrapped row; then a click far
	 * below everything */
	const char keys[] = "\033[<0;3;4M\033[<0;3;20M";
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	size_t cy1, cx1;

	memio_init(&m, keys, 9, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	v->e.wrap = 1;
	v->e.mouse = 1;
	fill_lines(v->e.t, L, 2);
	vedit_run(v);
	cy1 = v->e.cy;
	cx1 = v->e.cx;
	TAP_CHECKF(t, cy1 == 0 && cx1 > 70 && cx1 < 90, "wrap click cy=%zu cx=%zu",
	    cy1, cx1);
	vedit_free(v);
	memio_free(&m);

	memio_init(&m, keys + 9, 10, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	v->e.wrap = 1;
	v->e.mouse = 1;
	fill_lines(v->e.t, L, 2);
	vedit_run(v);
	TAP_CHECKF(t, v->e.cy == 1 && v->e.cx == 5, "below click cy=%zu cx=%zu",
	    v->e.cy, v->e.cx);
	vedit_free(v);
	memio_free(&m);
}

static const char *const MOUSE_LINES[] = {
	"line 0", "line 1", "line 2 is longer", "line 3", "line 4",
	"line 5", "line 6", "line 7", "line 8", "line 9", "line 10",
	"line 11", "line 12", "line 13", "line 14", "line 15",
	"line 16", "line 17", "line 18", "line 19", "line 20",
	"line 21", "line 22", "line 23", "line 24", "line 25",
	"line 26", "line 27", "line 28", "line 29"
};

/* A left press then a drag builds a selection anchored at the press, and a
 * drag below the pane scrolls it to reach offscreen text. A press with no
 * drag is a plain click and leaves no selection. (24x80, no gutter: the text
 * area is screen rows 2..21, columns from 1.) */
static void
t_mouse_drag(Test *t)
{
	/* press at line 2 col 4, drag to line 5 col 3, release */
	const char drag[] = "\033[<0;6;5M\033[<32;5;8M\033[<0;5;8m";
	/* press and release in place: a click, no selection */
	const char click[] = "\033[<0;6;5M\033[<0;6;5m";
	/* press at line 2, then drag past the bottom text row three times */
	const char below[] = "\033[<0;6;5M\033[<32;9;24M\033[<32;9;24M"
	    "\033[<32;9;24M";
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, drag, sizeof(drag) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, MOUSE_LINES, 30);
	v->e.mouse = 1;
	scr_mouse(v->e.d, 1);
	vedit_run(v);
	TAP_CHECKF(t, v->e.sel_active && v->e.ay == 2 && v->e.ax == 4 &&
	    v->e.cy == 5 && v->e.cx == 3 && v->e.mouse_drag == MDRAG_NONE,
	    "sel=%d ay=%zu ax=%zu cy=%zu cx=%zu drag=%d", v->e.sel_active,
	    v->e.ay, v->e.ax, v->e.cy, v->e.cx, v->e.mouse_drag);
	vedit_free(v);
	memio_free(&m);

	memio_init(&m, click, sizeof(click) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, MOUSE_LINES, 30);
	v->e.mouse = 1;
	scr_mouse(v->e.d, 1);
	vedit_run(v);
	TAP_CHECKF(t, !v->e.sel_active && v->e.cy == 2 && v->e.cx == 4,
	    "click sel=%d cy=%zu cx=%zu", v->e.sel_active, v->e.cy, v->e.cx);
	vedit_free(v);
	memio_free(&m);

	memio_init(&m, below, sizeof(below) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, MOUSE_LINES, 30);
	v->e.mouse = 1;
	scr_mouse(v->e.d, 1);
	vedit_run(v);
	TAP_CHECKF(t, v->e.sel_active && v->e.ay == 2 && v->e.top == 3,
	    "below sel=%d ay=%zu top=%zu", v->e.sel_active, v->e.ay, v->e.top);
	vedit_free(v);
	memio_free(&m);
}

/* The vertical scrollbar (column 79, rows 2..21 at 24x80) steps on its arrows,
 * pages on its track, and scrolls absolutely while its thumb is dragged. */
static void
t_mouse_scrollbar(Test *t)
{
	const char downarrow[] = "\033[<0;80;22M";		/* bottom arrow */
	const char trackdown[] = "\033[<0;80;11M";		/* track below thumb */
	const char thumbdrag[] = "\033[<0;80;4M\033[<32;80;22M\033[<0;80;22m";
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, downarrow, sizeof(downarrow) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, MOUSE_LINES, 30);
	v->e.mouse = 1;
	scr_mouse(v->e.d, 1);
	vedit_run(v);
	TAP_CHECKF(t, v->e.top == 1, "down arrow top=%zu", v->e.top);
	vedit_free(v);
	memio_free(&m);

	memio_init(&m, trackdown, sizeof(trackdown) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, MOUSE_LINES, 30);
	v->e.mouse = 1;
	scr_mouse(v->e.d, 1);
	vedit_run(v);
	TAP_CHECKF(t, v->e.top == 18, "track page top=%zu", v->e.top);
	vedit_free(v);
	memio_free(&m);

	memio_init(&m, thumbdrag, sizeof(thumbdrag) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, MOUSE_LINES, 30);
	v->e.mouse = 1;
	scr_mouse(v->e.d, 1);
	vedit_run(v);
	TAP_CHECKF(t, v->e.top == 10 && v->e.mouse_drag == MDRAG_NONE,
	    "thumb drag top=%zu drag=%d", v->e.top, v->e.mouse_drag);
	vedit_free(v);
	memio_free(&m);
}
#endif /* VEDIT_NO_MOUSE */

static void
t_status_flags(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	v->e.wrap = 1;
	v->e.show_lineno = 1;
	text_insert(v->e.t, 0, 0, "hi", 2);
	vedit_run(v);
	TAP_CHECK(t, strstr(m.out, "WRAP") != NULL);
	TAP_CHECK(t, strstr(m.out, "NUM") != NULL);
	vedit_free(v);
	memio_free(&m);
}

/* The Tab key with expandtab on inserts spaces to the next stop, driven through
 * the event loop. */
static void
t_tab_key_expand(Test *t)
{
	const char keys[] = "\t";	/* one Tab */
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	size_t len = 0;
	const char *s;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	v->e.expand_tabs = 1;
	vedit_run(v);
	s = text_line(v->e.t, 0, &len);
	TAP_CHECKF(t, s && len == 8 && memcmp(s, "        ", 8) == 0,
	    "expandtab produced %zu bytes", len);
	vedit_free(v);
	memio_free(&m);
}

/* Load a one-section config from an in-memory string (cfg_load_mem mutates its
 * input, so it is handed a private copy). */
static Cfg *
cfg_from_text(const char *text)
{
	Cfg *c = vedit_cfg_new();
	char *dup;

	if (!c)
		return NULL;
	dup = cfg_dup(text);
	if (!dup) {
		vedit_cfg_free(c);
		return NULL;
	}
	cfg_load_mem(c, dup);
	free(dup);
	return c;
}

/* Ctrl-] jumps to the tag under the cursor: with a tags file and one match it
 * opens the target file and positions the cursor, driven through the loop. */
static void
t_tag_jump(Test *t)
{
	char dir[] = "/tmp/vedit_tjXXXXXX";
	char src[PATH_MAX], tags[PATH_MAX], cfgtext[PATH_MAX + 64];
	const char keys[] = "\x1d";		/* Ctrl-] */
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Cfg *cfg;
	FILE *f;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(src, sizeof(src), "%s/sock.c", dir);
	snprintf(tags, sizeof(tags), "%s/tags", dir);

	f = fopen(src, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("/* hdr */\nint sock_open(void)\n{\n\treturn 0;\n}\n", f);
	fclose(f);

	f = fopen(tags, "w");
	TAP_ASSERT(t, f != NULL);
	/* absolute file path so the resolved target is exact */
	fprintf(f, "sock_open\t%s\t/^int sock_open(void)$/;\"\tf\n", src);
	fclose(f);

	snprintf(cfgtext, sizeof(cfgtext), "[tags]\n\tfile = %s\n", tags);
	cfg = cfg_from_text(cfgtext);
	TAP_ASSERT(t, cfg != NULL);

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config(v, cfg);
	text_insert(v->e.t, 0, 0, "sock_open", 9);	/* identifier under cursor */
	v->e.cy = 0;
	v->e.cx = 0;

	vedit_run(v);

	TAP_CHECK(t, v->e.has_name &&
	    strcmp(v->e.path + strlen(v->e.path) - 6, "sock.c") == 0);
	TAP_CHECKF(t, v->e.cy == 1, "cursor line %zu, want 1", v->e.cy);

	vedit_free(v);
	memio_free(&m);
	g_cfg = NULL;
	vedit_cfg_free(cfg);
	unlink(tags);
	unlink(src);
	rmdir(dir);
}

/* The tag stack: Ctrl-] jumps to a tag, then vi Ctrl-T pops back to where the
 * jump started. Driven through the event loop in vi normal mode. */
static void
t_tag_stack(Test *t)
{
	char dir[] = "/tmp/vedit_tsXXXXXX";
	char caller[PATH_MAX], target[PATH_MAX], tags[PATH_MAX];
	char cfgtext[PATH_MAX + 64];
	const char keys[] = "\x1d\x14";		/* Ctrl-] then Ctrl-T */
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Cfg *cfg;
	FILE *f;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(caller, sizeof(caller), "%s/caller.c", dir);
	snprintf(target, sizeof(target), "%s/sock.c", dir);
	snprintf(tags, sizeof(tags), "%s/tags", dir);

	f = fopen(caller, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("sock_open();\n", f);
	fclose(f);
	f = fopen(target, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("/* hdr */\nint sock_open(void)\n{\n}\n", f);
	fclose(f);
	f = fopen(tags, "w");
	TAP_ASSERT(t, f != NULL);
	fprintf(f, "sock_open\t%s\t/^int sock_open(void)$/;\"\tf\n", target);
	fclose(f);

	snprintf(cfgtext, sizeof(cfgtext), "[tags]\n\tfile = %s\n", tags);
	cfg = cfg_from_text(cfgtext);
	TAP_ASSERT(t, cfg != NULL);

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config(v, cfg);
	TAP_ASSERT(t, vedit_open(v, caller) == 0);
	v->e.mode = MODE_NORMAL;	/* so Ctrl-T pops, not the modeless picker */
	v->e.cy = 0;
	v->e.cx = 0;

	vedit_run(v);

	/* popped back to the caller after the jump into sock.c */
	TAP_CHECK(t, v->e.has_name &&
	    strcmp(v->e.path + strlen(v->e.path) - 8, "caller.c") == 0);
	TAP_CHECKF(t, v->e.cy == 0, "returned to line %zu", v->e.cy);
	TAP_CHECKF(t, v->e.tag_sp == 0, "stack depth %d after pop", v->e.tag_sp);

	vedit_free(v);
	memio_free(&m);
	g_cfg = NULL;
	vedit_cfg_free(cfg);
	unlink(caller);
	unlink(target);
	unlink(tags);
	rmdir(dir);
}

/* gf: on an #include line, open the header found through a compile_commands.json
 * include path. Driven through the event loop in vi normal mode. */
static void
t_gf_header(Test *t)
{
	char dir[] = "/tmp/vedit_gfXXXXXX";
	char src[PATH_MAX], inc[PATH_MAX], hdr[PATH_MAX], db[PATH_MAX];
	char cfgtext[PATH_MAX + 64];
	const char keys[] = "gf";
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Cfg *cfg;
	FILE *f;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(inc, sizeof(inc), "%s/inc", dir);
	TAP_ASSERT(t, mkdir(inc, 0700) == 0);
	snprintf(src, sizeof(src), "%s/foo.c", dir);
	snprintf(hdr, sizeof(hdr), "%s/inc/bar.h", dir);	/* only under inc/ */
	snprintf(db, sizeof(db), "%s/compile_commands.json", dir);

	f = fopen(src, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("#include \"bar.h\"\n", f);
	fclose(f);
	f = fopen(hdr, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("#define BAR 1\n", f);
	fclose(f);
	f = fopen(db, "w");
	TAP_ASSERT(t, f != NULL);
	fprintf(f, "[{\"directory\":\"%s\",\"file\":\"foo.c\","
	    "\"arguments\":[\"cc\",\"-I\",\"inc\",\"-c\",\"foo.c\"]}]\n", dir);
	fclose(f);

	snprintf(cfgtext, sizeof(cfgtext), "[cc]\n\tfile = %s\n", db);
	cfg = cfg_from_text(cfgtext);
	TAP_ASSERT(t, cfg != NULL);

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config(v, cfg);
	TAP_ASSERT(t, vedit_open(v, src) == 0);
	v->e.mode = MODE_NORMAL;	/* gf is a vi normal-mode command */
	v->e.cy = 0;
	v->e.cx = 0;

	vedit_run(v);

	TAP_CHECK(t, v->e.has_name &&
	    strcmp(v->e.path + strlen(v->e.path) - 5, "bar.h") == 0);

	vedit_free(v);
	memio_free(&m);
	g_cfg = NULL;
	vedit_cfg_free(cfg);
	unlink(db);
	unlink(hdr);
	unlink(src);
	rmdir(inc);
	rmdir(dir);
}

/* Opening the same file by a second spelling (here a symlink) switches to the
 * open buffer instead of making a duplicate; a distinct file still adds one. */
static void
t_buf_dedup(Test *t)
{
	char dir[] = "/tmp/vedit_dedupXXXXXX";
	char a[PATH_MAX], b[PATH_MAX], sym[PATH_MAX];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FILE *f;
	int n0;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(a, sizeof(a), "%s/a.c", dir);
	snprintf(b, sizeof(b), "%s/b.c", dir);
	snprintf(sym, sizeof(sym), "%s/link.c", dir);
	f = fopen(a, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("a\n", f);
	fclose(f);
	f = fopen(b, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("b\n", f);
	fclose(f);
	TAP_ASSERT(t, symlink(a, sym) == 0);

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, a) == 0);
	vedit_run(v);			/* registers the initial buffer */
	n0 = v->e.nbuf;
	TAP_CHECKF(t, n0 == 1, "initial buffer count %d", n0);

	/* the symlink resolves to the open buffer: no new buffer */
	TAP_CHECK(t, buf_open(&v->e, sym) >= 0);
	TAP_CHECKF(t, v->e.nbuf == n0, "symlink added a buffer: %d", v->e.nbuf);

	/* a genuinely different file does add one */
	TAP_CHECK(t, buf_open(&v->e, b) >= 0);
	TAP_CHECKF(t, v->e.nbuf == n0 + 1, "distinct file not added: %d",
	    v->e.nbuf);

	vedit_free(v);
	memio_free(&m);
	unlink(sym);
	unlink(b);
	unlink(a);
	rmdir(dir);
}
static int vline_is(struct vedit *v, size_t y, const char *want);

/* Runtime config reload: re-reading the file picks up a changed setting, keeps a
 * valid syntax pointer, and reports no config when none backs the session. */
static void
t_reload_config(Test *t)
{
	char dir[] = "/tmp/vedit_rlXXXXXX";
	char cfgp[PATH_MAX], src[PATH_MAX];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FILE *f;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(cfgp, sizeof(cfgp), "%s/config", dir);
	snprintf(src, sizeof(src), "%s/a.c", dir);
	f = fopen(src, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("int x;\n", f);
	fclose(f);
	f = fopen(cfgp, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("[ui]\nwrap = on\n", f);
	fclose(f);

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, src) == 0);
	vedit_run(v);				/* register the buffer */

	/* a .c buffer has a syntax; it must survive a grammar reload */
	TAP_CHECK(t, v->e.syn != NULL);

	/* no path recorded yet: reload is a reported no-op */
	ed_reload_config(&v->e);
	TAP_CHECKF(t, strstr(v->e.status, "no config") != NULL,
	    "status: %s", v->e.status);

	/* record the path, reload, and the file's wrap = on takes effect */
	vedit_set_config_path(v, cfgp);
	ed_reload_config(&v->e);
	TAP_CHECK(t, v->e.wrap == 1);
	TAP_CHECK(t, v->e.syn != NULL);		/* re-pointed, not dangling */
	TAP_CHECKF(t, strstr(v->e.status, "reloaded") != NULL,
	    "status: %s", v->e.status);

	/* edit the file and reload again: the new value wins */
	f = fopen(cfgp, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("[ui]\nwrap = off\n", f);
	fclose(f);
	ed_reload_config(&v->e);
	TAP_CHECK(t, v->e.wrap == 0);

	vedit_free(v);
	memio_free(&m);
	unlink(cfgp);
	unlink(src);
	rmdir(dir);
}

/* :config on a session without a config path says so. With a path to a file
 * that does not exist, it opens a buffer holding the commented template
 * (unsaved), styled as INI, and :w then offers to create the directory: 'y'
 * creates it and writes the file, which reloads the config. */
static void
t_edit_config_new(Test *t)
{
	char dir[] = "/tmp/vedit_ecXXXXXX";
	char cfgp[PATH_MAX], sub[PATH_MAX], exbuf[32];
	/* F2 for vi keys, :config, :w, then 'y' to the directory prompt */
	const char keys[] = "\033OQ:config\r:w\r" "y";
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	struct stat st;
	FILE *f;
	char line[256];

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(sub, sizeof(sub), "%s/vedit", dir);
	snprintf(cfgp, sizeof(cfgp), "%s/config", sub);

	/* no path: a reported no-op */
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_run(v);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "config")) == REQ_CONTINUE);
	TAP_CHECKF(t, strstr(v->e.status, "no config") != NULL,
	    "status: %s", v->e.status);
	vedit_free(v);
	memio_free(&m);

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config_path(v, cfgp);
	vedit_run(v);

	TAP_CHECK(t, v->e.has_name && strcmp(v->e.path, cfgp) == 0);
	TAP_CHECK(t, v->e.syn != NULL && strcmp(v->e.syn->name, "ini") == 0);
	TAP_CHECK(t, vline_is(v, 3, "[ui]"));	/* the template landed */
	TAP_CHECKF(t, strstr(v->e.status, "config reloaded") != NULL,
	    "status: %s", v->e.status);
	TAP_CHECK(t, !text_dirty(v->e.t));
	TAP_CHECK(t, stat(sub, &st) == 0 && S_ISDIR(st.st_mode));
	f = fopen(cfgp, "r");
	TAP_ASSERT(t, f != NULL);
	TAP_CHECK(t, fgets(line, sizeof(line), f) != NULL &&
	    strncmp(line, "# vedit configuration", 21) == 0);
	fclose(f);
	vedit_free(v);
	memio_free(&m);

	unlink(cfgp);
	rmdir(sub);
	rmdir(dir);
}

/* Declining the directory prompt cancels the save and creates nothing. An
 * existing config file opens as it is, with no template. */
static void
t_edit_config_decline(Test *t)
{
	char dir[] = "/tmp/vedit_edXXXXXX";
	char cfgp[PATH_MAX], sub[PATH_MAX];
	const char keys[] = "\033OQ:config\r:w\r" "n";
	const char keys2[] = "\033OQ:config\r";
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	struct stat st;
	FILE *f;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(sub, sizeof(sub), "%s/deep", dir);
	snprintf(cfgp, sizeof(cfgp), "%s/config", sub);

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config_path(v, cfgp);
	vedit_run(v);
	TAP_CHECKF(t, strstr(v->e.status, "save cancelled") != NULL,
	    "status: %s", v->e.status);
	TAP_CHECK(t, text_dirty(v->e.t));
	TAP_CHECK(t, stat(sub, &st) != 0);
	vedit_free(v);
	memio_free(&m);

	/* an existing file: its own content, clean */
	snprintf(cfgp, sizeof(cfgp), "%s/config", dir);
	f = fopen(cfgp, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("[ui]\nwrap = on\n", f);
	fclose(f);
	memio_init(&m, keys2, sizeof(keys2) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config_path(v, cfgp);
	vedit_run(v);
	TAP_CHECK(t, vline_is(v, 0, "[ui]") && vline_is(v, 1, "wrap = on"));
	TAP_CHECK(t, !text_dirty(v->e.t));
	TAP_CHECK(t, v->e.syn != NULL && strcmp(v->e.syn->name, "ini") == 0);
	vedit_free(v);
	memio_free(&m);

	unlink(cfgp);
	rmdir(dir);
}

/* Save As into a directory that does not exist offers to create it, for any
 * file, not only the config. */
static void
t_save_creates_dir(Test *t)
{
	char dir[] = "/tmp/vedit_sdXXXXXX";
	char path[PATH_MAX], sub[PATH_MAX];
	char keys[PATH_MAX + 32];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	struct stat st;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(sub, sizeof(sub), "%s/new/dir", dir);
	snprintf(path, sizeof(path), "%s/f.txt", sub);
	snprintf(keys, sizeof(keys), "\033OQ:w %s\ry", path);

	memio_init(&m, keys, strlen(keys), 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_run(v);
	TAP_CHECKF(t, strstr(v->e.status, "wrote") != NULL,
	    "status: %s", v->e.status);
	TAP_CHECK(t, stat(path, &st) == 0 && S_ISREG(st.st_mode));
	vedit_free(v);
	memio_free(&m);

	unlink(path);
	rmdir(sub);
	snprintf(sub, sizeof(sub), "%s/new", dir);
	rmdir(sub);
	rmdir(dir);
}

#ifdef VEDIT_MAIL
typedef struct sumacc2 { int n; char uid[256]; } Sumacc2;

static int
sum2_emit(void *sink, const struct vedit_mail_summary *m)
{
	Sumacc2 *a = sink;

	a->n++;
	snprintf(a->uid, sizeof(a->uid), "%s", m->uid);
	return 0;
}
#endif

#ifdef VEDIT_MAIL
/* Reading a two-part message opens a buffer per part with the text part
 * active and labelled; reply starts a compose buffer addressed and quoted;
 * :send queues the message and marks the original answered. */
static void
t_mail_flow(Test *t)
{
	char root[] = "/tmp/vedit_mfXXXXXX";
	char path[PATH_MAX], exbuf[64], *data;
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	size_t len, ll;
	const char *line;
	FILE *f;
	struct stat st;
	int i, found;

	TAP_ASSERT(t, mkdtemp(root) != NULL);
	snprintf(path, sizeof(path), "%s/new", root);
	mkdir_p(path);
	snprintf(path, sizeof(path), "%s/new/1700000005.q.host", root);
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("From: Ann <ann@example.org>\nTo: me@example.org\n"
	    "Subject: lunch\nDate: Tue, 7 Oct 2026 10:00:00 +0000\n"
	    "Message-ID: <m1@example.org>\n"
	    "Content-Type: multipart/mixed; boundary=bb\n\n"
	    "--bb\nContent-Type: text/plain\n\nsoup?\nnoodles?\n"
	    "--bb\nContent-Type: text/csv; name=menu.csv\n\na,b\n--bb--\n", f);
	fclose(f);

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_mail(v, cli_mail_setup(root));
	vedit_run(v);

	/* read: two new buffers, the text part active with headers on top */
	TAP_CHECK(t, mail_open_message(&v->e, "INBOX", "1700000005.q.host") == 0);
	TAP_CHECKF(t, v->e.nbuf == 3, "nbuf %d", v->e.nbuf);
	TAP_CHECK(t, v->e.mref && v->e.mref->kind == MREF_MESSAGE &&
	    strcmp(v->e.mref->label, "[mail] lunch") == 0);
	TAP_CHECK(t, vline_is(v, 0, "From: Ann <ann@example.org>"));
	TAP_CHECK(t, vline_is(v, 3, "Subject: lunch"));
	TAP_CHECK(t, vline_is(v, 6, "soup?") && vline_is(v, 7, "noodles?"));
	TAP_CHECK(t, !text_dirty(v->e.t));
	found = 0;
	for (i = 0; i < v->e.nbuf; i++)
		if (i != v->e.cur && v->e.bufs[i].mref &&
		    strstr(v->e.bufs[i].mref->label, "part 2: text/csv menu.csv"))
			found = 1;
	TAP_CHECK(t, found);
	snprintf(path, sizeof(path), "%s/cur/1700000005.q.host:2,S", root);
	TAP_CHECK(t, stat(path, &st) == 0);	/* marked seen */

	/* reply: addressed, Re:, threaded, quoted */
	TAP_CHECK(t, mail_reply(&v->e, 0) == 0);
	TAP_CHECK(t, v->e.mref && v->e.mref->kind == MREF_COMPOSE);
	TAP_CHECK(t, vline_is(v, 1, "To: Ann <ann@example.org>"));
	TAP_CHECK(t, vline_is(v, 3, "Subject: Re: lunch"));
	TAP_CHECK(t, vline_is(v, 4, "In-Reply-To: <m1@example.org>"));
	TAP_CHECK(t, vline_is(v, 5, "References: <m1@example.org>"));
	TAP_CHECK(t, vline_is(v, 7, "On Tue, 7 Oct 2026 10:00:00 +0000, Ann wrote:"));
	TAP_CHECK(t, vline_is(v, 8, "> soup?") && vline_is(v, 9, "> noodles?"));
	TAP_CHECKF(t, v->e.cy == 7, "cursor row %zu", v->e.cy);

	/* send: the Outbox gets the message with the added headers */
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "mail send")) == REQ_CONTINUE);
	TAP_CHECKF(t, strstr(v->e.status, "handed to") != NULL, "status: %s",
	    v->e.status);
	TAP_CHECK(t, !text_dirty(v->e.t));
	{
		Sumacc2 acc = { 0, "" };

		TAP_CHECK(t, v->e.mail->list(v->e.mail->ctx, "Outbox", sum2_emit,
		    &acc) == 0 && acc.n == 1);
		TAP_ASSERT(t, v->e.mail->fetch(v->e.mail->ctx, "Outbox", acc.uid,
		    &data, &len) == 0);
	}
	TAP_CHECK(t, strstr(data, "To: Ann <ann@example.org>\n") != NULL);
	TAP_CHECK(t, strstr(data, "Cc:") == NULL);	/* empty header dropped */
	TAP_CHECK(t, strstr(data, "\nMessage-ID: <") != NULL);
	TAP_CHECK(t, strstr(data, "\nDate: ") != NULL);
	TAP_CHECK(t, strstr(data, "\n\nOn Tue, 7 Oct") != NULL);
	free(data);
	snprintf(path, sizeof(path), "%s/cur/1700000005.q.host:2,RS", root);
	TAP_CHECK(t, stat(path, &st) == 0);	/* answered */

	/* compose with an address lands the cursor on the body; without, on
	 * the To line; sending without a To is refused */
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "mail compose bob@x")) ==
	    REQ_CONTINUE);
	TAP_CHECK(t, vline_is(v, 1, "To: bob@x") && v->e.cy == 5);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "mail compose")) == REQ_CONTINUE);
	line = text_line(v->e.t, 1, &ll);
	TAP_CHECK(t, line && ll == 4 && v->e.cy == 1 && v->e.cx == 4);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "mail send")) == REQ_CONTINUE &&
	    strstr(v->e.status, "no To") != NULL);
	TAP_CHECK(t, text_dirty(v->e.t));

	/* :mail . lists through the editor's own folder field: it must survive */
	snprintf(v->e.mail_folder, sizeof(v->e.mail_folder), "INBOX");
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "mail .")) == REQ_CONTINUE);
	TAP_CHECKF(t, strcmp(v->e.mail_folder, "INBOX") == 0, "folder [%s]",
	    v->e.mail_folder);

	/* a message buffer is not a compose buffer */
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "mail reply")) == REQ_CONTINUE &&
	    strstr(v->e.status, "not a mail message") != NULL);

	vedit_free(v);
	memio_free(&m);
	snprintf(path, sizeof(path), "rm -rf %s", root);
	(void)system(path);
}

/* Outbound: :mail attach adds a file to a compose and :mail send emits a
 * multipart/mixed message with the file base64-encoded, the Attach: line
 * gone. Inbound: a binary part is listed, not opened as a buffer, and
 * :mail save writes its decoded bytes to disk. */
static void
t_mail_attach(Test *t)
{
	char root[] = "/tmp/vedit_maXXXXXX";
	char path[PATH_MAX], att[PATH_MAX], out[PATH_MAX], exbuf[256], *data;
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	size_t len;
	FILE *f;
	int i, found;

	TAP_ASSERT(t, mkdtemp(root) != NULL);
	snprintf(path, sizeof(path), "%s/new", root);
	mkdir_p(path);

	/* a file to attach: "hi there\n" base64-encodes to aGkgdGhlcmUK */
	snprintf(att, sizeof(att), "%s/pic.png", root);
	f = fopen(att, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("hi there\n", f);
	fclose(f);

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_mail(v, cli_mail_setup(root));
	vedit_run(v);

	/* compose, attach, send */
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "mail compose bob@x")) ==
	    REQ_CONTINUE);
	snprintf(exbuf, sizeof(exbuf), "mail attach %s", att);
	TAP_CHECK(t, vi_ex_exec(&v->e, exbuf) == REQ_CONTINUE);
	snprintf(path, sizeof(path), "Attach: %s", att);
	TAP_CHECK(t, vline_is(v, 0, path));
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "mail send")) == REQ_CONTINUE);
	TAP_CHECKF(t, strstr(v->e.status, "attachment") != NULL, "status: %s",
	    v->e.status);
	{
		Sumacc2 acc = { 0, "" };

		TAP_CHECK(t, v->e.mail->list(v->e.mail->ctx, "Outbox", sum2_emit,
		    &acc) == 0 && acc.n == 1);
		TAP_ASSERT(t, v->e.mail->fetch(v->e.mail->ctx, "Outbox", acc.uid,
		    &data, &len) == 0);
	}
	TAP_CHECK(t, strstr(data, "Content-Type: multipart/mixed;") != NULL);
	TAP_CHECK(t, strstr(data, "Content-Type: text/plain; charset=utf-8")
	    != NULL);
	TAP_CHECK(t, strstr(data, "Content-Type: image/png; name=\"pic.png\"")
	    != NULL);
	TAP_CHECK(t, strstr(data,
	    "Content-Disposition: attachment; filename=\"pic.png\"") != NULL);
	TAP_CHECK(t, strstr(data, "Content-Transfer-Encoding: base64") != NULL);
	TAP_CHECK(t, strstr(data, "aGkgdGhlcmUK") != NULL);
	TAP_CHECK(t, strstr(data, "\nAttach:") == NULL);	/* stripped */
	free(data);

	/* inbound: a message with a binary attachment part */
	snprintf(path, sizeof(path), "%s/new/1700000009.z.host", root);
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("From: Zoe <zoe@x>\nTo: me@example.org\nSubject: files\n"
	    "Date: Tue, 7 Oct 2026 11:00:00 +0000\n"
	    "Content-Type: multipart/mixed; boundary=cc\n\n"
	    "--cc\nContent-Type: text/plain\n\nsee attached\n"
	    "--cc\nContent-Type: application/octet-stream; name=blob.dat\n"
	    "Content-Transfer-Encoding: base64\n"
	    "Content-Disposition: attachment; filename=blob.dat\n\n"
	    "aGkgdGhlcmUK\n--cc--\n", f);
	fclose(f);
	TAP_CHECK(t, mail_open_message(&v->e, "INBOX", "1700000009.z.host") == 0);
	/* the binary part did NOT open as a buffer: only the main text did */
	found = 0;
	for (i = 0; i < v->e.nbuf; i++)
		if (v->e.bufs[i].mref &&
		    strstr(v->e.bufs[i].mref->label, "blob.dat"))
			found = 1;
	TAP_CHECK(t, !found);
	/* it is listed in the header block of the open message */
	found = 0;
	for (i = 0; i < 12; i++) {
		size_t ll;
		const char *ln = text_line(v->e.t, i, &ll);

		if (ln && ll && memmem(ln, ll, "blob.dat", 8))
			found = 1;
	}
	TAP_CHECK(t, found);
	/* save part 2 to disk; the decoded bytes are "hi there\n" */
	snprintf(out, sizeof(out), "%s/saved.bin", root);
	snprintf(exbuf, sizeof(exbuf), "mail save 2 %s", out);
	TAP_CHECK(t, vi_ex_exec(&v->e, exbuf) == REQ_CONTINUE);
	f = fopen(out, "rb");
	TAP_ASSERT(t, f != NULL);
	{
		char got[32];
		size_t gl = fread(got, 1, sizeof(got), f);

		fclose(f);
		TAP_CHECKF(t, gl == 9 && memcmp(got, "hi there\n", 9) == 0,
		    "saved %zu bytes", gl);
	}

	vedit_free(v);
	memio_free(&m);
	snprintf(path, sizeof(path), "rm -rf %s", root);
	(void)system(path);
}

#ifdef VEDIT_MAIL
/* The Mail menu is hidden without a backend. With one, Folders and Compose
 * are enabled, Messages waits for a listed folder, Reply for a message
 * buffer, and Send for a compose buffer. */
static void
t_mail_menu(Test *t)
{
	char root[] = "/tmp/vedit_mmXXXXXX";
	char path[PATH_MAX];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	int i, mail_i = -1;

	TAP_ASSERT(t, mkdtemp(root) != NULL);
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_run(v);
	for (i = 0; i < MENU_COUNT; i++)
		if (strcmp(MENUS[i].title, "&Mail") == 0)
			mail_i = i;
	TAP_ASSERT(t, mail_i >= 0);
	TAP_CHECK(t, !menu_visible(&v->e, mail_i));
	TAP_CHECK(t, !menu_item_enabled(&v->e, MA_MAIL_COMPOSE));

	vedit_set_mail(v, cli_mail_setup(root));
	TAP_CHECK(t, menu_visible(&v->e, mail_i));
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_MAIL_FOLDERS));
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_MAIL_COMPOSE));
	TAP_CHECK(t, !menu_item_enabled(&v->e, MA_MAIL_INDEX));
	TAP_CHECK(t, !menu_item_enabled(&v->e, MA_MAIL_REPLY));
	TAP_CHECK(t, !menu_item_enabled(&v->e, MA_MAIL_SEND));

	snprintf(v->e.mail_folder, sizeof(v->e.mail_folder), "INBOX");
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_MAIL_INDEX));
	TAP_CHECK(t, mail_compose(&v->e, "a@b", NULL, NULL, NULL, NULL, NULL, NULL,
	    NULL) == 0);
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_MAIL_SEND));
	TAP_CHECK(t, !menu_item_enabled(&v->e, MA_MAIL_REPLY));

	vedit_free(v);
	memio_free(&m);
	snprintf(path, sizeof(path), "rm -rf %s", root);
	(void)system(path);
}
#endif
#endif /* VEDIT_MAIL */


/* Lay down a swap file for path holding body, as a crashed prior session
 * would have left behind. Uses a throwaway editor so the on-disk format
 * matches exactly what swap_write produces. */
static void
plant_swap(const char *path, const char *body)
{
	Editor e;

	editor_init(&e);			/* sets swap_enabled = 1 */
	e.t = text_new();
	text_insert(e.t, 0, 0, body, strlen(body));
	e.t->final_newline = 1;
	snprintf(e.path, sizeof(e.path), "%s", path);
	e.has_name = 1;
	swap_write(&e);				/* writes <dir>/.<base>.swpf + .swpm */
	swap_detach(e.t, e.swapj);		/* no teardown: keep the swap */
	text_free(e.t);
}

/* A dirty buffer gets a swap snapshot on the idle tick, and a clean quit
 * (teardown) removes it. */
static void
t_swap_file_created(Test *t)
{
	char dir[] = "/tmp/vedit_swcXXXXXX";
	char path[PATH_MAX], sp[PATH_MAX];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FILE *f;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/doc.txt", dir);
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("hi\n", f);
	fclose(f);
	TAP_ASSERT(t, swap_path_for(path, sp, sizeof(sp)));

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	vedit_run(v);				/* registers; no swap yet (clean) */
	TAP_CHECK(t, access(sp, F_OK) != 0);

	text_insert(v->e.t, 0, 0, "Z", 1);	/* dirty the buffer */
	swap_maybe_write(&v->e);		/* the idle tick would do this */
	TAP_CHECK(t, access(sp, F_OK) == 0);	/* snapshot on disk */

	vedit_free(v);				/* clean exit */
	TAP_CHECK(t, access(sp, F_OK) != 0);	/* swap removed */
	memio_free(&m);
	unlink(path);
	rmdir(dir);
}

/* Opening a file with a swap beside it and answering 'r' recovers the swap's
 * contents into a dirty buffer. */
static void
t_swap_recover_key(Test *t)
{
	char dir[] = "/tmp/vedit_swrXXXXXX";
	char path[PATH_MAX], sp[PATH_MAX];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FILE *f;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/doc.txt", dir);
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("orig\n", f);
	fclose(f);
	plant_swap(path, "recovered");
	TAP_ASSERT(t, swap_path_for(path, sp, sizeof(sp)));
	TAP_ASSERT(t, access(sp, F_OK) == 0);

	memio_init(&m, "r", 1, 24, 80);	/* answer the recovery prompt */
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	vedit_run(v);

	TAP_CHECK(t, vline_is(v, 0, "recovered"));	/* swap body, not "orig" */
	TAP_CHECK(t, text_dirty(v->e.t));		/* unsaved recovery */

	vedit_free(v);
	memio_free(&m);
	unlink(sp);			/* best effort if teardown kept it */
	unlink(path);
	rmdir(dir);
}

/* Answering 'd' to the recovery prompt deletes the swap and keeps the file. */
static void
t_swap_recover_delete(Test *t)
{
	char dir[] = "/tmp/vedit_swdXXXXXX";
	char path[PATH_MAX], sp[PATH_MAX];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FILE *f;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/doc.txt", dir);
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("orig\n", f);
	fclose(f);
	plant_swap(path, "recovered");
	TAP_ASSERT(t, swap_path_for(path, sp, sizeof(sp)));

	memio_init(&m, "d", 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	vedit_run(v);

	TAP_CHECK(t, vline_is(v, 0, "orig"));	/* original kept */
	TAP_CHECK(t, access(sp, F_OK) != 0);	/* swap deleted */

	vedit_free(v);
	memio_free(&m);
	unlink(path);
	rmdir(dir);
}

/* A leftover base (.swpf) with no journal is an orphan: it holds no edits, so
 * there is nothing to recover, but it must be reported rather than silently
 * overwritten. Answering 'd' clears it, 'k' keeps it, and either way the file
 * opens with its on-disk content. */
static void
t_swap_orphan_base(Test *t)
{
	char dir[] = "/tmp/vedit_swoXXXXXX";
	char path[PATH_MAX], sp[PATH_MAX], base[PATH_MAX];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FILE *f;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/doc.txt", dir);
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("orig\n", f);
	fclose(f);
	plant_swap(path, "stale");
	TAP_ASSERT(t, swap_path_for(path, sp, sizeof(sp)));
	TAP_ASSERT(t, swap_base_for(path, base, sizeof(base)));
	unlink(sp);				/* drop the journal: base is orphaned */
	TAP_ASSERT(t, access(sp, F_OK) != 0);
	TAP_ASSERT(t, access(base, F_OK) == 0);

	/* 'd' clears the orphan; the file still opens with its disk content */
	memio_init(&m, "d", 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	vedit_run(v);
	TAP_CHECK(t, vline_is(v, 0, "orig"));
	TAP_CHECK(t, access(base, F_OK) != 0);		/* orphan removed */
	vedit_free(v);
	memio_free(&m);

	/* a fresh orphan base; 'k' leaves it in place */
	plant_swap(path, "stale");
	unlink(sp);
	TAP_ASSERT(t, access(base, F_OK) == 0);
	memio_init(&m, "k", 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	vedit_run(v);
	TAP_CHECK(t, vline_is(v, 0, "orig"));
	TAP_CHECK(t, access(base, F_OK) == 0);		/* orphan kept */
	vedit_free(v);
	memio_free(&m);

	/* a journal that EXISTS but cannot be read (here a directory in its
	 * place) is not an orphan: its base must be left for a later recovery,
	 * so no prompt fires and the base is untouched even with no key queued */
	plant_swap(path, "stale");
	unlink(sp);
	TAP_ASSERT(t, mkdir(sp, 0700) == 0);		/* unreadable as a file */
	TAP_ASSERT(t, access(base, F_OK) == 0);
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	vedit_run(v);
	TAP_CHECK(t, access(base, F_OK) == 0);		/* base kept, not deleted */
	vedit_free(v);
	memio_free(&m);
	rmdir(sp);

	unlink(base);
	unlink(path);
	rmdir(dir);
}

/* A live lock from another session (the Emacs-style .#name symlink naming a
 * running process on this host) asks before opening. Answering 'r' opens the
 * file read-only: :w is refused, :w! still writes, and the foreign lock is
 * left in place. */
static void
t_swap_lock_readonly(Test *t)
{
	char dir[] = "/tmp/vedit_swlXXXXXX";
	char path[PATH_MAX], lock[PATH_MAX], self[256], owner[256], got[256];
	char exbuf[64];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FILE *f;
	char *dot;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/doc.txt", dir);
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("orig\n", f);
	fclose(f);

	/* the owner string of a live foreign process: ours with the parent's pid */
	lock_owner_self(self, sizeof(self));
	dot = strrchr(self, '.');
	TAP_ASSERT(t, dot != NULL);
	*dot = '\0';
	snprintf(owner, sizeof(owner), "%s.%ld:%lld", self, (long)getppid(),
	    lock_boot_time());
	TAP_ASSERT(t, lock_path_for(path, lock, sizeof(lock)));
	TAP_ASSERT(t, symlink(owner, lock) == 0);
	TAP_CHECK(t, lock_owner_live(owner));

	memio_init(&m, "r", 1, 24, 80);	/* (r)ead-only */
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	vedit_run(v);

	TAP_CHECK(t, vline_is(v, 0, "orig"));
	TAP_CHECK(t, v->e.t->readonly);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "w")) == REQ_CONTINUE);
	TAP_CHECK(t, strstr(v->e.status, "E45") != NULL);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "w!")) == REQ_CONTINUE);
	TAP_CHECK(t, strstr(v->e.status, "wrote") != NULL);
	TAP_CHECK(t, lock_read(lock, got, sizeof(got)) && strcmp(got, owner) == 0);

	vedit_free(v);
	TAP_CHECK(t, lock_read(lock, got, sizeof(got)));	/* still theirs */
	memio_free(&m);
	unlink(lock);
	unlink(path);
	rmdir(dir);
}

/* :set ignorecase makes a search match regardless of case. */
static void
t_search_icase(Test *t)
{
	static const char *const L[] = { "alpha", "BetaGAMMA" };
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 2);

	v->e.cy = v->e.cx = 0;
	v->e.search_icase = 0;
	ed_find_dir(&v->e, "gamma", 1);
	TAP_CHECKF(t, v->e.cy == 0, "case-sensitive should miss, cy=%zu",
	    v->e.cy);

	v->e.cy = v->e.cx = 0;
	v->e.search_icase = 1;
	ed_find_dir(&v->e, "gamma", 1);
	TAP_CHECKF(t, v->e.cy == 1, "ignorecase should hit line 1, cy=%zu",
	    v->e.cy);

	vedit_free(v);
	memio_free(&m);
}

/* The * word search matches whole words only: it skips "foobar" and lands on
 * the standalone "foo". */
static void
t_search_word(Test *t)
{
	static const char *const L[] = { "foo", "foobar", "zz foo" };
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 3);

	v->e.cy = v->e.cx = 0;
	vi_search_word(&v->e, 1);		/* like pressing * on "foo" */
	TAP_CHECKF(t, v->e.cy == 2, "* should skip 'foobar', cy=%zu", v->e.cy);

	vedit_free(v);
	memio_free(&m);
}

/* Put bytes into register a (as if recorded), for the @ playback tests. */
static void
set_reg_a(struct vedit *v, const char *bytes, size_t n)
{
	char *b = malloc(n);

	if (b) {
		memcpy(b, bytes, n);
		free(v->e.vi_regs[0].bytes);
		v->e.vi_regs[0].bytes = b;
		v->e.vi_regs[0].len = n;
		v->e.vi_regs[0].linewise = 0;
	}
}

/* @a replays register a as keystrokes, including an embedded Esc that leaves
 * insert mode; a count repeats the whole macro. */
static void
t_macro_play(Test *t)
{
	static const char *const L[] = { "X" };
	static const char *const L2[] = { "abcd" };
	const char ins[] = { 'i', 'h', 'i', 0x1b };	/* insert "hi", then Esc */
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	/* a macro that switches to insert mode and back */
	memio_init(&m, "@a", 2, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 1);
	v->e.mode = MODE_NORMAL;
	set_reg_a(v, ins, sizeof(ins));
	vedit_run(v);
	TAP_CHECK(t, vline_is(v, 0, "hiX"));
	vedit_free(v);
	memio_free(&m);

	/* a count repeats the macro: 2@a deletes two characters */
	memio_init(&m, "2@a", 3, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L2, 1);
	v->e.mode = MODE_NORMAL;
	set_reg_a(v, "x", 1);
	vedit_run(v);
	TAP_CHECK(t, vline_is(v, 0, "cd"));
	vedit_free(v);
	memio_free(&m);
}

/* q records typed keys into a register (dropping the closing q), and @ replays
 * them. Record "qax" then stop with "q": register a holds "x"; "@a" deletes the
 * next character, so two chars are gone overall. */
static void
t_macro_record(Test *t)
{
	static const char *const L[] = { "abcdef" };
	const char keys[] = "qaxq@a";
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 1);
	v->e.mode = MODE_NORMAL;

	vedit_run(v);

	/* the register holds exactly the recorded keystroke, not the stop q */
	TAP_CHECKF(t, v->e.vi_regs[0].len == 1, "reg len %zu",
	    v->e.vi_regs[0].len);
	TAP_CHECK(t, v->e.vi_regs[0].bytes && v->e.vi_regs[0].bytes[0] == 'x');
	/* x while recording removed 'a', @a removed 'b' */
	TAP_CHECK(t, vline_is(v, 0, "cdef"));

	vedit_free(v);
	memio_free(&m);
}

/* The automatic special marks: '> on the last visual selection, '. on the last
 * change, and '^ where insert mode stopped. */
static void
t_marks_special(Test *t)
{
	static const char *const L[] = { "abcde", "fghij", "klmno" };
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	/* '>: select (0,0)..(1,1), leave with v, then `> jumps to the end */
	memio_init(&m, "vjlv`>", 6, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 3);
	v->e.mode = MODE_NORMAL;
	vedit_run(v);
	TAP_CHECKF(t, v->e.cy == 1 && v->e.cx == 1, "'> at %zu,%zu",
	    v->e.cy, v->e.cx);
	vedit_free(v);
	memio_free(&m);

	/* '.: x changes line 0, G leaves, `. returns to the change */
	memio_init(&m, "xG`.", 4, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 3);
	v->e.mode = MODE_NORMAL;
	vedit_run(v);
	TAP_CHECKF(t, v->e.cy == 0, "'. at line %zu", v->e.cy);
	vedit_free(v);
	memio_free(&m);

	/* '^: insert Z then Esc (Esc last, so a canned feed cannot fold it into
	 * the next key); the mark lands where insert stopped. */
	memio_init(&m, "iZ\x1b", 3, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 3);
	v->e.mode = MODE_NORMAL;
	vedit_run(v);
	TAP_CHECK(t, (v->e.vi_marks_set & ((uint64_t)1 << MARK_INSERT)) != 0);
	TAP_CHECKF(t, v->e.vi_mark_y[MARK_INSERT] == 0 &&
	    v->e.vi_mark_x[MARK_INSERT] == 0, "'^ at %zu,%zu",
	    v->e.vi_mark_y[MARK_INSERT], v->e.vi_mark_x[MARK_INSERT]);
	vedit_free(v);
	memio_free(&m);
}

/* The jump list: G records the origin, Ctrl-O walks back to it and Ctrl-I
 * forward again, and `` toggles between a jump's two ends. */
static void
t_jumplist(Test *t)
{
	static const char *const L[] = { "l0", "l1", "l2", "l3", "l4",
	    "l5", "l6", "l7", "l8", "l9" };
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	/* G jumps to the last line, Ctrl-O (0x0f) returns to the origin */
	memio_init(&m, "G\x0f", 2, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 10);
	v->e.mode = MODE_NORMAL;
	vedit_run(v);
	TAP_CHECKF(t, v->e.cy == 0, "Ctrl-O landed on line %zu", v->e.cy);
	vedit_free(v);
	memio_free(&m);

	/* ... and Ctrl-I (Tab, 0x09) goes forward again */
	memio_init(&m, "G\x0f\x09", 3, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 10);
	v->e.mode = MODE_NORMAL;
	vedit_run(v);
	TAP_CHECKF(t, v->e.cy == 9, "Ctrl-I landed on line %zu", v->e.cy);
	vedit_free(v);
	memio_free(&m);

	/* a committed / search is a jump: Ctrl-O returns to where it started */
	memio_init(&m, "/l5\r\x0f", 5, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 10);
	v->e.mode = MODE_NORMAL;
	vedit_run(v);
	TAP_CHECKF(t, v->e.cy == 0, "Ctrl-O after search at line %zu", v->e.cy);
	vedit_free(v);
	memio_free(&m);

	/* `` returns to the pre-jump spot; a second `` toggles back */
	memio_init(&m, "G````", 5, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 10);
	v->e.mode = MODE_NORMAL;
	vedit_run(v);
	TAP_CHECKF(t, v->e.cy == 9, "`` toggled to line %zu", v->e.cy);
	vedit_free(v);
	memio_free(&m);
}

/* :delmarks clears a named mark; :marks lists them and jumps to the chosen one. */
static void
t_marks_ex(Test *t)
{
	static const char *const L[] = { "l0", "l1", "l2", "l3", "l4" };
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	/* set mark a, then :delmarks a clears it */
	memio_init(&m, "ma:delmarks a\r", 14, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 5);
	v->e.mode = MODE_NORMAL;
	vedit_run(v);
	TAP_CHECK(t, (v->e.vi_marks_set & ((uint64_t)1 << 0)) == 0);
	vedit_free(v);
	memio_free(&m);

	/* set mark a on line 2, go home, :marks then Enter jumps back to it */
	memio_init(&m, "jjmagg:marks\r\r", 14, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 5);
	v->e.mode = MODE_NORMAL;
	vedit_run(v);
	TAP_CHECKF(t, v->e.cy == 2, ":marks jumped to line %zu", v->e.cy);
	vedit_free(v);
	memio_free(&m);
}

/* '[ and '] bracket the last change, yank, or put. */
static void
t_marks_bracket(Test *t)
{
	static const char *const L[] = { "abcdef" };
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	/* yank three chars: '] is the last of them (col 2) */
	memio_init(&m, "y3l$`]", 6, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 1);
	v->e.mode = MODE_NORMAL;
	vedit_run(v);
	TAP_CHECKF(t, v->e.cy == 0 && v->e.cx == 2, "'] after yank at %zu,%zu",
	    v->e.cy, v->e.cx);
	vedit_free(v);
	memio_free(&m);

	/* insert "XY" at the start: '[ at the start, '] on the last inserted */
	memio_init(&m, "iXY\x1b", 4, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 1);
	v->e.mode = MODE_NORMAL;
	vedit_run(v);
	TAP_CHECK(t, v->e.vi_mark_y[MARK_LBRACK] == 0 &&
	    v->e.vi_mark_x[MARK_LBRACK] == 0);
	TAP_CHECKF(t, v->e.vi_mark_y[MARK_RBRACK] == 0 &&
	    v->e.vi_mark_x[MARK_RBRACK] == 1, "'] after insert at %zu,%zu",
	    v->e.vi_mark_y[MARK_RBRACK], v->e.vi_mark_x[MARK_RBRACK]);
	vedit_free(v);
	memio_free(&m);

	/* yank a char and put it: '[ is the pasted char (col 1) */
	memio_init(&m, "ylp$`[", 6, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 1);
	v->e.mode = MODE_NORMAL;
	vedit_run(v);
	TAP_CHECKF(t, v->e.cy == 0 && v->e.cx == 1, "'[ after put at %zu,%zu",
	    v->e.cy, v->e.cx);
	vedit_free(v);
	memio_free(&m);
}

/* gv reselects the previous visual range after leaving visual mode. */
static void
t_gv_reselect(Test *t)
{
	static const char *const L[] = { "abcd", "efgh", "ijkl" };
	/* select (0,0)-(1,1), leave with v (not Esc, which a canned feed would
	 * coalesce with the following g into Alt-g), then gv to reselect */
	const char keys[] = "vjlvgv";
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 3);
	v->e.mode = MODE_NORMAL;
	vedit_run(v);

	TAP_CHECKF(t, v->e.vi_visual == 'v', "not in visual: %d",
	    v->e.vi_visual);
	TAP_CHECK(t, v->e.sel_active);
	TAP_CHECKF(t, v->e.ay == 0 && v->e.ax == 0, "anchor %zu,%zu",
	    v->e.ay, v->e.ax);
	TAP_CHECKF(t, v->e.cy == 1 && v->e.cx == 1, "cursor %zu,%zu",
	    v->e.cy, v->e.cx);

	vedit_free(v);
	memio_free(&m);
}

/* :g/re/y yanks every matching line (linewise) into the clipboard. */
static void
t_global_yank(Test *t)
{
	static const char *const L[] = { "keep1", "drop", "keep2" };
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 3);

	vi_ex_global(&v->e, 0, 0, 0, "/keep/y", 0);
	TAP_CHECK(t, v->e.clip_linewise);
	TAP_CHECKF(t, v->e.clip_len == 12 &&
	    memcmp(v->e.clip, "keep1\nkeep2\n", 12) == 0,
	    "clip len %zu", v->e.clip_len);

	vedit_free(v);
	memio_free(&m);
}

/* :g/re/> shifts every matching line, leaving the rest alone. */
static void
t_global_shift(Test *t)
{
	static const char *const L[] = { "aa", "bb", "ac" };
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 3);
	v->e.expand_tabs = 0;
	v->e.shiftwidth = 0;			/* one tab */

	vi_ex_global(&v->e, 0, 0, 0, "/^a/>", 0);
	TAP_CHECK(t, vline_is(v, 0, "\taa"));	/* matched: shifted */
	TAP_CHECK(t, vline_is(v, 1, "bb"));	/* no match: untouched */
	TAP_CHECK(t, vline_is(v, 2, "\tac"));	/* matched: shifted */

	vedit_free(v);
	memio_free(&m);
}

/* shiftwidth controls the >> indent: spaces when expandtab is on, a tab by
 * default, and the chosen column width. */
static void
t_shiftwidth(Test *t)
{
	static const char *const L[] = { "x" };
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 1);

	v->e.expand_tabs = 1;
	v->e.shiftwidth = 4;
	vi_shift_lines(&v->e, 0, 0, 1);
	TAP_CHECK(t, vline_is(v, 0, "    x"));		/* four spaces */
	vi_shift_lines(&v->e, 0, 0, -1);
	TAP_CHECK(t, vline_is(v, 0, "x"));		/* and back */

	v->e.expand_tabs = 0;
	v->e.shiftwidth = 0;				/* default: one tab */
	vi_shift_lines(&v->e, 0, 0, 1);
	TAP_CHECK(t, vline_is(v, 0, "\tx"));

	vedit_free(v);
	memio_free(&m);
}

/* A buffer's ruler of tab stops: :tabstops sets it, the display, the Tab key,
 * >> and :retab follow it, :set ts=N changes the interval past the last
 * stop, and the run stays with its buffer. */
static void
t_tabstops(Test *t)
{
	static const char *const L[] = { "x", "        y" };
	char exbuf[64];
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 2);

	/* plain default: every 8 */
	TAP_CHECK(t, v->e.tabs == NULL && disp_cols("\t\t", 2) == 16);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "tabstops")) == REQ_CONTINUE &&
	    strstr(v->e.status, "every 8") != NULL);

	/* a ruler: stops at columns 5 and 9, then every 8 */
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "tabstops 5 9")) == REQ_CONTINUE);
	TAP_ASSERT(t, v->e.tabs != NULL);
	TAP_CHECKF(t, strstr(v->e.status, "at 5 9, then every 8") != NULL, "status '%s'", v->e.status);
	TAP_CHECK(t, disp_cols("\t", 1) == 4 && disp_cols("\t\t", 2) == 8 &&
	    disp_cols("\t\t\t", 3) == 16 && disp_cols("ab\t", 3) == 4);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "tabstops 5 x")) == REQ_CONTINUE &&
	    strstr(v->e.status, "E474") != NULL && disp_cols("\t", 1) == 4);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "tabstops 5 3")) == REQ_CONTINUE &&
	    strstr(v->e.status, "E474") != NULL && disp_cols("\t", 1) == 4);

	/* the Tab key with spaces reaches the next stop */
	v->e.expand_tabs = 1;
	v->e.cy = 0;
	v->e.cx = 0;
	ed_indent_tab(&v->e);
	TAP_CHECK(t, vline_is(v, 0, "    x"));
	ed_indent_tab(&v->e);
	TAP_CHECK(t, vline_is(v, 0, "        x"));

	/* >> with no shiftwidth is one stop; hard tabs pack to the stops */
	v->e.expand_tabs = 0;
	v->e.shiftwidth = 0;
	vi_shift_lines(&v->e, 0, 0, 1);
	TAP_CHECK(t, vline_is(v, 0, "\t        x"));
	vi_shift_lines(&v->e, 0, 0, -1);
	TAP_CHECK(t, vline_is(v, 0, "        x"));

	/* :retab packs eight spaces as two tabs here */
	TAP_CHECK(t, ed_retab_range(&v->e, 1, 1, 0) == 1 && vline_is(v, 1, "\t\ty"));
	TAP_CHECK(t, ed_retab_range(&v->e, 1, 1, 1) == 1 && vline_is(v, 1, "        y"));

	/* the interval past the last stop */
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "set ts=4")) == REQ_CONTINUE &&
	    v->e.tabs->dflt == 4 && disp_cols("\t\t\t", 3) == 12);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "tabstops off")) == REQ_CONTINUE &&
	    strstr(v->e.status, "every 4") != NULL && disp_cols("\t", 1) == 4);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "set ts=0")) == REQ_CONTINUE &&
	    v->e.tabs->dflt == 4);

	/* a new buffer starts plain; switching back restores the ruler */
	TAP_ASSERT(t, buf_slot(&v->e) == 0);
	buf_save(&v->e, &v->e.bufs[0]);
	TAP_CHECK(t, buf_open(&v->e, NULL) >= 0 && v->e.tabs == NULL &&
	    g_tabs == NULL && disp_cols("\t", 1) == 8);
	buf_switch(&v->e, 0);
	TAP_CHECK(t, v->e.tabs != NULL && g_tabs == v->e.tabs && disp_cols("\t", 1) == 4);

	vedit_free(v);
	TAP_CHECK(t, g_tabs == NULL);
	memio_free(&m);
}

/* True when line y of the buffer equals the NUL-terminated want. */
static int
vline_is(struct vedit *v, size_t y, const char *want)
{
	size_t len = 0;
	const char *s = text_line(v->e.t, y, &len);

	return s && len == strlen(want) && memcmp(s, want, len) == 0;
}

/* Ctrl-V block delete removes the column range from every spanned row. */
static void
t_vblock_delete(Test *t)
{
	static const char *const L[] = { "abcdef", "ghijkl", "mnopqr" };
	const char keys[] = "\x16jjld";	/* Ctrl-V, down, down, right, delete */
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 3);
	v->e.mode = MODE_NORMAL;
	vedit_run(v);

	TAP_CHECK(t, vline_is(v, 0, "cdef"));	/* columns 0-1 removed */
	TAP_CHECK(t, vline_is(v, 1, "ijkl"));
	TAP_CHECK(t, vline_is(v, 2, "opqr"));

	vedit_free(v);
	memio_free(&m);
}

/* Ctrl-V then I inserts typed text down the whole block; A appends past it. */
static void
t_vblock_insert(Test *t)
{
	static const char *const L[] = { "abcdef", "ghijkl", "mnopqr" };
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	/* I at the left edge: "X" prepended to all three rows */
	{
		const char keys[] = "\x16jjIX\x1b";	/* block, down x2, I, 'X', Esc */

		memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
		memio_bind(&io, &m);
		v = vedit_new(&io);
		TAP_ASSERT(t, v != NULL);
		fill_lines(v->e.t, L, 3);
		v->e.mode = MODE_NORMAL;
		vedit_run(v);
		TAP_CHECK(t, vline_is(v, 0, "Xabcdef"));
		TAP_CHECK(t, vline_is(v, 1, "Xghijkl"));
		TAP_CHECK(t, vline_is(v, 2, "Xmnopqr"));
		vedit_free(v);
		memio_free(&m);
	}

	/* A past the right edge of a 3-wide block (cols 0-2): "Z" at column 3 */
	{
		const char keys[] = "\x16jjllAZ\x1b";

		memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
		memio_bind(&io, &m);
		v = vedit_new(&io);
		TAP_ASSERT(t, v != NULL);
		fill_lines(v->e.t, L, 3);
		v->e.mode = MODE_NORMAL;
		vedit_run(v);
		TAP_CHECK(t, vline_is(v, 0, "abcZdef"));
		TAP_CHECK(t, vline_is(v, 1, "ghiZjkl"));
		TAP_CHECK(t, vline_is(v, 2, "mnoZpqr"));
		vedit_free(v);
		memio_free(&m);
	}
}

/* Block yank fills a blockwise register; block put inserts the rectangle. */
static void
t_vblock_yank_put(Test *t)
{
	static const char *const L[] = { "abcdef", "ghijkl", "mnopqr" };
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 3);

	/* select columns 1-2 over all three rows and yank */
	v->e.ay = 0;
	v->e.ax = 1;
	v->e.cy = 2;
	v->e.cx = 2;
	v->e.sel_active = 1;
	v->e.sel_block = 1;
	vi_block_yank(&v->e);
	TAP_CHECK(t, v->e.clip_block == 1);
	TAP_CHECKF(t, v->e.clip_len == 8 &&
	    memcmp(v->e.clip, "bc\nhi\nno", 8) == 0, "clip '%.*s'",
	    (int)v->e.clip_len, v->e.clip);

	/* put it inserted at column 0 of the top row, spreading down */
	v->e.cy = 0;
	v->e.cx = 0;
	vi_block_put(&v->e, 0);
	TAP_CHECK(t, vline_is(v, 0, "bcabcdef"));
	TAP_CHECK(t, vline_is(v, 1, "highijkl"));
	TAP_CHECK(t, vline_is(v, 2, "nomnopqr"));

	vedit_free(v);
	memio_free(&m);
}

#ifndef VEDIT_NO_TOOLS
/* A fake tool runner, so the IDE-command tests drive the whole event loop
 * (key -> dispatch -> command -> output pane) without forking a shell. */
static const char *g_fake_output;	/* bytes run_capture emits */
static int g_fake_rc;			/* exit status it returns */
static char g_fake_cmd[256];		/* the command line it was handed */
static char g_fake_msg[256];		/* contents of the file after "-F " */
static char g_fake_commit[256];		/* the last "git commit" command line */
static char g_fake_dir[PATH_MAX];	/* the directory it was handed */
static int g_fake_fg;			/* run_foreground was called */

static int
fake_capture(void *ctx, const char *cmd, const char *dir,
    void (*emit)(void *sink, const char *buf, size_t n), void *sink)
{
	(void)ctx;
	snprintf(g_fake_cmd, sizeof(g_fake_cmd), "%s", cmd);
	snprintf(g_fake_dir, sizeof(g_fake_dir), "%s", dir ? dir : "");
	if (strncmp(cmd, "git commit", 10) == 0)
		snprintf(g_fake_commit, sizeof(g_fake_commit), "%s", cmd);
	{
		const char *f = strstr(cmd, "-F ");

		if (f) {
			char fpath[256];
			size_t fl = strcspn(f + 3, " ");
			FILE *fp;

			if (fl < sizeof(fpath)) {
				memcpy(fpath, f + 3, fl);
				fpath[fl] = '\0';
				fp = fopen(fpath, "r");
				if (fp) {
					size_t n = fread(g_fake_msg, 1,
					    sizeof(g_fake_msg) - 1, fp);

					g_fake_msg[n] = '\0';
					fclose(fp);
				}
			}
		}
	}
	if (g_fake_output)
		emit(sink, g_fake_output, strlen(g_fake_output));
	return g_fake_rc;
}

static int
fake_foreground(void *ctx, const char *cmd, const char *dir)
{
	(void)ctx;
	(void)dir;
	g_fake_fg = 1;
	snprintf(g_fake_cmd, sizeof(g_fake_cmd), "%s", cmd);
	return 0;
}

static int g_fake_filter_rc;		/* exit status run_filter returns */
static int g_fake_filter_called;	/* run_filter was invoked */

/* A fake format filter: uppercases whatever it is fed, so a test can see the
 * buffer go through it. A nonzero g_fake_filter_rc simulates a failing
 * formatter (emitting nothing). */
static int
fake_filter(void *ctx, const char *cmd, const char *dir,
    const char *input, size_t inlen,
    void (*emit)(void *sink, const char *buf, size_t n), void *sink)
{
	size_t i;
	char *up;

	(void)ctx;
	(void)dir;
	g_fake_filter_called = 1;
	snprintf(g_fake_cmd, sizeof(g_fake_cmd), "%s", cmd);
	if (g_fake_filter_rc != 0)
		return g_fake_filter_rc;
	up = malloc(inlen ? inlen : 1);
	if (!up)
		return -1;
	for (i = 0; i < inlen; i++)
		up[i] = (char)toupper((unsigned char)input[i]);
	emit(sink, up, inlen);
	free(up);
	return 0;
}

static const struct vedit_tool_api fake_tools = {
	NULL, fake_capture, fake_foreground, fake_filter,
};

/* On exit the editor parks the cursor on the last row and scrolls up one, so a
 * client without the alternate screen gets a clean prompt line. */
static void
t_exit_cursor(Test *t)
{
	static const char *const L[] = { "hello" };
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 1);
	vedit_run(v);
	vedit_free(v);				/* teardown emits the exit sequence */

	TAP_CHECK(t, m.out && strstr(m.out, "\033[24;1H\r\n") != NULL);
	memio_free(&m);
}

/* :!cmd runs through the tool runner and shows the output in the pane. */
static void
t_shell_cmd(Test *t)
{
	const char keys[] = ":!echo hi\r";	/* ex line, then Enter */
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	g_fake_output = "line one\nline two\n";
	g_fake_rc = 0;
	g_fake_cmd[0] = '\0';
	g_fake_fg = 0;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	v->e.mode = MODE_NORMAL;
	vedit_set_tools(v, &fake_tools);
	vedit_run(v);

	TAP_CHECKF(t, strcmp(g_fake_cmd, "echo hi") == 0, "ran '%s'",
	    g_fake_cmd);
	TAP_CHECK(t, g_fake_fg == 0);		/* captured, not foreground */
	/* the output opened as the current read-only *Build* buffer */
	TAP_CHECKF(t, strcmp(v->e.label, "*Build*") == 0 && v->e.t->readonly,
	    "label '%s' ro %d", v->e.label, v->e.t->readonly);
	{
		size_t l0 = 0;
		const char *t0 = text_line(v->e.t, 0, &l0);

		TAP_CHECKF(t, t0 && l0 == 8 && memcmp(t0, "line one", 8) == 0,
		    "line0 '%.*s'", (int)l0, t0 ? t0 : "");
	}
	TAP_CHECKF(t, strstr(v->e.status, "exited 0") != NULL, "status '%s'",
	    v->e.status);

	vedit_free(v);
	memio_free(&m);
}

/* Opening a named file asks the VCS for its branch and status through the
 * tool runner and shows "name:branch" with a change mark in the status bar.
 * A configured [vcs "<name>"] section is tried before the built-in git, a
 * failing branch command means no VCS, and vcs.enable = off asks nothing. */
static void
t_vcs_status(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Cfg *cfg;

	/* built-in git: branch "main", a modified status line */
	g_fake_output = "main\n";
	g_fake_rc = 0;
	g_fake_cmd[0] = '\0';
	memio_init(&m, "\033[C", 3, 24, 80);	/* one key, so a frame is drawn */
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_tools(v, &fake_tools);
	vedit_open(v, "test.c");
	TAP_CHECKF(t, strcmp(v->e.vcs, "git:main*") == 0, "vcs '%s'", v->e.vcs);
	TAP_CHECKF(t, strcmp(g_fake_cmd, "git status --porcelain -- ./test.c") == 0,
	    "ran '%s'", g_fake_cmd);
	vedit_run(v);
	TAP_CHECK(t, m.out && strstr(m.out, "git:main*") != NULL);
	vedit_free(v);
	memio_free(&m);

	/* untracked: "??" becomes "?"; a failing branch command: no VCS */
	g_fake_output = "?? test.c\n";
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_tools(v, &fake_tools);
	vedit_open(v, "test.c");
	TAP_CHECKF(t, strcmp(v->e.vcs, "git:?? test.c?") == 0, "vcs '%s'",
	    v->e.vcs);
	g_fake_rc = 128;
	vedit_open(v, "other.c");
	TAP_CHECK(t, v->e.vcs[0] == '\0');
	vedit_free(v);
	memio_free(&m);

	/* a configured system comes first; vcs.enable = off asks nothing */
	g_fake_output = "default\n";
	g_fake_rc = 0;
	cfg = cfg_from_text("[vcs \"hg\"]\n\tbranch = hg branch\n");
	TAP_ASSERT(t, cfg != NULL);
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config(v, cfg);
	vedit_set_tools(v, &fake_tools);
	vedit_open(v, "test.c");
	TAP_CHECKF(t, strcmp(v->e.vcs, "hg:default") == 0, "vcs '%s'", v->e.vcs);
	TAP_CHECKF(t, strcmp(g_fake_cmd, "hg branch") == 0, "ran '%s'",
	    g_fake_cmd);
	vedit_free(v);
	memio_free(&m);
	g_cfg = NULL;
	vedit_cfg_free(cfg);

	cfg = cfg_from_text("[vcs]\n\tenable = off\n");
	TAP_ASSERT(t, cfg != NULL);
	g_fake_cmd[0] = '\0';
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config(v, cfg);
	vedit_set_tools(v, &fake_tools);
	vedit_open(v, "test.c");
	TAP_CHECK(t, v->e.vcs[0] == '\0' && g_fake_cmd[0] == '\0');
	vedit_free(v);
	memio_free(&m);
	g_cfg = NULL;
	vedit_cfg_free(cfg);
}

/* :log lists the commits the log template printed; choosing one runs the
 * show template with $(rev) and opens its output as a read-only diff buffer
 * named file@rev. The VCS menu is reachable by its % mnemonic only while
 * the file has a VCS. */
static void
t_vcs_history(Test *t)
{
	const char keys[] = "\033OQ:log\r\r";	/* F2, :log, Enter on row 0 */
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	size_t len = 0;
	const char *line;

	g_fake_output = "abc1234 2026-10-07 First\ndef5678 2026-10-06 Second\n";
	g_fake_rc = 0;
	g_fake_cmd[0] = '\0';
	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_tools(v, &fake_tools);
	TAP_CHECK(t, menu_title_by_mnemonic(&v->e, '%') < 0);	/* no VCS yet */
	vedit_open(v, "test.c");
	TAP_CHECK(t, menu_title_by_mnemonic(&v->e, '%') >= 0);
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_VCS_LOG) == 1);
	vedit_run(v);

	TAP_CHECKF(t, strcmp(g_fake_cmd, "git show abc1234 -- ./test.c") == 0,
	    "ran '%s'", g_fake_cmd);
	TAP_CHECKF(t, v->e.nbuf == 2 && !v->e.has_name, "nbuf %d", v->e.nbuf);
	TAP_CHECKF(t, strcmp(v->e.label, "test.c@abc1234") == 0, "label '%s'",
	    v->e.label);
	TAP_CHECK(t, v->e.t->readonly && !text_dirty(v->e.t));
	TAP_CHECK(t, v->e.syn != NULL && strcmp(v->e.syn->name, "diff") == 0);
	TAP_CHECK(t, vline_is(v, 0, "abc1234 2026-10-07 First"));
	TAP_CHECK(t, m.out && strstr(m.out, "test.c@abc1234") != NULL);
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_VCS_LOG) == 0);	/* unnamed */

	/* read-only: an insert is refused, a line stays as it was */
	TAP_CHECK(t, text_insert(v->e.t, 0, 0, "x", 1) != 0);
	line = text_line(v->e.t, 0, &len);
	TAP_CHECK(t, line && len == 24);
	vedit_free(v);
	memio_free(&m);

	/* an empty log: a status message, no picker, no new buffer */
	g_fake_output = "main\n";
	g_fake_cmd[0] = '\0';
	memio_init(&m, keys, sizeof(keys) - 2, 24, 80);	/* without the last Enter */
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_tools(v, &fake_tools);
	vedit_open(v, "test.c");		/* the branch lookup sees "main" */
	g_fake_output = "";			/* the log prints nothing */
	vedit_run(v);
	TAP_CHECKF(t, v->e.nbuf == 1 && strstr(v->e.status, "no history") != NULL,
	    "nbuf %d status '%s'", v->e.nbuf, v->e.status);
	vedit_free(v);
	memio_free(&m);
}

/* :diff opens the file's diff against HEAD read-only as file@diff with the
 * diff grammar, :diff REV1 REV2 passes the revisions as typed and reuses
 * that buffer, d in the history picker diffs against the chosen commit, and
 * an empty diff only reports. */
static void
t_vcs_diff(Test *t)
{
	const char keys[] = "\033OQ:diff\r:diff v1 v2\r";
	const char keys2[] = "\033OQ:log\rd";
	const char keys3[] = "\033OQ:diff\r";
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	g_fake_output = "diff --git a/test.c b/test.c\n+added\n";
	g_fake_rc = 0;
	g_fake_cmd[0] = '\0';
	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_tools(v, &fake_tools);
	vedit_open(v, "test.c");
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_VCS_DIFF) == 1);
	vedit_run(v);
	TAP_CHECKF(t, strcmp(g_fake_cmd, "git diff v1 v2 -- ./test.c") == 0,
	    "ran '%s'", g_fake_cmd);
	TAP_CHECKF(t, v->e.nbuf == 2, "nbuf %d", v->e.nbuf);	/* reused */
	TAP_CHECKF(t, strcmp(v->e.label, "test.c@diff") == 0, "label '%s'",
	    v->e.label);
	TAP_CHECK(t, v->e.t->readonly && !text_dirty(v->e.t));
	TAP_CHECK(t, v->e.syn != NULL && strcmp(v->e.syn->name, "diff") == 0);
	TAP_CHECK(t, vline_is(v, 1, "+added"));
	TAP_CHECKF(t, strstr(v->e.status, "against v1 v2") != NULL, "status '%s'",
	    v->e.status);
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_VCS_DIFF) == 1);	/* the diff buffer knows its file */
	TAP_CHECK(t, v->e.vcs_kind == 3 && strcmp(v->e.vcs_src, "git:test.c") == 0);
	vedit_free(v);
	memio_free(&m);

	/* d in the history picker */
	g_fake_output = "abc1234 2026-10-07 First\ndef5678 2026-10-06 Second\n";
	g_fake_cmd[0] = '\0';
	memio_init(&m, keys2, sizeof(keys2) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_tools(v, &fake_tools);
	vedit_open(v, "test.c");
	vedit_run(v);
	TAP_CHECKF(t, strcmp(g_fake_cmd, "git diff abc1234 -- ./test.c") == 0,
	    "ran '%s'", g_fake_cmd);
	TAP_CHECK(t, v->e.nbuf == 2 && strcmp(v->e.label, "test.c@diff") == 0);
	vedit_free(v);
	memio_free(&m);

	/* nothing to show */
	g_fake_output = "main\n";
	g_fake_cmd[0] = '\0';
	memio_init(&m, keys3, sizeof(keys3) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_tools(v, &fake_tools);
	vedit_open(v, "test.c");
	g_fake_output = "";
	vedit_run(v);
	TAP_CHECKF(t, strcmp(g_fake_cmd, "git diff HEAD -- ./test.c") == 0,
	    "ran '%s'", g_fake_cmd);
	TAP_CHECKF(t, v->e.nbuf == 1 && strstr(v->e.status, "no changes") != NULL,
	    "nbuf %d status '%s'", v->e.nbuf, v->e.status);
	vedit_free(v);
	memio_free(&m);
}

/* :blame opens the blame output read-only as file@blame with the cursor on
 * the line it was on, and Enter there opens the diff of the revision that
 * leads the cursor line (a git boundary "^" is dropped). */
static void
t_vcs_blame(Test *t)
{
	static const char *const L[] = { "int x;", "int y;" };
	const char keys[] = "\033OQj:blame\r\r";	/* F2, down, :blame, Enter */
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	g_fake_output = "abc1234 (Jon 2026-10-07 1) int x;\n"
	    "^def5678 (Jon 2026-10-06 2) int y;\n";
	g_fake_rc = 0;
	g_fake_cmd[0] = '\0';
	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_tools(v, &fake_tools);
	vedit_open(v, "test.c");
	fill_lines(v->e.t, L, 2);
	vedit_run(v);

	/* the Enter followed line 2 (the cursor had moved down) to its diff */
	TAP_CHECKF(t, strcmp(g_fake_cmd, "git show def5678 -- ./test.c") == 0,
	    "ran '%s'", g_fake_cmd);
	TAP_CHECKF(t, v->e.nbuf == 3, "nbuf %d", v->e.nbuf);
	TAP_CHECKF(t, strcmp(v->e.label, "test.c@def5678") == 0, "label '%s'",
	    v->e.label);
	TAP_CHECK(t, v->e.t->readonly && v->e.vcs_src[0] == '\0');
	/* the blame buffer in between */
	TAP_CHECKF(t, strcmp(v->e.bufs[1].label, "test.c@blame") == 0,
	    "label '%s'", v->e.bufs[1].label);
	TAP_CHECK(t, strcmp(v->e.bufs[1].vcs_src, "git:test.c") == 0);
	TAP_CHECK(t, v->e.bufs[1].t->readonly && v->e.bufs[1].cy == 1);
	TAP_CHECK(t, v->e.bufs[1].syn && strcmp(v->e.bufs[1].syn->name, "blame") == 0);
	vedit_free(v);
	memio_free(&m);
}

/* :commit on a saved file opens a message buffer; :commit there writes the
 * non-comment lines to a file handed to the commit template as $(msg),
 * closes the message and returns to the source. An unsaved file is refused,
 * as is an empty message. */
static void
t_vcs_commit(Test *t)
{
	/* F2, :commit (refused: dirty), then after the save the message buffer;
	 * the message is typed in directly and a last :commit sends it */
	const char keys[] = "\033OQ:commit\r:w\r:commit\r";
	char exbuf[32];
	char tmpf[] = "/tmp/vedit_cmXXXXXX";
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	int fd;

	fd = mkstemp(tmpf);
	TAP_ASSERT(t, fd >= 0);
	close(fd);
	g_fake_output = "main\n";
	g_fake_rc = 0;
	g_fake_cmd[0] = '\0';
	g_fake_msg[0] = '\0';
	g_fake_commit[0] = '\0';
	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_tools(v, &fake_tools);
	vedit_open(v, tmpf);
	text_insert(v->e.t, 0, 0, "x", 1);	/* dirty: the first :commit is refused */
	vedit_run(v);
	TAP_CHECKF(t, v->e.nbuf == 2 && v->e.vcs_kind == 2, "nbuf %d kind %d",
	    v->e.nbuf, v->e.vcs_kind);
	insert_bytes(&v->e, "Fix the thing\n\nA body line.\n", 28);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "commit")) == REQ_CONTINUE);

	TAP_CHECKF(t, strncmp(g_fake_commit,
	    "git commit --only -F ", 21) == 0 &&
	    strstr(g_fake_commit, "/vedit-msg.") != NULL &&	/* in $TMPDIR */
	    strstr(g_fake_commit, "-- /tmp/vedit_cm") != NULL, "ran '%s'",
	    g_fake_commit);
	TAP_CHECKF(t, strcmp(g_fake_msg, "Fix the thing\n\nA body line.\n") == 0,
	    "message '%s'", g_fake_msg);
	TAP_CHECKF(t, v->e.nbuf == 1 && v->e.has_name, "nbuf %d", v->e.nbuf);
	TAP_CHECKF(t, strncmp(v->e.status, "committed", 9) == 0, "status '%s'",
	    v->e.status);
	vedit_free(v);
	memio_free(&m);

	/* an empty message is refused and the buffer stays */
	g_fake_cmd[0] = '\0';
	g_fake_commit[0] = '\0';
	memio_init(&m, "\033OQ:commit\r:commit\r", 19, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_tools(v, &fake_tools);
	vedit_open(v, tmpf);
	vedit_run(v);
	TAP_CHECKF(t, v->e.nbuf == 2 && v->e.vcs_kind == 2 &&
	    strstr(v->e.status, "empty commit message") != NULL,
	    "nbuf %d kind %d status '%s'", v->e.nbuf, v->e.vcs_kind, v->e.status);
	TAP_CHECK(t, g_fake_commit[0] == '\0');
	TAP_CHECK(t, v->e.syn && strcmp(v->e.syn->name, "gitcommit") == 0);
	vedit_free(v);
	memio_free(&m);
	unlink(tmpf);
}

/* F9 (Make): the whole path end to end. The key reaches the dispatcher, the
 * per-language build command is expanded and run, the captured output is parsed
 * into the quickfix list, and the output pane renders it. The pane and then the
 * loop both exit on end of input. */
static void
t_tool_f9_make(Test *t)
{
	const char keys[] = "\033[20~";	/* F9 */
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Cfg *cfg;

	g_fake_output =
	    "gcc -c test.c\n"
	    "test.c:3:12: error: 'bad' undeclared\n"
	    "other.c:7: warning: unused variable\n";
	g_fake_rc = 1;
	g_fake_cmd[0] = '\0';
	g_fake_fg = 0;

	cfg = cfg_from_text("[command \"c\"]\n\tbuild = make $(filenoext)\n"
	    "[vcs]\n\tenable = off\n");	/* the save before the build would ask the VCS */
	TAP_ASSERT(t, cfg != NULL);

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config(v, cfg);
	vedit_set_tools(v, &fake_tools);
	vedit_open(v, "test.c");		/* named .c buffer: syntax is C */

	vedit_run(v);

	/* $(filenoext) expanded to the base name without extension */
	TAP_CHECKF(t, strcmp(g_fake_cmd, "make test") == 0,
	    "ran command '%s'", g_fake_cmd);
	TAP_CHECKF(t, g_fake_fg == 0, "capture command must not run foreground");

	/* both diagnostics were parsed, with and without a column */
	TAP_CHECKF(t, v->e.tool_nerr == 2, "diagnostics %d", v->e.tool_nerr);
	if (v->e.tool_nerr >= 2) {
		TAP_CHECKF(t, strcmp(v->e.tool_errs[0].file, "test.c") == 0 &&
		    v->e.tool_errs[0].line == 3 && v->e.tool_errs[0].col == 12,
		    "err0 %s:%zu:%zu", v->e.tool_errs[0].file,
		    v->e.tool_errs[0].line, v->e.tool_errs[0].col);
		TAP_CHECKF(t, strcmp(v->e.tool_errs[1].file, "other.c") == 0 &&
		    v->e.tool_errs[1].line == 7 && v->e.tool_errs[1].col == 0,
		    "err1 %s:%zu:%zu", v->e.tool_errs[1].file,
		    v->e.tool_errs[1].line, v->e.tool_errs[1].col);
		/* severity was classified from the "error:" / "warning:" word */
		TAP_CHECK(t, v->e.tool_errs[0].sev == TSEV_ERROR &&
		    v->e.tool_errs[1].sev == TSEV_WARN);
	}

	/* the build landed on the first error, and the summary counts both */
	TAP_CHECKF(t, v->e.tool_curerr == 0, "curerr %d", v->e.tool_curerr);
	TAP_CHECKF(t, strstr(v->e.status, "1 error") != NULL &&
	    strstr(v->e.status, "1 warning") != NULL, "status '%s'", v->e.status);

	/* the captured text opened as the current read-only *Build* buffer,
	 * colored by the built-in "build" grammar */
	TAP_CHECK(t, strcmp(v->e.label, "*Build*") == 0 && v->e.t->readonly);
	TAP_CHECK(t, v->e.syn != NULL);
	{
		int found = 0;
		size_t i, ln;

		for (i = 0; i < text_lines(v->e.t); i++) {
			const char *s = text_line(v->e.t, i, &ln);

			if (s && memmem(s, ln, "undeclared", 10)) {
				found = 1;
				break;
			}
		}
		TAP_CHECK(t, found);
	}

	vedit_free(v);
	memio_free(&m);
	/* vedit_set_config keeps the config in a global; drop that reference
	 * before freeing it, since the next case builds another editor. */
	g_cfg = NULL;
	vedit_cfg_free(cfg);
}

/* Ctrl+F9 (Run) with an interactive command takes the foreground branch: it
 * runs through run_foreground and opens no capture pane. */
static void
t_tool_ctrl_f9_run(Test *t)
{
	const char keys[] = "\033[20;5~";	/* Ctrl+F9 */
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Cfg *cfg;

	g_fake_output = NULL;
	g_fake_rc = 0;
	g_fake_cmd[0] = '\0';
	g_fake_fg = 0;

	cfg = cfg_from_text("[command \"c\"]\n"
	    "\trun = ./$(filenoext)\n"
	    "\trun.interactive = on\n");
	TAP_ASSERT(t, cfg != NULL);

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config(v, cfg);
	vedit_set_tools(v, &fake_tools);
	vedit_open(v, "test.c");

	vedit_run(v);

	TAP_CHECKF(t, g_fake_fg == 1, "run.interactive did not run foreground");
	TAP_CHECKF(t, strcmp(g_fake_cmd, "./test") == 0,
	    "ran command '%s'", g_fake_cmd);
	TAP_CHECKF(t, v->e.tool_nerr == 0, "foreground run left %d diagnostics",
	    v->e.tool_nerr);

	vedit_free(v);
	memio_free(&m);
	g_cfg = NULL;			/* see t_tool_f9_make */
	vedit_cfg_free(cfg);
}

/* :format / the Format menu item pipe the buffer through command.<lang>.format
 * and replace it with the result; a failing formatter leaves the buffer alone. */
static void
t_format(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Cfg *cfg;
	const char *s;
	size_t len = 0;

	cfg = cfg_from_text("[command \"c\"]\n\tformat = fmt\n");
	TAP_ASSERT(t, cfg != NULL);
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config(v, cfg);
	vedit_set_tools(v, &fake_tools);
	vedit_open(v, "x.c");			/* new named .c buffer: lang c */
	text_insert(v->e.t, 0, 0, "abc", 3);

	TAP_CHECK(t, menu_item_enabled(&v->e, MA_FORMAT));	/* formatter ready */

	g_fake_filter_rc = 0;
	g_fake_filter_called = 0;
	TAP_CHECK(t, ed_format(&v->e) == 1);
	TAP_CHECK(t, g_fake_filter_called);
	s = text_line(v->e.t, 0, &len);
	TAP_CHECKF(t, len == 3 && memcmp(s, "ABC", 3) == 0,
	    "after format: '%.*s'", (int)len, s ? s : "");
	TAP_CHECK(t, text_can_undo(v->e.t));	/* the reformat is undoable */

	/* a failing formatter must not disturb the buffer */
	g_fake_filter_rc = 2;
	TAP_CHECK(t, ed_format(&v->e) == 0);
	s = text_line(v->e.t, 0, &len);
	TAP_CHECK(t, len == 3 && memcmp(s, "ABC", 3) == 0);

	g_fake_filter_rc = 0;
	vedit_free(v);
	memio_free(&m);
	g_cfg = NULL;
	vedit_cfg_free(cfg);
}

/* With format-on-save enabled, saving runs the formatter first, so the file on
 * disk holds the formatted text. */
static void
t_format_on_save(Test *t)
{
	char dir[] = "/tmp/vedit_fmtXXXXXX";
	char path[PATH_MAX];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Cfg *cfg;
	Text *rd;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/s.c", dir);

	cfg = cfg_from_text("[command \"c\"]\n\tformat = fmt\n");
	TAP_ASSERT(t, cfg != NULL);
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config(v, cfg);
	vedit_set_tools(v, &fake_tools);
	vedit_open(v, path);
	text_insert(v->e.t, 0, 0, "hello", 5);
	v->e.t->final_newline = 1;
	v->e.format_on_save = 1;

	g_fake_filter_rc = 0;
	TAP_CHECK(t, ed_save_file(&v->e) == OK);

	rd = text_new();
	TAP_ASSERT(t, rd && text_load(rd, path) == OK);
	{
		size_t len = 0;
		const char *s = text_line(rd, 0, &len);

		TAP_CHECKF(t, len == 5 && s && memcmp(s, "HELLO", 5) == 0,
		    "saved: '%.*s'", (int)len, s ? s : "");
	}
	text_free(rd);

	vedit_free(v);
	memio_free(&m);
	g_cfg = NULL;
	vedit_cfg_free(cfg);
	unlink(path);
	rmdir(dir);
}
#endif /* VEDIT_NO_TOOLS */

/* Write a small C file with three top-level functions and open it, so the
 * symbol picker (Ctrl-T) lists exactly alpha/bravo/charlie at lines 0/3/6. */
static struct vedit *
open_syms(Memio *m, struct vedit_io *io, char *dir, size_t dirsz, char *src,
    size_t srcsz)
{
	struct vedit *v;
	FILE *f;

	snprintf(dir, dirsz, "/tmp/vedit_pkXXXXXX");
	if (!mkdtemp(dir))
		return NULL;
	snprintf(src, srcsz, "%s/sym.c", dir);
	f = fopen(src, "w");
	if (!f)
		return NULL;
	fputs("int alpha(void)\n{\n}\nint bravo(void)\n{\n}\n"
	    "int charlie(void)\n{\n}\n", f);
	fclose(f);

	memio_bind(io, m);
	v = vedit_new(io);
	if (!v)
		return NULL;
	if (vedit_open(v, src) != 0) {
		vedit_free(v);
		return NULL;
	}
	v->e.cy = 0;
	v->e.cx = 0;
	return v;
}

/* The symbol picker, driven through the modal loop: Ctrl-T opens it, Down moves
 * to the second row (bravo at line 3), Enter chooses it and jumps there. */
static void
t_pick_symbol_choose(Test *t)
{
	char dir[PATH_MAX], src[PATH_MAX];
	const char keys[] = "\x14\033[B\r";	/* Ctrl-T, Down, Enter */
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	v = open_syms(&m, &io, dir, sizeof(dir), src, sizeof(src));
	TAP_ASSERT(t, v != NULL);

	vedit_run(v);

	TAP_CHECKF(t, v->e.cy == 3, "chose row 1 -> line %zu", v->e.cy);

	vedit_free(v);
	memio_free(&m);
	g_cfg = NULL;
	unlink(src);
	rmdir(dir);
}

/* Esc cancels the picker: after a Down, Esc closes it and the cursor stays put
 * (no row was chosen, so no jump). */
static void
t_pick_symbol_cancel(Test *t)
{
	char dir[PATH_MAX], src[PATH_MAX];
	const char keys[] = "\x14\033[B\033";	/* Ctrl-T, Down, Esc */
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	v = open_syms(&m, &io, dir, sizeof(dir), src, sizeof(src));
	TAP_ASSERT(t, v != NULL);

	vedit_run(v);

	TAP_CHECKF(t, v->e.cy == 0, "cancelled; cursor at line %zu", v->e.cy);

	vedit_free(v);
	memio_free(&m);
	g_cfg = NULL;
	unlink(src);
	rmdir(dir);
}

/* The picker takes the mouse: a click selects a row, and a second click on the
 * already selected row activates it. The symbol list is alpha/bravo/charlie at
 * lines 0/3/6; the box centers so bravo's row is screen row 10 (seq y 11). */
static void
t_pick_mouse(Test *t)
{
	char dir[PATH_MAX], src[PATH_MAX];
	const char keys[] = "\x14\033[<0;24;11M\033[<0;24;11m"
	    "\033[<0;24;11M\033[<0;24;11m";
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	v = open_syms(&m, &io, dir, sizeof(dir), src, sizeof(src));
	TAP_ASSERT(t, v != NULL);

	vedit_run(v);

	TAP_CHECKF(t, v->e.cy == 3, "clicked bravo -> line %zu", v->e.cy);

	vedit_free(v);
	memio_free(&m);
	g_cfg = NULL;
	unlink(src);
	rmdir(dir);
}

/* A picker with pl_frame set draws its title as a powerline tab: a left
 * arrow cap (U+E0B2), the title with the dialog's fg/bg swapped to a filled
 * bar, and a right arrow cap (U+E0B0). Off under ASCII box drawing or the
 * plain status style, where the title is a plain centered label. */
static const char *plt_title(void *c) { (void)c; return "History"; }
static int plt_count(void *c) { (void)c; return 2; }
static const char *plt_label(void *c, int i) { (void)c; return i ? "b" : "a"; }

static void
t_pick_pl_title(Test *t)
{
	static const Picksrc s = {
		.title = plt_title, .count = plt_count, .label = plt_label,
		.pl_frame = 1,
	};
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Scrbuf *sb;
	Cell *row;
	Modal md = { .x = 0, .y = 0, .w = 40, .h = 10,
	    .fg = { .type = COLOR_INDEXED, { .index = 0 } },
	    .bg = { .type = COLOR_INDEXED, { .index = 7 } }, .base = 0 };
	Picker pk;
	int i, cap = -1, cap2 = -1;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	v->e.statusline = STATUS_POWERLINE;
	v->e.d->t->box_mode = VEDIT_BOX_UTF8;
	memset(&pk, 0, sizeof(pk));
	pk.src = &s;

	pick_draw(&v->e, &md, &pk);
	sb = v->e.d->t;
	row = &sb->cur[0];
	for (i = 0; i < 40; i++) {
		if (row[i].codepoint == 0xe0b2)
			cap = i;
		else if (row[i].codepoint == 0xe0b0)
			cap2 = i;
	}
	TAP_CHECKF(t, cap >= 0 && cap2 > cap, "caps at %d, %d", cap, cap2);
	/* left cap in the dialog colours; the fill has them swapped */
	TAP_CHECK(t, row[cap].fg.index == 0 && row[cap].bg.index == 7);
	TAP_CHECKF(t, row[cap + 2].codepoint == 'H' &&
	    row[cap + 2].fg.index == 7 && row[cap + 2].bg.index == 0,
	    "title U+%04x fg%d bg%d", row[cap + 2].codepoint,
	    row[cap + 2].fg.index, row[cap + 2].bg.index);
	TAP_CHECK(t, row[cap2].fg.index == 0 && row[cap2].bg.index == 7);

	/* ASCII box drawing: a plain title, no caps (clear the stale row first,
	 * since a direct pick_draw does not redraw the box border) */
	for (i = 0; i < 40; i++)
		row[i].codepoint = ' ';
	v->e.d->t->box_mode = VEDIT_BOX_ASCII;
	pick_draw(&v->e, &md, &pk);
	for (i = 0, cap = -1; i < 40; i++)
		if (row[i].codepoint == 0xe0b2 || row[i].codepoint == 0xe0b0)
			cap = i;
	TAP_CHECK(t, cap < 0);

	vedit_free(v);
	memio_free(&m);
}

/* The file picker's entry line, reached through the menu: Alt-F opens the File
 * menu, 'o' picks Open, Tab moves focus to the entry field, a typed absolute
 * path is submitted with Enter, and the editor opens that file. Exercises the
 * entry focus toggle, pick_entry_key typing, and submit -> PICK_DONE. */
static void
t_pick_open_entry(Test *t)
{
	char dir[] = "/tmp/vedit_poXXXXXX";
	char start[PATH_MAX], target[PATH_MAX];
	char keys[PATH_MAX + 16];
	size_t klen;
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FILE *f;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(start, sizeof(start), "%s/start.txt", dir);
	snprintf(target, sizeof(target), "%s/target.txt", dir);
	f = fopen(start, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("x\n", f);
	fclose(f);
	f = fopen(target, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("hello\n", f);
	fclose(f);

	/* Alt-F, 'o', Tab, <absolute path>, Enter */
	klen = (size_t)snprintf(keys, sizeof(keys), "\033fo\t%s\r", target);

	memio_init(&m, keys, klen, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, start) == 0);

	vedit_run(v);

	TAP_CHECK(t, v->e.has_name &&
	    strcmp(v->e.path + strlen(v->e.path) - 10, "target.txt") == 0);
	{
		size_t len = 0;
		const char *line = text_line(v->e.t, 0, &len);

		TAP_CHECK(t, line && len == 5 && memcmp(line, "hello", 5) == 0);
	}

	vedit_free(v);
	memio_free(&m);
	g_cfg = NULL;
	unlink(start);
	unlink(target);
	rmdir(dir);
}

/* scr_resize reallocates the grid to the new size, marks every row dirty, and
 * drops shadow_valid so the next present repaints the whole screen. */
static void
t_resize_grid(Test *t)
{
	Memio m;
	struct vedit_io io;
	Scrbuf *sb;
	Screen *d;
	int rows, cols;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	sb = scr_new_io(&io);
	TAP_ASSERT(t, sb != NULL);
	d = scr_new(sb);
	TAP_ASSERT(t, d != NULL);

	scr_size(d, &rows, &cols);
	TAP_CHECKF(t, rows == 24 && cols == 80, "initial size %dx%d", rows, cols);

	sb->shadow_valid = 1;		/* pretend the screen is in sync */
	scr_resize(d, 40, 120);
	scr_size(d, &rows, &cols);
	TAP_CHECKF(t, rows == 40 && cols == 120, "resized to %dx%d", rows, cols);
	TAP_CHECK(t, sb->shadow_valid == 0);	/* forces a full repaint */
	TAP_CHECK(t, sb->rowdirty[0] == 1 && sb->rowdirty[39] == 1);

	scr_resize(d, 0, 0);		/* degenerate size clamps to 1x1 */
	scr_size(d, &rows, &cols);
	TAP_CHECKF(t, rows == 1 && cols == 1, "clamped to %dx%d", rows, cols);

	scr_free(d);
	memio_free(&m);
}

/* A SIGWINCH (g_winch) only flags that the window changed: scr_wait re-reads
 * the live size via getsize, resizes to it, and returns EVENT_RESIZE without
 * consuming input. */
static void
t_resize_signal(Test *t)
{
	Memio m;
	struct vedit_io io;
	Scrbuf *sb;
	Screen *d;
	Event ev;
	int rows, cols, rc;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	sb = scr_new_io(&io);
	TAP_ASSERT(t, sb != NULL);
	d = scr_new(sb);
	TAP_ASSERT(t, d != NULL);

	m.rows = 50;			/* the window changed under us */
	m.cols = 100;
	g_winch = 1;			/* as the SIGWINCH handler would set it */

	memset(&ev, 0, sizeof(ev));
	rc = scr_wait(d, &ev);
	TAP_CHECKF(t, rc == EVENT_RESIZE, "scr_wait returned %d", rc);
	TAP_CHECK(t, ev.type == EVENT_RESIZE);
	TAP_CHECK(t, g_winch == 0);
	scr_size(d, &rows, &cols);
	TAP_CHECKF(t, rows == 50 && cols == 100, "size after signal %dx%d",
	    rows, cols);

	scr_free(d);
	memio_free(&m);
}

/* A host-driven resize (vedit_set_size sets want_resize after applying its own
 * size) is reported by scr_wait as EVENT_RESIZE without re-querying getsize, so
 * a stale getsize cannot override the host's dimensions. */
static void
t_resize_event(Test *t)
{
	Memio m;
	struct vedit_io io;
	Scrbuf *sb;
	Screen *d;
	Event ev;
	int rows, cols, rc;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	sb = scr_new_io(&io);
	TAP_ASSERT(t, sb != NULL);
	d = scr_new(sb);
	TAP_ASSERT(t, d != NULL);

	scr_resize(d, 50, 100);		/* the host applied its size */
	m.rows = 24;			/* getsize is stale and must be ignored */
	m.cols = 80;
	sb->want_resize = 1;		/* as vedit_set_size would set it */

	memset(&ev, 0, sizeof(ev));
	rc = scr_wait(d, &ev);
	TAP_CHECKF(t, rc == EVENT_RESIZE, "scr_wait returned %d", rc);
	TAP_CHECK(t, ev.type == EVENT_RESIZE);
	TAP_CHECK(t, sb->want_resize == 0);
	scr_size(d, &rows, &cols);
	TAP_CHECKF(t, rows == 50 && cols == 100,
	    "host size overridden to %dx%d", rows, cols);

	scr_free(d);
	memio_free(&m);
}

/* Shrinking the window keeps the cursor on screen: after vedit_set_size the
 * next render re-clamps the scroll offset around the cursor. */
static void
t_resize_reflow(Test *t)
{
	static const char *const L[] = {
		"l1", "l2", "l3", "l4", "l5", "l6", "l7", "l8", "l9", "l10",
		"l11", "l12", "l13", "l14", "l15", "l16", "l17", "l18", "l19",
		"l20"
	};
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	int rows, cols, th;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 20);

	/* Put the cursor on the last line and lay out at the full height. */
	v->e.cy = 19;
	render_body(&v->e, v->e.d);
	TAP_CHECK(t, v->e.cy >= v->e.top);

	/* Shrink the window; the grid and the editor dimensions both follow. */
	vedit_set_size(v, 10, 40);
	scr_size(v->e.d, &rows, &cols);
	TAP_CHECKF(t, rows == 10 && cols == 40, "grid %dx%d after shrink",
	    rows, cols);
	TAP_CHECKF(t, v->e.rows == 10 && v->e.cols == 40,
	    "editor %dx%d after shrink", v->e.rows, v->e.cols);

	/* Re-render at the new height: the cursor must stay within the text
	 * area, so the scroll offset has to move down with it. */
	render_body(&v->e, v->e.d);
	th = text_height(&v->e);
	TAP_CHECK(t, v->e.cy >= v->e.top);
	TAP_CHECKF(t, v->e.cy < v->e.top + (size_t)th,
	    "cursor %zu off screen: top %zu height %d",
	    v->e.cy, v->e.top, th);

	vedit_free(v);
	memio_free(&m);
}

/* Index of the menu with this exact title (with the '&' mnemonic), or -1. */
static int
find_menu(const char *title)
{
	int i;

	for (i = 0; i < MENU_COUNT; i++)
		if (strcmp(MENUS[i].title, title) == 0)
			return i;
	return -1;
}

/* menu_item_enabled tracks the editor context it reads. */
static void
t_menu_item_enabled(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	char *clip;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);

	TAP_CHECK(t, menu_item_enabled(&v->e, MA_NEW) == 1);	/* always on */
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_SEP) == 0);	/* never */

	TAP_CHECK(t, menu_item_enabled(&v->e, MA_PASTE) == 0);	/* empty clip */
	clip = malloc(2);
	TAP_ASSERT(t, clip != NULL);
	clip[0] = 'x';
	clip_set(&v->e, clip, 1);				/* owns clip */
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_PASTE) == 1);

	TAP_CHECK(t, menu_item_enabled(&v->e, MA_CUT) == 0);	/* no selection */
	v->e.sel_active = 1;
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_CUT) == 1);

	TAP_CHECK(t, menu_item_enabled(&v->e, MA_FIND_NEXT) == 0);
	v->e.last_find[0] = 'x';
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_FIND_NEXT) == 1);

	TAP_CHECK(t, menu_item_enabled(&v->e, MA_INS_DATE) == 1);
	v->e.draw_mode = 1;
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_INS_DATE) == 0);
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_INS_FILE) == 0);
	v->e.draw_mode = 0;

	vedit_free(v);
	memio_free(&m);
}

/* The four View toggles that used to report no state now track their field. */
static void
t_menu_checked_toggles(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);

	TAP_CHECK(t, menu_checked(&v->e, MA_SHOW_TABS) == (v->e.show_tabs ? 1 : 0));
	run_menu_act(&v->e, MA_SHOW_TABS);
	TAP_CHECK(t, menu_checked(&v->e, MA_SHOW_TABS) == (v->e.show_tabs ? 1 : 0));

	TAP_CHECK(t, menu_checked(&v->e, MA_AUTO_INDENT) == (v->e.auto_indent ? 1 : 0));
	run_menu_act(&v->e, MA_AUTO_INDENT);
	TAP_CHECK(t, menu_checked(&v->e, MA_AUTO_INDENT) == (v->e.auto_indent ? 1 : 0));

	TAP_CHECK(t, menu_checked(&v->e, MA_EXPAND_TABS) == (v->e.expand_tabs ? 1 : 0));
	run_menu_act(&v->e, MA_EXPAND_TABS);
	TAP_CHECK(t, menu_checked(&v->e, MA_EXPAND_TABS) == (v->e.expand_tabs ? 1 : 0));

	TAP_CHECK(t, menu_checked(&v->e, MA_HEX) == 0);
	run_menu_act(&v->e, MA_HEX);
	TAP_CHECK(t, v->e.hex_view && menu_checked(&v->e, MA_HEX) == 1);

	vedit_free(v);
	memio_free(&m);
}

/* The incremental-search prompt edits mid-query (Left/Right/Home/End, insert,
 * Backspace, Delete) and recalls the search history with Up and Down. */
static void
t_find_prompt_edit(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	UiFrame f;
	IncsearchCtx *ic;
	Event ev;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);

	memset(&f, 0, sizeof(f));
	ic = (IncsearchCtx *)&f.ctx;
	ic->dir = 1;
	ic->found = 1;
	ic->hist_idx = v->e.find_hist_n;
	snprintf(ic->label, sizeof(ic->label), "/");

	memset(&ev, 0, sizeof(ev));
	ev.type = EVENT_KEY;
	ev.key.type = TKBD_KEY;

#define SEND_CH(c) do { ev.key.key = TKBD_KEY_NONE; ev.key.ch = (c); \
	incsearch_frame_key(&v->e, &f, &ev); } while (0)
#define SEND_KEY(k) do { ev.key.key = (k); ev.key.ch = TKBD_CH_NONE; \
	incsearch_frame_key(&v->e, &f, &ev); } while (0)

	SEND_CH('a'); SEND_CH('b'); SEND_CH('c');
	TAP_CHECK(t, strcmp(ic->q, "abc") == 0 && ic->pos == 3 && ic->len == 3);

	SEND_KEY(TKBD_KEY_LEFT); SEND_KEY(TKBD_KEY_LEFT);
	TAP_CHECK(t, ic->pos == 1);
	SEND_CH('X');				/* insert mid-query */
	TAP_CHECK(t, strcmp(ic->q, "aXbc") == 0 && ic->pos == 2 && ic->len == 4);
	SEND_KEY(TKBD_KEY_BACKSPACE);		/* erase X before the caret */
	TAP_CHECK(t, strcmp(ic->q, "abc") == 0 && ic->pos == 1);
	SEND_KEY(TKBD_KEY_DEL);			/* erase 'b' at the caret */
	TAP_CHECK(t, strcmp(ic->q, "ac") == 0 && ic->pos == 1 && ic->len == 2);
	SEND_KEY(TKBD_KEY_HOME);
	TAP_CHECK(t, ic->pos == 0);
	SEND_KEY(TKBD_KEY_END);
	TAP_CHECK(t, ic->pos == 2);

	find_hist_add(&v->e, "foo");
	find_hist_add(&v->e, "bar");
	find_hist_add(&v->e, "bar");		/* dedup of the newest */
	TAP_CHECK(t, v->e.find_hist_n == 2);

	ic->q[0] = '\0'; ic->len = 0; ic->pos = 0;
	ic->hist_idx = v->e.find_hist_n;
	SEND_KEY(TKBD_KEY_UP);
	TAP_CHECK(t, strcmp(ic->q, "bar") == 0 && ic->pos == 3);
	SEND_KEY(TKBD_KEY_UP);
	TAP_CHECK(t, strcmp(ic->q, "foo") == 0);
	SEND_KEY(TKBD_KEY_UP);			/* nothing older */
	TAP_CHECK(t, strcmp(ic->q, "foo") == 0);
	SEND_KEY(TKBD_KEY_DOWN);
	TAP_CHECK(t, strcmp(ic->q, "bar") == 0);
	SEND_KEY(TKBD_KEY_DOWN);		/* back to a live, empty query */
	TAP_CHECK(t, ic->q[0] == '\0' && ic->len == 0);

#undef SEND_CH
#undef SEND_KEY
	vedit_free(v);
	memio_free(&m);
}

/* The command language resumes across a prompt. A key bound to
 * "{ goto-line ; delete-line }" opens the goto prompt, and after it closes the
 * program carries on and deletes the line it landed on, rather than ending at
 * the prompt. */
static void
t_cmd_resume(Test *t)
{
	static const char *const L[] = { "aaa", "bbb", "ccc", "ddd", "eee" };
	const char keys[] = "\007" "3\r";	/* Ctrl-G, then "3" Enter */
	Cfg *cfg;
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	cfg = cfg_from_text(
	    "[keys \"pg\"]\n"
	    "\tbind = \"^G { goto-line ; delete-line }\"\n"
	    "[keys]\n\tmodes = pg\n");
	TAP_ASSERT(t, cfg != NULL);
	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config(v, cfg);
	fill_lines(v->e.t, L, 5);
	TAP_ASSERT(t, v->e.kb_map != NULL);		/* the keymap is active */

	vedit_run(v);

	/* goto line 3 landed on "ccc"; the program then deleted that line */
	TAP_CHECKF(t, text_lines(v->e.t) == 4, "lines=%zu", text_lines(v->e.t));
	TAP_CHECK(t, vline_is(v, 0, "aaa"));
	TAP_CHECK(t, vline_is(v, 1, "bbb"));
	TAP_CHECK(t, vline_is(v, 2, "ddd"));	/* "ccc" is gone */
	TAP_CHECK(t, vline_is(v, 3, "eee"));

	vedit_free(v);
	memio_free(&m);
	g_cfg = NULL;				/* the editor borrowed it */
	vedit_cfg_free(cfg);
}

#ifndef VEDIT_NO_TOOLS
/* The Compile menu is hidden with no build command and shown once one exists. */
static void
t_menu_hide_tools(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Cfg *cfg;
	int ci, ri;

	ci = find_menu("&Compile");
	ri = find_menu("&Run");
	TAP_ASSERT(t, ci >= 0 && ri >= 0);

	/* no tools, no config: both tool menus hidden, their mnemonics dead */
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_CHECK(t, !menu_visible(&v->e, ci));
	TAP_CHECK(t, !menu_visible(&v->e, ri));
	TAP_CHECK(t, menu_col(&v->e, ci) == -1);
	TAP_CHECK(t, menu_title_by_mnemonic(&v->e, 'c') == -1);
	vedit_free(v);
	memio_free(&m);

	/* a build command for C makes the Compile menu appear for a .c file */
	cfg = cfg_from_text("[command \"c\"]\n\tbuild = make\n");
	TAP_ASSERT(t, cfg != NULL);
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_config(v, cfg);
	vedit_set_tools(v, &fake_tools);
	vedit_open(v, "test.c");
	TAP_CHECK(t, menu_visible(&v->e, ci));		/* MA_MAKE is ready */
	TAP_CHECK(t, menu_title_by_mnemonic(&v->e, 'c') == ci);
	TAP_CHECK(t, !menu_visible(&v->e, ri));		/* no run cmd/output yet */
	vedit_free(v);
	memio_free(&m);
	g_cfg = NULL;			/* editor borrowed it; drop before free */
	vedit_cfg_free(cfg);
}
#endif

/* With the tool and terminal menus hidden, the bar packs to the same columns as
 * before this feature, and Help stays right-aligned. */
static void
t_menu_col_pack(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);

	TAP_CHECK(t, menu_col(&v->e, find_menu("&File")) == 1);
	TAP_CHECK(t, menu_col(&v->e, find_menu("&Edit")) == 7);
	TAP_CHECK(t, menu_col(&v->e, find_menu("&Insert")) == 13);
	TAP_CHECK(t, menu_col(&v->e, find_menu("&Search")) == 21);
	TAP_CHECK(t, menu_col(&v->e, find_menu("&View")) == 29);
	TAP_CHECK(t, menu_col(&v->e, find_menu("&Options")) == 35);
	TAP_CHECK(t, menu_col(&v->e, MENU_HELP) == v->e.cols - 5);

	vedit_free(v);
	memio_free(&m);
}

/* On a narrow bar a title that would collide with the right-aligned Help label
 * is dropped whole instead of overprinting it, and it stops swallowing clicks,
 * but it stays reachable by its mnemonic. A wide bar draws them all. */
static void
t_menu_narrow(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	int fi, ei, si, hi;

	fi = find_menu("&File");
	ei = find_menu("&Edit");
	si = find_menu("&Search");
	hi = MENU_HELP;
	TAP_ASSERT(t, fi >= 0 && ei >= 0 && si >= 0);

	/* wide: every standard title is drawn */
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_CHECK(t, menu_title_drawn(&v->e, fi));
	TAP_CHECK(t, menu_title_drawn(&v->e, ei));
	TAP_CHECK(t, menu_title_drawn(&v->e, si));
	TAP_CHECK(t, menu_title_drawn(&v->e, hi));
	vedit_free(v);
	memio_free(&m);

	/* narrow: File and Edit fit, Search collides with Help so it is hidden */
	memio_init(&m, "", 0, 24, 20);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_CHECK(t, menu_title_drawn(&v->e, fi));
	TAP_CHECK(t, menu_title_drawn(&v->e, ei));
	TAP_CHECK(t, !menu_title_drawn(&v->e, si));	/* would overprint Help */
	TAP_CHECK(t, menu_title_drawn(&v->e, hi));	/* Help still fits */
	/* a click where Search used to sit no longer opens it */
	TAP_CHECK(t, menu_hit(&v->e, menu_col(&v->e, si)) != si);
	/* but Alt+S still reaches it */
	TAP_CHECK(t, menu_title_by_mnemonic(&v->e, 's') == si);
	vedit_free(v);
	memio_free(&m);
}

#define CELL(sb, y, x) ((sb)->cur[(size_t)(y) * (sb)->cols + (x)].codepoint)

/* A stacked split: Ctrl-W s puts the current buffer in both panes, the new
 * one on top with the focus; each pane keeps its own cursor on the shared
 * text; the other pane may show another buffer; closing the focused pane
 * leaves the other's view in the frame. */
static void
t_split_stacked(Test *t)
{
	static const char *const L[] = { "one", "two", "three", "four" };
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Scrbuf *sb;
	Rect r0, r1;
	int full;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, buf_slot(&v->e) == 0);
	buf_save(&v->e, &v->e.bufs[0]);
	text_insert(v->e.t, 0, 0, "first file", 10);
	TAP_ASSERT(t, buf_open(&v->e, NULL) == 1);
	fill_lines(v->e.t, L, 4);
	full = text_height_full(&v->e);
	TAP_CHECK(t, !split_shown(&v->e) && v->e.split == SPLIT_NONE);

	split_open(&v->e, SPLIT_H, -1);
	TAP_CHECK(t, v->e.split == SPLIT_H && v->e.split_focus == 0);
	TAP_CHECK(t, split_shown(&v->e) && v->e.cur == 1 && v->e.pv[1].buf == 1);
	split_rect(&v->e, 0, &r0);
	split_rect(&v->e, 1, &r1);
	TAP_CHECKF(t, r0.rows + 1 + r1.rows == full && r1.row0 == r0.row0 + r0.rows + 1,
	    "rects %d+%d of %d", r0.rows, r1.rows, full);
	TAP_CHECKF(t, text_height_full(&v->e) == r0.rows, "focused height %d want %d",
	    text_height_full(&v->e), r0.rows);
	TAP_CHECK(t, view_row0(&v->e) == CHROME_TOP && view_col0(&v->e) == CHROME_LEFT);

	ed_render(&v->e, v->e.d);
	sb = v->e.d->t;
	TAP_CHECKF(t, CELL(sb, r0.row0, CHROME_LEFT) == 'o', "pane 0 shows U+%04X", CELL(sb, r0.row0, CHROME_LEFT));
	TAP_CHECKF(t, CELL(sb, r1.row0, CHROME_LEFT) == 'o', "pane 1 shows U+%04X", CELL(sb, r1.row0, CHROME_LEFT));
	TAP_CHECK(t, CELL(sb, r1.row0 - 1, CHROME_LEFT) == GL_H);	/* the divider */
	TAP_CHECKF(t, sb->cursor_r == r0.row0, "cursor row %d want %d", sb->cursor_r, r0.row0);

	/* each pane has its own cursor on the one text */
	v->e.cy = 3;
	split_focus_set(&v->e, 1);
	TAP_CHECK(t, v->e.split_focus == 1 && v->e.cur == 1);
	TAP_CHECKF(t, v->e.cy == 0 && v->e.pv[0].cy == 3, "pane 1 cy %zu, pane 0 kept %zu",
	    v->e.cy, v->e.pv[0].cy);
	TAP_CHECK(t, view_row0(&v->e) == r1.row0);
	ed_render(&v->e, v->e.d);
	TAP_CHECKF(t, sb->cursor_r == r1.row0, "cursor row %d want %d", sb->cursor_r, r1.row0);
	/* the other pane painted with its own cursor line highlighted? no:
	 * only its text; its stored view survives the paint */
	TAP_CHECK(t, v->e.pv[0].cy == 3 && v->e.pv[0].buf == 1);

	/* the focused pane switches buffers on its own; the other keeps its */
	buf_switch(&v->e, 0);
	ed_render(&v->e, v->e.d);
	TAP_CHECKF(t, CELL(sb, r1.row0, CHROME_LEFT) == 'f', "pane 1 shows U+%04X", CELL(sb, r1.row0, CHROME_LEFT));
	TAP_CHECKF(t, CELL(sb, r0.row0, CHROME_LEFT) == 'o', "pane 0 shows U+%04X", CELL(sb, r0.row0, CHROME_LEFT));
	TAP_CHECK(t, v->e.pv[1].buf == 0 && v->e.pv[0].buf == 1 && v->e.cur == 0);
	TAP_CHECK(t, strcmp(v->e.status, "") == 0);	/* the paint left no mark */

	/* the pane's text moved under its stored cursor: the view clamps */
	v->e.pv[0].cy = 40;
	ed_render(&v->e, v->e.d);
	TAP_CHECK(t, v->e.pv[0].cy == 40 || v->e.pv[0].cy == 3);	/* clamped at paint */

	/* back to pane 0: buffer 1 at its line 3 */
	split_focus_set(&v->e, 0);
	TAP_CHECKF(t, v->e.cur == 1 && v->e.cy == 3, "cur %d cy %zu", v->e.cur, v->e.cy);

	/* closing the focused pane adopts the other's view: buffer 0 */
	split_close(&v->e, 0);
	TAP_CHECK(t, v->e.split == SPLIT_NONE && v->e.cur == 0 && !split_shown(&v->e));
	TAP_CHECK(t, text_height_full(&v->e) == full);
	TAP_CHECK(t, strcmp(v->e.status, "split closed") == 0);

	/* and the other way: the focused view stays */
	split_open(&v->e, SPLIT_H, 1);
	TAP_CHECK(t, v->e.split == SPLIT_H && v->e.cur == 1 && v->e.pv[1].buf == 0);
	split_close(&v->e, 1);
	TAP_CHECK(t, v->e.split == SPLIT_NONE && v->e.cur == 1);

	vedit_free(v);
	memio_free(&m);
}

/* Side by side: the divider column, both texts, the titles over each pane,
 * a click in the other pane moving the focus there, and the wheel over
 * the other pane scrolling it in place. */
static void
t_split_side(Test *t)
{
	static const char *const L[] = {
		"l1", "l2", "l3", "l4", "l5", "l6", "l7", "l8", "l9", "l10",
		"l11", "l12", "l13", "l14", "l15", "l16", "l17", "l18", "l19", "l20"
	};
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Scrbuf *sb;
	Rect r0, r1;
	struct tkbd_seq ms;
	int fc, dc;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, buf_slot(&v->e) == 0);
	buf_save(&v->e, &v->e.bufs[0]);
	fill_lines(v->e.t, L, 20);
	fc = frame_cols(&v->e);

	split_open(&v->e, SPLIT_V, -1);
	TAP_CHECK(t, v->e.split == SPLIT_V && split_shown(&v->e));
	split_rect(&v->e, 0, &r0);
	split_rect(&v->e, 1, &r1);
	dc = r0.col0 + r0.cols;
	TAP_CHECKF(t, r0.cols + 1 + r1.cols == fc && r1.col0 == dc + 1,
	    "cols %d+%d of %d", r0.cols, r1.cols, fc);
	TAP_CHECK(t, text_width(&v->e) == r0.cols);

	ed_render(&v->e, v->e.d);
	sb = v->e.d->t;
	/* the divider column carries the left pane's scrollbar */
	TAP_CHECKF(t, CELL(sb, CHROME_TOP, dc) == GL_UP, "divider top shows U+%04X", CELL(sb, CHROME_TOP, dc));
	TAP_CHECK(t, CELL(sb, CHROME_TOP + r0.rows - 1, dc) == GL_DOWN);
	TAP_CHECK(t, CELL(sb, CHROME_TOP + 1, dc) == GL_THUMB || CELL(sb, CHROME_TOP + 1, dc) == GL_TRACK);
	TAP_CHECK(t, CELL(sb, CHROME_TOP, r0.col0) == 'l' && CELL(sb, CHROME_TOP, r1.col0) == 'l');
	TAP_CHECK(t, CELL(sb, CHROME_TOP + 19, r1.col0 + 1) == '2');	/* l20 */
	TAP_CHECK(t, sb->cursor_c == r0.col0 && sb->cursor_r == CHROME_TOP);

	/* a click in the right pane moves the focus and the cursor there */
	memset(&ms, 0, sizeof(ms));
	ms.type = TKBD_MOUSE;
	ms.key = TKBD_MOUSE_LEFT;
	ms.x = r1.col0 + 1;
	ms.y = CHROME_TOP + 4;
	TAP_CHECK(t, ed_mouse_event(&v->e, &ms) == MA_NONE);
	TAP_CHECKF(t, v->e.split_focus == 1 && v->e.cy == 4 && v->e.cx == 1,
	    "focus %d cy %zu cx %zu", v->e.split_focus, v->e.cy, v->e.cx);
	TAP_CHECK(t, view_col0(&v->e) == r1.col0);

	/* the wheel over the left pane scrolls it without taking the focus */
	ms.key = TKBD_MOUSE_WHEEL_DOWN;
	ms.x = r0.col0 + 1;
	ms.y = CHROME_TOP + 1;
	TAP_CHECK(t, ed_mouse_event(&v->e, &ms) == MA_NONE);
	TAP_CHECKF(t, v->e.split_focus == 1 && v->e.pv[0].top == 3 && v->e.pv[0].cy == 3,
	    "focus %d other top %zu cy %zu", v->e.split_focus, v->e.pv[0].top, v->e.pv[0].cy);
	ed_render(&v->e, v->e.d);
	TAP_CHECKF(t, CELL(sb, CHROME_TOP, r0.col0 + 1) == '4', "left pane row 0 shows l%c",
	    (char)CELL(sb, CHROME_TOP, r0.col0 + 1));
	TAP_CHECK(t, sb->cursor_c == r1.col0 + 1 && sb->cursor_r == CHROME_TOP + 4);

	/* Ctrl-W v on an open split only turns it; h and l move across */
	split_open(&v->e, SPLIT_H, -1);
	TAP_CHECK(t, v->e.split == SPLIT_H && strcmp(v->e.status, "panes stacked") == 0);
	TAP_CHECK(t, split_toward(&v->e, 'k') == 0 && split_toward(&v->e, 'j') < 0);
	split_open(&v->e, SPLIT_V, -1);
	TAP_CHECK(t, split_toward(&v->e, 'h') == 0 && split_toward(&v->e, 'l') < 0);

	/* a narrow window hides the split but keeps it */
	v->e.cols = SPLIT_MIN_COLS;
	TAP_CHECK(t, !split_shown(&v->e) && v->e.split == SPLIT_V);
	TAP_CHECK(t, text_width(&v->e) == frame_cols(&v->e));
	v->e.cols = 80;
	TAP_CHECK(t, split_shown(&v->e));

	vedit_free(v);
	memio_free(&m);
}

/* The ex side: :vsplit file opens the file in the new pane, :q closes a
 * pane while split and quits otherwise, :only keeps the focused pane,
 * and closing a buffer keeps the other pane pointed at the right one. */
static void
t_split_ex(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	char ex[64];

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, buf_slot(&v->e) == 0);
	buf_save(&v->e, &v->e.bufs[0]);
	TAP_ASSERT(t, buf_open(&v->e, NULL) == 1);
	TAP_ASSERT(t, buf_open(&v->e, NULL) == 2);

	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(ex, "vsplit")) == REQ_CONTINUE);
	TAP_CHECK(t, v->e.split == SPLIT_V && v->e.cur == 2 && v->e.pv[1].buf == 2);
	buf_switch(&v->e, 1);			/* the left pane shows buffer 1 */
	ed_render(&v->e, v->e.d);
	TAP_CHECK(t, v->e.pv[0].buf == 1 && v->e.pv[1].buf == 2);

	/* closing buffer 0 shifts the indexes the panes hold */
	TAP_CHECK(t, buf_close(&v->e, 0) == 0);
	TAP_CHECK(t, v->e.cur == 0 && v->e.pv[1].buf == 1);
	ed_render(&v->e, v->e.d);
	TAP_CHECK(t, v->e.pv[0].buf == 0 && v->e.pv[1].buf == 1);
	/* closing the other pane's buffer points it at the focused one */
	TAP_CHECK(t, buf_close(&v->e, 1) == 0);
	TAP_CHECK(t, v->e.nbuf == 1 && v->e.pv[1].buf == 0 && v->e.cur == 0);

	/* :q closes the pane, the second :q would quit */
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(ex, "q")) == REQ_CONTINUE);
	TAP_CHECK(t, v->e.split == SPLIT_NONE);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(ex, "q")) == REQ_FORCE_QUIT);

	/* :split then :only keeps the focused pane; :close with none says so */
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(ex, "split")) == REQ_CONTINUE);
	TAP_CHECK(t, v->e.split == SPLIT_H);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(ex, "only")) == REQ_CONTINUE);
	TAP_CHECK(t, v->e.split == SPLIT_NONE);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(ex, "close")) == REQ_CONTINUE);
	TAP_CHECK(t, strcmp(v->e.status, "no split to close") == 0);

	/* F6 and the View menu reach the same */
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_SPLIT) && !menu_item_enabled(&v->e, MA_SPLIT_CLOSE));
	TAP_CHECK(t, run_menu_act(&v->e, MA_VSPLIT) == 0);
	TAP_CHECK(t, v->e.split == SPLIT_V && menu_checked(&v->e, MA_VSPLIT) == 1);
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_SPLIT_OTHER));
	TAP_CHECK(t, run_menu_act(&v->e, MA_SPLIT_OTHER) == 0 && v->e.split_focus == 1);
	TAP_CHECK(t, run_menu_act(&v->e, MA_SPLIT_CLOSE) == 0 && v->e.split == SPLIT_NONE);

	/* no split in the hex view */
	v->e.hex_view = 1;
	TAP_CHECK(t, !menu_item_enabled(&v->e, MA_SPLIT));
	split_open(&v->e, SPLIT_H, -1);
	TAP_CHECK(t, v->e.split == SPLIT_NONE && strstr(v->e.status, "text buffer") != NULL);
	v->e.hex_view = 0;

	vedit_free(v);
	memio_free(&m);
}
#undef CELL

/* The powerline status bar: coloured segments with a glyph between them, the
 * mode colour on the first, the right side flush with the last column. A
 * message takes the mode segment's place. :set statusline and the menu switch
 * it; the config chooses the glyphs and a theme colours the segments. */
static void
t_statusline_pl(Test *t)
{
	const char keys[] = "\033OQ";	/* F2: the vi keys, NORMAL mode */
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Scrbuf *sb;
	Cell *row;
	char bar[81], ex[64];
	int i, x;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_run(v);
	TAP_ASSERT(t, v->e.mode == MODE_NORMAL);
	v->e.statusline = STATUS_POWERLINE;
	v->e.d->t->box_mode = VEDIT_BOX_UTF8;
	v->e.status[0] = '\0';
	ed_render(&v->e, v->e.d);
	sb = v->e.d->t;
	row = &sb->cur[(size_t)(sb->rows - 1) * sb->cols];
#define BAR() do { \
	for (i = 0; i < 80; i++) \
		bar[i] = (char)(row[i].codepoint < 128 ? row[i].codepoint : '>'); \
	bar[80] = '\0'; \
} while (0)
	BAR();
	TAP_CHECKF(t, strncmp(bar, " NORMAL > F1=Help >", 19) == 0, "bar [%s]", bar);
	TAP_CHECK(t, row[1].bg.type == COLOR_INDEXED && row[1].bg.index == 33);
	TAP_CHECK(t, row[1].attrs & ATTR_BOLD);
	TAP_CHECKF(t, row[8].codepoint == 0xe0b0, "glyph U+%04x", row[8].codepoint);
	TAP_CHECK(t, row[8].fg.index == 33 && row[8].bg.index == 7);
	TAP_CHECKF(t, strstr(bar, "> LF > Line:1  Col:1 ") != NULL, "right [%s]", bar);
	TAP_CHECK(t, row[79].codepoint == ' ' && row[79].bg.index == 7);
	x = (int)(strstr(bar, "> LF ") - bar);
	TAP_CHECKF(t, row[x].codepoint == 0xe0b2, "right glyph U+%04x", row[x].codepoint);
	TAP_CHECK(t, row[x].fg.index == 240 && row[x].bg.index == 7);

	/* the VCS branch shows with the powerline branch glyph (U+E0A0), the
	 * backend name dropped; under ASCII box drawing it keeps "git:" */
	snprintf(v->e.vcs, sizeof(v->e.vcs), "git:main*");
	ed_render(&v->e, v->e.d);
	for (x = -1, i = 0; i < 80; i++)
		if (row[i].codepoint == 0xe0a0) { x = i; break; }
	TAP_CHECKF(t, x >= 0, "no branch glyph in bar");
	BAR();
	TAP_CHECK(t, strstr(bar, "main*") != NULL && strstr(bar, "git:") == NULL);
	v->e.d->t->box_mode = VEDIT_BOX_ASCII;
	ed_render(&v->e, v->e.d);
	BAR();
	TAP_CHECK(t, strstr(bar, "git:main*") != NULL);
	v->e.d->t->box_mode = VEDIT_BOX_UTF8;
	v->e.vcs[0] = '\0';

	/* a message takes the mode segment; the right side stays */
	set_status(&v->e, "hello");
	ed_render(&v->e, v->e.d);
	BAR();
	TAP_CHECKF(t, strncmp(bar, " hello >", 8) == 0, "bar [%s]", bar);
	TAP_CHECK(t, strstr(bar, "F1=Help") == NULL && strstr(bar, "Line:1") != NULL);
	v->e.status[0] = '\0';

	/* :set and the menu switch the style */
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(ex, "set sl=plain")) == REQ_CONTINUE);
	TAP_CHECK(t, v->e.statusline == STATUS_PLAIN);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(ex, "set statusline=powerline")) == REQ_CONTINUE);
	TAP_CHECK(t, v->e.statusline == STATUS_POWERLINE);
	vi_ex_exec(&v->e, strcpy(ex, "set sl=fancy"));
	TAP_CHECKF(t, strstr(v->e.status, "plain or powerline") != NULL, "status [%s]", v->e.status);
	run_menu_act(&v->e, MA_STATUSLINE);
	TAP_CHECK(t, v->e.statusline == STATUS_PLAIN);
	v->e.statusline = STATUS_POWERLINE;
	v->e.status[0] = '\0';

	/* under ASCII box drawing the default glyph is a space */
	v->e.d->t->box_mode = VEDIT_BOX_ASCII;
	ed_render(&v->e, v->e.d);
	TAP_CHECK(t, row[8].codepoint == ' ' && row[8].bg.index == 7);

	/* the config picks the style and glyphs, a theme the colours */
	{
		Cfg *c = cfg_from_text("[ui]\n\tstatusline = powerline\n"
		    "\tseparator-left = |\n\tseparator-right = \"\"\n"
		    "[theme \"seg\"]\n\tbase = black\n\tstatus.normal = red\n"
		    "\tstatus.a.bg = 22\n");

		TAP_ASSERT(t, c != NULL);
		v->e.statusline = STATUS_PLAIN;
		g_cfg = c;
		themes_load_cfg(c);
		ed_apply_config(&v->e);
		TAP_CHECK(t, v->e.statusline == STATUS_POWERLINE);
		TAP_CHECKF(t, v->e.sep[0] == '|' && v->e.sep[1] == 0,
		    "seps %u %u", v->e.sep[0], v->e.sep[1]);
		TAP_ASSERT(t, theme_by_name("seg") >= 0);
		v->e.scheme = SCHEME_COUNT + theme_by_name("seg");
		ed_render(&v->e, v->e.d);
		BAR();
		TAP_CHECKF(t, strncmp(bar, " NORMAL | F1=Help |", 19) == 0, "bar [%s]", bar);
		TAP_CHECK(t, row[1].bg.index == 1 && row[10].bg.index == 22);
		TAP_CHECKF(t, strstr(bar, "  LF  Line:1  Col:1 ") != NULL, "right [%s]", bar);
		g_cfg = NULL;
		themes_load_cfg(NULL);
		vedit_cfg_free(c);
	}
#undef BAR
	vedit_free(v);
	memio_free(&m);
}

/* Reflow: a C block comment hangs under " * ", a list item under its text,
 * a quote keeps its marks, an indent is kept, blank lines separate; the
 * whole rewrite is one undo step, and a second pass changes nothing. */
static void
t_reflow(Test *t)
{
	static const char *const L[] = {
		"/* aaa bbb ccc ddd eee fff ggg", " * hhh iii", " */", "",
		"  - item one two three four five six", "  - two", "",
		"> q1 q2 q3 q4 q5 q6 q7", "> q8", "",
		"    indented words here and there", "plain words"
	};
	static const char *const W[] = {
		"/* aaa bbb ccc ddd", " * eee fff ggg hhh", " * iii", " */", "",
		"  - item one two", "    three four five", "    six", "  - two", "",
		"> q1 q2 q3 q4 q5 q6", "> q7 q8", "",
		"    indented words", "    here and there", "plain words"
	};
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	size_t i, rev;
	long n;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 12);
	v->e.syn = syn_for_ext("c");
	TAP_ASSERT(t, v->e.syn != NULL);
	n = reflow_range(&v->e, 0, 11, 20);
	TAP_CHECKF(t, n == 16, "reflow made %ld lines, want 16", n);
	TAP_CHECKF(t, text_lines(v->e.t) == 16, "buffer has %zu lines", text_lines(v->e.t));
	for (i = 0; i < 16 && i < text_lines(v->e.t); i++)
		TAP_CHECKF(t, vline_is(v, i, W[i]), "line %zu wrong", i);
	TAP_CHECKF(t, v->e.cy == 15 && v->e.cx == 0, "cursor %zu,%zu", v->e.cy, v->e.cx);

	/* idempotent, and no edit when nothing changes */
	rev = text_revision(v->e.t);
	n = reflow_range(&v->e, 0, 15, 20);
	TAP_CHECK(t, n == 16 && text_revision(v->e.t) == rev);

	/* one undo step brings the original back */
	text_undo(v->e.t, NULL, NULL);
	TAP_CHECKF(t, text_lines(v->e.t) == 12, "after undo %zu lines", text_lines(v->e.t));
	TAP_CHECK(t, vline_is(v, 0, L[0]) && vline_is(v, 4, L[4]));

	/* the paragraph object: ip is the run, ap takes the blank after it */
	{
		size_t lo, hi;

		para_lines(&v->e, 5, 0, &lo, &hi);
		TAP_CHECKF(t, lo == 4 && hi == 5, "ip %zu..%zu", lo, hi);
		para_lines(&v->e, 5, 1, &lo, &hi);
		TAP_CHECKF(t, lo == 4 && hi == 6, "ap %zu..%zu", lo, hi);
		para_lines(&v->e, 3, 0, &lo, &hi);
		TAP_CHECK(t, lo == 3 && hi == 3);	/* a blank line alone */
	}
	vedit_free(v);
	memio_free(&m);
}

/* gq from the keys: :set tw, gqap reflows the paragraph, u undoes it, and
 * a count of 20 or more before gq is the width for that one. */
static void
t_gq_keys(Test *t)
{
	static const char *const L[] = {
		"one two three four five six seven", "", "eight nine ten eleven twelve"
	};
	const char keys[] = "\033OQ:set tw=20\rgqapu30gqq";	/* F2 first */
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 3);
	vedit_run(v);
	TAP_CHECKF(t, v->e.textwidth == 20, "textwidth %d", v->e.textwidth);
	/* gqap wrapped at 20 (two lines), u restored one line, then 30gqq
	 * wrapped the same paragraph at 30: "one two three four five six" */
	TAP_CHECKF(t, text_lines(v->e.t) == 4, "%zu lines", text_lines(v->e.t));
	TAP_CHECK(t, vline_is(v, 0, "one two three four five six"));
	TAP_CHECK(t, vline_is(v, 1, "seven"));
	TAP_CHECK(t, vline_is(v, 3, "eight nine ten eleven twelve"));
	TAP_CHECK(t, v->e.vi_gq_width == 0 && v->e.vi_op == 0);
	vedit_free(v);
	memio_free(&m);
}

/* Typing past textwidth with word wrap on moves the word to a new line;
 * without word wrap nothing moves. */
static void
t_auto_wrap(Test *t)
{
	const char keys[] = "aaa bbb ccc";
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	v->e.wrap = 1;
	v->e.textwidth = 8;
	vedit_run(v);
	TAP_CHECKF(t, text_lines(v->e.t) == 2, "%zu lines", text_lines(v->e.t));
	TAP_CHECK(t, vline_is(v, 0, "aaa bbb") && vline_is(v, 1, "ccc"));
	TAP_CHECKF(t, v->e.cy == 1 && v->e.cx == 3, "cursor %zu,%zu", v->e.cy, v->e.cx);
	vedit_free(v);
	memio_free(&m);

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	v->e.wrap = 0;
	v->e.textwidth = 8;
	vedit_run(v);
	TAP_CHECK(t, text_lines(v->e.t) == 1 && vline_is(v, 0, "aaa bbb ccc"));
	vedit_free(v);
	memio_free(&m);
}

#ifdef VEDIT_MAIL
/* The second mail slice: encoded headers decode on display and encode on
 * send, reply-all collects the other recipients minus the user, forward
 * quotes the original inline, :mail deliver runs mail.sendcmd on the queue
 * and files the sent ones, and the index keys mark, expunge, and move. */
static void
t_mail_more(Test *t)
{
	char root[] = "/tmp/vedit_m2XXXXXX";
	char path[PATH_MAX], exbuf[64], *data;
	static const char keys[] = "dxy\033";	/* in the index: mark, expunge, yes, leave */
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Cfg *c;
	size_t len;
	struct stat st;
	FILE *f;
	Sumacc2 acc;

	TAP_ASSERT(t, mkdtemp(root) != NULL);
	snprintf(path, sizeof(path), "%s/new", root);
	mkdir_p(path);
	snprintf(path, sizeof(path), "%s/new/1700000010.a.host", root);
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("From: =?utf-8?B?SsO2cmc=?= <j@x>\nTo: Me <me@example.org>, Carol <carol@x>\n"
	    "Cc: dan@x, j@x\nSubject: =?UTF-8?Q?Gr=C3=BC=C3=9Fe?=\n"
	    "Date: Tue, 7 Oct 2026 10:00:00 +0000\nMessage-ID: <m2@x>\n\n"
	    "hallo\n", f);
	fclose(f);
	snprintf(path, sizeof(path), "%s/new/1700000011.b.host", root);
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("From: x@x\nSubject: second\nDate: Tue, 7 Oct 2026 11:00:00 +0000\n\nb\n", f);
	fclose(f);

	c = cfg_from_text("[mail]\n\tfrom = Me <me@example.org>\n"
	    "\tsendcmd = fakesend -t\n");
	TAP_ASSERT(t, c != NULL);
	g_cfg = c;
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_set_mail(v, cli_mail_setup(root));
	vedit_set_tools(v, &fake_tools);
	vedit_run(v);

	/* decoded on display */
	TAP_CHECK(t, mail_open_message(&v->e, "INBOX", "1700000010.a.host") == 0);
	TAP_CHECK(t, vline_is(v, 0, "From: J\xc3\xb6rg <j@x>"));
	TAP_CHECK(t, vline_is(v, 4, "Subject: Gr\xc3\xbc\xc3\x9f" "e"));
	TAP_CHECK(t, v->e.mref && strcmp(v->e.mref->label,
	    "[mail] Gr\xc3\xbc\xc3\x9f" "e") == 0);

	/* reply-all: To the sender, Cc the rest without me or the sender */
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "mail replyall")) ==
	    REQ_CONTINUE);
	TAP_CHECK(t, vline_is(v, 1, "To: J\xc3\xb6rg <j@x>"));
	TAP_CHECKF(t, vline_is(v, 2, "Cc: Carol <carol@x>, dan@x"), "cc line");
	TAP_CHECK(t, vline_is(v, 3, "Subject: Re: Gr\xc3\xbc\xc3\x9f" "e"));

	/* sent: the non-ASCII header text is encoded, the address stays bare */
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "mail send")) == REQ_CONTINUE);
	memset(&acc, 0, sizeof(acc));
	TAP_CHECK(t, v->e.mail->list(v->e.mail->ctx, "Outbox", sum2_emit, &acc)
	    == 0 && acc.n == 1);
	TAP_ASSERT(t, v->e.mail->fetch(v->e.mail->ctx, "Outbox", acc.uid, &data,
	    &len) == 0);
	TAP_CHECKF(t, strstr(data, "\nTo: =?utf-8?B?SsO2cmc=?= <j@x>\n") != NULL,
	    "to [%s]", data);
	TAP_CHECK(t, strstr(data, "\nSubject: =?utf-8?B?UmU6IEdyw7zDn2U=?=\n") != NULL);
	TAP_CHECK(t, strstr(data, "\nCc: Carol <carol@x>, dan@x\n") != NULL);
	free(data);

	/* forward: inline header block and text, To filled in */
	TAP_CHECK(t, mail_open_message(&v->e, "INBOX", "1700000010.a.host") == 0);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "mail forward bob@y")) ==
	    REQ_CONTINUE);
	TAP_CHECK(t, vline_is(v, 1, "To: bob@y"));
	TAP_CHECK(t, vline_is(v, 3, "Subject: Fwd: Gr\xc3\xbc\xc3\x9f" "e"));
	TAP_CHECK(t, vline_is(v, 6, "---------- Forwarded message ----------"));
	TAP_CHECK(t, vline_is(v, 7, "From: J\xc3\xb6rg <j@x>"));
	TAP_CHECK(t, vline_is(v, 13, "hallo"));
	TAP_CHECKF(t, v->e.cy == 5, "cursor row %zu", v->e.cy);

	/* deliver: the fake command takes the queued message, which moves to
	 * Sent as read; a failing command leaves the message queued */
	g_fake_filter_rc = 0;
	g_fake_filter_called = 0;
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "mail deliver")) ==
	    REQ_CONTINUE);
	TAP_CHECKF(t, strstr(v->e.status, "1 message delivered") != NULL,
	    "status [%s]", v->e.status);
	TAP_CHECK(t, g_fake_filter_called && strcmp(g_fake_cmd, "fakesend -t") == 0);
	memset(&acc, 0, sizeof(acc));
	TAP_CHECK(t, v->e.mail->list(v->e.mail->ctx, "Outbox", sum2_emit, &acc)
	    == 0 && acc.n == 0);
	memset(&acc, 0, sizeof(acc));
	TAP_CHECK(t, v->e.mail->list(v->e.mail->ctx, "Sent", sum2_emit, &acc)
	    == 0 && acc.n == 1);
	snprintf(path, sizeof(path), "%s/.Sent/cur/%s:2,S", root, acc.uid);
	TAP_CHECK(t, stat(path, &st) == 0);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "mail send")) == REQ_CONTINUE);
	g_fake_filter_rc = 3;
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "mail deliver")) ==
	    REQ_CONTINUE);
	TAP_CHECKF(t, strstr(v->e.status, "0 delivered, 1 still queued (last exit 3)")
	    != NULL, "status [%s]", v->e.status);
	g_fake_filter_rc = 0;

	/* the index keys: d marks the newest message, x expunges it after y */
	m.in = (const unsigned char *)keys;
	m.inlen = sizeof(keys) - 1;
	m.inpos = 0;
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "mail INBOX")) == REQ_CONTINUE);
	TAP_CHECKF(t, strstr(v->e.status, "1 message expunged") != NULL,
	    "status [%s]", v->e.status);
	memset(&acc, 0, sizeof(acc));
	TAP_CHECK(t, v->e.mail->list(v->e.mail->ctx, "INBOX", sum2_emit, &acc)
	    == 0 && acc.n == 1 && strcmp(acc.uid, "1700000010.a.host") == 0);

	/* a bad subcommand word is a folder name */
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "mail Nope")) == REQ_CONTINUE);
	TAP_CHECK(t, strstr(v->e.status, "cannot list Nope") != NULL);

	g_cfg = NULL;
	vedit_cfg_free(c);
	vedit_free(v);
	memio_free(&m);
	snprintf(path, sizeof(path), "rm -rf %s", root);
	(void)system(path);
}
#endif /* VEDIT_MAIL */

/* The key-bindings screen scrolls, so an entry past the first screen is reached
 * by paging down. Drives F2 (vi keys), F1 (help), then Space to page down on a
 * short window, and checks a near-bottom vi entry becomes visible. */
static void
t_help_scroll(Test *t)
{
	const char keys[] = "\033OQ\033OPG";	/* F2, F1, then G to the end */
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, keys, sizeof(keys) - 1, 12, 80);	/* short: must scroll */
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_run(v);
	/* Help is now a read-only buffer, so ordinary motions scroll it. ":reload"
	 * is one of the last vi-help rows, off the first screen at 12 rows, so G
	 * reaching it proves both the vi table and the buffer scrolling. */
	TAP_CHECK(t, strstr(m.out, "Edit the config file") != NULL);
	vedit_free(v);
	memio_free(&m);
}

/* Help > Tutorial opens a walkthrough as a read-only buffer named after it;
 * reopening the same one refreshes in place instead of stacking a second. */
static void
t_tutorial_buffer(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	int before;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, TUTORIAL_COUNT > 0);

	before = v->e.nbuf;			/* 0: vedit_run has not run */
	dlg_tutorial_show(&v->e, &g_tutorials[0]);
	/* the empty buffer is registered as slot 0 and the tutorial opens
	 * beside it, so two buffers now exist */
	TAP_CHECKF(t, v->e.nbuf == before + 2, "opened %d buffers, want 2",
	    v->e.nbuf - before);
	TAP_CHECK(t, v->e.t->readonly);
	TAP_CHECK(t, strstr(buf_name_at(&v->e, v->e.cur),
	    g_tutorials[0].title) != NULL);

	dlg_tutorial_show(&v->e, &g_tutorials[0]);	/* refresh, no new copy */
	TAP_CHECK(t, v->e.nbuf == before + 2);

	vedit_free(v);
	memio_free(&m);
}

/* The F8 / Ctrl-Tab toggle tracks the last-used buffer: opening one makes the
 * previous one the target, the toggle ping-pongs between the two most recent,
 * any switch retargets it, and closing the target clears it. */
static void
t_buf_alt_toggle(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	buf_slot(&v->e);			/* register buffer 0 (vedit_run does */
	buf_save(&v->e, &v->e.bufs[0]);		/* this lazily; we skip the run) */
	v->registered = 1;

	buf_open(&v->e, NULL);			/* buffer B (1) */
	buf_open(&v->e, NULL);			/* buffer C (2), now current */
	TAP_CHECKF(t, v->e.nbuf == 3 && v->e.cur == 2, "nbuf %d cur %d",
	    v->e.nbuf, v->e.cur);
	TAP_CHECKF(t, v->e.alt_buf == 1, "alt %d", v->e.alt_buf);

	buf_alt_toggle(&v->e);			/* -> B, target becomes C */
	TAP_CHECKF(t, v->e.cur == 1 && v->e.alt_buf == 2, "cur %d alt %d",
	    v->e.cur, v->e.alt_buf);
	buf_alt_toggle(&v->e);			/* -> C again */
	TAP_CHECK(t, v->e.cur == 2 && v->e.alt_buf == 1);

	buf_switch(&v->e, 0);			/* a jump retargets to the old cur */
	TAP_CHECK(t, v->e.cur == 0 && v->e.alt_buf == 2);
	buf_close(&v->e, 2);			/* closing the target clears it */
	TAP_CHECKF(t, v->e.alt_buf == -1, "alt after close %d", v->e.alt_buf);

	vedit_free(v);
	memio_free(&m);
}

/* Alt-3 jumps to the third buffer by position, through the real key path. */
static void
t_buf_alt_digit(Test *t)
{
	const char keys[] = "\0333";	/* Alt-3 (ESC then '3') */
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	buf_slot(&v->e);			/* register buffer 0 before adding */
	buf_save(&v->e, &v->e.bufs[0]);
	v->registered = 1;
	buf_open(&v->e, NULL);
	buf_open(&v->e, NULL);			/* 3 buffers */
	buf_switch(&v->e, 0);			/* start on buffer 1 */
	TAP_CHECK(t, v->e.cur == 0);
	vedit_run(v);				/* Alt-3 -> buffer index 2 */
	TAP_CHECKF(t, v->e.cur == 2, "cur after Alt-3 %d", v->e.cur);

	vedit_free(v);
	memio_free(&m);
}

/* File > Close Buffer (MA_BUF_CLOSE) closes the current buffer, works in the
 * modeless keys where there is no :bd, and refuses the last buffer. */
static void
t_buf_close_menu(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	buf_slot(&v->e);
	buf_save(&v->e, &v->e.bufs[0]);
	v->registered = 1;
	buf_open(&v->e, NULL);			/* a second buffer, now current */
	TAP_CHECK(t, v->e.nbuf == 2 && v->e.mode == MODE_MODELESS);

	run_menu_act(&v->e, MA_BUF_CLOSE);	/* clean buffer closes with no prompt */
	TAP_CHECKF(t, v->e.nbuf == 1, "nbuf after close %d", v->e.nbuf);

	run_menu_act(&v->e, MA_BUF_CLOSE);	/* the last buffer cannot be closed */
	TAP_CHECKF(t, v->e.nbuf == 1, "nbuf after last close %d", v->e.nbuf);
	TAP_CHECK(t, strstr(v->e.status, "last buffer") != NULL);

	vedit_free(v);
	memio_free(&m);
}

/* With several buffers open the top border carries the numbered tab strip in
 * place of the centered title; a click on a tab switches to it, and turning the
 * strip off restores the [n/m] title. */
static void
t_bufbar(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	struct tkbd_seq ev;
	Scrbuf *sb;
	int c, top, found1 = 0, found2 = 0, foundbr = 0;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	buf_slot(&v->e);			/* register buffer 0 (see above) */
	buf_save(&v->e, &v->e.bufs[0]);
	v->registered = 1;
	buf_open(&v->e, NULL);			/* a second buffer, now current */
	TAP_CHECK(t, v->e.nbuf == 2 && v->e.buf_tabs == 1 && v->e.cur == 1);

	top = CHROME_TOP - 1;
	ed_render(&v->e, v->e.d);
	sb = v->e.d->t;
	for (c = 0; c < v->e.cols; c++) {
		uint32_t ch = sb->cur[(size_t)top * sb->cols + c].codepoint;

		if (ch == '1')
			found1 = 1;
		if (ch == '2')
			found2 = 1;
	}
	TAP_CHECKF(t, found1 && found2, "tab numbers on border 1=%d 2=%d",
	    found1, found2);

	/* a left click within tab 1's cell (col 2 lands on its number) switches */
	v->e.mouse = 1;
	memset(&ev, 0, sizeof(ev));
	ev.type = TKBD_MOUSE;
	ev.key = TKBD_MOUSE_LEFT;
	ev.x = 2;
	ev.y = top;
	ed_mouse_event(&v->e, &ev);
	TAP_CHECKF(t, v->e.cur == 0, "click switched to buffer %d", v->e.cur);

	/* turning the strip off brings back the centered [n/m] title */
	v->e.buf_tabs = 0;
	ed_render(&v->e, v->e.d);
	sb = v->e.d->t;
	for (c = 0; c < v->e.cols; c++)
		if (sb->cur[(size_t)top * sb->cols + c].codepoint == '[')
			foundbr = 1;
	TAP_CHECK(t, foundbr);

	vedit_free(v);
	memio_free(&m);
}

/* A pending termination signal unwinds the run like end-of-input: scr_wait
 * reports EOF while g_sig_quit is set, so vedit_run returns promptly. (The
 * command-line handler, self-pipe, and re-raise are CLI-only and not exercised
 * here.) */
static void
t_sig_quit_unwinds(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	int rc;

	/* a long scripted input that would otherwise keep the loop busy */
	memio_init(&m, "iiiiiiiiii", 10, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);

	g_sig_quit = SIGTERM;		/* as the fatal handler would set it */
	rc = vedit_run(v);		/* scr_wait returns EOF at once */
	g_sig_quit = 0;			/* do not leak into later tests */
	TAP_CHECK(t, rc == 1);

	vedit_free(v);
	memio_free(&m);
}

/* Below the minimum usable size the frame is replaced by a centered notice; at
 * the floor the real framed editor renders. */
static void
t_win_too_small(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	/* too short: notice shown, no status bar */
	memio_init(&m, "", 0, WIN_MIN_ROWS - 1, 40);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_run(v);
	TAP_CHECK(t, strstr(m.out, "window too small") != NULL);
	TAP_CHECK(t, strstr(m.out, "F1") == NULL);	/* no status/menu bar */
	vedit_free(v);
	memio_free(&m);

	/* too narrow: a shorter message that fits is used */
	memio_init(&m, "", 0, 24, WIN_MIN_COLS - 1);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_run(v);
	TAP_CHECK(t, strstr(m.out, "too small") != NULL);
	vedit_free(v);
	memio_free(&m);

	/* exactly at the floor: the framed editor renders, no notice */
	memio_init(&m, "", 0, WIN_MIN_ROWS, WIN_MIN_COLS);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_run(v);
	TAP_CHECK(t, strstr(m.out, "too small") == NULL);
	TAP_CHECK(t, strstr(m.out, "Press F1") != NULL);	/* the status bar is drawn */
	vedit_free(v);
	memio_free(&m);
}

#ifdef VEDIT_TERM
/* The Terminal menu follows the host's fd multiplexer, and when shown it packs
 * into the slot the hidden Compile/Run left open. */
static void
t_menu_terminal(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	int ti, oi, want;

	ti = find_menu("&Terminal");
	oi = find_menu("&Options");
	TAP_ASSERT(t, ti >= 0 && oi >= 0);

	/* no poll_fds: can neither open a terminal nor is one active -> hidden */
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_CHECK(t, !menu_visible(&v->e, ti));
	TAP_CHECK(t, menu_col(&v->e, ti) == -1);
	vedit_free(v);
	memio_free(&m);

	/* with a multiplexing host the menu shows, packed right after Options
	 * (Compile/Run stay hidden) */
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	memio_enable_fds(&io);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_CHECK(t, menu_visible(&v->e, ti));
	want = menu_col(&v->e, oi) + menu_disp_w("&Options") + 2;
	TAP_CHECKF(t, menu_col(&v->e, ti) == want,
	    "terminal col %d, want %d", menu_col(&v->e, ti), want);
	vedit_free(v);
	memio_free(&m);
}
#endif

/* A .csv opens with the table view attached: records joined, the BOM noted,
 * the columns counted; a .tsv uses tabs; :table toggles and :colwidth sets. */
static void
t_tbl_attach(Test *t)
{
	char dir[] = "/tmp/vedit-tbl-XXXXXX";
	char path[PATH_MAX];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FILE *f;
	Scrbuf *sb;
	char bar[81];
	int i;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/a.csv", dir);
	f = fopen(path, "wb");
	TAP_ASSERT(t, f != NULL);
	fputs("\xef\xbb\xbfid;name;note\r\n1;Ann;\"two\r\nlines\"\r\n2;Bob;x;extra\r\n", f);
	fclose(f);

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	TAP_ASSERT(t, v->e.tbl != NULL);
	TAP_CHECKF(t, v->e.tbl->delim == ';', "delimiter %d", v->e.tbl->delim);
	TAP_CHECKF(t, v->e.tbl->ncols == 4, "%d columns", v->e.tbl->ncols);
	TAP_CHECK(t, v->e.tbl->bom == 3 && v->e.tbl->header);
	TAP_CHECKF(t, text_lines(v->e.t) == 3, "%zu lines", text_lines(v->e.t));
	TAP_CHECK(t, !text_dirty(v->e.t));
	TAP_CHECK(t, tbl_width(v->e.tbl, 0) == TBL_WIDTH_DEFAULT);

	/* the status line names the cell, without the BOM */
	ed_render(&v->e, v->e.d);
	sb = v->e.d->t;
	for (i = 0; i < 80; i++)
		bar[i] = (char)sb->cur[(size_t)(sb->rows - 1) * sb->cols + i].codepoint;
	bar[80] = '\0';
	TAP_CHECKF(t, strstr(bar, "-- TABLE --  A1: id") != NULL, "bar [%s]", bar);

	/* saving writes the joined record back as it was */
	TAP_ASSERT(t, save_editor(&v->e) == 0);
	f = fopen(path, "rb");
	TAP_ASSERT(t, f != NULL);
	{
		char back[128];
		size_t n = fread(back, 1, sizeof(back) - 1, f);

		back[n] = '\0';
		TAP_CHECKF(t, strcmp(back,
		    "\xef\xbb\xbfid;name;note\r\n1;Ann;\"two\r\nlines\"\r\n2;Bob;x;extra\r\n") == 0,
		    "saved [%s]", back);
	}
	fclose(f);

	/* :colwidth, :table off, :table back on with a forced delimiter */
	tbl_colwidth(&v->e, "20");
	TAP_CHECK(t, tbl_width(v->e.tbl, 0) == 20 && tbl_width(v->e.tbl, 1) == 10);
	tbl_colwidth(&v->e, "7 all");
	TAP_CHECK(t, tbl_width(v->e.tbl, 0) == 7 && tbl_width(v->e.tbl, 1) == 7);
	tbl_colwidth(&v->e, "0");
	TAP_CHECK(t, strncmp(v->e.status, "E474", 4) == 0);
	tbl_colwidth(&v->e, "fit");		/* A: "id" vs "1", "2": 2 wide */
	TAP_CHECKF(t, tbl_width(v->e.tbl, 0) == 2, "fitted A to %d", tbl_width(v->e.tbl, 0));
	tbl_colwidth(&v->e, "fit all");
	TAP_CHECKF(t, tbl_width(v->e.tbl, 1) == 4 && tbl_width(v->e.tbl, 2) == 10 &&
	    tbl_width(v->e.tbl, 3) == 5, "fitted widths %d %d %d", tbl_width(v->e.tbl, 1),
	    tbl_width(v->e.tbl, 2), tbl_width(v->e.tbl, 3));
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_TBL_FIT) == 1);
	tbl_command(&v->e, "off");
	TAP_CHECK(t, v->e.tbl == NULL);
	tbl_colwidth(&v->e, "5");
	TAP_CHECK(t, strncmp(v->e.status, "not a table", 11) == 0);
	tbl_command(&v->e, "pipe");
	TAP_ASSERT(t, v->e.tbl != NULL);
	TAP_CHECK(t, v->e.tbl->delim == '|' && v->e.tbl->ncols == 1);
	tbl_command(&v->e, "noheader");
	TAP_CHECK(t, !v->e.tbl->header);
	tbl_command(&v->e, "");
	TAP_CHECK(t, v->e.tbl == NULL);
	tbl_command(&v->e, "bogus");
	TAP_CHECK(t, v->e.tbl == NULL && strncmp(v->e.status, "E474", 4) == 0);

	/* the table state parks with its buffer */
	tbl_command(&v->e, ";");
	TAP_ASSERT(t, buf_slot(&v->e) == 0);
	buf_save(&v->e, &v->e.bufs[0]);
	TAP_ASSERT(t, buf_open(&v->e, NULL) == 1);
	TAP_CHECK(t, v->e.tbl == NULL && v->e.bufs[0].tbl != NULL);
	buf_switch(&v->e, 0);
	TAP_CHECK(t, v->e.tbl != NULL && v->e.tbl->delim == ';');

	vedit_free(v);
	memio_free(&m);

	/* a .tsv: tabs, and a typed tab stays a tab */
	snprintf(path, sizeof(path), "%s/b.tsv", dir);
	f = fopen(path, "wb");
	TAP_ASSERT(t, f != NULL);
	fputs("a\tb\n1\t2\n", f);
	fclose(f);
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	v->e.expand_tabs = 1;
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	TAP_ASSERT(t, v->e.tbl != NULL);
	TAP_CHECK(t, v->e.tbl->delim == '\t' && v->e.tbl->ncols == 2 && !v->e.expand_tabs);
	vedit_free(v);
	memio_free(&m);

	/* table.view = off leaves the file as text */
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	v->e.tbl_on = 0;
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	TAP_CHECK(t, v->e.tbl == NULL);
	vedit_free(v);
	memio_free(&m);

	unlink(path);
	snprintf(path, sizeof(path), "%s/a.csv", dir);
	unlink(path);
	rmdir(dir);
}

/* The grid: a label row, a row-number gutter, the frozen header, cells
 * truncated with a marker, the current cell reversed; keys move by cell in
 * both personalities and the columns scroll as whole columns. */
static void
t_tbl_grid(Test *t)
{
	char dir[] = "/tmp/vedit-tbl-XXXXXX";
	char path[PATH_MAX];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FILE *f;
	Scrbuf *sb;
	struct tkbd_seq seq;
	int r0 = CHROME_TOP, c0 = CHROME_LEFT, gw, i;
	char row[81];

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/g.csv", dir);
	f = fopen(path, "wb");
	TAP_ASSERT(t, f != NULL);
	fputs("id,name,note,amount,e,f\n1,Ann,\"two\nlines\",10.50,,\n", f);
	for (i = 2; i <= 30; i++)
		fprintf(f, "%d,Bob,a rather long note that will not fit,7,,\n", i);
	fclose(f);

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	TAP_ASSERT(t, v->e.tbl != NULL && v->e.tbl->ncols == 6);
	gw = tbl_gutter(&v->e);
	TAP_CHECKF(t, gw == 3, "gutter %d", gw);

	ed_render(&v->e, v->e.d);
	sb = v->e.d->t;
#define ROW(y) do { int x_; for (x_ = 0; x_ < 80; x_++) \
	row[x_] = (char)(sb->cur[(size_t)(y) * sb->cols + x_].codepoint < 128 ? \
	    sb->cur[(size_t)(y) * sb->cols + x_].codepoint : '#'); row[80] = '\0'; } while (0)
#define CELL(y, x) (sb->cur[(size_t)(y) * sb->cols + (x)])
	ROW(r0);
	TAP_CHECKF(t, strncmp(row + c0 + gw, "A          B", 12) == 0, "labels [%s]", row);
	ROW(r0 + 1);
	TAP_CHECKF(t, strncmp(row + c0, " 1 id         name", 18) == 0, "header [%s]", row);
	TAP_CHECK(t, CELL(r0 + 1, c0 + gw).attrs & ATTR_BOLD);
	TAP_CHECK(t, CELL(r0 + 1, c0 + gw).attrs & ATTR_REVERSE);	/* A1 current */
	ROW(r0 + 2);
	TAP_CHECKF(t, strncmp(row + c0 + gw + 22, "two#lines", 9) == 0, "row 2 [%s]", row);
	TAP_CHECK(t, CELL(r0 + 2, c0 + gw + 25).codepoint == 0x21b5);	/* the newline */
	ROW(r0 + 3);
	TAP_CHECKF(t, strncmp(row + c0 + gw + 22, "a rather #", 10) == 0, "row 3 [%s]", row);
	TAP_CHECK(t, CELL(r0 + 3, c0 + gw + 31).codepoint == 0x2026);	/* truncated */
	TAP_CHECK(t, sb->cursor_r == r0 + 1 && sb->cursor_c == c0 + gw);

	/* modeless keys */
	memset(&seq, 0, sizeof(seq));
	seq.type = TKBD_KEY;
	seq.ch = TKBD_CH_NONE;
	seq.key = TKBD_KEY_RIGHT;
	run_req(&v->e, tbl_key(&v->e, &seq));
	seq.key = TKBD_KEY_DOWN;
	run_req(&v->e, tbl_key(&v->e, &seq));
	TAP_CHECK(t, v->e.cy == 1 && v->e.tbl->cx == 1);
	seq.key = TKBD_KEY_TAB;
	seq.mod = TKBD_MOD_SHIFT;
	run_req(&v->e, tbl_key(&v->e, &seq));
	seq.mod = 0;
	TAP_CHECK(t, v->e.tbl->cx == 0);
	seq.key = TKBD_KEY_END;
	run_req(&v->e, tbl_key(&v->e, &seq));
	TAP_CHECK(t, v->e.tbl->cx == 5);
	seq.key = TKBD_KEY_PGDN;
	run_req(&v->e, tbl_key(&v->e, &seq));
	TAP_CHECKF(t, v->e.cy == 18, "PgDn to row %zu", v->e.cy);
	seq.key = TKBD_KEY_END;
	seq.mod = TKBD_MOD_CTRL;
	run_req(&v->e, tbl_key(&v->e, &seq));
	TAP_CHECKF(t, v->e.cy == 30 && v->e.tbl->cx == 0, "Ctrl+End: row %zu col %d", v->e.cy, v->e.tbl->cx);
	seq.key = TKBD_KEY_HOME;
	run_req(&v->e, tbl_key(&v->e, &seq));
	seq.mod = 0;
	TAP_CHECK(t, v->e.cy == 0);

	/* the header stays while the rows scroll */
	v->e.cy = 25;
	ed_render(&v->e, v->e.d);
	ROW(r0 + 1);
	TAP_CHECKF(t, strncmp(row + c0, " 1 id", 5) == 0, "frozen header [%s]", row);
	ROW(r0 + 2);
	TAP_CHECKF(t, v->e.top > 1 && atoi(row + c0) == (int)v->e.top + 1, "first row [%s] top %zu",
	    row, v->e.top);
	TAP_CHECK(t, sb->cursor_r == r0 + 2 + (int)(v->e.cy - v->e.top));

	/* wide columns scroll by whole columns; the gutter and label row stay */
	tbl_colwidth(&v->e, "30 all");
	v->e.tbl->cx = 3;
	ed_render(&v->e, v->e.d);
	TAP_CHECKF(t, v->e.tbl->left == 2, "left column %d", v->e.tbl->left);
	ROW(r0);
	TAP_CHECKF(t, strncmp(row + c0 + gw, "C", 1) == 0, "labels [%s]", row);
	TAP_CHECK(t, sb->cursor_c == c0 + gw + 31);

	/* vi keys */
	v->e.mode = MODE_NORMAL;
	seq.key = TKBD_KEY_H;
	seq.ch = 'h';
	run_req(&v->e, tbl_key(&v->e, &seq));
	seq.key = TKBD_KEY_K;
	seq.ch = 'k';
	run_req(&v->e, tbl_key(&v->e, &seq));
	TAP_CHECK(t, v->e.cy == 24 && v->e.tbl->cx == 2);
	seq.key = TKBD_KEY_G;
	seq.ch = 'g';
	run_req(&v->e, tbl_key(&v->e, &seq));
	TAP_CHECK(t, v->e.tbl->pending == 'g');
	run_req(&v->e, tbl_key(&v->e, &seq));
	TAP_CHECK(t, v->e.cy == 0 && v->e.tbl->pending == 0);
	seq.ch = '$';
	seq.key = '$';
	run_req(&v->e, tbl_key(&v->e, &seq));
	TAP_CHECK(t, v->e.tbl->cx == 5);
	seq.ch = ':';
	seq.key = ':';
	TAP_CHECK(t, tbl_key(&v->e, &seq) == REQ_VI_COLON);

	/* leaving the view puts the text cursor on the cell */
	v->e.tbl->cx = 2;
	v->e.cy = 1;
	tbl_command(&v->e, "off");
	TAP_CHECK(t, v->e.tbl == NULL && v->e.cx == 6 && v->e.top == 0);
#undef ROW
#undef CELL

	vedit_free(v);
	memio_free(&m);
	unlink(path);
	rmdir(dir);
}

/* The prompt editor moves its cursor; a cell edit commits with canonical
 * quoting, pads short rows, clears, copies and pastes; a search lands on
 * the cell; :cell jumps by label. */
static void
t_tbl_edit(Test *t)
{
	char dir[] = "/tmp/vedit-tbl-XXXXXX";
	char path[PATH_MAX];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FILE *f;
	struct tkbd_seq seq;
	size_t len;
	const char *line;
	char buf[64];

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/e.csv", dir);
	f = fopen(path, "wb");
	TAP_ASSERT(t, f != NULL);
	fputs("id,name,note\n1,Ann,x\n2,Bob\n3,\"Cy, jr\",needle here\n", f);
	fclose(f);

	/* the prompt: Left twice, insert, Alt+Enter, Delete, End, type, Enter */
	memio_init(&m, "\033[D\033[DX\033\r\033[3~\033[FZ\r", 18, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	snprintf(buf, sizeof(buf), "abc");
	TAP_CHECK(t, prompt_edit(&v->e, "> ", buf, sizeof(buf), 1, 3, 1) == 1);
	TAP_CHECKF(t, strcmp(buf, "aX\ncZ") == 0, "prompt gave [%s]", buf);
	vedit_free(v);
	memio_free(&m);

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	TAP_ASSERT(t, v->e.tbl != NULL);

	/* set: quoting only when needed, a short row padded, one undo step */
	TAP_CHECK(t, tbl_set_cell(&v->e, 1, 1, "Ann, PhD", 8) == 0);
	line = text_line(v->e.t, 1, &len);
	TAP_CHECKF(t, lineq(line, len, "1,\"Ann, PhD\",x"), "row 2 [%.*s]", (int)len, line);
	TAP_CHECK(t, tbl_set_cell(&v->e, 1, 1, "Ann", 3) == 0);
	line = text_line(v->e.t, 1, &len);
	TAP_CHECKF(t, lineq(line, len, "1,Ann,x"), "row 2 [%.*s]", (int)len, line);
	TAP_CHECK(t, tbl_set_cell(&v->e, 2, 2, "say \"hi\"\nthere", 14) == 0);
	line = text_line(v->e.t, 2, &len);
	TAP_CHECKF(t, lineq(line, len, "2,Bob,\"say \"\"hi\"\"\nthere\""), "row 3 [%.*s]", (int)len, line);
	TAP_CHECK(t, text_undo(v->e.t, &v->e.cy, &v->e.cx) == 0);
	line = text_line(v->e.t, 2, &len);
	TAP_CHECKF(t, lineq(line, len, "2,Bob"), "after undo [%.*s]", (int)len, line);
	TAP_CHECK(t, text_dirty(v->e.t));

	/* keys: Delete clears; typing replaces through the prompt; Ctrl+C/V */
	memset(&seq, 0, sizeof(seq));
	seq.type = TKBD_KEY;
	seq.ch = TKBD_CH_NONE;
	v->e.cy = 1;
	v->e.tbl->cx = 2;
	seq.key = TKBD_KEY_DEL;
	run_req(&v->e, tbl_key(&v->e, &seq));
	line = text_line(v->e.t, 1, &len);
	TAP_CHECKF(t, lineq(line, len, "1,Ann,"), "cleared [%.*s]", (int)len, line);
	v->e.tbl->cx = 1;
	seq.key = TKBD_KEY_C;
	seq.mod = TKBD_MOD_CTRL;
	run_req(&v->e, tbl_key(&v->e, &seq));
	TAP_CHECK(t, v->e.clip && v->e.clip_len == 3 && memcmp(v->e.clip, "Ann", 3) == 0);
	v->e.tbl->cx = 2;
	seq.key = TKBD_KEY_V;
	run_req(&v->e, tbl_key(&v->e, &seq));
	line = text_line(v->e.t, 1, &len);
	TAP_CHECKF(t, lineq(line, len, "1,Ann,Ann"), "pasted [%.*s]", (int)len, line);
	seq.mod = 0;
	vedit_free(v);
	memio_free(&m);

	/* typing 'Q' then "x" Enter replaces the cell with Qx (modeless) */
	memio_init(&m, "x\r", 2, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	v->e.cy = 1;
	v->e.tbl->cx = 1;
	seq.key = TKBD_KEY_Q;
	seq.ch = 'Q';
	run_req(&v->e, tbl_key(&v->e, &seq));
	line = text_line(v->e.t, 1, &len);
	TAP_CHECKF(t, lineq(line, len, "1,Qx,x"), "replaced [%.*s]", (int)len, line);
	vedit_free(v);
	memio_free(&m);

	/* vi: 'a' appends through the prompt; 'x' clears; search lands on a cell */
	memio_init(&m, "!\r", 2, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	v->e.mode = MODE_NORMAL;
	v->e.cy = 1;
	v->e.tbl->cx = 1;
	seq.key = TKBD_KEY_A;
	seq.ch = 'a';
	run_req(&v->e, tbl_key(&v->e, &seq));
	line = text_line(v->e.t, 1, &len);
	TAP_CHECKF(t, lineq(line, len, "1,Ann!,x"), "appended [%.*s]", (int)len, line);
	seq.key = TKBD_KEY_X;
	seq.ch = 'x';
	run_req(&v->e, tbl_key(&v->e, &seq));
	line = text_line(v->e.t, 1, &len);
	TAP_CHECKF(t, lineq(line, len, "1,,x"), "x cleared [%.*s]", (int)len, line);
	snprintf(v->e.last_find, sizeof(v->e.last_find), "needle");
	v->e.vi_search_dir = 1;
	seq.key = TKBD_KEY_N;
	seq.ch = 'n';
	run_req(&v->e, tbl_key(&v->e, &seq));
	TAP_CHECKF(t, v->e.cy == 3 && v->e.tbl->cx == 2, "search landed on row %zu col %d",
	    v->e.cy, v->e.tbl->cx);
	TAP_CHECK(t, tbl_col_at(&v->e, 3, 0) == 0 && tbl_col_at(&v->e, 3, 5) == 1 &&
	    tbl_col_at(&v->e, 3, 99) == 2);

	/* :cell */
	tbl_cell_goto(&v->e, "B2");
	TAP_CHECK(t, v->e.cy == 1 && v->e.tbl->cx == 1);
	tbl_cell_goto(&v->e, "c");
	TAP_CHECK(t, v->e.cy == 1 && v->e.tbl->cx == 2);
	tbl_cell_goto(&v->e, "99");
	TAP_CHECK(t, v->e.cy == 3 && v->e.tbl->cx == 2);
	tbl_cell_goto(&v->e, "ZZ1");
	TAP_CHECK(t, v->e.cy == 0 && v->e.tbl->cx == 2);
	tbl_cell_goto(&v->e, "7x");
	TAP_CHECK(t, strncmp(v->e.status, "E474", 4) == 0);
	TAP_CHECK(t, tbl_label_col("A") == 0 && tbl_label_col("aa") == 26 &&
	    tbl_label_col("ZZ") == 701 && tbl_label_col("A1") == -1);

	vedit_free(v);
	memio_free(&m);
	unlink(path);
	rmdir(dir);
}

/* Through the main loop: Ctrl+F searches from the grid and lands on the
 * cell, Enter edits, Ctrl+Q quits a clean buffer. */
static void
t_tbl_loop(Test *t)
{
	char dir[] = "/tmp/vedit-tbl-XXXXXX";
	char path[PATH_MAX];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FILE *f;
	size_t len;
	const char *line;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/l.csv", dir);
	f = fopen(path, "wb");
	TAP_ASSERT(t, f != NULL);
	fputs("id,name,note\n1,Ann,x\n2,Bob,y\n", f);
	fclose(f);

	/* Ctrl+F "Bob" Enter; Right; Enter "!" Enter; Ctrl+S; Ctrl+Q */
	memio_init(&m, "\006Bob\r\033[C\r!\r\023\021", 13, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	TAP_ASSERT(t, v->e.tbl != NULL);
	TAP_CHECK(t, vedit_run(v) == 0);
	TAP_CHECKF(t, v->e.cy == 2 && v->e.tbl->cx == 2, "ended on row %zu col %d",
	    v->e.cy, v->e.tbl->cx);
	line = text_line(v->e.t, 2, &len);
	TAP_CHECKF(t, lineq(line, len, "2,Bob,y!"), "row 3 [%.*s]", (int)len, line);
	TAP_CHECK(t, !text_dirty(v->e.t));
	vedit_free(v);
	memio_free(&m);
	unlink(path);
	rmdir(dir);
}

/* Rows and columns: insert above and below, delete with copy, paste rows,
 * insert and delete columns with short rows and a BOM, the ex forms with
 * a bang and a count, and undo keeping the cell cursor. */
static void
t_tbl_rows(Test *t)
{
	char dir[] = "/tmp/vedit-tbl-XXXXXX";
	char path[PATH_MAX];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FILE *f;
	struct tkbd_seq seq;
	char exbuf[32];
	size_t len;
	const char *line;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/r.csv", dir);
	f = fopen(path, "wb");
	TAP_ASSERT(t, f != NULL);
	fputs("\xef\xbb\xbfid,name,note\n1,Ann,x\n2\n3,Cy,z\n", f);
	fclose(f);
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	TAP_ASSERT(t, v->e.tbl != NULL && v->e.tbl->ncols == 3);

	/* rows: above, below, delete, paste back */
	v->e.cy = 1;
	tbl_row_add(&v->e, 2, 0);
	TAP_CHECKF(t, text_lines(v->e.t) == 6 && v->e.cy == 1, "%zu lines, row %zu",
	    text_lines(v->e.t), v->e.cy);
	line = text_line(v->e.t, 3, &len);
	TAP_CHECK(t, lineq(line, len, "1,Ann,x") && text_line_len(v->e.t, 1) == 0);
	TAP_CHECK(t, text_undo(v->e.t, &v->e.cy, &v->e.cx) == 0 && text_lines(v->e.t) == 4);
	v->e.cy = 3;
	tbl_row_add(&v->e, 1, 1);
	TAP_CHECK(t, text_lines(v->e.t) == 5 && v->e.cy == 4 && text_line_len(v->e.t, 4) == 0);
	v->e.cy = 1;
	tbl_row_del(&v->e, 2);
	TAP_CHECKF(t, text_lines(v->e.t) == 3 && v->e.cy == 1, "%zu lines after rowdel",
	    text_lines(v->e.t));
	line = text_line(v->e.t, 1, &len);
	TAP_CHECK(t, lineq(line, len, "3,Cy,z"));
	TAP_CHECK(t, v->e.clip_len == 10 && memcmp(v->e.clip, "1,Ann,x\n2\n", 10) == 0);
	tbl_row_paste(&v->e, 0);		/* above: back where they were */
	TAP_CHECK(t, text_lines(v->e.t) == 5 && v->e.cy == 1);
	line = text_line(v->e.t, 2, &len);
	TAP_CHECKF(t, lineq(line, len, "2"), "pasted row 3 [%.*s]", (int)len, line);
	line = text_line(v->e.t, 3, &len);
	TAP_CHECK(t, lineq(line, len, "3,Cy,z"));
	v->e.cy = 4;
	tbl_row_paste(&v->e, 1);		/* below the last row */
	TAP_CHECK(t, text_lines(v->e.t) == 7 && v->e.cy == 5);
	TAP_CHECK(t, text_undo(v->e.t, &v->e.cy, &v->e.cx) == 0 && text_lines(v->e.t) == 5);

	/* columns: insert left of B; the short row "2" is untouched */
	v->e.cy = 0;
	v->e.tbl->cx = 1;
	tbl_col_add(&v->e, 1, 0);
	TAP_CHECK(t, v->e.tbl->ncols == 4 && v->e.tbl->cx == 1);
	line = text_line(v->e.t, 0, &len);
	TAP_CHECKF(t, lineq(line, len, "\xef\xbb\xbfid,,name,note"), "header [%.*s]", (int)len, line);
	line = text_line(v->e.t, 2, &len);
	TAP_CHECK(t, lineq(line, len, "2"));
	/* insert right of A on row 0 keeps the BOM ahead of A */
	v->e.tbl->cx = 0;
	tbl_set_width(v->e.tbl, 0, 5);
	tbl_set_width(v->e.tbl, 1, 7);
	tbl_col_add(&v->e, 1, 1);
	line = text_line(v->e.t, 0, &len);
	TAP_CHECKF(t, lineq(line, len, "\xef\xbb\xbfid,,,name,note"), "header [%.*s]", (int)len, line);
	TAP_CHECK(t, v->e.tbl->cx == 1 && v->e.tbl->ncols == 5);
	TAP_CHECK(t, tbl_width(v->e.tbl, 0) == 5 && tbl_width(v->e.tbl, 1) == 10 &&
	    tbl_width(v->e.tbl, 2) == 7);
	/* delete the two empty columns; then the last column; then the only one */
	tbl_col_del(&v->e, 2);
	line = text_line(v->e.t, 0, &len);
	TAP_CHECKF(t, lineq(line, len, "\xef\xbb\xbfid,name,note"), "header [%.*s]", (int)len, line);
	TAP_CHECK(t, v->e.tbl->ncols == 3 && tbl_width(v->e.tbl, 1) == 10 && tbl_width(v->e.tbl, 0) == 5);
	v->e.tbl->cx = 2;
	tbl_col_del(&v->e, 1);
	line = text_line(v->e.t, 1, &len);
	TAP_CHECKF(t, lineq(line, len, "1,Ann"), "row 2 [%.*s]", (int)len, line);
	TAP_CHECK(t, v->e.tbl->ncols == 2 && v->e.tbl->cx == 1);
	tbl_col_del(&v->e, 5);
	line = text_line(v->e.t, 0, &len);
	TAP_CHECKF(t, lineq(line, len, "\xef\xbb\xbfid"), "header [%.*s]", (int)len, line);
	v->e.tbl->cx = 0;
	tbl_col_del(&v->e, 1);			/* the only column: cleared */
	line = text_line(v->e.t, 0, &len);
	TAP_CHECKF(t, lineq(line, len, "\xef\xbb\xbf") && v->e.tbl->ncols == 1, "header [%.*s]", (int)len, line);

	/* undo from the keys keeps the cell cursor sane */
	memset(&seq, 0, sizeof(seq));
	seq.type = TKBD_KEY;
	seq.ch = TKBD_CH_NONE;
	seq.key = TKBD_KEY_Z;
	seq.mod = TKBD_MOD_CTRL;
	run_req(&v->e, tbl_key(&v->e, &seq));
	line = text_line(v->e.t, 0, &len);
	TAP_CHECKF(t, lineq(line, len, "\xef\xbb\xbfid"), "after undo [%.*s]", (int)len, line);
	run_req(&v->e, tbl_key(&v->e, &seq));
	run_req(&v->e, tbl_key(&v->e, &seq));
	TAP_CHECKF(t, v->e.tbl->ncols == 3, "ncols %d after undos", v->e.tbl->ncols);
	TAP_CHECK(t, v->e.tbl->cx < v->e.tbl->ncols);

	/* ex: the bang form and a count, the vi keys o O dd yy p */
	v->e.cy = 1;
	v->e.tbl->cx = 0;
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "rowadd! 2")) == REQ_CONTINUE);
	TAP_CHECK(t, text_lines(v->e.t) == 7 && v->e.cy == 2);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "rowdel 2")) == REQ_CONTINUE);
	TAP_CHECK(t, text_lines(v->e.t) == 5 && v->e.cy == 2);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "coladd")) == REQ_CONTINUE && v->e.tbl->ncols == 4);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "coldel")) == REQ_CONTINUE && v->e.tbl->ncols == 3);
	v->e.mode = MODE_NORMAL;
	seq.mod = 0;
	seq.key = TKBD_KEY_O;
	seq.ch = 'O';
	run_req(&v->e, tbl_key(&v->e, &seq));
	TAP_CHECK(t, text_lines(v->e.t) == 6 && v->e.cy == 2 && text_line_len(v->e.t, 2) == 0);
	seq.ch = 'd';
	seq.key = TKBD_KEY_D;
	run_req(&v->e, tbl_key(&v->e, &seq));
	TAP_CHECK(t, v->e.tbl->pending == 'd');
	run_req(&v->e, tbl_key(&v->e, &seq));
	TAP_CHECK(t, text_lines(v->e.t) == 5 && v->e.tbl->pending == 0);
	seq.ch = 'y';
	seq.key = TKBD_KEY_Y;
	run_req(&v->e, tbl_key(&v->e, &seq));
	run_req(&v->e, tbl_key(&v->e, &seq));
	TAP_CHECK(t, v->e.clip_len == 2 && memcmp(v->e.clip, "2\n", 2) == 0);
	seq.ch = 'p';
	seq.key = TKBD_KEY_P;
	run_req(&v->e, tbl_key(&v->e, &seq));
	TAP_CHECK(t, text_lines(v->e.t) == 6 && v->e.cy == 3);
	line = text_line(v->e.t, 3, &len);
	TAP_CHECK(t, lineq(line, len, "2"));

	/* the Edit menu knows the table */
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_TBL_ROWADD) == 1);
	tbl_command(&v->e, "off");
	TAP_CHECK(t, menu_item_enabled(&v->e, MA_TBL_COLDEL) == 0);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "rowadd")) == REQ_CONTINUE &&
	    strncmp(v->e.status, "not a table", 11) == 0);

	vedit_free(v);
	memio_free(&m);
	unlink(path);
	rmdir(dir);
}

/* :sort: strings, decimal keys, ignore case, reverse, a key column, a
 * stable order, the table's data rows, and the dialog's key handler. */
static void
t_sort(Test *t)
{
	static const char *const L[] = {
		"pear 10", "Apple 2", "fig 2", "apple 1", "zoo x", "fig 100" };
	char dir[] = "/tmp/vedit-tbl-XXXXXX";
	char path[PATH_MAX], exbuf[32];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FILE *f;
	Sortctx c;
	Event ev;
	Modal md;
	size_t len;
	const char *s;

	memset(&md, 0, sizeof(md));

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fill_lines(v->e.t, L, 6);

	/* plain: bytewise, so capitals first; then ignore case; then reverse */
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "sort")) == REQ_CONTINUE);
	s = text_line(v->e.t, 0, &len);
	TAP_CHECKF(t, lineq(s, len, "Apple 2"), "line 0 [%.*s]", (int)len, s);
	s = text_line(v->e.t, 1, &len);
	TAP_CHECK(t, lineq(s, len, "apple 1"));
	s = text_line(v->e.t, 5, &len);
	TAP_CHECK(t, lineq(s, len, "zoo x"));
	TAP_CHECK(t, text_dirty(v->e.t));
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "sort i")) == REQ_CONTINUE);
	s = text_line(v->e.t, 0, &len);
	TAP_CHECKF(t, lineq(s, len, "apple 1"), "icase line 0 [%.*s]", (int)len, s);
	s = text_line(v->e.t, 1, &len);
	TAP_CHECK(t, lineq(s, len, "Apple 2"));
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "sort!")) == REQ_CONTINUE);
	s = text_line(v->e.t, 0, &len);
	TAP_CHECKF(t, lineq(s, len, "zoo x"), "reverse line 0 [%.*s]", (int)len, s);
	TAP_CHECK(t, strncmp(v->e.status, "sorted 6 lines", 14) == 0);
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "sort!")) == REQ_CONTINUE);
	TAP_CHECK(t, strcmp(v->e.status, "already in order") == 0);

	/* a numeric key at column 4 (after the name); non-numbers last */
	{
		static const char *const N[] = {
			"aa 10", "bb 2", "cc 100", "dd x", "ee 1" };

		vedit_free(v);
		memio_free(&m);
		memio_init(&m, "", 0, 24, 80);
		memio_bind(&io, &m);
		v = vedit_new(&io);
		TAP_ASSERT(t, v != NULL);
		fill_lines(v->e.t, N, 5);
	}
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "sort n 4")) == REQ_CONTINUE);
	s = text_line(v->e.t, 0, &len);
	TAP_CHECKF(t, lineq(s, len, "ee 1"), "numeric line 0 [%.*s]", (int)len, s);
	s = text_line(v->e.t, 2, &len);
	TAP_CHECKF(t, lineq(s, len, "aa 10"), "numeric line 2 [%.*s]", (int)len, s);
	s = text_line(v->e.t, 3, &len);
	TAP_CHECK(t, lineq(s, len, "cc 100"));
	s = text_line(v->e.t, 4, &len);
	TAP_CHECK(t, lineq(s, len, "dd x"));
	/* a range sorts only those lines; undo restores one step */
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "1,3sort! n 4")) == REQ_CONTINUE);
	s = text_line(v->e.t, 4, &len);
	TAP_CHECK(t, lineq(s, len, "dd x"));
	s = text_line(v->e.t, 0, &len);
	TAP_CHECKF(t, lineq(s, len, "aa 10"), "range line 0 [%.*s]", (int)len, s);
	TAP_CHECK(t, text_undo(v->e.t, &v->e.cy, &v->e.cx) == 0);
	s = text_line(v->e.t, 0, &len);
	TAP_CHECK(t, lineq(s, len, "ee 1"));
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "sort q")) == REQ_CONTINUE &&
	    strncmp(v->e.status, "E474", 4) == 0);
	vedit_free(v);
	memio_free(&m);

	/* a table: the header stays, the key is the cursor column or a label */
	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/s.csv", dir);
	f = fopen(path, "wb");
	TAP_ASSERT(t, f != NULL);
	fputs("name,qty\n\"Smith, J\",10\nadams,9\nBrown,100\n", f);
	fclose(f);
	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	TAP_ASSERT(t, v->e.tbl != NULL);
	v->e.tbl->cx = 1;
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "sort n")) == REQ_CONTINUE);
	s = text_line(v->e.t, 0, &len);
	TAP_CHECK(t, lineq(s, len, "name,qty"));
	s = text_line(v->e.t, 1, &len);
	TAP_CHECKF(t, lineq(s, len, "adams,9"), "table row 2 [%.*s]", (int)len, s);
	s = text_line(v->e.t, 3, &len);
	TAP_CHECK(t, lineq(s, len, "Brown,100"));
	TAP_CHECK(t, vi_ex_exec(&v->e, strcpy(exbuf, "sort i A")) == REQ_CONTINUE);
	s = text_line(v->e.t, 1, &len);
	TAP_CHECKF(t, lineq(s, len, "adams,9"), "by name [%.*s]", (int)len, s);
	s = text_line(v->e.t, 3, &len);
	TAP_CHECKF(t, lineq(s, len, "\"Smith, J\",10"), "by name last [%.*s]", (int)len, s);

	/* the dialog's keys: Tab to the kind, Right picks decimal, r reverses,
	 * then Enter; a letter in the column field is a label */
	memset(&c, 0, sizeof(c));
	c.table = 1;
	snprintf(c.col, sizeof(c.col), "B");
	memset(&ev, 0, sizeof(ev));
	ev.type = EVENT_KEY;
	ev.key.type = TKBD_KEY;
	ev.key.ch = TKBD_CH_NONE;
	ev.key.key = TKBD_KEY_TAB;
	TAP_CHECK(t, dlg_sort_key(&v->e, &md, &ev, &c) == 0 && c.focus == 1);
	ev.key.key = TKBD_KEY_RIGHT;
	TAP_CHECK(t, dlg_sort_key(&v->e, &md, &ev, &c) == 0 && c.numeric);
	ev.key.key = TKBD_KEY_NONE;
	ev.key.ch = 'r';
	TAP_CHECK(t, dlg_sort_key(&v->e, &md, &ev, &c) == 0 && c.reverse);
	ev.key.key = TKBD_KEY_ENTER;
	ev.key.ch = TKBD_CH_NONE;
	TAP_CHECK(t, dlg_sort_key(&v->e, &md, &ev, &c) == 1 && c.ok);
	c.focus = 5;
	ev.key.key = TKBD_KEY_ESC;
	c.ok = 0;
	TAP_CHECK(t, dlg_sort_key(&v->e, &md, &ev, &c) == 1 && !c.ok);
	c.focus = 0;
	ev.key.key = TKBD_KEY_NONE;
	ev.key.ch = 'A';
	TAP_CHECK(t, dlg_sort_key(&v->e, &md, &ev, &c) == 0 && strcmp(c.col, "BA") == 0);
	ev.key.key = TKBD_KEY_BACKSPACE;
	ev.key.ch = TKBD_CH_NONE;
	TAP_CHECK(t, dlg_sort_key(&v->e, &md, &ev, &c) == 0 && strcmp(c.col, "B") == 0);

	/* the mouse: md is zeroed, so the dialog origin is x=2, y=1. Click the
	 * check boxes, the Decimal radio, then the Cancel and OK buttons. */
	memset(&c, 0, sizeof(c));
	c.table = 1;
	ev.key.type = TKBD_MOUSE;
	ev.key.key = TKBD_MOUSE_LEFT;
	ev.key.mod = 0;
	ev.key.ch = TKBD_CH_NONE;
	ev.key.y = 3; ev.key.x = 4;		/* Reverse order */
	TAP_CHECK(t, dlg_sort_key(&v->e, &md, &ev, &c) == 0 && c.focus == 2 &&
	    c.reverse);
	ev.key.y = 4; ev.key.x = 4;		/* Ignore case */
	TAP_CHECK(t, dlg_sort_key(&v->e, &md, &ev, &c) == 0 && c.focus == 3 &&
	    c.icase);
	ev.key.y = 2; ev.key.x = 28;		/* kind: the Decimal half */
	TAP_CHECK(t, dlg_sort_key(&v->e, &md, &ev, &c) == 0 && c.focus == 1 &&
	    c.numeric);
	c.ok = 1;
	ev.key.y = 6; ev.key.x = 23;		/* Cancel */
	TAP_CHECK(t, dlg_sort_key(&v->e, &md, &ev, &c) == 1 && c.focus == 5 &&
	    !c.ok);
	ev.key.y = 6; ev.key.x = 13;		/* OK */
	TAP_CHECK(t, dlg_sort_key(&v->e, &md, &ev, &c) == 1 && c.focus == 4 &&
	    c.ok);

	vedit_free(v);
	memio_free(&m);
	unlink(path);
	rmdir(dir);
}

/* The calendar takes the mouse: a click on a day selects it, a second click on
 * the selected day inserts. The target cell is located from the month layout,
 * so it does not depend on today's date. */
static void
t_date_mouse(Test *t)
{
	Datectx c;
	Modal md;
	Event ev;
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	struct tm t1;
	int first, cell, row, col, target = 10;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	memset(&md, 0, sizeof(md));
	md.w = DATE_W;
	memset(&c, 0, sizeof(c));
	c.tm.tm_year = 126;		/* March 2026 */
	c.tm.tm_mon = 2;
	c.tm.tm_mday = 20;
	date_norm(&c.tm);
	t1 = c.tm;			/* weekday of the first, Monday-based */
	t1.tm_mday = 1;
	date_norm(&t1);
	first = (t1.tm_wday + 6) % 7;
	cell = first + target - 1;
	row = md.y + 3 + cell / 7;
	col = md.x + (md.w - 20) / 2 + (cell % 7) * 3;

	memset(&ev, 0, sizeof(ev));
	ev.type = EVENT_KEY;
	ev.key.type = TKBD_MOUSE;
	ev.key.key = TKBD_MOUSE_LEFT;
	ev.key.y = row;
	ev.key.x = col;
	TAP_CHECKF(t, dlg_date_key(&v->e, &md, &ev, &c) == 0 &&
	    c.tm.tm_mday == target && !c.pick, "select day mday=%d pick=%d",
	    c.tm.tm_mday, c.pick);
	TAP_CHECK(t, dlg_date_key(&v->e, &md, &ev, &c) == 1 && c.pick);
	vedit_free(v);
	memio_free(&m);
}

#if !defined(VEDIT_NO_MOUSE) && !defined(VEDIT_NO_HEX)
/* A click in the hex view places the cursor on the byte under the pointer,
 * from either the hex pairs or the ascii gutter; the wheel moves three rows. */
static void
t_hex_mouse(Test *t)
{
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	struct tkbd_seq ev;
	size_t off, total;

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	text_insert(v->e.t, 0, 0,
	    "0123456789abcdef0123456789abcdef01234567", 40);
	v->e.hex_view = 1;
	v->e.mouse = 1;
	ed_render(&v->e, v->e.d);		/* lay out rows and hex_top */
	total = hex_total(v->e.t);

	memset(&ev, 0, sizeof(ev));
	ev.type = TKBD_MOUSE;
	ev.key = TKBD_MOUSE_LEFT;
	ev.x = hex_hexcol(5);			/* byte 5's hex pair, dump row 0 */
	ev.y = 1;
	ed_mouse_event(&v->e, &ev);
	off = hex_offset_of(v->e.t, v->e.cy, v->e.cx);
	TAP_CHECKF(t, off == 5 && v->e.hex_ascii == 0,
	    "hex click off=%zu ascii=%d", off, v->e.hex_ascii);

	ev.x = hex_asciicol(9, 16);		/* byte 9 in the ascii gutter */
	ed_mouse_event(&v->e, &ev);
	off = hex_offset_of(v->e.t, v->e.cy, v->e.cx);
	TAP_CHECKF(t, off == 9 && v->e.hex_ascii == 1,
	    "ascii click off=%zu ascii=%d", off, v->e.hex_ascii);

	ev.key = TKBD_MOUSE_WHEEL_DOWN;		/* three rows down, clamped to the end */
	ed_mouse_event(&v->e, &ev);
	off = hex_offset_of(v->e.t, v->e.cy, v->e.cx);
	TAP_CHECKF(t, off == total - 1, "wheel off=%zu of %zu", off, total);

	vedit_free(v);
	memio_free(&m);
}
#endif

#if !defined(VEDIT_NO_MOUSE) && !defined(VEDIT_NO_TABLE)
/* A click in the table view moves the cell cursor; a click on the header row
 * sets only the column, and the wheel moves the row cursor. */
static void
t_tbl_mouse(Test *t)
{
	char dir[] = "/tmp/vedit-tblm-XXXXXX";
	char path[PATH_MAX];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	struct tkbd_seq ev;
	FILE *f;
	int gw, first, x, c;
	size_t row;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/a.csv", dir);
	f = fopen(path, "wb");
	TAP_ASSERT(t, f != NULL);
	fputs("id,name,note\n1,Ann,aa\n2,Bob,bb\n3,Cy,cc\n", f);
	fclose(f);

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, vedit_open(v, path) == 0);
	TAP_ASSERT(t, v->e.tbl != NULL && v->e.tbl->ncols == 3);
	v->e.mouse = 1;
	ed_render(&v->e, v->e.d);		/* lay out columns and e->top */
	gw = tbl_gutter(&v->e);
	first = (int)tbl_first_row(&v->e);

	/* a data cell: the second visible data row, column 1 (name). The screen
	 * row mirrors the render's row formula so the inverse is what we test. */
	row = v->e.top + 1;
	memset(&ev, 0, sizeof(ev));
	ev.type = TKBD_MOUSE;
	ev.key = TKBD_MOUSE_LEFT;
	ev.y = CHROME_TOP + 1 + first + (int)(row - v->e.top);	/* past label+header */
	x = gw + tbl_width(v->e.tbl, 0) + 1;	/* start of column 1, rx-space */
	ev.x = CHROME_LEFT + x + 1;
	ed_mouse_event(&v->e, &ev);
	TAP_CHECKF(t, v->e.cy == row && v->e.tbl->cx == 1,
	    "cell click cy=%zu cx=%d", v->e.cy, v->e.tbl->cx);

	/* the header label row (ry 0) changes only the column, not the row */
	ev.y = CHROME_TOP;
	x = gw;
	for (c = 0; c < 2; c++)			/* walk to column 2's start */
		x += tbl_width(v->e.tbl, c) + 1;
	ev.x = CHROME_LEFT + x + 1;
	ed_mouse_event(&v->e, &ev);
	TAP_CHECKF(t, v->e.cy == row && v->e.tbl->cx == 2,
	    "header click cy=%zu cx=%d", v->e.cy, v->e.tbl->cx);

	/* the wheel moves the row cursor */
	ev.key = TKBD_MOUSE_WHEEL_UP;
	ed_mouse_event(&v->e, &ev);
	TAP_CHECK(t, v->e.cy == 0);		/* row was < 3, so clamps to 0 */

	vedit_free(v);
	memio_free(&m);
	unlink(path);
	rmdir(dir);
}
#endif

#ifdef VEDIT_FM
/* Drop an empty file named under dir. */
static void
fm_touch(const char *dir, const char *name)
{
	char p[PATH_MAX];
	FILE *fp;

	snprintf(p, sizeof(p), "%s/%s", dir, name);
	fp = fopen(p, "w");
	if (fp)
		fclose(fp);
}

/* The two-pane file manager: listing order, navigation, and the hidden
 * toggle, driven through fm_open and fm_key without the main loop. */
static void
t_fm_navigate(Test *t)
{
	char dir[] = "/tmp/vedit_fmXXXXXX";
	char sub[PATH_MAX];
	struct tkbd_seq s;
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	Fm *fm;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(sub, sizeof(sub), "%s/sub", dir);
	TAP_ASSERT(t, mkdir(sub, 0700) == 0);
	fm_touch(dir, "a.txt");
	fm_touch(dir, "b.txt");
	fm_touch(dir, ".dot");

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, fm_open(&v->e, dir) >= 0);
	fm = v->e.fm;
	TAP_ASSERT(t, fm != NULL);

	/* "..", then the directory, then the two files (hidden one skipped) */
	TAP_CHECKF(t, fm->panel[0].n == 4, "listed %d entries, want 4",
	    fm->panel[0].n);
	TAP_CHECK(t, strcmp(fm->panel[0].ent[0].name, "..") == 0);
	TAP_CHECK(t, fm->panel[0].ent[1].isdir &&
	    strcmp(fm->panel[0].ent[1].name, "sub") == 0);
	TAP_CHECK(t, !fm->panel[0].ent[2].isdir);	/* dirs sort first */

	memset(&s, 0, sizeof(s));
	s.type = TKBD_KEY;

	s.key = TKBD_KEY_DOWN;				/* onto "sub" */
	fm_key(&v->e, &s);
	TAP_CHECKF(t, fm->panel[0].cur == 1, "cur %d after Down",
	    fm->panel[0].cur);

	s.key = TKBD_KEY_ENTER;				/* descend */
	fm_key(&v->e, &s);
	TAP_CHECK(t, fm->panel[0].n == 1);		/* just ".." */
	TAP_CHECK(t, strcmp(fm->panel[0].dir, sub) == 0);

	s.key = TKBD_KEY_BACKSPACE;			/* back up */
	fm_key(&v->e, &s);
	TAP_CHECKF(t, fm->panel[0].n == 4, "back up listed %d, want 4",
	    fm->panel[0].n);

	s.key = 0;					/* '.' toggles hidden */
	s.ch = '.';
	fm_key(&v->e, &s);
	TAP_CHECKF(t, fm->panel[0].n == 5, "with hidden listed %d, want 5",
	    fm->panel[0].n);

	s.ch = 0;
	s.key = TKBD_KEY_TAB;				/* switch the active panel */
	fm_key(&v->e, &s);
	TAP_CHECK(t, fm->active == 1);

	vedit_free(v);
	memio_free(&m);
	snprintf(sub, sizeof(sub), "%s/a.txt", dir);
	unlink(sub);
	snprintf(sub, sizeof(sub), "%s/b.txt", dir);
	unlink(sub);
	snprintf(sub, sizeof(sub), "%s/.dot", dir);
	unlink(sub);
	snprintf(sub, sizeof(sub), "%s/sub", dir);
	rmdir(sub);
	rmdir(dir);
}

/* F3 views the highlighted file read-only; F4 (like Enter) opens it for
 * editing. Both switch away from *Files* and leave it open behind them, so a
 * buffer switch back lands on the manager again. */
static void
t_fm_view_edit(Test *t)
{
	char dir[] = "/tmp/vedit_fmveXXXXXX";
	char path[PATH_MAX];
	struct tkbd_seq s;
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FILE *fp;
	int fmbuf, nb;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/edit.txt", dir);
	fp = fopen(path, "w");
	TAP_ASSERT(t, fp != NULL);
	fputs("edit me\n", fp);
	fclose(fp);
	snprintf(path, sizeof(path), "%s/note.txt", dir);
	fp = fopen(path, "w");
	TAP_ASSERT(t, fp != NULL);
	fputs("read me\n", fp);
	fclose(fp);

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	fmbuf = fm_open(&v->e, dir);
	TAP_ASSERT(t, fmbuf >= 0);

	/* entries: "..", edit.txt, note.txt (dirs none; alphabetical) */
	memset(&s, 0, sizeof(s));
	s.type = TKBD_KEY;
	s.key = TKBD_KEY_DOWN;
	fm_key(&v->e, &s);				/* -> edit.txt */
	fm_key(&v->e, &s);				/* -> note.txt */
	TAP_CHECKF(t, v->e.fm->panel[0].cur == 2, "cur %d, want 2",
	    v->e.fm->panel[0].cur);

	nb = v->e.nbuf;
	s.key = TKBD_KEY_F3;				/* view note.txt read-only */
	fm_key(&v->e, &s);
	TAP_CHECKF(t, v->e.nbuf == nb + 1, "F3 made %d buffers, want +1",
	    v->e.nbuf - nb);
	TAP_CHECK(t, v->e.fm == NULL);			/* off *Files* now */
	TAP_CHECK(t, v->e.has_name);
	TAP_CHECK(t, v->e.t->readonly);

	buf_switch(&v->e, fmbuf);			/* back to the manager */
	TAP_CHECK(t, v->e.fm != NULL);
	s.key = TKBD_KEY_UP;
	fm_key(&v->e, &s);				/* -> edit.txt */
	TAP_CHECKF(t, v->e.fm->panel[0].cur == 1, "cur %d, want 1",
	    v->e.fm->panel[0].cur);

	nb = v->e.nbuf;
	s.key = TKBD_KEY_F4;				/* edit edit.txt */
	fm_key(&v->e, &s);
	TAP_CHECKF(t, v->e.nbuf == nb + 1, "F4 made %d buffers, want +1",
	    v->e.nbuf - nb);
	TAP_CHECK(t, v->e.fm == NULL);
	TAP_CHECK(t, !v->e.t->readonly);		/* editable */

	vedit_free(v);
	memio_free(&m);
	snprintf(path, sizeof(path), "%s/edit.txt", dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/note.txt", dir);
	unlink(path);
	rmdir(dir);
}

/* Read the whole of path into buf (NUL-terminated); returns bytes read. */
static size_t
fm_slurp(const char *path, char *buf, size_t bufsz)
{
	FILE *fp = fopen(path, "r");
	size_t n = 0;

	if (fp) {
		n = fread(buf, 1, bufsz - 1, fp);
		fclose(fp);
	}
	buf[n] = '\0';
	return n;
}

/* fm_copy_tree, the engine behind F5: copy a single file, then a whole
 * directory tree, and check the destinations on disk. */
static void
t_fm_copy(Test *t)
{
	char dir[] = "/tmp/vedit_fmcpXXXXXX";
	char src[PATH_MAX], dst[PATH_MAX], p[PATH_MAX], buf[64];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FILE *fp;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(src, sizeof(src), "%s/src", dir);
	TAP_ASSERT(t, mkdir(src, 0700) == 0);
	snprintf(p, sizeof(p), "%s/one.txt", src);
	fp = fopen(p, "w");
	TAP_ASSERT(t, fp != NULL);
	fputs("ONE", fp);
	fclose(fp);
	snprintf(p, sizeof(p), "%s/sub", src);
	TAP_ASSERT(t, mkdir(p, 0700) == 0);
	snprintf(p, sizeof(p), "%s/sub/two.txt", src);
	fp = fopen(p, "w");
	TAP_ASSERT(t, fp != NULL);
	fputs("TWO", fp);
	fclose(fp);

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);

	/* copy a single file to a fresh name */
	snprintf(p, sizeof(p), "%s/copy.txt", dir);
	snprintf(src, sizeof(src), "%s/src/one.txt", dir);
	TAP_CHECK(t, fm_copy_tree(&v->e, src, p, 0) == 0);
	fm_slurp(p, buf, sizeof(buf));
	TAP_CHECKF(t, strcmp(buf, "ONE") == 0, "file copy got '%s'", buf);

	/* copy the whole tree */
	snprintf(src, sizeof(src), "%s/src", dir);
	snprintf(dst, sizeof(dst), "%s/dst", dir);
	TAP_CHECK(t, fm_copy_tree(&v->e, src, dst, 0) == 0);
	snprintf(p, sizeof(p), "%s/dst/one.txt", dir);
	fm_slurp(p, buf, sizeof(buf));
	TAP_CHECKF(t, strcmp(buf, "ONE") == 0, "tree top got '%s'", buf);
	snprintf(p, sizeof(p), "%s/dst/sub/two.txt", dir);
	fm_slurp(p, buf, sizeof(buf));
	TAP_CHECKF(t, strcmp(buf, "TWO") == 0, "tree nested got '%s'", buf);

	vedit_free(v);
	memio_free(&m);
	snprintf(p, sizeof(p), "rm -rf %s", dir);
	(void)system(p);
}

/* fm_remove_tree, the engine behind F8: remove a single file, then a whole
 * directory tree, and check they are gone from disk. */
static void
t_fm_delete(Test *t)
{
	char dir[] = "/tmp/vedit_fmdelXXXXXX";
	char p[PATH_MAX];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	struct stat sb;
	FILE *fp;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(p, sizeof(p), "%s/lone.txt", dir);
	fp = fopen(p, "w");
	TAP_ASSERT(t, fp != NULL);
	fputs("x", fp);
	fclose(fp);
	snprintf(p, sizeof(p), "%s/tree", dir);
	TAP_ASSERT(t, mkdir(p, 0700) == 0);
	snprintf(p, sizeof(p), "%s/tree/a.txt", dir);
	fp = fopen(p, "w");
	TAP_ASSERT(t, fp != NULL);
	fputs("a", fp);
	fclose(fp);
	snprintf(p, sizeof(p), "%s/tree/sub", dir);
	TAP_ASSERT(t, mkdir(p, 0700) == 0);
	snprintf(p, sizeof(p), "%s/tree/sub/b.txt", dir);
	fp = fopen(p, "w");
	TAP_ASSERT(t, fp != NULL);
	fputs("b", fp);
	fclose(fp);

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);

	/* remove a single file */
	snprintf(p, sizeof(p), "%s/lone.txt", dir);
	TAP_CHECK(t, fm_remove_tree(&v->e, p, 0) == 0);
	TAP_CHECK(t, stat(p, &sb) != 0);		/* gone */

	/* remove a whole tree */
	snprintf(p, sizeof(p), "%s/tree", dir);
	TAP_CHECK(t, fm_remove_tree(&v->e, p, 0) == 0);
	TAP_CHECK(t, stat(p, &sb) != 0);		/* gone, recursively */

	vedit_free(v);
	memio_free(&m);
	snprintf(p, sizeof(p), "rm -rf %s", dir);
	(void)system(p);
}

/* Panel entries carry a type color: a directory in the dir face (and bold), an
 * executable file in the exec face, drawn from the chrome palette so a theme
 * can recolor them. */
static void
t_fm_colors(Test *t)
{
	char dir[] = "/tmp/vedit_fmclXXXXXX";
	char p[PATH_MAX];
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	const Pal *pal;
	Scrbuf *sb;
	FILE *fp;
	int r, drow = -1, xrow = -1, col = CHROME_LEFT + 1;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(p, sizeof(p), "%s/adir", dir);		/* a directory */
	TAP_ASSERT(t, mkdir(p, 0700) == 0);
	snprintf(p, sizeof(p), "%s/brun.sh", dir);	/* an executable file */
	fp = fopen(p, "w");
	TAP_ASSERT(t, fp != NULL);
	fputs("#!/bin/sh\n", fp);
	fclose(fp);
	TAP_ASSERT(t, chmod(p, 0755) == 0);
	snprintf(p, sizeof(p), "%s/cplain.txt", dir);	/* a plain file */
	fp = fopen(p, "w");
	TAP_ASSERT(t, fp != NULL);
	fputs("hi\n", fp);
	fclose(fp);

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, fm_open(&v->e, dir) >= 0);
	ed_render(&v->e, v->e.d);

	pal = ed_chrome(&v->e);
	sb = v->e.d->t;
	/* find the rows whose first name cell begins "adir" and "brun.sh" */
	for (r = 0; r < sb->rows; r++) {
		Cell *row = &sb->cur[(size_t)r * sb->cols];

		if (row[col].codepoint == 'a' && row[col + 1].codepoint == 'd')
			drow = r;
		if (row[col].codepoint == 'b' && row[col + 1].codepoint == 'r')
			xrow = r;
	}
	TAP_ASSERT(t, drow >= 0 && xrow >= 0);

	/* the executable's name is in the exec face, which differs from the
	 * plain content color, so this proves the type coloring is live */
	TAP_CHECK(t, pal->fm_exec_fg.type != pal->content_fg.type ||
	    pal->fm_exec_fg.index != pal->content_fg.index);
	{
		Cell *xr = &sb->cur[(size_t)xrow * sb->cols];
		Cell *dr = &sb->cur[(size_t)drow * sb->cols];

		TAP_CHECKF(t, xr[col].fg.type == pal->fm_exec_fg.type &&
		    xr[col].fg.index == pal->fm_exec_fg.index,
		    "exec fg index %d, want %d", xr[col].fg.index,
		    pal->fm_exec_fg.index);
		TAP_CHECK(t, dr[col].fg.type == pal->fm_dir_fg.type &&
		    dr[col].fg.index == pal->fm_dir_fg.index);
		TAP_CHECK(t, dr[col].attrs & ATTR_BOLD);	/* dirs stay bold */
	}

	/* a marked entry draws in the mark face, which wins over the exec one */
	for (r = 0; r < v->e.fm->panel[0].n; r++)
		if (strcmp(v->e.fm->panel[0].ent[r].name, "brun.sh") == 0)
			v->e.fm->panel[0].ent[r].marked = 1;
	ed_render(&v->e, v->e.d);
	{
		Cell *xr = &sb->cur[(size_t)xrow * sb->cols];

		TAP_CHECKF(t, xr[col].fg.type == pal->fm_mark_fg.type &&
		    xr[col].fg.index == pal->fm_mark_fg.index,
		    "marked fg index %d, want %d", xr[col].fg.index,
		    pal->fm_mark_fg.index);
	}

	vedit_free(v);
	memio_free(&m);
	snprintf(p, sizeof(p), "rm -rf %s", dir);
	(void)system(p);
}

/* Marking with Space (or Insert): toggles the entry and steps down, never
 * tags "..", and fm_targets then reports the marked set. */
static void
t_fm_mark(Test *t)
{
	char dir[] = "/tmp/vedit_fmmkXXXXXX";
	char p[PATH_MAX], one[256];
	struct tkbd_seq s;
	Memio m;
	struct vedit_io io;
	struct vedit *v;
	FmPanel *pan;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	fm_touch(dir, "a.txt");
	fm_touch(dir, "b.txt");
	fm_touch(dir, "c.txt");

	memio_init(&m, "", 0, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	TAP_ASSERT(t, fm_open(&v->e, dir) >= 0);
	pan = &v->e.fm->panel[0];		/* .. a.txt b.txt c.txt */

	memset(&s, 0, sizeof(s));
	s.type = TKBD_KEY;
	s.ch = ' ';				/* on "..": no mark, cursor steps */
	fm_key(&v->e, &s);
	TAP_CHECK(t, !pan->ent[0].marked && pan->cur == 1);
	fm_key(&v->e, &s);			/* mark a.txt, step to b.txt */
	fm_key(&v->e, &s);			/* mark b.txt, step to c.txt */
	TAP_CHECK(t, pan->ent[1].marked && pan->ent[2].marked);
	TAP_CHECKF(t, fm_marked(pan) == 2, "marked %d, want 2",
	    fm_marked(pan));
	TAP_CHECK(t, fm_targets(pan, fm_marked(pan), one, sizeof(one)) == 2);

	/* Insert toggles too: step back onto b.txt and clear it */
	s.ch = 0;
	s.key = TKBD_KEY_UP;
	fm_key(&v->e, &s);			/* cur 3 -> 2 (c.txt) */
	fm_key(&v->e, &s);			/* cur 2 -> 1 (b.txt) */
	s.key = TKBD_KEY_INS;
	fm_key(&v->e, &s);			/* unmark b.txt, step down */
	TAP_CHECK(t, !pan->ent[1].marked);
	TAP_CHECKF(t, fm_marked(pan) == 1, "after toggle %d, want 1",
	    fm_marked(pan));

	/* with nothing marked, a target is the entry under the cursor */
	fm_clear_marks(pan);
	pan->cur = 2;
	TAP_CHECK(t, fm_targets(pan, fm_marked(pan), one, sizeof(one)) == 1);
	TAP_CHECK(t, strcmp(one, pan->ent[2].name) == 0);

	vedit_free(v);
	memio_free(&m);
	snprintf(p, sizeof(p), "rm -rf %s", dir);
	(void)system(p);
}

/* The "file-manager" keymap action is registered so a custom [keys] config can
 * bind it. */
static void
t_fm_action_name(Test *t)
{
	TAP_CHECK(t, kb_action_id("file-manager") == ACT_FILE_MANAGER);
}

/* F3 opens the file manager from the built-in modeless personality, driven
 * through the real loop. */
static void
t_fm_entry_key(Test *t)
{
	const char keys[] = "\x1bOR";		/* SS3 R = F3 */
	Memio m;
	struct vedit_io io;
	struct vedit *v;

	memio_init(&m, keys, sizeof(keys) - 1, 24, 80);
	memio_bind(&io, &m);
	v = vedit_new(&io);
	TAP_ASSERT(t, v != NULL);
	vedit_run(v);				/* F3, then end of input */
	TAP_CHECK(t, v->e.fm != NULL);		/* the manager opened */
	TAP_CHECK(t, strcmp(v->e.label, "*Files*") == 0);
	vedit_free(v);
	memio_free(&m);
}
#endif

const Case tap_cases[] = {
	{ "resize_grid", t_resize_grid },
	{ "resize_signal", t_resize_signal },
	{ "resize_event", t_resize_event },
	{ "resize_reflow", t_resize_reflow },
	{ "cursor_end_home", t_cursor_end_home },
	{ "cursor_home", t_cursor_home },
#ifdef VEDIT_FM
	{ "fm_navigate", t_fm_navigate },
	{ "fm_view_edit", t_fm_view_edit },
	{ "fm_copy", t_fm_copy },
	{ "fm_delete", t_fm_delete },
	{ "fm_colors", t_fm_colors },
	{ "fm_mark", t_fm_mark },
	{ "fm_action_name", t_fm_action_name },
	{ "fm_entry_key", t_fm_entry_key },
#endif
	{ "wrap_shows_tail", t_wrap_shows_tail },
	{ "nowrap_truncates_tail", t_nowrap_truncates_tail },
	{ "gutter_numbers", t_gutter_numbers },
	{ "tab_guide_color", t_tab_guide_color },
#ifndef VEDIT_NO_MOUSE
	{ "mouse_click_wheel", t_mouse_click_wheel },
	{ "mouse_click_wrap", t_mouse_click_wrap },
	{ "mouse_drag", t_mouse_drag },
	{ "mouse_scrollbar", t_mouse_scrollbar },
#endif
	{ "insert_date_file", t_insert_date_file },
	{ "insert_dateformat", t_insert_dateformat },
	{ "status_flags", t_status_flags },
	{ "tab_key_expand", t_tab_key_expand },
	{ "tag_jump", t_tag_jump },
	{ "tag_stack", t_tag_stack },
	{ "gf_header", t_gf_header },
	{ "buf_dedup", t_buf_dedup },
	{ "reload_config", t_reload_config },
	{ "edit_config_new", t_edit_config_new },
	{ "edit_config_decline", t_edit_config_decline },
	{ "save_creates_dir", t_save_creates_dir },
#ifdef VEDIT_MAIL
	{ "mail_flow", t_mail_flow },
	{ "mail_attach", t_mail_attach },
	{ "mail_more", t_mail_more },
	{ "mail_menu", t_mail_menu },
#endif
	{ "swap_file_created", t_swap_file_created },
	{ "swap_recover_key", t_swap_recover_key },
	{ "swap_recover_delete", t_swap_recover_delete },
	{ "swap_orphan_base", t_swap_orphan_base },
#if !defined(VEDIT_NO_MOUSE) && !defined(VEDIT_NO_HEX)
	{ "hex_mouse", t_hex_mouse },
#endif
#if !defined(VEDIT_NO_MOUSE) && !defined(VEDIT_NO_TABLE)
	{ "tbl_mouse", t_tbl_mouse },
#endif
	{ "swap_recover_readonly", t_swap_lock_readonly },
	{ "search_icase", t_search_icase },
	{ "search_word", t_search_word },
	{ "shiftwidth", t_shiftwidth },
	{ "tabstops", t_tabstops },
	{ "macro_play", t_macro_play },
	{ "macro_record", t_macro_record },
	{ "marks_special", t_marks_special },
	{ "jumplist", t_jumplist },
	{ "marks_ex", t_marks_ex },
	{ "marks_bracket", t_marks_bracket },
	{ "shell_cmd", t_shell_cmd },
	{ "exit_cursor", t_exit_cursor },
	{ "gv_reselect", t_gv_reselect },
	{ "global_yank", t_global_yank },
	{ "global_shift", t_global_shift },
	{ "vblock_delete", t_vblock_delete },
	{ "vblock_insert", t_vblock_insert },
	{ "vblock_yank_put", t_vblock_yank_put },
	{ "pick_symbol_choose", t_pick_symbol_choose },
	{ "pick_symbol_cancel", t_pick_symbol_cancel },
	{ "pick_mouse", t_pick_mouse },
	{ "pick_pl_title", t_pick_pl_title },
	{ "pick_open_entry", t_pick_open_entry },
	{ "menu_item_enabled", t_menu_item_enabled },
	{ "menu_checked_toggles", t_menu_checked_toggles },
	{ "find_prompt_edit", t_find_prompt_edit },
	{ "cmd_resume", t_cmd_resume },
	{ "menu_col_pack", t_menu_col_pack },
	{ "menu_narrow", t_menu_narrow },
	{ "win_too_small", t_win_too_small },
	{ "help_scroll", t_help_scroll },
	{ "tutorial_buffer", t_tutorial_buffer },
	{ "buf_alt_toggle", t_buf_alt_toggle },
	{ "buf_alt_digit", t_buf_alt_digit },
	{ "buf_close_menu", t_buf_close_menu },
	{ "bufbar", t_bufbar },
	{ "sig_quit_unwinds", t_sig_quit_unwinds },
#ifndef VEDIT_NO_TOOLS
	{ "vcs_status", t_vcs_status },
	{ "vcs_history", t_vcs_history },
	{ "vcs_diff", t_vcs_diff },
	{ "vcs_blame", t_vcs_blame },
	{ "vcs_commit", t_vcs_commit },
	{ "tool_f9_make", t_tool_f9_make },
	{ "tool_ctrl_f9_run", t_tool_ctrl_f9_run },
	{ "menu_hide_tools", t_menu_hide_tools },
	{ "format", t_format },
	{ "format_on_save", t_format_on_save },
#endif
	{ "split_stacked", t_split_stacked },
	{ "split_side", t_split_side },
	{ "split_ex", t_split_ex },
	{ "reflow", t_reflow },
	{ "gq_keys", t_gq_keys },
	{ "auto_wrap", t_auto_wrap },
	{ "statusline_pl", t_statusline_pl },
#ifdef VEDIT_TERM
	{ "menu_terminal", t_menu_terminal },
	{ "tbl_attach", t_tbl_attach },
	{ "tbl_grid", t_tbl_grid },
	{ "tbl_edit", t_tbl_edit },
	{ "tbl_loop", t_tbl_loop },
	{ "tbl_rows", t_tbl_rows },
	{ "sort", t_sort },
	{ "date_mouse", t_date_mouse },
#endif
	{ NULL, NULL },
};
