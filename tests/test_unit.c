/*
 * Unit tests for vedit's internal helpers. The whole editor is included as a
 * single translation unit (with main renamed out of the way), so the static
 * functions are reachable directly.
 */
#include "test.h"
#include <utime.h>

#define main test_main
#include "../vedit.c"
#undef main

static void
t_utf8_roundtrip(Test *t)
{
	static const uint32_t cps[] = { 'A', 0x00e9, 0x4e00, 0x1f600 };
	size_t k;

	for (k = 0; k < sizeof(cps) / sizeof(cps[0]); k++) {
		unsigned char buf[4];
		uint32_t got = 0;
		int n = utf8_encode(buf, cps[k]);
		int m = utf8_decode(&got, buf, (size_t)n);

		TAP_CHECKF(t, n == m, "len mismatch for U+%04X: %d vs %d",
		    cps[k], n, m);
		TAP_CHECKF(t, got == cps[k], "U+%04X decoded as U+%04X",
		    cps[k], got);
	}
}

static void
t_rune_width(Test *t)
{
	TAP_CHECK(t, rune_width('A') == 1);
	TAP_CHECK(t, rune_width(0x4e00) == 2);		/* CJK: wide */
	TAP_CHECK(t, rune_width(0x0301) == 0);		/* combining acute */
}

static void
t_disp_cols(Test *t)
{
	TAP_CHECK(t, disp_cols("abc", 3) == 3);
	/* a tab from column 1 advances to the next multiple of 8 */
	TAP_CHECK(t, disp_cols("a\tb", 3) == 9);
	TAP_CHECK(t, disp_cols("", 0) == 0);
}

static void
t_color256_to_16(Test *t)
{
	int i;

	for (i = 0; i < 16; i++)
		TAP_CHECKF(t, color256_to_16(i) == i, "index %d not identity", i);
	TAP_CHECK(t, color256_to_16(16) == 0);		/* cube 0,0,0 -> black */
	TAP_CHECK(t, color256_to_16(231) == 15);	/* cube max -> white */
}

static void
t_rgb_to_ansi16(Test *t)
{
	TAP_CHECK(t, rgb_to_ansi16(0, 0, 0) == 0);
	TAP_CHECK(t, rgb_to_ansi16(255, 255, 255) == 15);
	TAP_CHECK(t, rgb_to_ansi16(255, 0, 0) == 9);	/* bright red */
}

static void
t_wrap_next(Test *t)
{
	const char *s = "hello world";		/* 11 bytes */
	size_t next = 0;
	int nextcol = -1;
	size_t end = wrap_next(s, 11, 0, 0, 8, &next, &nextcol);

	TAP_CHECKF(t, end == 5, "break at %zu, want 5", end);	/* "hello" */
	TAP_CHECKF(t, next == 6, "next at %zu, want 6", next);	/* past space */
	TAP_CHECK(t, nextcol == 6);
}

static void
t_line_rows(Test *t)
{
	TAP_CHECK(t, line_rows("", 0, 80) == 1);
	TAP_CHECK(t, line_rows("hi", 2, 80) == 1);
	TAP_CHECK(t, line_rows("hello world", 11, 8) == 2);
	/* a word longer than the window still makes progress, one row per chunk */
	TAP_CHECK(t, line_rows("aaaaaaaaaa", 10, 4) >= 3);
}

static void
t_seg_index_of(Test *t)
{
	const char *s = "hello world";

	TAP_CHECK(t, seg_index_of(s, 11, 0, 8) == 0);
	TAP_CHECK(t, seg_index_of(s, 11, 6, 8) == 1);	/* into "world" */
	TAP_CHECK(t, seg_index_of(s, 11, 11, 8) == 1);	/* end of line */
}

/* Class index by name for a grammar reached through its Syntax wrapper. */
static int
fsm_class(const Jsf *j, const char *name)
{
	int k;

	for (k = 0; k < j->nclasses; k++)
		if (strcmp(j->classname[k], name) == 0)
			return k;
	return -1;
}

static void
t_syntax_c(Test *t)
{
	const Syntax *sy = syn_for_ext("c");	/* the built-in default grammar */
	uint16_t out[32];
	int type, kw, com, pre;

	TAP_ASSERT(t, sy != NULL && sy->fsm != NULL);
	type = fsm_class(sy->fsm, "type");
	kw = fsm_class(sy->fsm, "keyword");
	com = fsm_class(sy->fsm, "comment");
	pre = fsm_class(sy->fsm, "preproc");
	TAP_ASSERT(t, type > 0 && kw > 0 && com > 0 && pre > 0);

	syn_line(sy, sy->start, "int", 3, out);
	TAP_CHECKF(t, out[0] == type, "int -> %d", out[0]);

	syn_line(sy, sy->start, "if", 2, out);
	TAP_CHECKF(t, out[0] == kw, "if -> %d", out[0]);

	syn_line(sy, sy->start, "// hi", 5, out);
	TAP_CHECKF(t, out[0] == com, "// -> %d", out[0]);

	syn_line(sy, sy->start, "#include", 8, out);
	TAP_CHECKF(t, out[0] == pre, "# -> %d", out[0]);

	/* .sh resolves to the shell grammar, an unknown extension to nothing */
	TAP_CHECK(t, syn_for_ext("sh") != NULL);
	TAP_CHECK(t, syn_for_ext("xyz") == NULL);
}

static void
t_syntax_block_comment_carry(Test *t)
{
	const Syntax *sy = syn_for_ext("c");
	uint16_t out[32];
	uint32_t st;
	int com;

	TAP_ASSERT(t, sy != NULL && sy->fsm != NULL);
	com = fsm_class(sy->fsm, "comment");

	/* an unterminated block comment carries its state to the next line */
	st = syn_line(sy, sy->start, "/* open", 7, out);
	TAP_CHECKF(t, out[0] == com, "open -> %d", out[0]);
	TAP_CHECKF(t, st != sy->start, "carry should be in-comment: %u", st);
	st = syn_line(sy, st, "still */ x", 10, out);
	TAP_CHECKF(t, out[0] == com, "cont -> %d", out[0]);	/* still comment */
	TAP_CHECK(t, st == sy->start);			/* closed on this line */
}

static void
t_syntax_refine(Test *t)
{
	const Syntax *c = syn_for_ext("c");
	const Syntax *sh = syn_for_ext("sh");
	uint16_t out[32];
	uint32_t st;
	int pre, str, var;

	TAP_ASSERT(t, c && c->fsm && sh && sh->fsm);
	pre = fsm_class(c->fsm, "preproc");
	str = fsm_class(c->fsm, "string");

	/* a string literal inside a preprocessor line is colored as a string */
	syn_line(c, c->start, "#include \"x.h\"", 14, out);
	TAP_CHECKF(t, out[0] == pre, "directive -> %d", out[0]);
	TAP_CHECKF(t, out[9] == str && out[13] == str, "inc target [%d %d]",
	    out[9], out[13]);

	/* a trailing backslash continues the preprocessor line onto the next */
	st = syn_line(c, c->start, "#define A \\", 11, out);
	TAP_CHECKF(t, st != c->start, "continuation carry: %u", st);
	syn_line(c, st, "cont", 4, out);
	TAP_CHECKF(t, out[0] == pre, "continued line -> %d", out[0]);

	/* a $var inside a double-quoted shell string is colored as a variable */
	str = fsm_class(sh->fsm, "string");
	var = fsm_class(sh->fsm, "variable");
	syn_line(sh, sh->start, "\"$HOME\"", 7, out);
	TAP_CHECKF(t, out[0] == str && out[6] == str, "quotes [%d %d]",
	    out[0], out[6]);
	TAP_CHECKF(t, out[1] == var && out[5] == var, "var [%d %d]",
	    out[1], out[5]);
}

static void
t_syntax_md(Test *t)
{
	const Syntax *md = syn_for_ext("md");
	uint16_t out[64];
	uint32_t st;
	int head, bold, ital, code, cb, quote, link, url, lm, txt;

	TAP_ASSERT(t, md != NULL && md->fsm != NULL);
	head = fsm_class(md->fsm, "heading");
	bold = fsm_class(md->fsm, "bold");
	ital = fsm_class(md->fsm, "italic");
	code = fsm_class(md->fsm, "code");
	cb = fsm_class(md->fsm, "codeblock");
	quote = fsm_class(md->fsm, "quote");
	link = fsm_class(md->fsm, "link");
	url = fsm_class(md->fsm, "url");
	lm = fsm_class(md->fsm, "listmark");
	txt = fsm_class(md->fsm, "text");
	TAP_ASSERT(t, head > 0 && bold > 0 && code > 0 && link > 0);

	/* a heading colors the whole line, '#' included */
	syn_line(md, md->start, "# Title", 7, out);
	TAP_CHECKF(t, out[0] == head && out[6] == head, "heading [%d %d]",
	    out[0], out[6]);

	/* blockquote colors the whole line */
	syn_line(md, md->start, "> quoted", 8, out);
	TAP_CHECKF(t, out[0] == quote && out[7] == quote, "quote [%d %d]",
	    out[0], out[7]);

	/* **bold** paints the markers and the span */
	syn_line(md, md->start, "a **b** c", 9, out);
	TAP_CHECKF(t, out[0] == txt, "pre-bold text %d", out[0]);
	TAP_CHECKF(t, out[2] == bold && out[3] == bold && out[5] == bold &&
	    out[6] == bold, "bold [%d %d %d %d]", out[2], out[3], out[5],
	    out[6]);
	TAP_CHECKF(t, out[8] == txt, "post-bold text %d", out[8]);

	/* *italic* with single stars */
	syn_line(md, md->start, "a *b* c", 7, out);
	TAP_CHECKF(t, out[2] == ital && out[3] == ital && out[4] == ital,
	    "italic [%d %d %d]", out[2], out[3], out[4]);

	/* `code` span, including both backticks */
	syn_line(md, md->start, "x `y` z", 7, out);
	TAP_CHECKF(t, out[2] == code && out[3] == code && out[4] == code,
	    "code span [%d %d %d]", out[2], out[3], out[4]);

	/* a backslash escapes the next byte so '*' stays plain text */
	syn_line(md, md->start, "a \\*b\\* c", 9, out);
	TAP_CHECKF(t, out[3] == txt && out[4] == txt, "escaped star [%d %d]",
	    out[3], out[4]);

	/* [text](url) link */
	syn_line(md, md->start, "[t](u)", 6, out);
	TAP_CHECKF(t, out[0] == link && out[1] == link && out[2] == link,
	    "link text [%d %d %d]", out[0], out[1], out[2]);
	TAP_CHECKF(t, out[4] == url, "link url %d", out[4]);

	/* a dash bullet colors the marker; the rest is inline */
	syn_line(md, md->start, "- item", 6, out);
	TAP_CHECKF(t, out[0] == lm && out[1] == lm, "bullet [%d %d]",
	    out[0], out[1]);

	/* an ordered-list marker is repainted once the dot and space confirm it */
	syn_line(md, md->start, "12. item", 8, out);
	TAP_CHECKF(t, out[0] == lm && out[1] == lm && out[2] == lm,
	    "ordered [%d %d %d]", out[0], out[1], out[2]);

	/* a plain '-' that is not a bullet is not mis-colored */
	syn_line(md, md->start, "-x", 2, out);
	TAP_CHECKF(t, out[0] == txt, "lone dash %d", out[0]);

	/* a fenced code block carries across lines until the closing fence (a
	 * language the editor knows is styled by its grammar: t_syntax_md_embed) */
	st = syn_line(md, md->start, "```nosuch", 9, out);
	TAP_CHECKF(t, out[0] == code && out[3] == code, "fence open [%d %d]",
	    out[0], out[3]);
	TAP_CHECKF(t, st != md->start, "fence carries state %u", st);
	st = syn_line(md, st, "int x;", 6, out);
	TAP_CHECKF(t, out[0] == cb && out[5] == cb, "code body [%d %d]",
	    out[0], out[5]);
	st = syn_line(md, st, "```", 3, out);
	TAP_CHECKF(t, out[0] == cb, "fence close %d", out[0]);
	TAP_CHECK(t, st == md->start);		/* block closed on this line */
}

/* A fenced block whose info string names a known language is styled by that
 * language's grammar, tagged with its id, and the carry state packs both
 * grammars until the closing fence returns the line to Markdown. An unknown
 * language keeps the block in Markdown's own codeblock color. */
static void
t_syntax_md_embed(Test *t)
{
	const Syntax *md = syn_for_ext("md");
	const Syntax *c = syn_for_ext("c");
	uint16_t out[32];
	uint32_t st;
	int cb, type, kw, gid;

	TAP_ASSERT(t, md && md->fsm && c && c->fsm);
	cb = fsm_class(md->fsm, "codeblock");
	type = fsm_class(c->fsm, "type");
	kw = fsm_class(c->fsm, "keyword");
	gid = syn_gid(c);
	TAP_ASSERT(t, cb > 0 && type > 0 && kw > 0 && gid > 0);

	st = syn_line(md, md->start, "```c", 4, out);
	TAP_CHECKF(t, SYN_GID(st) == gid && SYN_INNER(st) == c->start,
	    "after the fence: gid %d inner %u", SYN_GID(st), SYN_INNER(st));
	st = syn_line(md, st, "int x; return", 13, out);
	TAP_CHECKF(t, out[0] == ((gid << 8) | type), "int -> %#x", out[0]);
	TAP_CHECKF(t, out[7] == ((gid << 8) | kw), "return -> %#x", out[7]);
	TAP_CHECK(t, SYN_GID(st) == gid);
	/* a C block comment left open carries the inner state across lines */
	st = syn_line(md, st, "/* open", 7, out);
	TAP_CHECK(t, SYN_GID(st) == gid && SYN_INNER(st) != c->start);
	st = syn_line(md, st, "still", 5, out);
	TAP_CHECKF(t, (out[0] >> 8) == gid && (out[0] & 0xff) ==
	    fsm_class(c->fsm, "comment"), "comment carry -> %#x", out[0]);
	/* the closing fence, even indented, ends the region in Markdown's color */
	st = syn_line(md, st, "  ```", 5, out);
	TAP_CHECKF(t, out[2] == cb, "fence close -> %#x", out[2]);
	TAP_CHECKF(t, st == SYN_PACK(md->start, 0, 0), "closed: %#x", st);

	/* the info string's first word picks the language; extras are ignored */
	st = syn_line(md, md->start, "```sh title=x", 13, out);
	TAP_CHECKF(t, SYN_GID(st) == syn_gid(syn_for_ext("sh")),
	    "sh fence gid %d", SYN_GID(st));
	st = syn_line(md, st, "```", 3, out);
	TAP_CHECK(t, st == SYN_PACK(md->start, 0, 0));

	/* an unknown language: plain codeblock, no inner grammar */
	st = syn_line(md, md->start, "```nosuch", 9, out);
	TAP_CHECKF(t, SYN_GID(st) == 0, "unknown gid %d", SYN_GID(st));
	st = syn_line(md, st, "int x;", 6, out);
	TAP_CHECKF(t, out[0] == cb && out[5] == cb, "plain body [%#x %#x]",
	    out[0], out[5]);
	st = syn_line(md, st, "```", 3, out);
	TAP_CHECK(t, st == SYN_PACK(md->start, 0, 0));

	/* a bare fence too */
	st = syn_line(md, md->start, "```", 3, out);
	st = syn_line(md, st, "x", 1, out);
	TAP_CHECK(t, out[0] == cb && SYN_GID(st) == 0);
}

/* The JavaScript grammar: keywords, builtins, a line comment, and a template
 * literal that carries its string color across lines. */
static void
t_syntax_js(Test *t)
{
	const Syntax *js = syn_for_ext("js");
	uint16_t out[64];
	uint32_t st;
	int kw, type, str, com, txt;

	TAP_ASSERT(t, js && js->fsm && syn_for_ext("mjs") == js);
	kw = fsm_class(js->fsm, "keyword");
	type = fsm_class(js->fsm, "type");
	str = fsm_class(js->fsm, "string");
	com = fsm_class(js->fsm, "comment");
	txt = fsm_class(js->fsm, "text");
	TAP_ASSERT(t, kw > 0 && type > 0 && str > 0 && com > 0);

	/* "const $x = null; // c" */
	syn_line(js, js->start, "const $x = null; // c", 21, out);
	TAP_CHECKF(t, out[0] == kw && out[4] == kw, "const [%d %d]", out[0], out[4]);
	TAP_CHECKF(t, out[6] == txt && out[7] == txt, "$x [%d %d]", out[6], out[7]);
	TAP_CHECKF(t, out[11] == type && out[14] == type, "null [%d %d]",
	    out[11], out[14]);
	TAP_CHECKF(t, out[17] == com && out[20] == com, "comment [%d %d]",
	    out[17], out[20]);

	/* a template literal spans lines; a double-quoted string does not */
	st = syn_line(js, js->start, "f(`a ${b}", 9, out);
	TAP_CHECKF(t, out[2] == str && out[8] == str, "template [%d %d]",
	    out[2], out[8]);
	st = syn_line(js, st, "c` + 1", 6, out);
	TAP_CHECKF(t, out[0] == str && out[1] == str && out[3] == txt,
	    "template carry [%d %d %d]", out[0], out[1], out[3]);
	TAP_CHECK(t, st == SYN_PACK(js->start, 0, 0));
	st = syn_line(js, js->start, "\"open", 5, out);
	TAP_CHECK(t, st == SYN_PACK(js->start, 0, 0));
}

/* The HTML grammar: tags, attributes, quoted values, entities, comments, and
 * a <script> body colored by the JavaScript grammar until </script>. */
static void
t_syntax_html(Test *t)
{
	const Syntax *html = syn_for_ext("html");
	const Syntax *js = syn_for_ext("js");
	uint16_t out[64];
	uint32_t st;
	int tag, attr, str, com, ent, txt, gid, kw;

	TAP_ASSERT(t, html && html->fsm && js && js->fsm);
	TAP_CHECK(t, syn_for_ext("htm") == html);
	tag = fsm_class(html->fsm, "tag");
	attr = fsm_class(html->fsm, "attr");
	str = fsm_class(html->fsm, "string");
	com = fsm_class(html->fsm, "comment");
	ent = fsm_class(html->fsm, "entity");
	txt = fsm_class(html->fsm, "text");
	gid = syn_gid(js);
	kw = fsm_class(js->fsm, "keyword");
	TAP_ASSERT(t, tag > 0 && attr > 0 && str > 0 && com > 0 && ent > 0 && gid > 0);

	/* <a href="x">&amp;</a> */
	syn_line(html, html->start, "<a href=\"x\">&amp;</a>", 21, out);
	TAP_CHECKF(t, out[0] == tag && out[1] == tag, "open tag [%d %d]",
	    out[0], out[1]);
	TAP_CHECKF(t, out[3] == attr && out[6] == attr, "attr [%d %d]", out[3], out[6]);
	TAP_CHECKF(t, out[8] == str && out[10] == str, "value [%d %d]", out[8], out[10]);
	TAP_CHECKF(t, out[11] == tag, "close > %d", out[11]);
	TAP_CHECKF(t, out[12] == ent && out[16] == ent, "entity [%d %d]",
	    out[12], out[16]);
	TAP_CHECKF(t, out[17] == tag && out[20] == tag, "end tag [%d %d]",
	    out[17], out[20]);

	/* a comment carries across lines; a doctype does not */
	st = syn_line(html, html->start, "x<!-- c", 7, out);
	TAP_CHECKF(t, out[0] == txt && out[1] == com && out[6] == com,
	    "comment [%d %d %d]", out[0], out[1], out[6]);
	st = syn_line(html, st, "--> y", 5, out);
	TAP_CHECKF(t, out[0] == com && out[4] == txt, "comment end [%d %d]",
	    out[0], out[4]);
	TAP_CHECK(t, st == SYN_PACK(html->start, 0, 0));

	/* <script>var x</script>: the body is JavaScript, the tags are HTML */
	syn_line(html, html->start, "<script>var x</script>!", 23, out);
	TAP_CHECKF(t, out[8] == ((gid << 8) | kw) && out[10] == out[8],
	    "script var [%#x %#x]", out[8], out[10]);
	TAP_CHECKF(t, out[13] == tag && out[21] == tag && out[22] == txt,
	    "script close [%d %d %d]", out[13], out[21], out[22]);

	/* with attributes and in upper case, carrying to a later line */
	st = syn_line(html, html->start, "<SCRIPT type=\"module\">let a", 27, out);
	TAP_CHECKF(t, out[8] == attr && out[14] == str, "script attrs [%d %d]",
	    out[8], out[14]);
	TAP_CHECKF(t, out[22] == ((gid << 8) | kw), "let -> %#x", out[22]);
	TAP_CHECKF(t, SYN_GID(st) == gid, "carry gid %d", SYN_GID(st));
	st = syn_line(html, st, "b</SCRIPT><p>", 13, out);
	TAP_CHECKF(t, (out[0] >> 8) == gid && out[1] == tag && out[10] == tag,
	    "after script [%#x %d %d]", out[0], out[1], out[10]);
	TAP_CHECK(t, st == SYN_PACK(html->start, 0, 0));

	/* "<scripts>" is an ordinary tag, not a script */
	st = syn_line(html, html->start, "<scripts>if", 11, out);
	TAP_CHECKF(t, out[9] == txt && SYN_GID(st) == 0, "scripts tag %d gid %d",
	    out[9], SYN_GID(st));

	/* a Markdown fence names JavaScript by extension */
	st = syn_line(syn_for_ext("md"), syn_for_ext("md")->start, "```js", 5, out);
	TAP_CHECKF(t, SYN_GID(st) == gid, "md js fence gid %d", SYN_GID(st));
}

/* The built-in INI grammar: section headers, keys, values, strings, and
 * comments, each line standing alone. */
static void
t_syntax_ini(Test *t)
{
	const Syntax *ini = syn_for_ext("ini");
	uint16_t out[64];
	int sec, key, val, str, com, txt;

	TAP_ASSERT(t, ini != NULL && ini->fsm != NULL);
	sec = fsm_class(ini->fsm, "section");
	key = fsm_class(ini->fsm, "key");
	val = fsm_class(ini->fsm, "value");
	str = fsm_class(ini->fsm, "string");
	com = fsm_class(ini->fsm, "comment");
	txt = fsm_class(ini->fsm, "text");
	TAP_ASSERT(t, sec > 0 && key > 0 && val > 0 && str > 0 && com > 0);

	syn_line(ini, ini->start, "[ui \"sub\"]", 10, out);
	TAP_CHECKF(t, out[0] == sec && out[9] == sec, "section [%d %d]",
	    out[0], out[9]);

	/* key = value: key, separator as text, value */
	syn_line(ini, ini->start, "wrap = on", 9, out);
	TAP_CHECKF(t, out[0] == key && out[3] == key, "key [%d %d]",
	    out[0], out[3]);
	TAP_CHECKF(t, out[5] == txt, "separator %d", out[5]);
	TAP_CHECKF(t, out[7] == val && out[8] == val, "value [%d %d]",
	    out[7], out[8]);

	/* both comment leaders, also after leading blanks */
	syn_line(ini, ini->start, "; note", 6, out);
	TAP_CHECKF(t, out[0] == com && out[5] == com, "; comment [%d %d]",
	    out[0], out[5]);
	syn_line(ini, ini->start, "  # note", 8, out);
	TAP_CHECKF(t, out[2] == com && out[7] == com, "# comment [%d %d]",
	    out[2], out[7]);

	/* a quoted value and a trailing comment */
	syn_line(ini, ini->start, "k = \"a;b\" # c", 13, out);
	TAP_CHECKF(t, out[4] == str && out[6] == str && out[8] == str,
	    "string [%d %d %d]", out[4], out[6], out[8]);
	TAP_CHECKF(t, out[10] == com && out[12] == com, "trailing [%d %d]",
	    out[10], out[12]);

	/* a key alone (a gitconfig boolean) stays a key */
	syn_line(ini, ini->start, "bare", 4, out);
	TAP_CHECKF(t, out[0] == key && out[3] == key, "bare [%d %d]",
	    out[0], out[3]);

	/* the extension and basename mappings */
	TAP_CHECK(t, syn_for_ext("cfg") == ini);
	TAP_CHECK(t, syn_for_ext("gitconfig") == ini);
	TAP_CHECK(t, syn_for_path("/home/u/.veditrc") == ini);
	TAP_CHECK(t, syn_for_path("/home/u/.config/vedit/config") == ini);
	TAP_CHECK(t, syn_for_path(".git/config") == ini);
	TAP_CHECK(t, syn_for_path("config") == ini);
	TAP_CHECK(t, syn_for_path("/x/Makefile") == NULL);
	TAP_CHECK(t, syn_for_path("/x/main.c") == syn_for_ext("c"));
}

/* The git message grammar and the column rule behind it: the subject past
 * column 50 and body lines past 72 are "over", comments and everything below
 * a scissors line are comment, a tab counts to the next multiple of 8, a
 * UTF-8 continuation byte adds no column, and the widths follow the config
 * keys after a defaults rebuild. */
static void
t_syntax_gitcommit(Test *t)
{
	const Syntax *gc = syn_for_path("/repo/.git/COMMIT_EDITMSG");
	uint16_t out[128];
	uint32_t st;
	char line[128];
	int subj, over, com, txt, i;
	Cfg *cfg;

	TAP_ASSERT(t, gc != NULL && gc->fsm != NULL);
	TAP_CHECK(t, syn_for_path("/x/MERGE_MSG") == gc);
	TAP_CHECK(t, syn_for_path("/home/u/.gitmessage") == gc);
	subj = fsm_class(gc->fsm, "subject");
	over = fsm_class(gc->fsm, "over");
	com = fsm_class(gc->fsm, "comment");
	txt = fsm_class(gc->fsm, "text");
	TAP_ASSERT(t, subj > 0 && over > 0 && com > 0);

	/* a comment line before the subject leaves the subject a subject */
	st = syn_line(gc, gc->start, "# please edit", 13, out);
	TAP_CHECK(t, out[0] == com && out[12] == com);
	st = syn_line(gc, st, "", 0, out);
	for (i = 0; i < 60; i++)
		line[i] = 'a' + i % 26;
	st = syn_line(gc, st, line, 60, out);
	TAP_CHECKF(t, out[0] == subj && out[49] == subj && out[50] == over &&
	    out[59] == over, "subject [%d %d %d %d]", out[0], out[49], out[50],
	    out[59]);

	/* body lines: text to 72, then over; a comment; the scissors cut */
	for (i = 0; i < 80; i++)
		line[i] = 'b';
	st = syn_line(gc, st, "", 0, out);
	st = syn_line(gc, st, line, 80, out);
	TAP_CHECKF(t, out[0] == txt && out[71] == txt && out[72] == over &&
	    out[79] == over, "body [%d %d %d %d]", out[0], out[71], out[72],
	    out[79]);
	st = syn_line(gc, st, "# a comment", 11, out);
	TAP_CHECK(t, out[0] == com && out[10] == com);
	st = syn_line(gc, st, "# ------------------------ >8 ------------------------",
	    54, out);
	TAP_CHECK(t, out[53] == com);
	st = syn_line(gc, st, "diff --git a/f b/f", 18, out);
	TAP_CHECKF(t, out[0] == com && out[17] == com, "cut [%d %d]", out[0],
	    out[17]);
	st = syn_line(gc, st, "+a long line that would otherwise be marked past "
	    "column seventy-two for sure", 77, out);
	TAP_CHECK(t, out[76] == com);

	/* a tab is 8 columns: the 73rd column is byte 65 after a leading tab */
	line[0] = '\t';
	for (i = 1; i < 80; i++)
		line[i] = 'c';
	st = syn_line(gc, gc->start, "s", 1, out);	/* a subject line */
	st = syn_line(gc, st, "", 0, out);
	st = syn_line(gc, st, line, 80, out);
	TAP_CHECKF(t, out[64] == txt && out[65] == over, "tab [%d %d]", out[64],
	    out[65]);

	/* UTF-8: "é" is two bytes but one column */
	for (i = 0; i < 49; i++)
		line[i] = 'd';
	line[49] = (char)0xc3;
	line[50] = (char)0xa9;
	line[51] = 'x';
	st = syn_line(gc, gc->start, line, 52, out);
	TAP_CHECKF(t, out[49] == subj && out[50] == subj && out[51] == over,
	    "utf8 [%d %d %d]", out[49], out[50], out[51]);

	/* the widths come from the config once the defaults are rebuilt */
	cfg = vedit_cfg_new();
	TAP_ASSERT(t, cfg != NULL);
	cfg_set(cfg, "gitcommit.subject", "10");
	g_cfg = cfg;
	syntax_reload_defaults();
	gc = syn_for_path("COMMIT_EDITMSG");
	TAP_ASSERT(t, gc != NULL);
	subj = fsm_class(gc->fsm, "subject");
	over = fsm_class(gc->fsm, "over");
	for (i = 0; i < 20; i++)
		line[i] = 'e';
	syn_line(gc, gc->start, line, 20, out);
	TAP_CHECKF(t, out[9] == subj && out[10] == over, "cfg width [%d %d]",
	    out[9], out[10]);
	g_cfg = NULL;
	syntax_reload_defaults();
	vedit_cfg_free(cfg);
	gc = syn_for_path("COMMIT_EDITMSG");
	syn_line(gc, gc->start, line, 20, out);
	TAP_CHECK(t, out[19] == fsm_class(gc->fsm, "subject"));
}

/* The Pascal grammar (shared by .pas, .pp and Kobold Pascal .kp): keywords and
 * types, the three comment forms, a single-quoted string with a doubled quote,
 * and a hex literal introduced by '$'. */
static void
t_syntax_pascal(Test *t)
{
	const Syntax *sy = syn_for_ext("pas");
	uint16_t out[64];
	uint32_t st;
	int kw, type, com, str, num, txt;

	TAP_ASSERT(t, sy != NULL && sy->fsm != NULL);
	TAP_CHECK(t, syn_for_ext("pp") == sy);
	TAP_CHECK(t, syn_for_ext("kp") == sy);	/* Kobold Pascal */
	kw = fsm_class(sy->fsm, "keyword");
	type = fsm_class(sy->fsm, "type");
	com = fsm_class(sy->fsm, "comment");
	str = fsm_class(sy->fsm, "string");
	num = fsm_class(sy->fsm, "number");
	txt = fsm_class(sy->fsm, "text");
	TAP_ASSERT(t, kw > 0 && type > 0 && com > 0 && str > 0 && num > 0);

	/* begin is a keyword, integer a type */
	syn_line(sy, sy->start, "begin", 5, out);
	TAP_CHECKF(t, out[0] == kw, "begin -> %d", out[0]);
	syn_line(sy, sy->start, "integer", 7, out);
	TAP_CHECKF(t, out[0] == type, "integer -> %d", out[0]);

	/* a line comment // to end of line */
	syn_line(sy, sy->start, "x // c", 6, out);
	TAP_CHECKF(t, out[0] == txt && out[2] == com && out[5] == com,
	    "line comment [%d %d %d]", out[0], out[2], out[5]);

	/* a brace comment, with a compiler directive inside, stays comment */
	syn_line(sy, sy->start, "{$R+} a", 7, out);
	TAP_CHECKF(t, out[0] == com && out[4] == com && out[6] == txt,
	    "brace comment [%d %d %d]", out[0], out[4], out[6]);

	/* a (* *) comment carries across lines */
	st = syn_line(sy, sy->start, "a (* open", 9, out);
	TAP_CHECKF(t, out[0] == txt && out[3] == com && out[8] == com,
	    "paren open [%d %d %d]", out[0], out[3], out[8]);
	TAP_CHECKF(t, st != sy->start, "paren comment carries %u", st);
	st = syn_line(sy, st, "still *) b", 10, out);
	TAP_CHECKF(t, out[0] == com && out[6] == com && out[9] == txt,
	    "paren close [%d %d %d]", out[0], out[6], out[9]);
	TAP_CHECK(t, st == sy->start);

	/* a string with a doubled quote stays string throughout */
	syn_line(sy, sy->start, "'it''s'", 7, out);
	TAP_CHECKF(t, out[0] == str && out[3] == str && out[4] == str &&
	    out[6] == str, "string [%d %d %d %d]", out[0], out[3], out[4],
	    out[6]);

	/* a $ hex literal and a plain number are both number-colored */
	syn_line(sy, sy->start, "$FF 10", 6, out);
	TAP_CHECKF(t, out[0] == num && out[2] == num && out[4] == num,
	    "hex/dec [%d %d %d]", out[0], out[2], out[4]);

	/* a Kobold external declaration: the keyword still highlights */
	syn_line(sy, sy->start, "procedure p; external;", 22, out);
	TAP_CHECKF(t, out[0] == kw, "procedure -> %d", out[0]);
	TAP_CHECKF(t, out[13] == kw, "external -> %d", out[13]);
}

/* The BASIC grammar (.bas): upper-case keywords and types, a double-quoted
 * string with a doubled quote, both comment forms (' and REM), and the REM
 * word boundary that keeps REF/REMOVE/REPEAT/RETURN highlighting as keywords. */
static void
t_syntax_basic(Test *t)
{
	const Syntax *sy = syn_for_ext("bas");
	uint16_t out[64];
	int kw, type, com, str, num, txt;

	TAP_ASSERT(t, sy != NULL && sy->fsm != NULL);
	kw = fsm_class(sy->fsm, "keyword");
	type = fsm_class(sy->fsm, "type");
	com = fsm_class(sy->fsm, "comment");
	str = fsm_class(sy->fsm, "string");
	num = fsm_class(sy->fsm, "number");
	txt = fsm_class(sy->fsm, "text");
	TAP_ASSERT(t, kw > 0 && type > 0 && com > 0 && str > 0 && num > 0);

	/* PRINT is a keyword, a $-suffixed builtin keeps its $ in the token */
	syn_line(sy, sy->start, "PRINT CHR$(65)", 14, out);
	TAP_CHECKF(t, out[0] == kw, "PRINT -> %d", out[0]);
	TAP_CHECKF(t, out[6] == kw && out[9] == kw, "CHR$ [%d %d]", out[6],
	    out[9]);

	/* INTEGER-like type words */
	syn_line(sy, sy->start, "DIM n AS FLOAT", 14, out);
	TAP_CHECKF(t, out[9] == type && out[13] == type, "FLOAT [%d %d]",
	    out[9], out[13]);

	/* a double-quoted string, doubled quote stays string */
	syn_line(sy, sy->start, "\"a\"\"b\"", 6, out);
	TAP_CHECKF(t, out[0] == str && out[3] == str && out[5] == str,
	    "string [%d %d %d]", out[0], out[3], out[5]);

	/* an apostrophe comment to end of line */
	syn_line(sy, sy->start, "x ' c", 5, out);
	TAP_CHECKF(t, out[0] == txt && out[2] == com && out[4] == com,
	    "tick comment [%d %d %d]", out[0], out[2], out[4]);

	/* REM to end of line is a comment, even with keyword-like words after */
	syn_line(sy, sy->start, "REM FROM IMPORT", 15, out);
	TAP_CHECKF(t, out[0] == com && out[2] == com && out[4] == com &&
	    out[14] == com, "REM [%d %d %d %d]", out[0], out[2], out[4],
	    out[14]);

	/* lower-case rem is also a comment */
	syn_line(sy, sy->start, "rem x", 5, out);
	TAP_CHECKF(t, out[0] == com && out[4] == com, "rem [%d %d]", out[0],
	    out[4]);

	/* REM at end of line with nothing after it */
	syn_line(sy, sy->start, "REM", 3, out);
	TAP_CHECKF(t, out[0] == com && out[2] == com, "bare REM [%d %d]",
	    out[0], out[2]);

	/* keywords that merely begin with REM/REx still highlight, not comment */
	syn_line(sy, sy->start, "REMOVE x", 8, out);
	TAP_CHECKF(t, out[0] == kw && out[5] == kw, "REMOVE [%d %d]", out[0],
	    out[5]);
	syn_line(sy, sy->start, "RETURN", 6, out);
	TAP_CHECKF(t, out[0] == kw && out[5] == kw, "RETURN [%d %d]", out[0],
	    out[5]);
	syn_line(sy, sy->start, "REPEAT", 6, out);
	TAP_CHECKF(t, out[0] == kw, "REPEAT -> %d", out[0]);
	syn_line(sy, sy->start, "REF", 3, out);
	TAP_CHECKF(t, out[0] == kw, "REF -> %d", out[0]);

	/* a bare identifier starting with r is plain text, not a keyword */
	syn_line(sy, sy->start, "radius", 6, out);
	TAP_CHECKF(t, out[0] == txt && out[5] == txt, "radius [%d %d]",
	    out[0], out[5]);

	/* hex and binary numeric literals */
	syn_line(sy, sy->start, "0xFF 0b1010", 11, out);
	TAP_CHECKF(t, out[0] == num && out[3] == num && out[5] == num &&
	    out[10] == num, "hex/bin [%d %d %d %d]", out[0], out[3], out[5],
	    out[10]);
}

/* mkdir_p creates nested directories, accepts existing ones, and refuses a
 * path through a regular file. */
static void
t_mkdir_p(Test *t)
{
	char dir[] = "/tmp/vedit_mkXXXXXX";
	char path[PATH_MAX], file[PATH_MAX], bad[PATH_MAX];
	struct stat st;
	FILE *f;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/a/b/c", dir);
	TAP_CHECK(t, mkdir_p(path) == 0);
	TAP_CHECK(t, stat(path, &st) == 0 && S_ISDIR(st.st_mode));
	TAP_CHECK(t, mkdir_p(path) == 0);		/* already there */

	snprintf(file, sizeof(file), "%s/a/file", dir);
	f = fopen(file, "w");
	TAP_ASSERT(t, f != NULL);
	fclose(f);
	snprintf(bad, sizeof(bad), "%s/a/file/sub", dir);
	TAP_CHECK(t, mkdir_p(bad) != 0);
	TAP_CHECK(t, mkdir_p(file) != 0 && errno == ENOTDIR);

	unlink(file);
	rmdir(path);
	snprintf(path, sizeof(path), "%s/a/b", dir);
	rmdir(path);
	snprintf(path, sizeof(path), "%s/a", dir);
	rmdir(path);
	rmdir(dir);
}

/* cli_config_path: an explicit path as given; else $XDG_CONFIG_HOME/vedit/
 * config, with ~/.config when the variable is unset, found or not. ~/.veditrc
 * is not consulted on an XDG build. */
static void
t_cli_config_path(Test *t)
{
	char home[] = "/tmp/vedit_cpXXXXXX";
	char buf[PATH_MAX], want[PATH_MAX], sub[PATH_MAX];
	FILE *f;
	const char *old_home = getenv("HOME"), *old_xdg = getenv("XDG_CONFIG_HOME");
	const char *old_cfg = getenv("VEDIT_CONFIG");
	char save_home[PATH_MAX] = "", save_xdg[PATH_MAX] = "", save_cfg[PATH_MAX] = "";

	if (old_home)
		snprintf(save_home, sizeof(save_home), "%s", old_home);
	if (old_xdg)
		snprintf(save_xdg, sizeof(save_xdg), "%s", old_xdg);
	if (old_cfg)
		snprintf(save_cfg, sizeof(save_cfg), "%s", old_cfg);

	TAP_ASSERT(t, mkdtemp(home) != NULL);
	setenv("HOME", home, 1);
	unsetenv("XDG_CONFIG_HOME");
	unsetenv("VEDIT_CONFIG");

	/* nothing exists: the default location, flagged as missing */
	snprintf(want, sizeof(want), "%s/.config/vedit/config", home);
	TAP_CHECK(t, cli_config_path(NULL, buf, sizeof(buf)) == 0 &&
	    strcmp(buf, want) == 0);

	/* a ~/.veditrc is ignored on an XDG build */
	snprintf(sub, sizeof(sub), "%s/.veditrc", home);
	f = fopen(sub, "w");
	TAP_ASSERT(t, f != NULL);
	fclose(f);
	TAP_CHECK(t, cli_config_path(NULL, buf, sizeof(buf)) == 0 &&
	    strcmp(buf, want) == 0);
	unlink(sub);

	/* ~/.config/vedit/config exists: found and read, XDG unset */
	snprintf(sub, sizeof(sub), "%s/.config/vedit", home);
	mkdir_p(sub);
	f = fopen(want, "w");
	TAP_ASSERT(t, f != NULL);
	fclose(f);
	TAP_CHECKF(t, cli_config_path(NULL, buf, sizeof(buf)) == 1 &&
	    strcmp(buf, want) == 0, "got %s", buf);

	/* an explicit path wins as given, existing or not */
	TAP_CHECK(t, cli_config_path("/nowhere/x", buf, sizeof(buf)) == 1 &&
	    strcmp(buf, "/nowhere/x") == 0);
	setenv("VEDIT_CONFIG", "/nowhere/y", 1);
	TAP_CHECK(t, cli_config_path(NULL, buf, sizeof(buf)) == 1 &&
	    strcmp(buf, "/nowhere/y") == 0);
	unsetenv("VEDIT_CONFIG");

	/* XDG_CONFIG_HOME set: that location, whether the file exists or not */
	setenv("XDG_CONFIG_HOME", "/nonexistent-xdg", 1);
	TAP_CHECK(t, cli_config_path(NULL, buf, sizeof(buf)) == 0 &&
	    strcmp(buf, "/nonexistent-xdg/vedit/config") == 0);
	unsetenv("XDG_CONFIG_HOME");

	/* no HOME at all: no path */
	unsetenv("HOME");
	TAP_CHECK(t, cli_config_path(NULL, buf, sizeof(buf)) == -1);

	unlink(want);
	rmdir(sub);
	snprintf(sub, sizeof(sub), "%s/.config", home);
	rmdir(sub);
	rmdir(home);

	/* leave the process environment as it was for the other tests */
	if (old_home)
		setenv("HOME", save_home, 1);
	else
		unsetenv("HOME");
	if (old_xdg)
		setenv("XDG_CONFIG_HOME", save_xdg, 1);
	else
		unsetenv("XDG_CONFIG_HOME");
	if (old_cfg)
		setenv("VEDIT_CONFIG", save_cfg, 1);
	else
		unsetenv("VEDIT_CONFIG");
}

/* xterm modifyOtherKeys reports: CSI 27 ; mod ; code ~ carries a key with no
 * unambiguous encoding. Ctrl-Tab (code 9) is the one the editor needs. */
static void
t_tkbd_modother(Test *t)
{
	struct tkbd_seq seq;
	int n;

	n = tkbd_decode(&seq, (const unsigned char *)"\033[27;5;9~", 9);
	TAP_CHECKF(t, n == 9 && seq.type == TKBD_KEY &&
	    seq.key == TKBD_KEY_TAB && seq.mod == TKBD_MOD_CTRL,
	    "Ctrl-Tab: n=%d key=%d mod=%d", n, seq.key, seq.mod);

	n = tkbd_decode(&seq, (const unsigned char *)"\033[27;6;9~", 9);
	TAP_CHECKF(t, n == 9 && seq.key == TKBD_KEY_TAB &&
	    (seq.mod & TKBD_MOD_CTRL) && (seq.mod & TKBD_MOD_SHIFT),
	    "Ctrl-Shift-Tab: key=%d mod=%d", seq.key, seq.mod);

	n = tkbd_decode(&seq, (const unsigned char *)"\033[27;5;13~", 10);
	TAP_CHECK(t, n == 10 && seq.key == TKBD_KEY_ENTER &&
	    seq.mod == TKBD_MOD_CTRL);

	/* a modified letter: code is the ascii of the key, carried in ch too */
	n = tkbd_decode(&seq, (const unsigned char *)"\033[27;5;97~", 10);
	TAP_CHECKF(t, n == 10 && seq.key == TKBD_KEY_A &&
	    seq.mod == TKBD_MOD_CTRL && seq.ch == 'a',
	    "Ctrl-a: key=%d mod=%d ch=%u", seq.key, seq.mod, seq.ch);

	n = tkbd_decode(&seq, (const unsigned char *)"\033[27;5", 6);
	TAP_CHECK(t, n == -1);			/* incomplete */
}

static Cfg *load_cfg_text(const char *text, char *path, size_t pathsz);
#ifndef VEDIT_NO_MOUSE
/* SGR mouse reports decode to mouse pseudo-keys with 0-based coordinates;
 * a partial report asks for more bytes. */
static void
t_tkbd_mouse(Test *t)
{
	struct tkbd_seq seq;
	int n;

	n = tkbd_decode(&seq, (const unsigned char *)"\033[<0;5;3M", 9);
	TAP_CHECKF(t, n == 9 && seq.type == TKBD_MOUSE &&
	    seq.key == TKBD_MOUSE_LEFT && seq.x == 4 && seq.y == 2 &&
	    seq.mod == 0, "left press: n=%d type=%d x=%d y=%d", n, seq.type,
	    seq.x, seq.y);
	n = tkbd_decode(&seq, (const unsigned char *)"\033[<0;5;3m", 9);
	TAP_CHECK(t, n == 9 && seq.key == TKBD_MOUSE_RELEASE);
	n = tkbd_decode(&seq, (const unsigned char *)"\033[<64;1;1M", 10);
	TAP_CHECK(t, n == 10 && seq.key == TKBD_MOUSE_WHEEL_UP && seq.x == 0);
	n = tkbd_decode(&seq, (const unsigned char *)"\033[<65;80;24M", 12);
	TAP_CHECK(t, n == 12 && seq.key == TKBD_MOUSE_WHEEL_DOWN &&
	    seq.x == 79 && seq.y == 23);
	n = tkbd_decode(&seq, (const unsigned char *)"\033[<34;7;8M", 10);
	TAP_CHECK(t, n == 10 && seq.key == TKBD_MOUSE_RIGHT &&
	    (seq.mod & TKBD_MOD_MOTION));
	n = tkbd_decode(&seq, (const unsigned char *)"\033[<20;1;1M", 10);
	TAP_CHECK(t, n == 10 && seq.key == TKBD_MOUSE_LEFT &&
	    (seq.mod & TKBD_MOD_CTRL) && (seq.mod & TKBD_MOD_SHIFT));
	n = tkbd_decode(&seq, (const unsigned char *)"\033[<0;5", 6);
	TAP_CHECK(t, n == -1);			/* incomplete */
	n = tkbd_decode(&seq, (const unsigned char *)"\033[<0;5;3X", 9);
	TAP_CHECK(t, n == 9 && seq.type != TKBD_MOUSE);	/* malformed: eaten */
}

/* glob_match and mouse_default: the environment wins, then [mouse "<glob>"]
 * sections matching $TERM in file order over ui.mouse, else on. */
static void
t_mouse_default(Test *t)
{
	static const char *text =
	    "[ui]\nmouse = off\n"
	    "[mouse \"xterm*\"]\nenable = on\n"
	    "[mouse \"xterm-kitty\"]\nenable = off\n";
	char path[256];
	Cfg *c;
	const Cfg *old = g_cfg;
	const char *oterm = getenv("TERM"), *omouse = getenv("VEDIT_MOUSE");
	char sterm[256] = "", smouse[64] = "";

	if (oterm)
		snprintf(sterm, sizeof(sterm), "%s", oterm);
	if (omouse)
		snprintf(smouse, sizeof(smouse), "%s", omouse);
	unsetenv("VEDIT_MOUSE");

	TAP_CHECK(t, glob_match("xterm*", "xterm-256color"));
	TAP_CHECK(t, glob_match("*color", "xterm-256color"));
	TAP_CHECK(t, glob_match("scree?", "screen") && !glob_match("scree?", "screens"));
	TAP_CHECK(t, !glob_match("xterm", "xterm-256color"));
	TAP_CHECK(t, glob_match("*", "") && glob_match("", ""));

	c = load_cfg_text(text, path, sizeof(path));
	TAP_ASSERT(t, c != NULL);
	g_cfg = NULL;
	setenv("TERM", "vt100", 1);
	TAP_CHECK(t, mouse_default() == 1);		/* nothing set: on */
	g_cfg = c;
	TAP_CHECK(t, mouse_default() == 0);		/* ui.mouse off, no match */
	setenv("TERM", "xterm-256color", 1);
	TAP_CHECK(t, mouse_default() == 1);		/* xterm* turns it on */
	setenv("TERM", "xterm-kitty", 1);
	TAP_CHECK(t, mouse_default() == 0);		/* the later section wins */
	setenv("VEDIT_MOUSE", "1", 1);
	TAP_CHECK(t, mouse_default() == 1);		/* the environment wins */
	setenv("VEDIT_MOUSE", "off", 1);
	setenv("TERM", "xterm-256color", 1);
	TAP_CHECK(t, mouse_default() == 0);

	g_cfg = old;
	vedit_cfg_free(c);
	unlink(path);
	if (oterm)
		setenv("TERM", sterm, 1);
	else
		unsetenv("TERM");
	if (omouse)
		setenv("VEDIT_MOUSE", smouse, 1);
	else
		unsetenv("VEDIT_MOUSE");
}
#endif /* VEDIT_NO_MOUSE */

#ifdef VEDIT_MAIL
/* Header unfolding, content-type parsing, the two transfer decoders, and
 * splitting a nested multipart message into its leaf parts. */
/* Encoded words decode (Q and B, UTF-8 and Latin-1, joined across the gap
 * between two words); base64 encodes; a header with non-ASCII text goes out
 * as encoded words, with the addresses of an address header left bare. */
static void
t_mail_words(Test *t)
{
	char out[256], b64[32], *buf = NULL;
	size_t blen = 0;
	FILE *fp;

	mail_decode_words("=?UTF-8?Q?Caf=C3=A9_au_lait?= =?utf-8?B?w6k=?= plain",
	    out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "Caf\xc3\xa9 au lait\xc3\xa9 plain") == 0,
	    "decoded [%s]", out);
	mail_decode_words("=?iso-8859-1?Q?=E9t=E9?= x", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "\xc3\xa9t\xc3\xa9 x") == 0, "latin1 [%s]", out);
	mail_decode_words("no =?words here", out, sizeof(out));
	TAP_CHECK(t, strcmp(out, "no =?words here") == 0);

	mail_b64_encode((const unsigned char *)"ab", 2, b64);
	TAP_CHECK(t, strcmp(b64, "YWI=") == 0);
	mail_b64_encode((const unsigned char *)"abc", 3, b64);
	TAP_CHECK(t, strcmp(b64, "YWJj") == 0);
	mail_b64_encode((const unsigned char *)"a", 1, b64);
	TAP_CHECK(t, strcmp(b64, "YQ==") == 0);

	fp = open_memstream(&buf, &blen);
	TAP_ASSERT(t, fp != NULL);
	mail_put_header(fp, "Subject", 7, "Caf\xc3\xa9");
	mail_put_header(fp, "To", 2, "J\xc3\xb6rg <j@x>, bob@y");
	mail_put_header(fp, "Cc", 2, "plain <p@x>");
	fclose(fp);
	TAP_CHECKF(t, strcmp(buf,
	    "Subject: =?utf-8?B?Q2Fmw6k=?=\n"
	    "To: =?utf-8?B?SsO2cmc=?= <j@x>, bob@y\n"
	    "Cc: plain <p@x>\n") == 0, "headers [%s]", buf);
	free(buf);
}

static void
t_mail_parse(Test *t)
{
	static const char msg[] =
	    "From: Ann <ann@example.org>\r\n"
	    "subject: hello\r\n"
	    "  there\r\n"
	    "Content-Type: Multipart/Mixed;\r\n"
	    " boundary=\"outer\"\r\n"
	    "\r\n"
	    "preamble\r\n"
	    "--outer\r\n"
	    "Content-Type: multipart/alternative; boundary=inner\r\n"
	    "\r\n"
	    "--inner\r\n"
	    "Content-Type: text/html\r\n"
	    "\r\n"
	    "<b>hi</b>\r\n"
	    "--inner\r\n"
	    "Content-Type: text/plain; charset=utf-8\r\n"
	    "Content-Transfer-Encoding: quoted-printable\r\n"
	    "\r\n"
	    "a=3Db=\r\n"
	    "c\r\n"
	    "--inner--\r\n"
	    "--outer\r\n"
	    "Content-Type: image/png; name=\"p.png\"\r\n"
	    "Content-Transfer-Encoding: base64\r\n"
	    "Content-Disposition: attachment; filename=\"photo.png\"\r\n"
	    "\r\n"
	    "aGVs\r\nbG8=\r\n"
	    "--outer--\r\n"
	    "epilogue\r\n";
	size_t len = sizeof(msg) - 1, hlen, n;
	char val[256], type[64], par[64], buf[64];
	Mailpart parts[MAIL_PARTS_MAX];
	int np, main_i;
	char *dec;

	hlen = mail_body_off(msg, len);
	TAP_CHECK(t, hlen > 0 && msg[hlen - 2] == '\r' && msg[hlen - 1] == '\n');
	TAP_CHECK(t, mail_header(msg, hlen, "Subject", val, sizeof(val)) &&
	    strcmp(val, "hello there") == 0);
	TAP_CHECK(t, mail_header(msg, hlen, "FROM", val, sizeof(val)) &&
	    strcmp(val, "Ann <ann@example.org>") == 0);
	TAP_CHECK(t, !mail_header(msg, hlen, "Cc", val, sizeof(val)) &&
	    val[0] == '\0');
	mail_header(msg, hlen, "Content-Type", val, sizeof(val));
	mail_ct_type(val, type, sizeof(type));
	TAP_CHECKF(t, strcmp(type, "multipart/mixed") == 0, "type %s", type);
	TAP_CHECK(t, mail_ct_param(val, "boundary", par, sizeof(par)) &&
	    strcmp(par, "outer") == 0);
	TAP_CHECK(t, !mail_ct_param(val, "charset", par, sizeof(par)));
	mail_ct_type("", type, sizeof(type));
	TAP_CHECK(t, strcmp(type, "text/plain") == 0);

	n = mail_qp_decode("a=3Db=\r\nc=zz", 12, buf);
	TAP_CHECKF(t, n == 7 && memcmp(buf, "a=bc=zz", 7) == 0, "qp %zu", n);
	n = mail_b64_decode("aGVs\r\nbG8=", 10, buf);
	TAP_CHECKF(t, n == 5 && memcmp(buf, "hello", 5) == 0, "b64 %zu", n);

	np = mail_parts(msg, len, parts);
	TAP_CHECKF(t, np == 3, "parts %d", np);
	TAP_ASSERT(t, np == 3);
	TAP_CHECK(t, strcmp(parts[0].type, "text/html") == 0);
	TAP_CHECK(t, strcmp(parts[1].type, "text/plain") == 0 &&
	    strcmp(parts[1].enc, "quoted-printable") == 0);
	TAP_CHECK(t, strcmp(parts[2].type, "image/png") == 0 &&
	    strcmp(parts[2].name, "photo.png") == 0);
	main_i = mail_main_part(parts, np);
	TAP_CHECK(t, main_i == 1);
	dec = mail_part_decode(&parts[1], &n);
	TAP_ASSERT(t, dec != NULL);
	TAP_CHECKF(t, strcmp(dec, "a=bc") == 0, "decoded [%s]", dec);
	free(dec);
	dec = mail_part_decode(&parts[2], &n);
	TAP_ASSERT(t, dec != NULL);
	TAP_CHECK(t, n == 5 && memcmp(dec, "hello", 5) == 0);
	free(dec);

	/* a plain single-part message is one part: its whole body */
	np = mail_parts("Subject: s\n\nbody\n", 17, parts);
	TAP_CHECK(t, np == 1 && parts[0].blen == 5 &&
	    strcmp(parts[0].type, "text/plain") == 0);
}

/* Write a message file into a Maildir subdirectory. */
static void
maildir_plant(const char *dir, const char *sub, const char *name,
    const char *body)
{
	char path[PATH_MAX];
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", dir, sub);
	mkdir_p(path);
	snprintf(path, sizeof(path), "%s/%s/%s", dir, sub, name);
	f = fopen(path, "w");
	if (f) {
		fputs(body, f);
		fclose(f);
	}
}

static int
names_emit(void *sink, const char *name)
{
	char *acc = sink;

	if (acc[0])
		strcat(acc, ",");
	strcat(acc, name);
	return 0;
}

typedef struct sumacc {
	int		n;
	unsigned	flags;
	char		uid[256];
	char		from[128];
	char		subject[128];
} Sumacc;

static int
sum_emit(void *sink, const struct vedit_mail_summary *m)
{
	Sumacc *a = sink;

	a->n++;
	a->flags = m->flags;
	snprintf(a->uid, sizeof(a->uid), "%s", m->uid);
	snprintf(a->from, sizeof(a->from), "%s", m->from);
	snprintf(a->subject, sizeof(a->subject), "%s", m->subject);
	return 0;
}

/* The Maildir++ backend through the vtable: folders, list, fetch, flag
 * changes (new/ to cur/), move, append, and send into the Outbox. */
static void
t_maildir(Test *t)
{
	char root[] = "/tmp/vedit_mdXXXXXX";
	char names[512], path[PATH_MAX], *data;
	const struct vedit_mail_api *api;
	Sumacc acc;
	size_t len;
	struct stat st;
	DIR *d;
	struct dirent *de;
	int found;

	TAP_ASSERT(t, mkdtemp(root) != NULL);
	maildir_plant(root, "new", "1700000002.a.host",
	    "From: Bob <bob@example.org>\nSubject: second\nDate: Tue, 7 Oct "
	    "2026 10:00:00 +0000\n\nbody two\n");
	maildir_plant(root, "cur", "1700000001.b.host:2,S",
	    "From: Ann <ann@example.org>\nSubject: first\n\nbody one\n");
	maildir_plant(root, ".Sent/cur", "1600000000.c.host:2,S",
	    "From: me\nSubject: sent\n\nx\n");
	maildir_plant(root, ".lists.vedit/cur", "1600000001.d.host:2,S",
	    "From: me\nSubject: nested\n\nx\n");

	api = cli_mail_setup(root);
	TAP_ASSERT(t, api != NULL);
	names[0] = '\0';
	TAP_CHECK(t, api->folders(api->ctx, names_emit, names) == 0);
	TAP_CHECKF(t, strcmp(names, "INBOX,Sent,lists/vedit") == 0, "folders %s",
	    names);

	memset(&acc, 0, sizeof(acc));
	TAP_CHECK(t, api->list(api->ctx, "INBOX", sum_emit, &acc) == 0);
	TAP_CHECKF(t, acc.n == 2, "rows %d", acc.n);
	memset(&acc, 0, sizeof(acc));
	TAP_CHECK(t, api->list(api->ctx, "lists/vedit", sum_emit, &acc) == 0 &&
	    acc.n == 1 && strcmp(acc.subject, "nested") == 0);
	TAP_CHECK(t, api->list(api->ctx, "Nope", sum_emit, &acc) != 0 &&
	    errno == ENOENT);

	/* fetch by uid regardless of the flag suffix */
	TAP_CHECK(t, api->fetch(api->ctx, "INBOX", "1700000001.b.host", &data,
	    &len) == 0 && strstr(data, "body one") != NULL);
	free(data);
	TAP_CHECK(t, api->fetch(api->ctx, "INBOX", "1700000002.a.host", &data,
	    &len) == 0 && strstr(data, "body two") != NULL);
	free(data);
	TAP_CHECK(t, api->fetch(api->ctx, "INBOX", "nothing", &data, &len) != 0 &&
	    errno == ENOENT);

	/* marking the new message seen moves it into cur/ with the S flag */
	TAP_CHECK(t, api->store(api->ctx, "INBOX", "1700000002.a.host",
	    VEDIT_MAIL_SEEN | VEDIT_MAIL_ANSWERED, 0) == 0);
	snprintf(path, sizeof(path), "%s/cur/1700000002.a.host:2,RS", root);
	TAP_CHECKF(t, stat(path, &st) == 0, "stored name missing: %s", path);
	snprintf(path, sizeof(path), "%s/new/1700000002.a.host", root);
	TAP_CHECK(t, stat(path, &st) != 0);
	TAP_CHECK(t, api->store(api->ctx, "INBOX", "1700000002.a.host", 0,
	    VEDIT_MAIL_ANSWERED) == 0);
	snprintf(path, sizeof(path), "%s/cur/1700000002.a.host:2,S", root);
	TAP_CHECK(t, stat(path, &st) == 0);

	/* move keeps the file name, in the destination's cur/ */
	TAP_CHECK(t, api->move(api->ctx, "INBOX", "1700000001.b.host",
	    "Archive/2026") == 0);
	snprintf(path, sizeof(path), "%s/.Archive.2026/cur/1700000001.b.host:2,S",
	    root);
	TAP_CHECK(t, stat(path, &st) == 0);
	memset(&acc, 0, sizeof(acc));
	TAP_CHECK(t, api->list(api->ctx, "INBOX", sum_emit, &acc) == 0 &&
	    acc.n == 1 && acc.flags == VEDIT_MAIL_SEEN &&
	    strcmp(acc.from, "Bob <bob@example.org>") == 0);

	/* append with a flag lands in cur/, send queues in Outbox/new */
	TAP_CHECK(t, api->append(api->ctx, "Drafts", "Subject: d\n\nx\n", 15,
	    VEDIT_MAIL_DRAFT) == 0);
	snprintf(path, sizeof(path), "%s/.Drafts/cur", root);
	d = opendir(path);
	found = 0;
	TAP_ASSERT(t, d != NULL);
	while ((de = readdir(d)) != NULL)
		if (strstr(de->d_name, ":2,D"))
			found++;
	closedir(d);
	TAP_CHECK(t, found == 1);
	TAP_CHECK(t, api->send(api->ctx, "To: x\n\ny\n", 10) == 0);
	memset(&acc, 0, sizeof(acc));
	TAP_CHECK(t, api->list(api->ctx, "Outbox", sum_emit, &acc) == 0 &&
	    acc.n == 1 && acc.flags == 0);
	TAP_CHECK(t, api->fetch(api->ctx, "Outbox", acc.uid, &data, &len) == 0 &&
	    len == 10 && memcmp(data, "To: x\n\ny\n", 10) == 0);
	free(data);

	/* expunge removes only the messages flagged deleted */
	maildir_plant(root, "cur", "1700000003.e.host:2,S",
	    "From: x\nSubject: doomed\n\nx\n");
	TAP_CHECK(t, api->store(api->ctx, "INBOX", "1700000003.e.host",
	    VEDIT_MAIL_TRASHED, 0) == 0);
	TAP_CHECK(t, api->expunge(api->ctx, "INBOX") == 0);
	snprintf(path, sizeof(path), "%s/cur/1700000003.e.host:2,ST", root);
	TAP_CHECK(t, stat(path, &st) != 0);
	snprintf(path, sizeof(path), "%s/cur/1700000002.a.host:2,S", root);
	TAP_CHECK(t, stat(path, &st) == 0);

	{
		char cmd[PATH_MAX + 16];

		snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
		(void)system(cmd);
	}
}
#endif /* VEDIT_MAIL */

/* Serialize the whole buffer the way the file on disk would read: each line's
 * bytes in order, joined by '\n', with no trailing newline. Caller frees. */
static char *
text_dump(Text *tx, size_t *lenout)
{
	size_t n = text_lines(tx), i, len = 0, cap = 64;
	char *s = malloc(cap);

	if (!s)
		return NULL;
	for (i = 0; i < n; i++) {
		size_t ll = 0;
		const char *l = text_line(tx, i, &ll);

		while (len + ll + 2 > cap) {
			char *ns = realloc(s, cap *= 2);

			if (!ns) {
				free(s);
				return NULL;
			}
			s = ns;
		}
		if (ll)
			memcpy(s + len, l, ll);
		len += ll;
		if (i + 1 < n)
			s[len++] = '\n';
	}
	s[len] = '\0';
	if (lenout)
		*lenout = len;
	return s;
}

/* True when the buffer serializes to exactly want (a NUL-free string). */
static int
dump_is(Text *tx, const char *want)
{
	size_t len = 0;
	char *s = text_dump(tx, &len);
	int ok = s && len == strlen(want) && memcmp(s, want, len) == 0;

	free(s);
	return ok;
}

/* Fill a fresh (one empty line) Text with n whole lines. */
static void
tx_fill(Text *tx, const char *const *lines, int n)
{
	int i;

	if (n <= 0)
		return;
	text_insert(tx, 0, 0, lines[0], strlen(lines[0]));
	for (i = 1; i < n; i++)
		lines_insert_at(tx, (size_t)i, lines[i], strlen(lines[i]));
}

/* The picker entry field scrolls its tail into view in fixed jumps, keeping
 * the cursor visible without reflowing on every keystroke. */
static void
t_entry_scroll(Test *t)
{
	char s[64];
	int off, n;

	TAP_CHECK(t, entry_scroll_off("abc", 10) == 0);	/* fits: no scroll */

	/* avail 10, chunk 5: the offset is a multiple of the chunk and always
	 * leaves the end (the cursor) within avail columns. */
	for (n = 1; n <= 40; n++) {
		memset(s, 'x', (size_t)n);
		s[n] = '\0';
		off = entry_scroll_off(s, 10);
		TAP_CHECKF(t, off % 5 == 0, "len %d off %d not a jump", n, off);
		TAP_CHECKF(t, n - off <= 10, "len %d off %d hides cursor", n, off);
		TAP_CHECKF(t, n <= 10 ? off == 0 : off > 0,
		    "len %d off %d scroll wrong", n, off);
	}

	/* the offset holds steady within a chunk, then jumps by one chunk */
	memset(s, 'x', 15); s[15] = '\0';
	TAP_CHECKF(t, entry_scroll_off(s, 10) == 5, "len 15");
	memset(s, 'x', 16); s[16] = '\0';
	TAP_CHECKF(t, entry_scroll_off(s, 10) == 10, "len 16 should jump");
}

/* The FILE* serializer cores round-trip content and every line-ending style. */
static void
t_text_fp_roundtrip(Test *t)
{
	static const char *const L[] = { "alpha", "beta", "gamma" };
	int eols[] = { EOL_LF, EOL_CRLF, EOL_NUL };
	size_t k;

	for (k = 0; k < sizeof(eols) / sizeof(eols[0]); k++) {
		Text *a = text_new(), *b = text_new();
		FILE *fp = tmpfile();

		TAP_ASSERT(t, a && b && fp);
		tx_fill(a, L, 3);
		a->eol = eols[k];
		a->final_newline = (k != 1);	/* also exercise no-final-newline */
		TAP_CHECK(t, text_write_fp(a, fp) == OK);
		rewind(fp);
		TAP_CHECK(t, text_load_fp(b, fp) == OK);
		TAP_CHECKF(t, dump_is(b, "alpha\nbeta\ngamma"),
		    "eol %d body mismatch", eols[k]);
		TAP_CHECKF(t, b->eol == eols[k], "eol %d not detected: %d",
		    eols[k], b->eol);
		TAP_CHECKF(t, b->final_newline == (k != 1),
		    "final_newline %d wrong for eol %d", b->final_newline,
		    eols[k]);
		fclose(fp);
		text_free(a);
		text_free(b);
	}
}

/* Swap and backup path construction: beside the file, and in a shared dir. */
static void
t_swap_paths(Test *t)
{
	char dir[] = "/tmp/vedit_spXXXXXX";
	char out[PATH_MAX], want[PATH_MAX];

	TAP_ASSERT(t, swap_path_for("/a/b/foo.c", out, sizeof(out)));
	TAP_CHECKF(t, strcmp(out, "/a/b/.foo.c.swpm") == 0, "beside swap: %s",
	    out);
	TAP_ASSERT(t, swap_path_for("foo.c", out, sizeof(out)));
	TAP_CHECKF(t, strcmp(out, ".foo.c.swpm") == 0, "no-dir swap: %s", out);
	TAP_ASSERT(t, backup_path_for("/a/b/foo.c", out, sizeof(out)));
	TAP_CHECKF(t, strcmp(out, "/a/b/foo.c~") == 0, "beside backup: %s",
	    out);

	/* A configured swapdir mangles the full path into one flat name. */
	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	setenv("VEDIT_EDIT_SWAPDIR", dir, 1);
	TAP_ASSERT(t, swap_path_for("/a/b/foo.c", out, sizeof(out)));
	snprintf(want, sizeof(want), "%s/%%a%%b%%foo.c.swpm", dir);
	TAP_CHECKF(t, strcmp(out, want) == 0, "swapdir name: %s", out);
	unsetenv("VEDIT_EDIT_SWAPDIR");
	rmdir(dir);
}

/* text_save writes atomically: the target gets the new bytes and no temp file
 * is left behind in the directory. */
static void
t_atomic_save(Test *t)
{
	char dir[] = "/tmp/vedit_asXXXXXX";
	char path[PATH_MAX];
	static const char *const L[] = { "one", "two" };
	Text *tx = text_new();
	DIR *d;
	struct dirent *de;
	int leftover = 0;

	TAP_ASSERT(t, tx && mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/out.txt", dir);
	tx_fill(tx, L, 2);
	tx->final_newline = 1;
	TAP_CHECK(t, text_save(tx, path) == OK);

	{
		Text *rd = text_new();

		TAP_ASSERT(t, rd && text_load(rd, path) == OK);
		TAP_CHECK(t, dump_is(rd, "one\ntwo"));
		text_free(rd);
	}
	d = opendir(dir);
	TAP_ASSERT(t, d != NULL);
	while ((de = readdir(d)))
		if (strncmp(de->d_name, ".vedit-save-", 12) == 0)
			leftover = 1;
	closedir(d);
	TAP_CHECK(t, !leftover);

	text_free(tx);
	unlink(path);
	rmdir(dir);
}

/* A writable file in a read-only directory still saves: the atomic temp cannot
 * be created there, so text_save falls back to a direct in-place write. */
static void
t_save_rodir_fallback(Test *t)
{
	char dir[] = "/tmp/vedit_roXXXXXX";
	char path[PATH_MAX];
	static const char *const L[] = { "updated" };
	Text *tx;
	FILE *f;

	if (geteuid() == 0) {		/* root ignores directory permissions */
		TAP_CHECK(t, 1);
		return;
	}
	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/f.txt", dir);
	f = fopen(path, "wb");
	TAP_ASSERT(t, f != NULL);
	fputs("old\n", f);
	fclose(f);
	TAP_ASSERT(t, chmod(dir, 0500) == 0);	/* read + execute, no write */

	tx = text_new();
	TAP_ASSERT(t, tx != NULL);
	tx_fill(tx, L, 1);
	tx->final_newline = 1;
	TAP_CHECK(t, text_save(tx, path) == OK);	/* direct-write fallback */

	chmod(dir, 0700);			/* restore so we can read/clean up */
	{
		Text *rd = text_new();

		TAP_ASSERT(t, rd && text_load(rd, path) == OK);
		TAP_CHECK(t, dump_is(rd, "updated"));
		text_free(rd);
	}
	text_free(tx);
	unlink(path);
	rmdir(dir);
}

/* With backups on, a save copies the previous version to a "~" file first. */
static void
t_backup_save(Test *t)
{
	char dir[] = "/tmp/vedit_bkXXXXXX";
	char path[PATH_MAX], backup[PATH_MAX];
	static const char *const NEW[] = { "new" };
	Editor e;
	FILE *f;
	Text *rd;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/f.txt", dir);
	f = fopen(path, "wb");
	TAP_ASSERT(t, f != NULL);
	fputs("old\n", f);
	fclose(f);

	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, NEW, 1);
	e.t->final_newline = 1;
	snprintf(e.path, sizeof(e.path), "%s", path);
	e.has_name = 1;
	e.backup_enabled = 1;
	TAP_CHECK(t, ed_save_file(&e) == OK);

	rd = text_new();
	TAP_ASSERT(t, rd && text_load(rd, path) == OK);
	TAP_CHECK(t, dump_is(rd, "new"));		/* target updated */
	text_free(rd);

	TAP_ASSERT(t, backup_path_for(path, backup, sizeof(backup)));
	rd = text_new();
	TAP_ASSERT(t, rd && text_load(rd, backup) == OK);
	TAP_CHECK(t, dump_is(rd, "old"));		/* previous kept */
	text_free(rd);

	text_free(e.t);
	unlink(backup);
	unlink(path);
	rmdir(dir);
}

/* text_load maps a file: the lines borrow from the map (cap 0), an edit
 * copies just its line to the heap, a DOS file loses its CRs, and
 * materializing copies every line and drops the map. */
static void
t_map_load(Test *t)
{
	char dir[] = "/tmp/vedit_mapXXXXXX";
	char path[PATH_MAX];
	Text *tx;
	FILE *f;
	size_t i;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/m.txt", dir);
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("one\ntwo\nthree", f);
	fclose(f);

	tx = text_new();
	TAP_ASSERT(t, tx != NULL);
	TAP_ASSERT(t, text_load(tx, path) == OK);
	TAP_CHECK(t, tx->map != NULL && tx->map_len == 13);
	TAP_CHECK(t, text_lines(tx) == 3 && !tx->final_newline);
	for (i = 0; i < 3; i++) {
		size_t ll = 0;
		const char *lp = text_line(tx, i, &ll);

		TAP_CHECK(t, !line_is_owned(tx, i) && lp >= tx->map &&
		    lp < tx->map + tx->map_len);
	}
	TAP_CHECK(t, dump_is(tx, "one\ntwo\nthree"));

	/* an edit owns its line only */
	TAP_CHECK(t, text_insert(tx, 1, 3, "!", 1) == OK);
	TAP_CHECK(t, line_is_owned(tx, 1) && !line_is_owned(tx, 0) &&
	    !line_is_owned(tx, 2));
	TAP_CHECK(t, dump_is(tx, "one\ntwo!\nthree"));
	TAP_CHECK(t, text_delete(tx, 0, 0, 1) == OK);	/* a delete copies too */
	TAP_CHECK(t, line_is_owned(tx, 0));
	TAP_CHECK(t, text_split(tx, 2, 2) == OK);	/* and a split */
	TAP_CHECK(t, dump_is(tx, "ne\ntwo!\nth\nree"));
	{
		size_t ul = 0, uc = 0;

		TAP_CHECK(t, text_undo(tx, &ul, &uc) == 0 &&
		    text_undo(tx, &ul, &uc) == 0 && text_undo(tx, &ul, &uc) == 0);
	}
	TAP_CHECK(t, dump_is(tx, "one\ntwo\nthree"));

	/* materialize: everything owned, no map */
	TAP_CHECK(t, text_materialize(tx) == OK);
	TAP_CHECK(t, tx->map == NULL);
	for (i = 0; i < text_lines(tx); i++)
		TAP_CHECK(t, line_is_owned(tx, i));
	TAP_CHECK(t, dump_is(tx, "one\ntwo\nthree"));
	text_free(tx);

	/* DOS line endings: the CR sits in the map, outside the line */
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("a\r\nbb\r\n", f);
	fclose(f);
	tx = text_new();
	TAP_ASSERT(t, tx != NULL);
	TAP_ASSERT(t, text_load(tx, path) == OK);
	TAP_CHECK(t, tx->map != NULL && text_eol(tx) == EOL_CRLF &&
	    tx->final_newline);
	TAP_CHECK(t, text_lines(tx) == 2 && text_line_len(tx, 0) == 1 &&
	    text_line_len(tx, 1) == 2);
	TAP_CHECK(t, dump_is(tx, "a\nbb"));

	/* a reload into the same text swaps maps */
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("new\n", f);
	fclose(f);
	TAP_ASSERT(t, text_load(tx, path) == OK);
	TAP_CHECK(t, tx->map != NULL && tx->map_len == 4);
	TAP_CHECK(t, dump_is(tx, "new"));
	text_free(tx);

	/* an empty file is not mapped */
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	fclose(f);
	tx = text_new();
	TAP_ASSERT(t, tx != NULL);
	TAP_ASSERT(t, text_load(tx, path) == OK);
	TAP_CHECK(t, tx->map == NULL && text_lines(tx) == 1);
	text_free(tx);

	unlink(path);
	rmdir(dir);
}

/* The line records are a gap buffer: inserting and removing lines at the
 * front, the back and in the middle, across growth of the record array,
 * keeps every line in order. A line too long for a borrowed record is
 * copied at load; its neighbours still borrow. */
static void
t_lines_gap(Test *t)
{
	char dir[] = "/tmp/vedit_gapXXXXXX";
	char path[PATH_MAX], want[4096], num[16];
	Text *tx;
	FILE *f;
	size_t i, n;
	const char *s;
	int ok = 1;

	tx = text_new();
	TAP_ASSERT(t, tx != NULL);
	/* build 0..199 by inserting at the front, back and middle in turn */
	TAP_CHECK(t, text_insert(tx, 0, 0, "100", 3) == OK);
	for (i = 1; i <= 100; i++) {
		snprintf(num, sizeof(num), "%zu", 100 - i);
		TAP_ASSERT(t, text_split(tx, 0, 0) == OK);	/* a new empty line 0 */
		TAP_ASSERT(t, text_insert(tx, 0, 0, num, strlen(num)) == OK);
		snprintf(num, sizeof(num), "%zu", 100 + i);
		n = text_lines(tx);
		TAP_ASSERT(t, text_split(tx, n - 1, text_line_len(tx, n - 1)) == OK);
		TAP_ASSERT(t, text_insert(tx, n, 0, num, strlen(num)) == OK);
	}
	TAP_CHECK(t, text_lines(tx) == 201);
	for (i = 0; i < 201 && ok; i++) {
		snprintf(num, sizeof(num), "%zu", i);
		s = text_line(tx, i, &n);	/* fetch first: argument order is unspecified */
		ok = lineq(s, n, num);
	}
	TAP_CHECKF(t, ok, "line %zu out of order: [%.*s] of %zu lines", i - 1,
	    (int)text_line_len(tx, i - 1), text_line(tx, i - 1, NULL),
	    text_lines(tx));
	/* remove every odd line from the middle outward, then join the rest */
	for (i = 1; i < text_lines(tx); i++) {
		size_t ll = text_line_len(tx, i - 1);

		TAP_ASSERT(t, text_delete(tx, i, 0, text_line_len(tx, i)) == OK);
		TAP_ASSERT(t, text_join(tx, i - 1) == OK);	/* drops line i */
		TAP_CHECK(t, text_line_len(tx, i - 1) == ll);
	}
	TAP_CHECK(t, text_lines(tx) == 101);
	for (i = 0, ok = 1; i < 101 && ok; i++) {
		snprintf(num, sizeof(num), "%zu", i * 2);
		s = text_line(tx, i, &n);	/* fetch first: argument order is unspecified */
		ok = lineq(s, n, num);
	}
	TAP_CHECKF(t, ok, "after removal line %zu: [%.*s] of %zu", i - 1,
	    (int)text_line_len(tx, i - 1), text_line(tx, i - 1, NULL),
	    text_lines(tx));
	TAP_CHECK(t, dump_is(tx, "0\n2\n4\n6\n8\n10\n12\n14\n16\n18\n20\n22\n24\n26\n28\n30\n32\n34\n36\n38\n40\n42\n44\n46\n48\n50\n52\n54\n56\n58\n60\n62\n64\n66\n68\n70\n72\n74\n76\n78\n80\n82\n84\n86\n88\n90\n92\n94\n96\n98\n100\n102\n104\n106\n108\n110\n112\n114\n116\n118\n120\n122\n124\n126\n128\n130\n132\n134\n136\n138\n140\n142\n144\n146\n148\n150\n152\n154\n156\n158\n160\n162\n164\n166\n168\n170\n172\n174\n176\n178\n180\n182\n184\n186\n188\n190\n192\n194\n196\n198\n200"));
	text_free(tx);

	/* a mapped file with a line past the record's length limit */
	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/long.txt", dir);
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("short\n", f);
	memset(want, 'y', sizeof(want));
	for (i = 0; i < (LREC_LEN_MAX + 4096) / sizeof(want); i++)
		fwrite(want, 1, sizeof(want), f);
	fputs("\nlast\n", f);
	fclose(f);
	tx = text_new();
	TAP_ASSERT(t, tx != NULL);
	TAP_ASSERT(t, text_load(tx, path) == OK);
	TAP_CHECK(t, tx->map != NULL && text_lines(tx) == 3);
	TAP_CHECK(t, !line_is_owned(tx, 0) && line_is_owned(tx, 1) &&
	    !line_is_owned(tx, 2));
	TAP_CHECK(t, text_line_len(tx, 1) > LREC_LEN_MAX);
	s = text_line(tx, 2, &n);
	TAP_CHECK(t, lineq(s, n, "last"));
	text_free(tx);
	unlink(path);
	rmdir(dir);
}

/* The first edit of a mapped, clean file clones it to the swap base and
 * moves the map onto the clone, so the original can be rewritten freely
 * afterward; the borrowed lines still read right and the swap recovers. */
static void
t_map_remap(Test *t)
{
	char dir[] = "/tmp/vedit_mrXXXXXX";
	char path[PATH_MAX], base[PATH_MAX];
	Editor e;
	Text *rd;
	Vstat st;
	FILE *f;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/r.txt", dir);
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("keep\nme\n", f);
	fclose(f);
	TAP_ASSERT(t, swap_base_for(path, base, sizeof(base)));

	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	TAP_ASSERT(t, text_load(e.t, path) == OK);
	TAP_ASSERT(t, e.t->map != NULL);
	snprintf(e.path, sizeof(e.path), "%s", path);
	e.has_name = 1;
	swap_attach(&e);
	TAP_CHECK(t, text_maps_file(e.t, path));
	TAP_CHECK(t, text_insert(e.t, 1, 2, "!", 1) == OK);	/* starts the swap */
	TAP_CHECK(t, g_vfs->stat(base, &st) == 0);
	TAP_CHECK(t, text_maps_file(e.t, base));	/* the map moved to the base */
	TAP_CHECK(t, !text_maps_file(e.t, path));
	TAP_CHECK(t, !line_is_owned(e.t, 0));		/* still borrowed */

	/* the original can now be truncated without touching the buffer */
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	fclose(f);
	TAP_CHECK(t, dump_is(e.t, "keep\nme!"));

	/* recovery from the base and journal sees the same text */
	swap_maybe_write(&e);
	rd = text_new();
	TAP_ASSERT(t, rd != NULL);
	TAP_CHECK(t, swap_recover_text(rd, base, e.swap_path) == 0);
	TAP_CHECK(t, dump_is(rd, "keep\nme!"));
	text_free(rd);

	/* compaction rewrites the base by rename; the map stays valid */
	swap_compact(e.swapj, e.t);
	TAP_CHECK(t, !e.swapj->failed);
	TAP_CHECK(t, dump_is(e.t, "keep\nme!"));

	TAP_CHECK(t, ed_save_file(&e) == OK);
	TAP_CHECK(t, access(base, F_OK) != 0);
	TAP_CHECK(t, dump_is(e.t, "keep\nme!"));	/* unlinked base still mapped */

	/* the file on disk holds the buffer, written through the still-mapped
	 * base (on Windows the base is renamed aside, not copied to the heap) */
	rd = text_new();
	TAP_ASSERT(t, rd && text_load(rd, path) == OK);
	TAP_CHECK(t, dump_is(rd, "keep\nme!"));
	text_free(rd);

	swap_detach(e.t, e.swapj);
	text_free(e.t);
	unlink(path);
	rmdir(dir);
}

#ifdef __linux__
/* Another program truncating a mapped file: the guard turns the fault
 * into a torn map and a blank page instead of a crash. Linux only: macOS
 * keeps the truncated pages readable, so nothing faults there. */
static void
t_map_torn(Test *t)
{
	char dir[] = "/tmp/vedit_mtXXXXXX";
	char path[PATH_MAX];
	Text *tx;
	FILE *f;
	size_t i, len = 0;
	const char *s;
	long pg = sysconf(_SC_PAGESIZE);
	volatile char sink = 0;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/t.txt", dir);
	f = fopen(path, "w");
	TAP_ASSERT(t, f != NULL);
	for (i = 0; i < (size_t)pg * 3; i++)
		fputc(i % 64 == 63 ? '\n' : 'x', f);
	fclose(f);
	tx = text_new();
	TAP_ASSERT(t, tx != NULL);
	TAP_ASSERT(t, text_load(tx, path) == OK);
	TAP_ASSERT(t, tx->map != NULL);
	TAP_CHECK(t, text_lines(tx) == (size_t)pg * 3 / 64);
	TAP_ASSERT(t, truncate(path, 10) == 0);	/* the last two pages vanish */
	s = text_line(tx, text_lines(tx) - 2, &len);
	TAP_ASSERT(t, s != NULL && len == 63);
	sink = s[0];				/* faults; the guard patches it */
	TAP_CHECK(t, tx->map_torn);
	TAP_CHECK(t, s[0] == '\0' && sink == '\0');	/* reads as zeros now */
	text_free(tx);
	unlink(path);
	rmdir(dir);
}
#endif

/* swap_write lays down a base and a journal that recover to the text; an
 * edit appends to the journal; a save then clears both and the lock. */
static void
t_swap_write_clear(Test *t)
{
	char dir[] = "/tmp/vedit_swXXXXXX";
	char path[PATH_MAX], base[PATH_MAX], lock[PATH_MAX];
	static const char *const L[] = { "swapme" };
	Editor e;
	Text *rd;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(path, sizeof(path), "%s/s.txt", dir);
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, L, 1);
	e.t->final_newline = 1;
	snprintf(e.path, sizeof(e.path), "%s", path);
	e.has_name = 1;
	swap_write(&e);
	TAP_CHECK(t, e.swap_on && e.swap_path[0]);
	TAP_ASSERT(t, swap_base_for(path, base, sizeof(base)));
	TAP_ASSERT(t, lock_path_for(path, lock, sizeof(lock)));
	TAP_CHECK(t, access(e.swap_path, F_OK) == 0);
	TAP_CHECK(t, access(base, F_OK) == 0);
	{ struct stat ls; TAP_CHECK(t, lstat(lock, &ls) == 0); }	/* the Emacs-style lock, a symlink */

	/* the base alone recovers the text as it was */
	rd = text_new();
	TAP_ASSERT(t, rd != NULL);
	TAP_CHECK(t, swap_recover_text(rd, base, e.swap_path) == 0);
	TAP_CHECK(t, dump_is(rd, "swapme"));
	text_free(rd);

	/* an edit is journaled and replays on top of the base */
	TAP_CHECK(t, text_insert(e.t, 0, 6, "!", 1) == OK);
	swap_maybe_write(&e);
	rd = text_new();
	TAP_ASSERT(t, rd != NULL);
	TAP_CHECK(t, swap_recover_text(rd, base, e.swap_path) == 0);
	TAP_CHECK(t, dump_is(rd, "swapme!"));
	text_free(rd);

	/* a successful save removes the now-redundant swap and the lock */
	TAP_CHECK(t, ed_save_file(&e) == OK);
	TAP_CHECK(t, !e.swap_on);
	TAP_CHECK(t, access(e.swap_path, F_OK) != 0);
	TAP_CHECK(t, access(base, F_OK) != 0);
	{ struct stat ls; TAP_CHECK(t, lstat(lock, &ls) != 0); }

	swap_detach(e.t, e.swapj);
	text_free(e.t);
	unlink(path);
	rmdir(dir);
}

/* The crash/OOM flush syncs the journal of every dirty buffer: the active
 * one from the flat editor state and the parked ones from their slots, and
 * each recovers to its own text. */
static void
t_swap_flush_all(Test *t)
{
	char dir[] = "/tmp/vedit_flushXXXXXX";
	char pa[PATH_MAX], pb[PATH_MAX], spa[PATH_MAX], spb[PATH_MAX];
	char ba[PATH_MAX], bb[PATH_MAX], la[PATH_MAX], lb[PATH_MAX];
	static const char *const A[] = { "active-dirty" };
	static const char *const B[] = { "parked-dirty" };
	Editor e;
	Buf bufs[2];
	Text *rd;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(pa, sizeof(pa), "%s/a.txt", dir);
	snprintf(pb, sizeof(pb), "%s/b.txt", dir);

	editor_init(&e);
	memset(bufs, 0, sizeof(bufs));
	e.bufs = bufs;
	e.nbuf = 2;
	e.cur = 0;

	/* buffer 1 first: attached and edited as if active, then parked */
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, B, 1);
	e.t->final_newline = 1;
	e.has_name = 1;
	snprintf(e.path, sizeof(e.path), "%s", pb);
	swap_attach(&e);
	TAP_CHECK(t, text_insert(e.t, 0, 12, "!", 1) == OK);	/* starts the journal */
	bufs[1].t = e.t;
	bufs[1].swapj = e.swapj;
	bufs[1].has_name = 1;
	snprintf(bufs[1].path, sizeof(bufs[1].path), "%s", pb);

	/* buffer 0: active, named, dirty -- flushed from the flat state */
	e.t = text_new();
	e.swapj = NULL;
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, A, 1);
	e.t->final_newline = 1;
	snprintf(e.path, sizeof(e.path), "%s", pa);
	swap_attach(&e);
	TAP_CHECK(t, text_insert(e.t, 0, 12, "!", 1) == OK);
	bufs[0].t = e.t;
	bufs[0].has_name = 1;
	snprintf(bufs[0].path, sizeof(bufs[0].path), "%s", pa);

	TAP_ASSERT(t, swap_path_for(pa, spa, sizeof(spa)));
	TAP_ASSERT(t, swap_path_for(pb, spb, sizeof(spb)));
	TAP_ASSERT(t, swap_base_for(pa, ba, sizeof(ba)));
	TAP_ASSERT(t, swap_base_for(pb, bb, sizeof(bb)));
	TAP_ASSERT(t, lock_path_for(pa, la, sizeof(la)));
	TAP_ASSERT(t, lock_path_for(pb, lb, sizeof(lb)));

	swap_flush_all(&e);

	TAP_CHECK(t, access(spa, F_OK) == 0);	/* active buffer flushed */
	TAP_CHECK(t, access(spb, F_OK) == 0);	/* parked buffer flushed */

	/* each swap carries its own buffer's text */
	rd = text_new();
	TAP_ASSERT(t, rd != NULL);
	TAP_CHECK(t, swap_recover_text(rd, bb, spb) == 0);
	TAP_CHECK(t, dump_is(rd, "parked-dirty!"));
	text_free(rd);
	rd = text_new();
	TAP_ASSERT(t, rd != NULL);
	TAP_CHECK(t, swap_recover_text(rd, ba, spa) == 0);
	TAP_CHECK(t, dump_is(rd, "active-dirty!"));
	text_free(rd);

	swap_detach(bufs[0].t, e.swapj);
	swap_detach(bufs[1].t, bufs[1].swapj);
	text_free(bufs[0].t);
	text_free(bufs[1].t);
	unlink(spa);
	unlink(spb);
	unlink(ba);
	unlink(bb);
	unlink(la);
	unlink(lb);
	unlink(pa);
	unlink(pb);
	rmdir(dir);
}

static void
t_text_edit_undo(Test *t)
{
	Text *tx = text_new();
	size_t line = 0, col = 0, len = 0;
	const char *s;

	TAP_ASSERT(t, tx != NULL);

	text_insert(tx, 0, 0, "hello", 5);
	s = text_line(tx, 0, &len);
	TAP_CHECKF(t, len == 5 && memcmp(s, "hello", 5) == 0,
	    "insert gave len %zu", len);

	text_delete(tx, 0, 0, 1);		/* drop the 'h' */
	s = text_line(tx, 0, &len);
	TAP_CHECKF(t, len == 4 && memcmp(s, "ello", 4) == 0,
	    "delete gave len %zu", len);

	TAP_CHECK(t, text_undo(tx, &line, &col) == 0);	/* restore the 'h' */
	s = text_line(tx, 0, &len);
	TAP_CHECK(t, len == 5 && memcmp(s, "hello", 5) == 0);

	TAP_CHECK(t, text_redo(tx, &line, &col) == 0);	/* re-delete it */
	s = text_line(tx, 0, &len);
	TAP_CHECK(t, len == 4 && memcmp(s, "ello", 4) == 0);

	text_free(tx);
}

/* A long editing session exercising insert, delete, split, join, grouped undo,
 * a full undo/redo sweep, and a save/reload round-trip, checking byte-exact
 * content at every milestone. This is the data-integrity guard for the editor:
 * nothing it does should silently drop or corrupt a byte. */
static void
t_edit_roundtrip(Test *t)
{
	Text *tx = text_new(), *re = NULL;
	size_t line = 0, col = 0, len = 0;
	char path[64];
	char *final = NULL, *reloaded = NULL;

	TAP_ASSERT(t, tx != NULL);

	/* Build three lines from nothing with inserts and splits. */
	TAP_CHECK(t, text_insert(tx, 0, 0, "The quick", 9) == OK);
	TAP_CHECK(t, text_split(tx, 0, 9) == OK);	/* open line 1 */
	TAP_CHECK(t, text_insert(tx, 1, 0, "brown fox", 9) == OK);
	TAP_CHECK(t, text_split(tx, 1, 9) == OK);	/* open line 2 */
	TAP_CHECK(t, text_insert(tx, 2, 0, "jumps over", 10) == OK);
	TAP_CHECK(t, dump_is(tx, "The quick\nbrown fox\njumps over"));

	/* Insert inside a line, then delete part of another. */
	TAP_CHECK(t, text_insert(tx, 0, 3, " very", 5) == OK);	/* "The very quick" */
	TAP_CHECK(t, dump_is(tx, "The very quick\nbrown fox\njumps over"));
	TAP_CHECK(t, text_delete(tx, 2, 5, 5) == OK);		/* drop " over" */
	TAP_CHECK(t, dump_is(tx, "The very quick\nbrown fox\njumps"));

	/* Join line 1 onto line 0, splitting the three lines down to two. */
	TAP_CHECK(t, text_join(tx, 1) == OK);
	TAP_CHECK(t, dump_is(tx, "The very quick\nbrown foxjumps"));

	/* A grouped edit must undo and redo as a single unit. */
	text_undo_group_begin(tx);
	TAP_CHECK(t, text_insert(tx, 0, 0, "[", 1) == OK);
	TAP_CHECK(t, text_insert(tx, 0, 1, "]", 1) == OK);
	text_undo_group_end(tx);
	TAP_CHECK(t, dump_is(tx, "[]The very quick\nbrown foxjumps"));
	TAP_CHECK(t, text_undo(tx, &line, &col) == OK);		/* both inserts */
	TAP_CHECK(t, dump_is(tx, "The very quick\nbrown foxjumps"));
	TAP_CHECK(t, text_redo(tx, &line, &col) == OK);
	TAP_CHECK(t, dump_is(tx, "[]The very quick\nbrown foxjumps"));

	final = text_dump(tx, &len);
	TAP_ASSERT(t, final != NULL);

	/* Undo everything: the buffer must return to a single empty line. */
	while (text_undo(tx, &line, &col) == OK)
		;
	TAP_CHECK(t, text_lines(tx) == 1 && dump_is(tx, ""));

	/* Redo everything: byte-identical to the state before the undo sweep. */
	while (text_redo(tx, &line, &col) == OK)
		;
	TAP_CHECK(t, dump_is(tx, final));

	/* Save and reload: the bytes must survive a disk round-trip intact. */
	snprintf(path, sizeof(path), "/tmp/vedit_rtXXXXXX");
	{
		int fd = mkstemp(path);

		TAP_ASSERT(t, fd >= 0);
		close(fd);
	}
	TAP_ASSERT(t, text_save(tx, path) == OK);
	re = text_new();
	TAP_ASSERT(t, re != NULL && text_load(re, path) == OK);
	reloaded = text_dump(re, &len);
	TAP_ASSERT(t, reloaded != NULL);
	TAP_CHECKF(t, strcmp(final, reloaded) == 0,
	    "reload mismatch:\n  saved=[%s]\n  read =[%s]", final, reloaded);

	remove(path);
	free(final);
	free(reloaded);
	text_free(tx);
	text_free(re);
}

static void
t_multiline_buffer(Test *t)
{
	Text *tx = text_new();

	TAP_ASSERT(t, tx != NULL);
	text_insert(tx, 0, 0, "a", 1);
	lines_insert_at(tx, 1, "b", 1);
	lines_insert_at(tx, 2, "c", 1);
	TAP_CHECKF(t, text_lines(tx) == 3, "line count %zu", text_lines(tx));
	text_free(tx);
}

static void
t_pick_fit(Test *t)
{
	char buf[16];
	int w;

	w = pick_fit(buf, sizeof(buf), "hello", 10);
	TAP_CHECKF(t, w == 5 && strcmp(buf, "hello") == 0, "fit full: %s", buf);
	w = pick_fit(buf, sizeof(buf), "hello world", 5);
	TAP_CHECKF(t, w == 5 && strcmp(buf, "hello") == 0, "fit clip: %s", buf);
	w = pick_fit(buf, sizeof(buf), "abc", 0);
	TAP_CHECKF(t, w == 0 && buf[0] == '\0', "fit zero: '%s'", buf);
}

static void
t_filepick_cmp(Test *t)
{
	Fpent e[4] = {
		{ (char *)"zebra", 0 },
		{ (char *)"apple/", 1 },
		{ (char *)"beta", 0 },
		{ (char *)"alpha/", 1 },
	};

	qsort(e, 4, sizeof(e[0]), filepick_cmp);
	TAP_CHECKF(t, e[0].isdir && strcmp(e[0].name, "alpha/") == 0,
	    "first %s", e[0].name);
	TAP_CHECKF(t, e[1].isdir && strcmp(e[1].name, "apple/") == 0,
	    "second %s", e[1].name);
	TAP_CHECKF(t, !e[2].isdir && strcmp(e[2].name, "beta") == 0,
	    "third %s", e[2].name);
	TAP_CHECKF(t, !e[3].isdir && strcmp(e[3].name, "zebra") == 0,
	    "fourth %s", e[3].name);
}

/* A picker source backed by a fixed string array, for pick_jump. */
static const char *t_jump_rows[] = { "alpha", "beta", "banana", "gamma" };

static int
t_jump_count(void *ctx)
{
	(void)ctx;
	return 4;
}

static const char *
t_jump_label(void *ctx, int i)
{
	(void)ctx;
	return t_jump_rows[i];
}

static void
t_pick_jump(Test *t)
{
	Picksrc src = { .count = t_jump_count, .label = t_jump_label };
	Picker pk;

	memset(&pk, 0, sizeof(pk));
	pk.src = &src;
	pk.sel = 0;
	pick_jump(&pk, 4, 'b');			/* -> beta */
	TAP_CHECKF(t, pk.sel == 1, "first b at %d", pk.sel);
	pick_jump(&pk, 4, 'b');			/* -> banana (next b) */
	TAP_CHECKF(t, pk.sel == 2, "second b at %d", pk.sel);
	pick_jump(&pk, 4, 'g');			/* -> gamma */
	TAP_CHECKF(t, pk.sel == 3, "g at %d", pk.sel);
	pick_jump(&pk, 4, 'z');			/* no match, stay */
	TAP_CHECKF(t, pk.sel == 3, "no match stays %d", pk.sel);
}

static void
t_filepick_load(Test *t)
{
	char tmpl[] = "/tmp/vedit_fpXXXXXX";
	char *dir = mkdtemp(tmpl);
	char path[PATH_MAX];
	Filepick fp;
	int i, saw_sub = 0, saw_file = 0;

	TAP_ASSERT(t, dir != NULL);
	snprintf(path, sizeof(path), "%s/sub", dir);
	TAP_ASSERT(t, mkdir(path, 0700) == 0);
	snprintf(path, sizeof(path), "%s/zfile", dir);
	TAP_ASSERT(t, fclose(fopen(path, "w")) == 0);

	memset(&fp, 0, sizeof(fp));
	snprintf(fp.dir, sizeof(fp.dir), "%s", dir);
	filepick_load(&fp);
	/* .. and sub (dirs) sort before zfile */
	TAP_CHECKF(t, fp.n == 3, "entry count %d", fp.n);
	TAP_CHECK(t, fp.ent[fp.n - 1].isdir == 0);	/* file last */
	for (i = 0; i < fp.n; i++) {
		if (strcmp(fp.ent[i].name, "sub/") == 0 && fp.ent[i].isdir)
			saw_sub = 1;
		if (strcmp(fp.ent[i].name, "zfile") == 0 && !fp.ent[i].isdir)
			saw_file = 1;
	}
	TAP_CHECK(t, saw_sub && saw_file);
	filepick_clear(&fp);
	free(fp.ent);

	snprintf(path, sizeof(path), "%s/sub", dir);
	rmdir(path);
	snprintf(path, sizeof(path), "%s/zfile", dir);
	unlink(path);
	rmdir(dir);
}

static void
t_filepick_start_dir(Test *t)
{
	char tmpl[] = "/tmp/vedit_sdXXXXXX";
	char *dir = mkdtemp(tmpl);
	char sub[PATH_MAX], file[PATH_MAX], real[PATH_MAX], out[PATH_MAX];

	TAP_ASSERT(t, dir != NULL);
	TAP_ASSERT(t, realpath(dir, real) != NULL);	/* canonical form */
	snprintf(sub, sizeof(sub), "%s/sub", dir);
	TAP_ASSERT(t, mkdir(sub, 0700) == 0);
	snprintf(file, sizeof(file), "%s/afile", dir);
	TAP_ASSERT(t, fclose(fopen(file, "w")) == 0);

	/* a directory hint resolves to itself */
	filepick_start_dir(dir, out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, real) == 0, "dir hint -> %s", out);

	/* a file-path hint resolves to its containing directory */
	filepick_start_dir(file, out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, real) == 0, "file hint -> %s", out);

	/* a missing file under a real dir still resolves to that dir */
	snprintf(file, sizeof(file), "%s/nope.txt", dir);
	filepick_start_dir(file, out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, real) == 0, "new-file hint -> %s", out);

	/* NULL falls back to the current directory */
	filepick_start_dir(NULL, out, sizeof(out));
	TAP_CHECK(t, realpath(".", real) && strcmp(out, real) == 0);

	rmdir(sub);
	snprintf(file, sizeof(file), "%s/afile", dir);
	unlink(file);
	rmdir(dir);
}

/* The file browser's entry line: an absolute path and a name relative to the
 * current directory each pick a file, a "~" expands against $HOME, and a typed
 * directory descends into it rather than picking. */
static void
t_filepick_submit(Test *t)
{
	char tmpl[] = "/tmp/vedit_fsXXXXXX";
	char *dir = mkdtemp(tmpl);
	char sub[PATH_MAX], hfile[PATH_MAX], real[PATH_MAX], want[PATH_MAX];
	char keep_home[PATH_MAX];
	char *saved_home = getenv("HOME");
	Filepick fp;

	TAP_ASSERT(t, dir != NULL);
	TAP_ASSERT(t, realpath(dir, real) != NULL);
	keep_home[0] = '\0';
	if (saved_home)
		snprintf(keep_home, sizeof(keep_home), "%s", saved_home);
	setenv("HOME", real, 1);			/* HOME is this temp dir */

	snprintf(sub, sizeof(sub), "%s/sub", real);
	TAP_ASSERT(t, mkdir(sub, 0700) == 0);
	snprintf(hfile, sizeof(hfile), "%s/hfile", real);
	TAP_ASSERT(t, fclose(fopen(hfile, "w")) == 0);

	memset(&fp, 0, sizeof(fp));
	snprintf(fp.dir, sizeof(fp.dir), "%s", real);

	/* an absolute path is taken as given */
	TAP_CHECK(t, filepick_submit(&fp, hfile) == PICK_DONE);
	TAP_CHECKF(t, strcmp(fp.chosen, hfile) == 0, "absolute -> %s", fp.chosen);

	/* a bare name is relative to the current directory */
	TAP_CHECK(t, filepick_submit(&fp, "hfile") == PICK_DONE);
	snprintf(want, sizeof(want), "%s/hfile", real);
	TAP_CHECKF(t, strcmp(fp.chosen, want) == 0, "relative -> %s", fp.chosen);

	/* "~/name" expands against $HOME */
	fp.chosen[0] = '\0';
	TAP_CHECK(t, filepick_submit(&fp, "~/hfile") == PICK_DONE);
	TAP_CHECKF(t, strcmp(fp.chosen, want) == 0, "~ expand -> %s", fp.chosen);

	/* a typed directory descends instead of picking */
	TAP_CHECK(t, filepick_submit(&fp, "sub") == PICK_STAY);
	TAP_ASSERT(t, realpath(sub, want) != NULL);
	TAP_CHECKF(t, strcmp(fp.dir, want) == 0, "descend -> %s", fp.dir);
	filepick_clear(&fp);
	free(fp.ent);

	if (keep_home[0])
		setenv("HOME", keep_home, 1);
	else
		unsetenv("HOME");
	rmdir(sub);
	unlink(hfile);
	rmdir(real);
}

/* The breadcrumb walk splits the current directory into clickable components:
 * component 0 is the root, then each path element, each carrying the absolute
 * path to navigate to. */
static void
t_filepick_crumbs(Test *t)
{
	Filepick fp;
	char name[64], path[PATH_MAX];

	memset(&fp, 0, sizeof(fp));

	snprintf(fp.dir, sizeof(fp.dir), "/home/jon/Vibe");
	TAP_CHECKF(t, filepick_crumbs(&fp, -1, NULL, 0, NULL, 0) == 4,
	    "component count %d", filepick_crumbs(&fp, -1, NULL, 0, NULL, 0));
	filepick_crumbs(&fp, 0, name, sizeof(name), path, sizeof(path));
	TAP_CHECKF(t, strcmp(name, "/") == 0 && strcmp(path, "/") == 0,
	    "root: %s @ %s", name, path);
	filepick_crumbs(&fp, 1, name, sizeof(name), path, sizeof(path));
	TAP_CHECKF(t, strcmp(name, "home") == 0 && strcmp(path, "/home") == 0,
	    "lvl1: %s @ %s", name, path);
	filepick_crumbs(&fp, 2, name, sizeof(name), path, sizeof(path));
	TAP_CHECKF(t, strcmp(name, "jon") == 0 &&
	    strcmp(path, "/home/jon") == 0, "lvl2: %s @ %s", name, path);
	filepick_crumbs(&fp, 3, name, sizeof(name), path, sizeof(path));
	TAP_CHECKF(t, strcmp(name, "Vibe") == 0 &&
	    strcmp(path, "/home/jon/Vibe") == 0, "lvl3: %s @ %s", name, path);

	/* the root alone is a single component */
	snprintf(fp.dir, sizeof(fp.dir), "/");
	TAP_CHECK(t, filepick_crumbs(&fp, -1, NULL, 0, NULL, 0) == 1);
	filepick_crumbs(&fp, 0, name, sizeof(name), path, sizeof(path));
	TAP_CHECK(t, strcmp(name, "/") == 0 && strcmp(path, "/") == 0);
}

/* The ellipsis fit truncates with "…" (or "..." in ASCII) only when needed. */
static void
t_pick_fit_crumb(Test *t)
{
	char buf[64];

	pick_fit_crumb(1, buf, sizeof(buf), "Documents", 10);
	TAP_CHECKF(t, strcmp(buf, "Documents") == 0, "fits: %s", buf);
	pick_fit_crumb(1, buf, sizeof(buf), "LongDirectoryName", 10);
	TAP_CHECKF(t, strcmp(buf, "LongDirec\xe2\x80\xa6") == 0,
	    "utf8 ellipsis: %s", buf);
	pick_fit_crumb(0, buf, sizeof(buf), "LongDirectoryName", 10);
	TAP_CHECKF(t, strcmp(buf, "LongDir...") == 0, "ascii ellipsis: %s", buf);
}

/* Write text to a temp file and parse it; caller frees *out and unlinks path. */
static Cfg *
load_cfg_text(const char *text, char *path, size_t pathsz)
{
	int fd;
	FILE *f;
	Cfg *c;

	snprintf(path, pathsz, "/tmp/vedit_cfgXXXXXX");
	fd = mkstemp(path);
	if (fd < 0)
		return NULL;
	f = fdopen(fd, "w");
	if (!f) {
		close(fd);
		return NULL;
	}
	fputs(text, f);
	fclose(f);
	c = vedit_cfg_new();
	if (c && vedit_cfg_load(c, path) != 0) {
		vedit_cfg_free(c);
		c = NULL;
	}
	return c;
}

static void
t_cfg_parse(Test *t)
{
	static const char *text =
	    "# a comment\n"
	    "\n"			/* a blank line must not fail the parse */
	    "ui.scheme = dos\n"		/* shorthand, overwritten below */
	    "edit.mode = vi\n"
	    "\n"
	    "[ui]\n"
	    "  scheme = black ; trailing comment\n"
	    "  wrap = on\n"
	    "\t\n"			/* a whitespace-only line is also blank */
	    "[theme \"midnight\"]\n"
	    "  content.fg = 250\n"
	    "  title.fg = \"#ff8000\"\n";	/* quoted: '#' is not a comment */
	char path[256];
	Cfg *c = load_cfg_text(text, path, sizeof(path));
	const char *v;

	TAP_ASSERT(t, c != NULL);
	v = cfg_get(c, "edit.mode");
	TAP_CHECKF(t, v && strcmp(v, "vi") == 0, "edit.mode=%s", v ? v : "(nil)");
	v = cfg_get(c, "ui.scheme");			/* section wins, overwrite */
	TAP_CHECKF(t, v && strcmp(v, "black") == 0, "ui.scheme=%s",
	    v ? v : "(nil)");
	v = cfg_get(c, "ui.wrap");
	TAP_CHECKF(t, v && strcmp(v, "on") == 0, "ui.wrap=%s", v ? v : "(nil)");
	v = cfg_get(c, "theme.midnight.content.fg");
	TAP_CHECKF(t, v && strcmp(v, "250") == 0, "theme fg=%s",
	    v ? v : "(nil)");
	v = cfg_get(c, "theme.midnight.title.fg");	/* quotes stripped, # kept */
	TAP_CHECKF(t, v && strcmp(v, "#ff8000") == 0, "quoted hex=%s",
	    v ? v : "(nil)");
	TAP_CHECK(t, cfg_get(c, "comment") == NULL);	/* comment not a key */
	TAP_CHECK(t, cfg_bool(c, "ui.wrap", 0) == 1);
	TAP_CHECK(t, cfg_bool(c, "missing", 1) == 1);	/* default when unset */

	vedit_cfg_free(c);
	unlink(path);
}

/* Write text to an exact path, creating it (caller unlinks). */
static int
write_file_at(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");

	if (!f)
		return -1;
	fputs(text, f);
	return fclose(f) == 0 ? 0 : -1;
}

/* An [include] path resolves by shape: a bare or slashed name against the
 * default config directory (the outermost file, even from a nested include), a
 * "./" or "../" name against the including file's directory, and a leading "~"
 * against $HOME. */
static void
t_cfg_include_resolve(Test *t)
{
	char dir[] = "/tmp/vedit_incXXXXXX";
	char sub[PATH_MAX], home[PATH_MAX], p[PATH_MAX];
	char *saved_home = getenv("HOME");
	char keep_home[PATH_MAX];
	Cfg *c;
	const char *v;

	keep_home[0] = '\0';
	if (saved_home)
		snprintf(keep_home, sizeof(keep_home), "%s", saved_home);

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(sub, sizeof(sub), "%s/sub", dir);
	snprintf(home, sizeof(home), "%s/home", dir);
	TAP_ASSERT(t, mkdir(sub, 0700) == 0 && mkdir(home, 0700) == 0);
	setenv("HOME", home, 1);

	/* main -> sub/mid.conf (slashed: against the config dir -> dir/sub).  */
	snprintf(p, sizeof(p), "%s/main.conf", dir);
	TAP_ASSERT(t, write_file_at(p,
	    "[include]\n\tpath = sub/mid.conf\n") == 0);
	/* mid, inside sub/, pulls a bare "leaf.conf" (against the config dir,
	 * dir/leaf.conf, not dir/sub/leaf.conf), a "./sib.conf" (against its
	 * own dir, dir/sub/sib.conf), and a "~/h.conf" (against HOME). */
	snprintf(p, sizeof(p), "%s/mid.conf", sub);
	TAP_ASSERT(t, write_file_at(p,
	    "[include]\n\tpath = leaf.conf\n"
	    "\tpath = ./sib.conf\n"
	    "\tpath = ~/h.conf\n") == 0);
	snprintf(p, sizeof(p), "%s/leaf.conf", dir);
	TAP_ASSERT(t, write_file_at(p, "mark.leaf = root\n") == 0);
	snprintf(p, sizeof(p), "%s/leaf.conf", sub);	/* must NOT be chosen */
	TAP_ASSERT(t, write_file_at(p, "mark.leaf = sub\n") == 0);
	snprintf(p, sizeof(p), "%s/sib.conf", sub);
	TAP_ASSERT(t, write_file_at(p, "mark.sib = here\n") == 0);
	snprintf(p, sizeof(p), "%s/h.conf", home);
	TAP_ASSERT(t, write_file_at(p, "mark.home = yes\n") == 0);

	c = vedit_cfg_new();
	TAP_ASSERT(t, c != NULL);
	snprintf(p, sizeof(p), "%s/main.conf", dir);
	TAP_ASSERT(t, vedit_cfg_load(c, p) == 0);

	v = cfg_get(c, "mark.leaf");
	TAP_CHECKF(t, v && strcmp(v, "root") == 0, "bare name -> config dir: %s",
	    v ? v : "(nil)");
	v = cfg_get(c, "mark.sib");
	TAP_CHECKF(t, v && strcmp(v, "here") == 0, "./ -> including dir: %s",
	    v ? v : "(nil)");
	v = cfg_get(c, "mark.home");
	TAP_CHECKF(t, v && strcmp(v, "yes") == 0, "~ -> HOME: %s",
	    v ? v : "(nil)");

	vedit_cfg_free(c);
	if (keep_home[0])
		setenv("HOME", keep_home, 1);
	else
		unsetenv("HOME");
	/* clean up the tree */
	snprintf(p, sizeof(p), "%s/main.conf", dir);	unlink(p);
	snprintf(p, sizeof(p), "%s/leaf.conf", dir);	unlink(p);
	snprintf(p, sizeof(p), "%s/mid.conf", sub);	unlink(p);
	snprintf(p, sizeof(p), "%s/leaf.conf", sub);	unlink(p);
	snprintf(p, sizeof(p), "%s/sib.conf", sub);	unlink(p);
	snprintf(p, sizeof(p), "%s/h.conf", home);	unlink(p);
	rmdir(sub);
	rmdir(home);
	rmdir(dir);
}

static void
t_cfg_resolve(Test *t)
{
	static const char *text =
	    "[ui]\n"
	    "box = dec\n"
	    "colors = 256\n"
	    "scroll = on\n"
	    "scheme = black\n"
	    "wrap = on\n"
	    "number = on\n"
	    "[edit]\n"
	    "mode = vi\n"
	    "[syntax]\n"
	    "enable = off\n";
	char path[256];
	Cfg *c = load_cfg_text(text, path, sizeof(path));
	const Cfg *old = g_cfg;
	int sb = g_box_force, sc = g_colors_force, ss = g_scroll_force;
	Editor e;

	TAP_ASSERT(t, c != NULL);
	unsetenv("VEDIT_BOX");
	unsetenv("VEDIT_ASCII");
	unsetenv("VEDIT_COLORS");
	unsetenv("VEDIT_SCROLL");
	g_box_force = g_colors_force = g_scroll_force = -1;
	g_cfg = c;

	/* config beats auto-detect for the startup knobs */
	TAP_CHECK(t, box_default() == VEDIT_BOX_DEC);
	TAP_CHECK(t, color_default() == 256);
	TAP_CHECK(t, scroll_default() == 1);
	/* a flag still beats config */
	g_box_force = VEDIT_BOX_ASCII;
	TAP_CHECK(t, box_default() == VEDIT_BOX_ASCII);

	/* editor-level toggles */
	editor_init(&e);
	ed_apply_config(&e);
	TAP_CHECK(t, e.scheme == SCHEME_BLACK);
	TAP_CHECK(t, e.wrap == 1);
	TAP_CHECK(t, e.show_lineno == 1);
	TAP_CHECK(t, e.mode == MODE_NORMAL);
	TAP_CHECK(t, e.hl_on == 0);

	g_cfg = old;
	g_box_force = sb;
	g_colors_force = sc;
	g_scroll_force = ss;
	vedit_cfg_free(c);
	unlink(path);
}

/* F2 steps the keymap cycle. With no config the built-in default is "msedit
 * vi", so F2 toggles the two personalities and wraps, exactly as before. A
 * [keys] modes list sets a longer cycle; an unknown name drives the modeless
 * personality for now. edit.mode points kb_cur at the matching built-in. */
static void
t_keymap_cycle(Test *t)
{
	static const char *text =
	    "[keys]\n"
	    "modes = msedit vi draw\n"
	    "[edit]\n"
	    "mode = vi\n";
	char path[256];
	const Cfg *old = g_cfg;
	Editor e;
	Cfg *c;

	/* the built-in default, with no config at all */
	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();		/* vi_clamp needs a buffer; vedit_new's job */
	TAP_ASSERT(t, e.t != NULL);
	TAP_CHECK(t, e.kb_nmode == 2 && e.kb_cur == 0);
	TAP_CHECK(t, strcmp(e.kb_modes[0], "msedit") == 0 &&
	    strcmp(e.kb_modes[1], "vi") == 0);
	TAP_CHECK(t, e.mode == MODE_MODELESS);
	kb_cycle(&e);
	TAP_CHECK(t, e.kb_cur == 1 && e.mode == MODE_NORMAL);
	kb_cycle(&e);			/* wraps back to msedit */
	TAP_CHECK(t, e.kb_cur == 0 && e.mode == MODE_MODELESS);
	e.mode = MODE_INSERT;		/* ignored mid-insert, so typing is safe */
	kb_cycle(&e);
	TAP_CHECK(t, e.kb_cur == 0 && e.mode == MODE_INSERT);
	text_free(e.t);

	/* a config list sets a longer cycle; edit.mode = vi starts there */
	c = load_cfg_text(text, path, sizeof(path));
	TAP_ASSERT(t, c != NULL);
	g_cfg = c;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	ed_apply_config(&e);
	TAP_CHECK(t, e.kb_nmode == 3);
	TAP_CHECK(t, strcmp(e.kb_modes[2], "draw") == 0 &&
	    e.kb_base[2] == MODE_MODELESS);	/* unknown name: modeless for now */
	TAP_CHECK(t, e.kb_cur == 1 && e.mode == MODE_NORMAL);	/* edit.mode = vi */
	kb_cycle(&e);
	TAP_CHECK(t, e.kb_cur == 2 && e.mode == MODE_MODELESS);	/* draw */
	kb_cycle(&e);			/* wraps across three modes */
	TAP_CHECK(t, e.kb_cur == 0 && e.mode == MODE_MODELESS);	/* msedit */
	text_free(e.t);

	g_cfg = old;
	vedit_cfg_free(c);
	unlink(path);
}

/* Build a key event for the keymap dispatch test. */
static struct tkbd_seq
kseq(uint16_t key, uint8_t mod, uint32_t ch)
{
	struct tkbd_seq s;

	memset(&s, 0, sizeof(s));
	s.type = TKBD_KEY;
	s.key = key;
	s.mod = mod;
	s.ch = ch;
	return s;
}

/* A [keys "name"] section binds keys for a custom keymap mode: single keys and
 * two-key chords resolve to actions, an [include] merges the bindings from a
 * second file, an unknown action is skipped, and an unbound printable key still
 * self-inserts. */
static void
t_keymap_bind(Test *t)
{
	char incpath[256], mainpath[256], text[512];
	const Cfg *old = g_cfg;
	Cfg *inc, *c;
	Editor e;
	struct tkbd_seq s;

	/* the bindings live in a separate file that the main config includes */
	inc = load_cfg_text(
	    "[keys \"ws\"]\n"
	    "\tbind = ^D right\n"
	    "\tbind = ^F word-right\n"
	    "\tbind = ^Q S line-begin\n"
	    "\tbind = ^G nonesuch\n"	/* unknown action: dropped */
	    "\tbind = enter newline\n",
	    incpath, sizeof(incpath));
	TAP_ASSERT(t, inc != NULL);
	vedit_cfg_free(inc);		/* only the file on disk is needed */

	snprintf(text, sizeof(text),
	    "[include]\n\tpath = %s\n[keys]\n\tmodes = ws\n", incpath);
	c = load_cfg_text(text, mainpath, sizeof(mainpath));
	TAP_ASSERT(t, c != NULL);
	g_cfg = c;

	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "hello world", 11);
	ed_apply_config(&e);

	/* the ws mode is active, modeless, with a bind table of four keys */
	TAP_CHECK(t, e.kb_nmode == 1 && e.mode == MODE_MODELESS);
	TAP_ASSERT(t, e.kb_map != NULL);
	TAP_CHECKF(t, e.kb_map->n == 4, "bindings %d", e.kb_map->n);

	/* ^D moves right */
	e.cy = e.cx = 0;
	s = kseq(TKBD_KEY_D, TKBD_MOD_CTRL, TKBD_CH_NONE);
	kb_keymap_dispatch(&e, &s);
	TAP_CHECKF(t, e.cx == 1, "after ^D cx=%zu", e.cx);

	/* ^F jumps to the next word */
	s = kseq(TKBD_KEY_F, TKBD_MOD_CTRL, TKBD_CH_NONE);
	kb_keymap_dispatch(&e, &s);
	TAP_CHECKF(t, e.cx == 6, "after ^F cx=%zu", e.cx);

	/* ^Q then S is a chord to line-begin; the prefix sets kb_pending */
	s = kseq(TKBD_KEY_Q, TKBD_MOD_CTRL, TKBD_CH_NONE);
	kb_keymap_dispatch(&e, &s);
	TAP_CHECK(t, e.kb_pending == 1);
	s = kseq(TKBD_KEY_S, 0, 's');	/* second key matches without Ctrl */
	kb_keymap_dispatch(&e, &s);
	TAP_CHECK(t, e.kb_pending == 0 && e.cx == 0);

	/* an unbound printable key self-inserts */
	s = kseq(TKBD_KEY_Z, 0, 'z');
	kb_keymap_dispatch(&e, &s);
	TAP_CHECKF(t, text_line_len(e.t, 0) == 12 && e.cx == 1,
	    "after z len=%zu cx=%zu", text_line_len(e.t, 0), e.cx);

	text_free(e.t);
	kb_free_maps(&e);
	g_cfg = old;
	vedit_cfg_free(c);
	unlink(incpath);
	unlink(mainpath);
}

/* The WordStar-style keymap actions: overtype replaces the rune under the
 * cursor, numbered markers remember and restore a position, and the persistent
 * block (begin/end) copies, deletes, and moves its region whatever the cursor
 * does. Actions are invoked directly, so no config is needed. */
static void
t_keymap_block(Test *t)
{
	const Cfg *old = g_cfg;
	struct tkbd_seq s;
	const char *ln;
	size_t len;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "hello world", 11);

	/* overtype: typing X over the first rune keeps the length */
	e.cy = e.cx = 0;
	kb_run_action(&e, ACT_OVERTYPE_TOGGLE, -1, &s);
	TAP_CHECK(t, e.overtype == 1);
	s = kseq(TKBD_KEY_X, 0, 'X');
	ed_dispatch(&e, CMD_INSERT, &s);
	ln = text_line(e.t, 0, &len);
	TAP_CHECKF(t, len == 11 && ln[0] == 'X', "overtype len=%zu c=%c",
	    len, ln ? ln[0] : '?');
	e.overtype = 0;

	/* a numbered marker remembers and restores a column */
	e.cy = 0; e.cx = 5;
	kb_run_action(&e, ACT_MARKER_SET, 3, &s);
	e.cx = 0;
	kb_run_action(&e, ACT_MARKER_GOTO, 3, &s);
	TAP_CHECKF(t, e.cx == 5, "marker cx=%zu", e.cx);

	/* the block from column 0 to 5 is "Xello"; deleting it leaves " world" */
	e.cx = 0;
	kb_run_action(&e, ACT_BLOCK_BEGIN, -1, &s);
	e.cx = 5;
	kb_run_action(&e, ACT_BLOCK_END, -1, &s);
	kb_run_action(&e, ACT_BLOCK_DELETE, -1, &s);
	ln = text_line(e.t, 0, &len);
	TAP_CHECKF(t, len == 6 && ln[0] == ' ', "after delete len=%zu", len);

	/* block move: "ABC" from the front to after the cursor at the end */
	text_free(e.t);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "ABCDEFGH", 8);
	e.blk_bset = e.blk_eset = 0;
	e.cy = e.cx = 0;
	kb_run_action(&e, ACT_BLOCK_BEGIN, -1, &s);
	e.cx = 3;
	kb_run_action(&e, ACT_BLOCK_END, -1, &s);
	e.cx = 8;
	kb_run_action(&e, ACT_BLOCK_MOVE, -1, &s);
	ln = text_line(e.t, 0, &len);
	TAP_CHECKF(t, len == 8 && memcmp(ln, "DEFGHABC", 8) == 0,
	    "after move [%.*s]", (int)len, ln);

	text_free(e.t);
	kb_free_maps(&e);
	g_cfg = old;
}

/* Centering sets a line's leading space so it sits between the margins, the
 * margin actions read the cursor's display column, and reflow indents its
 * output to the left margin. */
static void
t_keymap_format(Test *t)
{
	const Cfg *old = g_cfg;
	struct tkbd_seq s;
	const char *ln;
	size_t len;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);

	/* center "hello" in a width of 20: pad = (20 - 5) / 2 = 7 */
	text_insert(e.t, 0, 0, "hello", 5);
	e.cy = e.cx = 0;
	e.textwidth = 20;
	e.leftmargin = 0;
	kb_run_action(&e, ACT_CENTER_LINE, -1, &s);
	ln = text_line(e.t, 0, &len);
	TAP_CHECKF(t, len == 12 && e.cx == 7 && memcmp(ln + 7, "hello", 5) == 0,
	    "center [%.*s]", (int)len, ln);

	/* the margin actions take the cursor's display column */
	kb_run_action(&e, ACT_LEFT_MARGIN, -1, &s);	/* cursor at column 7 */
	TAP_CHECKF(t, e.leftmargin == 7, "left margin %d", e.leftmargin);
	kb_run_action(&e, ACT_RIGHT_MARGIN, -1, &s);
	TAP_CHECKF(t, e.textwidth == 7, "right margin %d", e.textwidth);

	/* reflow indents every output line to the left margin */
	text_free(e.t);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "one two three four five", 23);
	e.cy = e.cx = 0;
	e.leftmargin = 2;
	reflow_range(&e, 0, 0, 12);
	ln = text_line(e.t, 0, &len);
	TAP_CHECKF(t, len >= 3 && ln[0] == ' ' && ln[1] == ' ' && ln[2] != ' ',
	    "reflow indent [%.*s]", (int)len, ln);

	text_free(e.t);
	kb_free_maps(&e);
	g_cfg = old;
}

/* A custom keymap carries its own F1 help: the config's help lines when it has
 * them, otherwise an auto-generated key-to-action list from its bindings. */
static void
t_keymap_help(Test *t)
{
	char path[256];
	const Cfg *old = g_cfg;
	const char *ln;
	Cfg *c;
	Editor e;

	/* help lines from the config are shown verbatim */
	c = load_cfg_text(
	    "[keys]\n\tmodes = ws\n"
	    "[keys \"ws\"]\n"
	    "\tbind = ^D right\n"
	    "\thelp = first line\n"
	    "\thelp = second line\n",
	    path, sizeof(path));
	TAP_ASSERT(t, c != NULL);
	g_cfg = c;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	ed_apply_config(&e);
	TAP_ASSERT(t, e.kb_map != NULL);
	TAP_CHECKF(t, kb_help_count(&e) == 2, "help count %d", kb_help_count(&e));
	ln = kb_help_line(&e, NULL, 0);
	TAP_CHECKF(t, ln && strcmp(ln, "first line") == 0, "help0 [%s]",
	    ln ? ln : "(nil)");
	ln = kb_help_line(&e, NULL, 1);
	TAP_CHECK(t, ln && strcmp(ln, "second line") == 0);
	TAP_CHECK(t, kb_help_line(&e, NULL, 2) == NULL);
	text_free(e.t);
	kb_free_maps(&e);
	vedit_cfg_free(c);
	unlink(path);

	/* with no help lines, F1 shows a single notice, not the bindings */
	c = load_cfg_text(
	    "[keys]\n\tmodes = ws2\n"
	    "[keys \"ws2\"]\n"
	    "\tbind = ^D right\n"
	    "\tbind = ^K B block-begin\n",
	    path, sizeof(path));
	TAP_ASSERT(t, c != NULL);
	g_cfg = c;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	ed_apply_config(&e);
	TAP_ASSERT(t, e.kb_map != NULL);
	TAP_CHECKF(t, kb_help_count(&e) == 1, "notice count %d",
	    kb_help_count(&e));
	ln = kb_help_line(&e, NULL, 0);
	TAP_CHECKF(t, ln && strstr(ln, "no help"), "notice [%s]",
	    ln ? ln : "(nil)");
	TAP_CHECK(t, kb_help_line(&e, NULL, 1) == NULL);
	text_free(e.t);
	kb_free_maps(&e);
	g_cfg = old;
	vedit_cfg_free(c);
	unlink(path);
}

/* Per-project keys may be overridden by VEDIT_<KEY> environment variables:
 * env wins over the config, an empty var is treated as unset, and the key's dots
 * map to underscores with the whole name uppercased. */
static void
t_cfg_env(Test *t)
{
	static const char *text = "[tags]\nfile = from_config\n";
	char path[256];
	Cfg *c = load_cfg_text(text, path, sizeof(path));
	const Cfg *old = g_cfg;

	TAP_ASSERT(t, c != NULL);
	g_cfg = c;
	unsetenv("VEDIT_TAGS_FILE");

	/* config value when no env var is set */
	TAP_CHECK(t, cfg_proj_get("tags.file") &&
	    strcmp(cfg_proj_get("tags.file"), "from_config") == 0);

	/* the env var wins over the config */
	setenv("VEDIT_TAGS_FILE", "from_env", 1);
	TAP_CHECK(t, strcmp(cfg_proj_get("tags.file"), "from_env") == 0);

	/* a dotted key maps '.' -> '_' and uppercases: command.c.build */
	setenv("VEDIT_COMMAND_C_BUILD", "make -j", 1);
	TAP_CHECK(t, cfg_proj_get("command.c.build") &&
	    strcmp(cfg_proj_get("command.c.build"), "make -j") == 0);
	unsetenv("VEDIT_COMMAND_C_BUILD");

	/* an empty variable is treated as unset: the config value shows again */
	setenv("VEDIT_TAGS_FILE", "", 1);
	TAP_CHECK(t, strcmp(cfg_proj_get("tags.file"), "from_config") == 0);
	unsetenv("VEDIT_TAGS_FILE");

	/* the override works even with no config loaded at all */
	g_cfg = NULL;
	setenv("VEDIT_CC_FILE", "/tmp/cc.json", 1);
	TAP_CHECK(t, cfg_proj_get("cc.file") &&
	    strcmp(cfg_proj_get("cc.file"), "/tmp/cc.json") == 0);
	unsetenv("VEDIT_CC_FILE");
	TAP_CHECK(t, cfg_proj_get("cc.file") == NULL);	/* neither set */

	g_cfg = old;
	vedit_cfg_free(c);
	unlink(path);
}

static void
t_cfg_color(Test *t)
{
	Color c;

	TAP_CHECK(t, cfg_color("default", &c) && c.type == COLOR_DEFAULT);
	TAP_CHECK(t, cfg_color("250", &c) && c.type == COLOR_INDEXED &&
	    c.index == 250);
	TAP_CHECK(t, cfg_color("#ff8000", &c) && c.type == COLOR_RGB &&
	    c.rgb.r == 0xff && c.rgb.g == 0x80 && c.rgb.b == 0);
	TAP_CHECK(t, cfg_color("blue", &c) && c.type == COLOR_INDEXED &&
	    c.index == 4);
	TAP_CHECK(t, cfg_color("bright-red", &c) && c.type == COLOR_INDEXED &&
	    c.index == 9);
	TAP_CHECK(t, !cfg_color("nope", &c));
	TAP_CHECK(t, !cfg_color("300", &c));
}

static void
t_cfg_theme(Test *t)
{
	static const char *text =
	    "[ui]\n"
	    "scheme = midnight\n"
	    "[theme \"midnight\"]\n"
	    "base = black\n"		/* borderless preset... */
	    "content.fg = 250\n"
	    "bar.bg = 244\n"
	    "guide.fg = 60\n"
	    "borderless = off\n";	/* ...overridden back on */
	char path[256];
	Cfg *c = load_cfg_text(text, path, sizeof(path));
	const Cfg *old = g_cfg;
	const Pal *p;
	Editor e;
	int ti;

	TAP_ASSERT(t, c != NULL);
	g_cfg = c;
	themes_load_cfg(c);
	ti = theme_by_name("midnight");
	TAP_ASSERT(t, ti >= 0);

	editor_init(&e);
	ed_apply_config(&e);
	TAP_CHECK(t, e.scheme == SCHEME_COUNT + ti);	/* ui.scheme resolves */
	p = ed_chrome(&e);
	TAP_CHECK(t, p->content_fg.type == COLOR_INDEXED &&
	    p->content_fg.index == 250);
	TAP_CHECK(t, p->bar_bg.type == COLOR_INDEXED && p->bar_bg.index == 244);
	TAP_CHECK(t, p->guide_fg.type == COLOR_INDEXED && p->guide_fg.index == 60);
	TAP_CHECK(t, p->content_bg.type == COLOR_DEFAULT);	/* from black base */
	TAP_CHECK(t, chrome_right(&e) == CHROME_RIGHT);	/* borderless=off wins */

	g_cfg = old;
	themes_load_cfg(NULL);			/* clear for other tests */
	vedit_cfg_free(c);
	unlink(path);
}

static void
t_jsf_charset(Test *t)
{
	uint8_t set[32];

	TAP_CHECK(t, jsf_charset("*", set) && (set[0] == 0xff));
	TAP_ASSERT(t, jsf_charset("\"a-c\"", set));
	TAP_CHECK(t, (set['a' >> 3] & (1 << ('a' & 7))));
	TAP_CHECK(t, (set['c' >> 3] & (1 << ('c' & 7))));
	TAP_CHECK(t, !(set['d' >> 3] & (1 << ('d' & 7))));
	TAP_ASSERT(t, jsf_charset("\"0-9\\t\"", set));
	TAP_CHECK(t, (set['5' >> 3] & (1 << ('5' & 7))));
	TAP_CHECK(t, (set['\t' >> 3] & (1 << ('\t' & 7))));
}

static int
jsf_class_of(int lang, const char *name)
{
	int k;

	for (k = 0; k < g_user.lang[lang].nclasses; k++)
		if (strcmp(g_user.lang[lang].classname[k], name) == 0)
			return k;
	return -1;
}

static void
t_jsf_highlight(Test *t)
{
	static const char *text =
	    "[language \"mini\"]\n"
	    "[color \"mini\"]\n"
	    "  kw  = yellow\n"
	    "  num = cyan\n"
	    "[words \"mini.w\"]\n"
	    "  list = if while\n"
	    "[state \"mini.idle\"]\n"
	    "  color = text\n"
	    "  rule = \"0-9\" num recolor\n"
	    "  rule = \"a-z\" word buffer\n"
	    "  rule = * idle\n"
	    "[state \"mini.num\"]\n"
	    "  color = num\n"
	    "  rule = \"0-9\" num\n"
	    "  rule = * idle noeat\n"
	    "[state \"mini.word\"]\n"
	    "  color = text\n"
	    "  rule = \"a-z\" word\n"
	    "  rule = * idle noeat kw=mini.w:kw\n";
	char path[256];
	Cfg *c = load_cfg_text(text, path, sizeof(path));
	const Cfg *old = g_cfg;
	const Syntax *sy;
	const char *line = "if 42x";
	uint16_t out[16];
	int lang, kw, num, txt;

	TAP_ASSERT(t, c != NULL);
	g_cfg = c;
	syntax_load_cfg(&g_user, c);
	lang = jsf_find(&g_user, "mini");
	TAP_ASSERT(t, lang >= 0);
	kw = jsf_class_of(lang, "kw");
	num = jsf_class_of(lang, "num");
	txt = jsf_class_of(lang, "text");
	TAP_ASSERT(t, kw > 0 && num > 0 && txt >= 0);

	sy = syn_for_ext("mini");		/* resolves to the FSM language */
	TAP_ASSERT(t, sy && sy->fsm);
	memset(out, 0xee, sizeof(out));
	syn_line(sy, sy->start, line, strlen(line), out);

	/* "if 42x" -> keyword, keyword, text, num, num, text */
	TAP_CHECKF(t, out[0] == kw && out[1] == kw, "kw [%d %d]", out[0], out[1]);
	TAP_CHECK(t, out[2] == txt);
	TAP_CHECKF(t, out[3] == num && out[4] == num, "num [%d %d]",
	    out[3], out[4]);
	TAP_CHECK(t, out[5] == txt);

	g_cfg = old;
	syntax_load_cfg(&g_user, NULL);			/* clear registry for other tests */
	vedit_cfg_free(c);
	unlink(path);
}

/* A [color "c"] section with no states of its own recolors the built-in C
 * grammar rather than shadowing it: the state machine is inherited (so
 * highlighting still works) while the named colors take the user's values. */
static void
t_jsf_color_only(Test *t)
{
	static const char *text =
	    "[color \"c\"]\n"
	    "  keyword = 208\n"
	    "  type    = 55 bold\n";
	char path[256];
	Cfg *c;
	const Cfg *old = g_cfg;
	int lang, kw, ty;

	syntax_load_defaults();			/* g_def must hold the C grammar */
	c = load_cfg_text(text, path, sizeof(path));
	TAP_ASSERT(t, c != NULL);
	g_cfg = c;
	syntax_load_user(c);			/* the wrapper that folds colors in */

	lang = jsf_find(&g_user, "c");
	TAP_ASSERT(t, lang >= 0);
	/* the cloned state machine came across, so highlighting is not broken */
	TAP_CHECKF(t, g_user.lang[lang].nstates > 0,
	    "c inherited states: %d", g_user.lang[lang].nstates);

	kw = jsf_class_of(lang, "keyword");
	ty = jsf_class_of(lang, "type");
	TAP_ASSERT(t, kw > 0 && ty > 0);
	TAP_CHECKF(t, g_user.lang[lang].fg[kw].type == COLOR_INDEXED &&
	    g_user.lang[lang].fg[kw].index == 208, "keyword recolored");
	TAP_CHECKF(t, g_user.lang[lang].fg[ty].type == COLOR_INDEXED &&
	    g_user.lang[lang].fg[ty].index == 55 &&
	    (g_user.lang[lang].attr[ty] & ATTR_BOLD), "type recolored bold");

	/* the resolver still finds a usable grammar */
	TAP_CHECK(t, syn_for_ext("c") != NULL);

	g_cfg = old;
	syntax_load_cfg(&g_user, NULL);		/* clear for other tests */
	vedit_cfg_free(c);
	unlink(path);

	/* a color-only section for a language with no built-in to inherit from
	 * stays stateless, so it must not shadow: the resolver finds nothing
	 * rather than an empty grammar that would highlight nothing. */
	{
		static const char *orphan =
		    "[color \"nosuchlang\"]\n"
		    "  keyword = 160\n";
		char p2[256];
		Cfg *c2 = load_cfg_text(orphan, p2, sizeof(p2));

		TAP_ASSERT(t, c2 != NULL);
		g_cfg = c2;
		syntax_load_user(c2);
		TAP_CHECK(t, jsf_find(&g_user, "nosuchlang") >= 0);	/* loaded */
		TAP_CHECK(t, syn_for_ext("nosuchlang") == NULL);	/* not shadowing */
		g_cfg = old;
		syntax_load_cfg(&g_user, NULL);
		vedit_cfg_free(c2);
		unlink(p2);
	}
}

/* A user grammar can embed one by name with a mid-line end string, matched
 * without regard to case; the outer grammar resumes on the end string with
 * its own rules, and the region carries across lines until it is seen. */
static void
t_jsf_embed(Test *t)
{
	static const char *text =
	    "[language \"mini\"]\n"
	    "[color \"mini\"]\n"
	    "  tag = red\n"
	    "[state \"mini.idle\"]\n"
	    "  color = text\n"
	    "  rule = \"<\" tag recolor\n"
	    "  rule = * idle\n"
	    "[state \"mini.tag\"]\n"
	    "  color = tag\n"
	    "  embed = c\n"
	    "  end = </c>\n"
	    "  endcase = off\n"
	    "  rule = \">\" idle\n"
	    "  rule = * tag\n";
	char path[256];
	Cfg *cfg = load_cfg_text(text, path, sizeof(path));
	const Cfg *old = g_cfg;
	const Syntax *sy, *c;
	uint16_t out[32];
	uint32_t st;
	int lang, tag, txt, gid, type;

	TAP_ASSERT(t, cfg != NULL);
	g_cfg = cfg;
	syntax_load_cfg(&g_user, cfg);
	lang = jsf_find(&g_user, "mini");
	TAP_ASSERT(t, lang >= 0);
	tag = jsf_class_of(lang, "tag");
	txt = jsf_class_of(lang, "text");
	sy = syn_for_ext("mini");
	c = syn_for_ext("c");
	TAP_ASSERT(t, sy && sy->fsm && c && c->fsm && tag > 0);
	gid = syn_gid(c);
	type = fsm_class(c->fsm, "type");

	/* "a<int</C>b": '<' enters tag, which embeds C from the next byte */
	st = syn_line(sy, sy->start, "a<int</C>b", 10, out);
	TAP_CHECKF(t, out[0] == txt && out[1] == tag, "lead [%#x %#x]",
	    out[0], out[1]);
	TAP_CHECKF(t, out[2] == ((gid << 8) | type) && out[4] == out[2],
	    "embedded int [%#x %#x]", out[2], out[4]);
	TAP_CHECKF(t, out[5] == tag && out[8] == tag, "end string [%#x %#x]",
	    out[5], out[8]);
	TAP_CHECKF(t, out[9] == txt, "after -> %#x", out[9]);
	TAP_CHECK(t, st == SYN_PACK(sy->start, 0, 0));

	/* no end on the line: the region carries, and ends on a later line */
	st = syn_line(sy, sy->start, "<int", 4, out);
	TAP_CHECKF(t, SYN_GID(st) == gid, "carry gid %d", SYN_GID(st));
	st = syn_line(sy, st, "char</c>z", 9, out);
	TAP_CHECKF(t, out[0] == ((gid << 8) | type), "line 2 char -> %#x", out[0]);
	TAP_CHECKF(t, out[4] == tag && out[8] == txt, "line 2 tail [%#x %#x]",
	    out[4], out[8]);
	TAP_CHECK(t, st == SYN_PACK(sy->start, 0, 0));

	g_cfg = old;
	syntax_load_cfg(&g_user, NULL);
	vedit_cfg_free(cfg);
	unlink(path);
}


static void
t_jsf_linecomment(Test *t)
{
	static const char *text =
	    "[color \"lc\"]\n"
	    "  kw  = yellow\n"
	    "  com = green\n"
	    "[words \"lc.w\"]\n"
	    "  list = if\n"
	    "[state \"lc.idle\"]\n"
	    "  color = text\n"
	    "  rule = \"/\" slash\n"
	    "  rule = \"a-z\" word buffer\n"
	    "  rule = * idle\n"
	    "[state \"lc.slash\"]\n"
	    "  color = text\n"
	    "  rule = \"/\" com recolor=2\n"
	    "  rule = * idle noeat\n"
	    "[state \"lc.com\"]\n"
	    "  color = com\n"
	    "  rule = \"\\n\" idle\n"
	    "  rule = * com\n"
	    "[state \"lc.word\"]\n"
	    "  color = text\n"
	    "  rule = \"a-z\" word\n"
	    "  rule = * idle noeat kw=lc.w:kw\n";
	char path[256];
	Cfg *c = load_cfg_text(text, path, sizeof(path));
	const Cfg *old = g_cfg;
	const Syntax *sy;
	uint16_t out[32];
	uint16_t carry;
	int lang, kw, com;

	TAP_ASSERT(t, c != NULL);
	g_cfg = c;
	syntax_load_cfg(&g_user, c);
	lang = jsf_find(&g_user, "lc");
	TAP_ASSERT(t, lang >= 0);
	kw = jsf_class_of(lang, "kw");
	com = jsf_class_of(lang, "com");
	sy = syn_for_ext("lc");
	TAP_ASSERT(t, sy && sy->fsm);

	/* line 1 ends in a line comment; the virtual newline must return the
	 * carry state to idle so the comment does not leak onto line 2 */
	memset(out, 0, sizeof(out));
	carry = syn_line(sy, sy->start, "a // x", 6, out);
	TAP_CHECKF(t, out[3] == com && out[5] == com, "comment [%d %d]",
	    out[3], out[5]);
	TAP_CHECKF(t, carry == sy->start, "carry leaked: %u", carry);

	/* line 2: a bare "if" at end of line matches the keyword via the
	 * end-of-line token flush */
	memset(out, 0, sizeof(out));
	syn_line(sy, carry, "if", 2, out);
	TAP_CHECKF(t, out[0] == kw && out[1] == kw, "eol kw [%d %d]",
	    out[0], out[1]);

	g_cfg = old;
	syntax_load_cfg(&g_user, NULL);
	vedit_cfg_free(c);
	unlink(path);
}

static void
t_jsf_recolormark(Test *t)
{
	/* A "<...>" region whose length is unknown until ">" is seen: mark at
	 * "<", then recolormark repaints the whole span once the end matches. */
	static const char *text =
	    "[color \"rm\"]\n"
	    "  reg = magenta\n"
	    "[state \"rm.idle\"]\n"
	    "  color = text\n"
	    "  rule = \"<\" open mark\n"
	    "  rule = * idle\n"
	    "[state \"rm.open\"]\n"
	    "  color = text\n"
	    "  rule = \">\" close recolormark\n"
	    "  rule = * open\n"
	    "[state \"rm.close\"]\n"
	    "  color = reg\n"
	    "  rule = * idle noeat\n";
	char path[256];
	Cfg *c = load_cfg_text(text, path, sizeof(path));
	const Cfg *old = g_cfg;
	const Syntax *sy;
	const char *line = "a<bcd>e";
	uint16_t out[16];
	int lang, reg, txt;

	TAP_ASSERT(t, c != NULL);
	g_cfg = c;
	syntax_load_cfg(&g_user, c);
	lang = jsf_find(&g_user, "rm");
	TAP_ASSERT(t, lang >= 0);
	reg = jsf_class_of(lang, "reg");
	txt = jsf_class_of(lang, "text");
	TAP_ASSERT(t, reg > 0 && txt >= 0);
	sy = syn_for_ext("rm");
	TAP_ASSERT(t, sy && sy->fsm);

	memset(out, 0xee, sizeof(out));
	syn_line(sy, sy->start, line, strlen(line), out);

	/* "a<bcd>e": the "<bcd" span is repainted reg, ">" and the rest are not */
	TAP_CHECKF(t, out[0] == txt, "pre [%d]", out[0]);
	TAP_CHECKF(t, out[1] == reg && out[2] == reg && out[3] == reg &&
	    out[4] == reg, "region [%d %d %d %d]",
	    out[1], out[2], out[3], out[4]);
	TAP_CHECKF(t, out[5] == txt && out[6] == txt, "post [%d %d]",
	    out[5], out[6]);

	g_cfg = old;
	syntax_load_cfg(&g_user, NULL);
	vedit_cfg_free(c);
	unlink(path);
}

static void
t_jsf_include(Test *t)
{
	/* State "sa" has no rules of its own; it includes "shared", so it
	 * borrows shared's transitions while keeping its own color. */
	static const char *text =
	    "[language \"inc\"]\n"
	    "  start = sa\n"
	    "[color \"inc\"]\n"
	    "  a = red\n"
	    "  b = green\n"
	    "[state \"inc.sa\"]\n"
	    "  color = a\n"
	    "  include = shared\n"
	    "[state \"inc.sb\"]\n"
	    "  color = b\n"
	    "  rule = \"x\" sa\n"
	    "[state \"inc.shared\"]\n"
	    "  color = text\n"
	    "  rule = \"x\" sb\n"
	    "  rule = * shared\n";
	char path[256];
	Cfg *c = load_cfg_text(text, path, sizeof(path));
	const Cfg *old = g_cfg;
	const Syntax *sy;
	uint16_t out[16];
	int lang, ca, cb;

	TAP_ASSERT(t, c != NULL);
	g_cfg = c;
	syntax_load_cfg(&g_user, c);
	lang = jsf_find(&g_user, "inc");
	TAP_ASSERT(t, lang >= 0);
	ca = jsf_class_of(lang, "a");
	cb = jsf_class_of(lang, "b");
	TAP_ASSERT(t, ca > 0 && cb > 0);
	sy = syn_for_ext("inc");
	TAP_ASSERT(t, sy && sy->fsm);

	memset(out, 0xee, sizeof(out));
	syn_line(sy, sy->start, "xy", 2, out);

	/* "x" matches shared's borrowed rule but is colored with sa's own
	 * class, then transitions to sb; "y" falls through sb as sb's color */
	TAP_CHECKF(t, out[0] == ca, "own color on borrowed rule [%d]", out[0]);
	TAP_CHECKF(t, out[1] == cb, "transitioned via borrowed rule [%d]",
	    out[1]);

	g_cfg = old;
	syntax_load_cfg(&g_user, NULL);
	vedit_cfg_free(c);
	unlink(path);
}

static void
t_replace(Test *t)
{
	Editor e;
	size_t y, x, my, mx, mlen, count, len;
	const char *s;
	rx_t *re;

	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);

	/* two lines, three occurrences of "foo" */
	text_insert(e.t, 0, 0, "foo foo", 7);
	lines_insert_at(e.t, 1, "x foo y", 7);

	/* replace-all driven by the same primitives the interactive loop uses */
	re = rx_compile("foo", 0, NULL);
	TAP_ASSERT(t, re != NULL);
	y = x = count = 0;
	while (replace_next(&e, re, y, x, &my, &mx, &mlen)) {
		replace_at(&e, my, mx, mlen, "BARS", 4);
		count++;
		y = my;
		x = mx + 4;
	}
	rx_free(re);
	TAP_CHECKF(t, count == 3, "count %zu", count);
	s = text_line(e.t, 0, &len);
	TAP_CHECKF(t, len == 9 && memcmp(s, "BARS BARS", 9) == 0,
	    "grow line 0: '%.*s'", (int)len, s);
	s = text_line(e.t, 1, &len);
	TAP_CHECKF(t, len == 8 && memcmp(s, "x BARS y", 8) == 0,
	    "grow line 1: '%.*s'", (int)len, s);

	/* an empty replacement deletes the match */
	re = rx_compile("BARS", 0, NULL);
	TAP_ASSERT(t, re != NULL);
	TAP_ASSERT(t, replace_next(&e, re, 1, 0, &my, &mx, &mlen));
	replace_at(&e, my, mx, mlen, "", 0);
	rx_free(re);
	s = text_line(e.t, 1, &len);
	TAP_CHECKF(t, len == 4 && memcmp(s, "x  y", 4) == 0,
	    "delete: '%.*s'", (int)len, s);

	/* no match past the end returns 0 */
	re = rx_compile("zzz", 0, NULL);
	TAP_ASSERT(t, re != NULL);
	TAP_CHECK(t, !replace_next(&e, re, 0, 0, &my, &mx, &mlen));
	rx_free(re);

	text_free(e.t);
}

/* The vendored rx engine, as the editor drives it: a regex match with a
 * variable-width span, and a replacement template with a backreference. */
static void
t_regex_engine(Test *t)
{
	rx_t *re;
	const char *s = "size_t n = 0;";
	rx_match m[3];
	char *out;

	re = rx_compile("([a-z_]+)_t", 0, NULL);
	TAP_ASSERT(t, re != NULL);
	TAP_CHECKF(t, rx_exec(re, s, strlen(s), 0, m, 3) == 1 &&
	    m[0].so == 0 && m[0].eo == 6, "match span %ld..%ld",
	    m[0].so, m[0].eo);
	TAP_CHECKF(t, m[1].so == 0 && m[1].eo == 4, "group1 %ld..%ld",
	    m[1].so, m[1].eo);
	rx_free(re);

	/* backreference and the whole-match & in a replacement template */
	re = rx_compile("(\\w+)@(\\w+)", 0, NULL);
	TAP_ASSERT(t, re != NULL);
	out = rx_replace(re, "user@host", 9, "\\2.\\1", 0);
	TAP_ASSERT(t, out != NULL);
	TAP_CHECKF(t, strcmp(out, "host.user") == 0, "swap: '%s'", out);
	free(out);
	rx_free(re);
}

/* Base64 encoder used for the OSC 52 terminal clipboard, against the RFC 4648
 * test vectors (padding and all). */
static void
t_base64(Test *t)
{
	static const struct { const char *in; const char *out; } v[] = {
		{ "", "" },
		{ "f", "Zg==" },
		{ "fo", "Zm8=" },
		{ "foo", "Zm9v" },
		{ "foob", "Zm9vYg==" },
		{ "fooba", "Zm9vYmE=" },
		{ "foobar", "Zm9vYmFy" },
	};
	size_t k;

	for (k = 0; k < sizeof(v) / sizeof(v[0]); k++) {
		char buf[16];
		size_t n = b64_encode((const unsigned char *)v[k].in,
		    strlen(v[k].in), buf);

		TAP_CHECKF(t, n == strlen(v[k].out) &&
		    strcmp(buf, v[k].out) == 0, "b64('%s') = '%s' (want '%s')",
		    v[k].in, buf, v[k].out);
	}
}

/* Write raw bytes to a fresh temp file, returning its path in `path`. */
static int
write_tmp(const char *bytes, size_t n, char *path, size_t pathsz)
{
	int fd;
	FILE *f;

	snprintf(path, pathsz, "/tmp/vedit_eolXXXXXX");
	fd = mkstemp(path);
	if (fd < 0)
		return -1;
	f = fdopen(fd, "wb");
	if (!f) {
		close(fd);
		return -1;
	}
	if (n)
		fwrite(bytes, 1, n, f);
	fclose(f);
	return 0;
}

/* Read a whole file into buf; returns the byte count, or -1. */
static long
read_file(const char *path, char *buf, size_t cap)
{
	FILE *f = fopen(path, "rb");
	size_t n;

	if (!f)
		return -1;
	n = fread(buf, 1, cap, f);
	fclose(f);
	return (long)n;
}

/* Line-ending detection on load and emission on save, for LF, CRLF, and NUL. */
static void
t_eol(Test *t)
{
	char path[64], buf[32];
	Text *tx;
	size_t l0 = 0, l1 = 0;
	const char *s0, *s1;

	/* CRLF is detected and the trailing CR is stripped from each line */
	TAP_ASSERT(t, write_tmp("a\r\nbb\r\n", 7, path, sizeof(path)) == 0);
	tx = text_new();
	TAP_ASSERT(t, tx != NULL && text_load(tx, path) == OK);
	TAP_CHECKF(t, text_eol(tx) == EOL_CRLF, "eol %d", text_eol(tx));
	TAP_CHECKF(t, text_lines(tx) == 2, "lines %zu", text_lines(tx));
	s0 = text_line(tx, 0, &l0);
	s1 = text_line(tx, 1, &l1);
	TAP_CHECKF(t, l0 == 1 && s0[0] == 'a', "line0 len %zu", l0);
	TAP_CHECKF(t, l1 == 2 && s1[0] == 'b', "line1 len %zu", l1);
	TAP_CHECK(t, text_final_newline(tx));
	remove(path);
	text_free(tx);

	/* a NUL byte marks NUL-separated records */
	TAP_ASSERT(t, write_tmp("x\0yz\0", 5, path, sizeof(path)) == 0);
	tx = text_new();
	TAP_ASSERT(t, tx != NULL && text_load(tx, path) == OK);
	TAP_CHECKF(t, text_eol(tx) == EOL_NUL, "eol %d", text_eol(tx));
	TAP_CHECKF(t, text_lines(tx) == 2, "lines %zu", text_lines(tx));
	remove(path);
	text_free(tx);

	/* plain LF, no trailing terminator */
	TAP_ASSERT(t, write_tmp("one\ntwo", 7, path, sizeof(path)) == 0);
	tx = text_new();
	TAP_ASSERT(t, tx != NULL && text_load(tx, path) == OK);
	TAP_CHECK(t, text_eol(tx) == EOL_LF);
	TAP_CHECKF(t, text_lines(tx) == 2, "lines %zu", text_lines(tx));
	TAP_CHECK(t, !text_final_newline(tx));

	/* set CRLF and save: the content keeps no trailing terminator */
	text_set_eol(tx, EOL_CRLF);
	TAP_CHECK(t, text_dirty(tx));		/* the change dirtied the buffer */
	TAP_ASSERT(t, text_save(tx, path) == OK);
	TAP_CHECKF(t, read_file(path, buf, sizeof(buf)) == 8 &&
	    memcmp(buf, "one\r\ntwo", 8) == 0, "crlf save");

	/* set NUL and save */
	text_set_eol(tx, EOL_NUL);
	TAP_ASSERT(t, text_save(tx, path) == OK);
	TAP_CHECKF(t, read_file(path, buf, sizeof(buf)) == 7 &&
	    memcmp(buf, "one\0two", 7) == 0, "nul save");

	remove(path);
	text_free(tx);
}

/* Compare line y of e->t against a NUL-terminated expected string. */
static int
line_is(Editor *e, size_t y, const char *want)
{
	size_t len = 0;
	const char *s = text_line(e->t, y, &len);

	return s && len == strlen(want) && memcmp(s, want, len) == 0;
}

/* The Tab key and auto-indent: literal tabs vs spaces, and copying indent. */
static void
t_indent(Test *t)
{
	Editor e;

	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);

	/* Tab with expandtab off inserts a literal tab */
	e.expand_tabs = 0;
	e.cy = e.cx = 0;
	ed_indent_tab(&e);
	TAP_CHECK(t, line_is(&e, 0, "\t"));

	/* Tab with expandtab on fills spaces to the next 8-column stop. The line
	 * already holds one tab (8 columns), so this adds a full 8 spaces. */
	e.expand_tabs = 1;
	ed_indent_tab(&e);
	TAP_CHECK(t, line_is(&e, 0, "\t        "));

	/* a tab three columns in adds five spaces to reach column 8 */
	text_free(e.t);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "abc", 3);
	e.cy = 0;
	e.cx = 3;
	e.expand_tabs = 1;
	ed_indent_tab(&e);
	TAP_CHECK(t, line_is(&e, 0, "abc     "));	/* abc + 5 spaces */

	/* auto-indent copies the leading whitespace onto the new line */
	text_free(e.t);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "\t\tcode", 6);
	e.auto_indent = 1;
	e.cy = 0;
	e.cx = text_line_len(e.t, 0);		/* end of line */
	ed_newline_indent(&e);
	TAP_CHECK(t, text_lines(e.t) == 2);
	TAP_CHECK(t, line_is(&e, 1, "\t\t"));
	TAP_CHECKF(t, e.cy == 1 && e.cx == 2, "cursor %zu,%zu", e.cy, e.cx);

	/* with auto-indent off the new line starts empty */
	text_free(e.t);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "\t\tcode", 6);
	e.auto_indent = 0;
	e.cy = 0;
	e.cx = text_line_len(e.t, 0);
	ed_newline_indent(&e);
	TAP_CHECK(t, line_is(&e, 1, ""));

	text_free(e.t);
}

/* Convert tabs to spaces and indentation back to tabs. */
static void
t_retab(Test *t)
{
	Editor e;

	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);

	/* a leading tab expands to eight spaces; a tab after content fills to the
	 * next stop (here "ab" + a tab -> "ab" + six spaces) */
	text_insert(e.t, 0, 0, "\tab\tc", 5);
	TAP_CHECK(t, ed_retab_range(&e, 0, 0, 1) == 1);
	TAP_CHECK(t, line_is(&e, 0, "        ab      c"));	/* 8 + ab + 6 + c */

	/* convert indentation back to tabs: eight leading spaces -> one tab, and
	 * spaces inside the line are left alone */
	text_free(e.t);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "        ab c", 12);
	TAP_CHECK(t, ed_retab_range(&e, 0, 0, 0) == 1);
	TAP_CHECK(t, line_is(&e, 0, "\tab c"));

	/* ten leading spaces -> one tab plus two spaces (8 + 2) */
	text_free(e.t);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "          x", 11);
	TAP_CHECK(t, ed_retab_range(&e, 0, 0, 0) == 1);
	TAP_CHECK(t, line_is(&e, 0, "\t  x"));

	text_free(e.t);
}

/* Parse an Exuberant/Universal ctags "tags" file: pseudo-tags skipped, a
 * pattern address unescaped and de-anchored, a numeric address, and kinds. */
static void
t_tags(Test *t)
{
	char dir[] = "/tmp/vedit_tagsXXXXXX";
	char tagspath[PATH_MAX], target[PATH_MAX];
	Tagdb db;
	FILE *f;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(tagspath, sizeof(tagspath), "%s/tags", dir);
	f = fopen(tagspath, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("!_TAG_FILE_FORMAT\t2\t//\n", f);		/* pseudo-tag: skipped */
	fputs("sock_open\tnet/sock.c\t/^int sock_open(void)$/;\"\tf\n", f);
	fputs("MAX\tnet/sock.c\t12;\"\td\n", f);		/* numeric address */
	fputs("Conn\tnet/sock.c\t/^struct Conn {/;\"\tkind:s\n", f);
	fclose(f);

	memset(&db, 0, sizeof(db));
	TAP_ASSERT(t, tags_load(&db, tagspath) == 0);
	TAP_CHECKF(t, db.n == 3, "entries %d", db.n);
	if (db.n >= 3) {
		TAP_CHECK(t, strcmp(db.ent[0].name, "sock_open") == 0 &&
		    db.ent[0].kind == 'f' && db.ent[0].line == 0 &&
		    strcmp(db.ent[0].pattern, "int sock_open(void)") == 0);
		TAP_CHECK(t, strcmp(db.ent[1].name, "MAX") == 0 &&
		    db.ent[1].kind == 'd' && db.ent[1].line == 12);
		TAP_CHECK(t, strcmp(db.ent[2].name, "Conn") == 0 &&
		    db.ent[2].kind == 's' &&
		    strcmp(db.ent[2].pattern, "struct Conn {") == 0);
	}
	/* a relative tagfile resolves against the tags file's directory */
	tag_resolve(&db, db.ent[0].file_idx, target, sizeof(target));
	TAP_CHECKF(t, strncmp(target, dir, strlen(dir)) == 0 &&
	    strcmp(target + strlen(target) - 10, "net/sock.c") == 0,
	    "resolved '%s'", target);

	tagdb_free(&db);
	unlink(tagspath);
	rmdir(dir);
}

/* ex command names resolve by the vi abbreviation rule: any prefix of the full
 * name at least `min` long, with the standard minimums not colliding. */
static void
t_ex_abbrev(Test *t)
{
	static const struct { const char *w; int id; } v[] = {
		{ "s", EX_SUBST }, { "su", EX_SUBST }, { "substitute", EX_SUBST },
		{ "se", EX_SET }, { "set", EX_SET },
		{ "sy", EX_SYNTAX }, { "syntax", EX_SYNTAX },
		{ "e", EX_EDIT }, { "ed", EX_EDIT }, { "edit", EX_EDIT },
		{ "en", EX_NONE }, { "ene", EX_ENEW }, { "enew", EX_ENEW },
		{ "w", EX_WRITE }, { "write", EX_WRITE },
		{ "wq", EX_WQ }, { "wqa", EX_WQALL }, { "wqall", EX_WQALL },
		{ "x", EX_XIT }, { "ex", EX_XIT }, { "exit", EX_XIT },
		{ "xa", EX_WQALL }, { "xall", EX_WQALL },
		{ "q", EX_QUIT }, { "quit", EX_QUIT },
		{ "qa", EX_QALL }, { "qall", EX_QALL }, { "quitall", EX_QALL },
		{ "cq", EX_CQUIT }, { "cquit", EX_CQUIT },
		{ "d", EX_DELETE }, { "delete", EX_DELETE },
		{ "y", EX_YANK }, { "g", EX_GLOBAL }, { "v", EX_VGLOBAL },
		{ "r", EX_READ }, { "re", EX_READ }, { "read", EX_READ },
		{ "ret", EX_RETAB }, { "retab", EX_RETAB },
		{ "rel", EX_RELOAD }, { "reload", EX_RELOAD },
		{ "b", EX_BUFFER }, { "bu", EX_BUFFER }, { "buffer", EX_BUFFER },
		{ "buffers", EX_LS }, { "ls", EX_LS }, { "files", EX_LS },
		{ "bn", EX_BNEXT }, { "bp", EX_BPREV }, { "bN", EX_BPREV },
		{ "bd", EX_BDELETE },
		{ "ta", EX_TAG }, { "tag", EX_TAG },
		{ "po", EX_POP }, { "pop", EX_POP },
		{ "dr", EX_DRAW }, { "draw", EX_DRAW },
		{ "zzz", EX_NONE }, { "", EX_NONE },
	};
	size_t k;

	for (k = 0; k < sizeof(v) / sizeof(v[0]); k++)
		TAP_CHECKF(t, ex_lookup(v[k].w) == v[k].id,
		    "lookup '%s' = %d (want %d)", v[k].w, ex_lookup(v[k].w),
		    v[k].id);
}

/* A substitute works spelled short (:s) or in full (:substitute), proving the
 * delimiter is read from after the command word, not a fixed offset. */
static void
t_ex_subst(Test *t)
{
	Editor e;
	char cmd[64];

	editor_init(&e);
	e.rows = 24;
	e.cols = 80;
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "foo foo", 7);
	e.cy = e.cx = 0;

	snprintf(cmd, sizeof(cmd), "s/foo/bar/");
	vi_ex_exec(&e, cmd);
	TAP_CHECK(t, line_is(&e, 0, "bar foo"));

	snprintf(cmd, sizeof(cmd), "%%substitute/foo/baz/g");
	vi_ex_exec(&e, cmd);
	TAP_CHECK(t, line_is(&e, 0, "bar baz"));

	text_free(e.t);
}

/* The lexical path normalizer: ".", "..", and duplicate slashes. */
static void
t_path_normalize(Test *t)
{
	char out[PATH_MAX];

	TAP_CHECK(t, path_normalize("inc/../bar.h", out, sizeof(out)) == 0 &&
	    strcmp(out, "bar.h") == 0);
	TAP_CHECK(t, path_normalize("a//b///c", out, sizeof(out)) == 0 &&
	    strcmp(out, "a/b/c") == 0);
	TAP_CHECK(t, path_normalize("./a/./b", out, sizeof(out)) == 0 &&
	    strcmp(out, "a/b") == 0);
	TAP_CHECK(t, path_normalize("a/b/../../c", out, sizeof(out)) == 0 &&
	    strcmp(out, "c") == 0);
	TAP_CHECK(t, path_normalize("/a/../b", out, sizeof(out)) == 0 &&
	    strcmp(out, "/b") == 0);
	TAP_CHECK(t, path_normalize("/a/../..", out, sizeof(out)) == 0 &&
	    strcmp(out, "/") == 0);	/* ".." cannot climb above root */
	TAP_CHECK(t, path_normalize("../x", out, sizeof(out)) == 0 &&
	    strcmp(out, "../x") == 0);	/* relative ".." is kept */
	TAP_CHECK(t, path_normalize("a/../../x", out, sizeof(out)) == 0 &&
	    strcmp(out, "../x") == 0);
	TAP_CHECK(t, path_normalize(".", out, sizeof(out)) == 0 &&
	    strcmp(out, ".") == 0);
	TAP_CHECK(t, path_normalize("a/b/", out, sizeof(out)) == 0 &&
	    strcmp(out, "a/b") == 0);	/* trailing slash dropped */
	TAP_CHECK(t, path_normalize("/", out, sizeof(out)) == 0 &&
	    strcmp(out, "/") == 0);
}

/* The #include target parser: "name" / <name>, spaces, and non-matches. */
static void
t_include_target(Test *t)
{
	char out[PATH_MAX];
	int angle;

	TAP_CHECK(t, include_target("#include \"foo.h\"", 16, out,
	    sizeof(out), &angle) == 5 && angle == 0 &&
	    strcmp(out, "foo.h") == 0);
	TAP_CHECK(t, include_target("#include <a/b.h>", 16, out,
	    sizeof(out), &angle) == 5 && angle == 1 &&
	    strcmp(out, "a/b.h") == 0);
	TAP_CHECK(t, include_target("   #  include   \"x.h\"", 21, out,
	    sizeof(out), &angle) == 3 && strcmp(out, "x.h") == 0);
	TAP_CHECK(t, include_target("int x;", 6, out, sizeof(out),
	    &angle) == 0);
	TAP_CHECK(t, include_target("#include foo", 12, out, sizeof(out),
	    &angle) == 0);
	TAP_CHECK(t, include_target("#include \"bad", 13, out, sizeof(out),
	    &angle) == 0);
}

/* The shell-style splitter for a "command" string: quotes and escapes. */
static void
t_cc_split(Test *t)
{
	char cmd[] = "cc -I /a \"b c\" -DX=\\\"y\\\" foo.c";
	int argc = 0;
	char **argv = cc_split(cmd, &argc);

	TAP_ASSERT(t, argv != NULL);
	TAP_CHECKF(t, argc == 6, "argc %d", argc);
	TAP_CHECK(t, strcmp(argv[0], "cc") == 0);
	TAP_CHECK(t, strcmp(argv[1], "-I") == 0);
	TAP_CHECK(t, strcmp(argv[2], "/a") == 0);
	TAP_CHECK(t, strcmp(argv[3], "b c") == 0);
	TAP_CHECK(t, strcmp(argv[4], "-DX=\"y\"") == 0);
	TAP_CHECK(t, strcmp(argv[5], "foo.c") == 0);
	free(argv);
}

/* End to end: cc_resolve finds the current file's entry in a temp
 * compile_commands.json and resolves its -I dir relative to directory. */
static void
t_cc_db(Test *t)
{
	char tmpl[] = "/tmp/vedit_ccXXXXXX";
	char *dir = mkdtemp(tmpl);
	char src[PATH_MAX], inc[PATH_MAX], hdr[PATH_MAX];
	char db[PATH_MAX], cfgpath[PATH_MAX], json[1024], cfgtext[PATH_MAX + 32];
	char cand[PATH_MAX];
	Cfg *c;
	Editor e;
	CcIncludes ci;

	TAP_ASSERT(t, dir != NULL);
	snprintf(inc, sizeof(inc), "%s/inc", dir);
	TAP_ASSERT(t, mkdir(inc, 0700) == 0);
	snprintf(src, sizeof(src), "%s/foo.c", dir);
	TAP_ASSERT(t, fclose(fopen(src, "w")) == 0);
	snprintf(hdr, sizeof(hdr), "%s/inc/bar.h", dir);
	TAP_ASSERT(t, fclose(fopen(hdr, "w")) == 0);

	/* An entry with a relative file and a relative -I, plus a decoy. */
	snprintf(json, sizeof(json),
	    "[\n"
	    " { \"directory\": \"%s\", \"file\": \"other.c\",\n"
	    "   \"arguments\": [\"cc\", \"-Iwrong\", \"-c\", \"other.c\"] },\n"
	    " { \"directory\": \"%s\", \"file\": \"foo.c\",\n"
	    "   \"arguments\": [\"cc\", \"-I\", \"inc\", \"-c\", \"foo.c\"] }\n"
	    "]\n", dir, dir);
	snprintf(db, sizeof(db), "%s/compile_commands.json", dir);
	{
		FILE *f = fopen(db, "w");

		TAP_ASSERT(t, f != NULL);
		fputs(json, f);
		fclose(f);
	}

	snprintf(cfgtext, sizeof(cfgtext), "[cc]\nfile = %s\n", db);
	c = load_cfg_text(cfgtext, cfgpath, sizeof(cfgpath));
	TAP_ASSERT(t, c != NULL);

	memset(&e, 0, sizeof(e));
	e.has_name = 1;
	snprintf(e.path, sizeof(e.path), "%s", src);

	g_cfg = c;
	TAP_CHECK(t, cc_resolve(&e, &ci) == 0);
	TAP_CHECKF(t, ci.found && ci.ninc == 1, "found %d ninc %d",
	    ci.found, ci.ninc);
	/* the resolved -I dir holds bar.h */
	snprintf(cand, sizeof(cand), "%.4000s/bar.h", ci.inc[0]);
	TAP_CHECK(t, access(cand, R_OK) == 0);
	g_cfg = NULL;
	vedit_cfg_free(c);

	unlink(db);
	unlink(hdr);
	unlink(src);
	rmdir(inc);
	rmdir(dir);
	unlink(cfgpath);
}

/* cc_resolve caches one result: rewriting the database with equal-length but
 * different content while holding its mtime fixed is not re-read (the stale
 * result stands), and bumping the mtime invalidates the cache. */
static void
t_cc_cache(Test *t)
{
	char tmpl[] = "/tmp/vedit_cccXXXXXX";
	char *dir = mkdtemp(tmpl);
	char src[PATH_MAX], db[PATH_MAX], cfgpath[PATH_MAX];
	char cfgtext[PATH_MAX + 32], j1[512], j2[512];
	struct stat st0;
	struct utimbuf ut;
	Cfg *c;
	Editor e;
	CcIncludes ci;
	FILE *f;
	size_t n;

	TAP_ASSERT(t, dir != NULL);
	snprintf(src, sizeof(src), "%s/foo.c", dir);
	TAP_ASSERT(t, fclose(fopen(src, "w")) == 0);
	snprintf(db, sizeof(db), "%s/compile_commands.json", dir);

	/* j1 and j2 differ only inc <-> oth, so their byte length is identical. */
	snprintf(j1, sizeof(j1), "[{\"directory\":\"%s\",\"file\":\"foo.c\","
	    "\"arguments\":[\"cc\",\"-Iinc\",\"-c\",\"foo.c\"]}]\n", dir);
	snprintf(j2, sizeof(j2), "[{\"directory\":\"%s\",\"file\":\"foo.c\","
	    "\"arguments\":[\"cc\",\"-Ioth\",\"-c\",\"foo.c\"]}]\n", dir);
	f = fopen(db, "w");
	TAP_ASSERT(t, f != NULL);
	fputs(j1, f);
	fclose(f);

	snprintf(cfgtext, sizeof(cfgtext), "[cc]\nfile = %s\n", db);
	c = load_cfg_text(cfgtext, cfgpath, sizeof(cfgpath));
	TAP_ASSERT(t, c != NULL);
	g_cfg = c;

	memset(&e, 0, sizeof(e));
	e.has_name = 1;
	snprintf(e.path, sizeof(e.path), "%s", src);

	TAP_CHECK(t, cc_resolve(&e, &ci) == 0 && ci.ninc == 1);
	n = strlen(ci.inc[0]);
	TAP_CHECK(t, n >= 4 && strcmp(ci.inc[0] + n - 4, "/inc") == 0);
	TAP_ASSERT(t, stat(db, &st0) == 0);

	/* rewrite with the other dir but restore the mtime: a cache hit */
	f = fopen(db, "w");
	TAP_ASSERT(t, f != NULL);
	fputs(j2, f);
	fclose(f);
	ut.actime = st0.st_atime;
	ut.modtime = st0.st_mtime;
	TAP_ASSERT(t, utime(db, &ut) == 0);
	TAP_CHECK(t, cc_resolve(&e, &ci) == 0 && ci.ninc == 1);
	n = strlen(ci.inc[0]);
	TAP_CHECKF(t, n >= 4 && strcmp(ci.inc[0] + n - 4, "/inc") == 0,
	    "cache hit should keep stale '%s'", ci.inc[0]);

	/* bump the mtime: the cache is now stale and the new content is read */
	ut.modtime = st0.st_mtime + 5;
	TAP_ASSERT(t, utime(db, &ut) == 0);
	TAP_CHECK(t, cc_resolve(&e, &ci) == 0 && ci.ninc == 1);
	n = strlen(ci.inc[0]);
	TAP_CHECKF(t, n >= 4 && strcmp(ci.inc[0] + n - 4, "/oth") == 0,
	    "mtime bump should reparse to '%s'", ci.inc[0]);

	g_cfg = NULL;
	vedit_cfg_free(c);
	unlink(db);
	unlink(src);
	rmdir(dir);
	unlink(cfgpath);
}

#ifndef VEDIT_NO_TOOLS
/* The $(...) substitution the per-language tool commands use. */
static void
t_tool_expand(Test *t)
{
	char *s;

	/* Commands run in the file's directory, so filename/filenoext are the
	 * bare basename; file keeps the full path and dir names the directory. */
	s = tool_expand("gcc -c $(filename) -o $(filenoext).o", "src/main.c");
	TAP_ASSERT(t, s != NULL);
	TAP_CHECKF(t, strcmp(s, "gcc -c main.c -o main.o") == 0,
	    "expand: '%s'", s);
	free(s);

	s = tool_expand("$(file) $(fileext) $(dir)", "src/main.c");
	TAP_ASSERT(t, s != NULL);
	TAP_CHECKF(t, strcmp(s, "src/main.c c src") == 0, "parts: '%s'", s);
	free(s);

	/* no directory: dir is ".", so $(file) gets a leading "./" */
	s = tool_expand("$(file) $(dir)", "note.txt");
	TAP_ASSERT(t, s != NULL);
	TAP_CHECKF(t, strcmp(s, "./note.txt .") == 0, "nodir: '%s'", s);
	free(s);

	/* an unknown $(name) is copied through verbatim */
	s = tool_expand("x $(bogus) y", "a.c");
	TAP_ASSERT(t, s != NULL);
	TAP_CHECKF(t, strcmp(s, "x $(bogus) y") == 0, "unknown: '%s'", s);
	free(s);
}

/* The gcc/clang diagnostic parser that feeds the quickfix list. */
static void
t_tool_parse(Test *t)
{
	Editor e;
	const char *out =
	    "gcc -c main.c\n"
	    "main.c:10:5: error: 'x' undeclared\n"
	    "util.h:3: warning: unused\n"
	    "C:\\src\\foo.c:12:7: error: oops\n"	/* a Windows drive path */
	    "make: *** [all] Error 1\n";

	editor_init(&e);
	sb_append(&e.tool_raw, &e.tool_rawlen, &e.tool_rawcap, out, strlen(out));
	tool_parse_output(&e);

	TAP_CHECKF(t, e.tool_nlines == 5, "lines %d", e.tool_nlines);
	TAP_CHECKF(t, e.tool_nerr == 3, "errors %d", e.tool_nerr);
	if (e.tool_nerr == 3) {
		TAP_CHECKF(t, strcmp(e.tool_errs[0].file, "main.c") == 0 &&
		    e.tool_errs[0].line == 10 && e.tool_errs[0].col == 5 &&
		    e.tool_errs[0].outline == 1, "err0 %s:%zu:%zu@%d",
		    e.tool_errs[0].file, e.tool_errs[0].line,
		    e.tool_errs[0].col, e.tool_errs[0].outline);
		TAP_CHECKF(t, strcmp(e.tool_errs[1].file, "util.h") == 0 &&
		    e.tool_errs[1].line == 3 && e.tool_errs[1].col == 0 &&
		    e.tool_errs[1].outline == 2, "err1 %s:%zu:%zu@%d",
		    e.tool_errs[1].file, e.tool_errs[1].line,
		    e.tool_errs[1].col, e.tool_errs[1].outline);
		TAP_CHECKF(t, strcmp(e.tool_errs[2].file, "C:\\src\\foo.c") == 0 &&
		    e.tool_errs[2].line == 12 && e.tool_errs[2].col == 7 &&
		    e.tool_errs[2].outline == 3, "err2 %s:%zu:%zu@%d",
		    e.tool_errs[2].file, e.tool_errs[2].line,
		    e.tool_errs[2].col, e.tool_errs[2].outline);
	}
	tool_free(&e);
}

/* User error.pattern regexes augment the built-ins and are tried first, so they
 * can parse formats gcc/clang do not. Group 1 = file, 2 = line, 3 = column. */
static void
t_tool_pattern(Test *t)
{
	static const char *cfgtext =
	    "[error]\n"
	    "pattern = ^([^(]+)\\(([0-9]+),([0-9]+)\\): \n"	/* MSVC/TS form */
	    "pattern = File \"([^\"]+)\", line ([0-9]+)\n";	/* no column */
	char cfgpath[256];
	Cfg *c = load_cfg_text(cfgtext, cfgpath, sizeof(cfgpath));
	const Cfg *old = g_cfg;
	Editor e;
	const char *out =
	    "main.c:10:5: error: boom\n"		/* still the built-in */
	    "widget.ts(12,5): error TS2322: bad\n"	/* config, with column */
	    "  File \"app.py\", line 42\n";		/* config, no column */

	TAP_ASSERT(t, c != NULL);
	g_cfg = c;
	editor_init(&e);
	sb_append(&e.tool_raw, &e.tool_rawlen, &e.tool_rawcap, out, strlen(out));
	tool_parse_output(&e);

	TAP_CHECKF(t, e.tool_nerr == 3, "errors %d", e.tool_nerr);
	if (e.tool_nerr == 3) {
		TAP_CHECK(t, strcmp(e.tool_errs[0].file, "main.c") == 0 &&
		    e.tool_errs[0].line == 10 && e.tool_errs[0].col == 5);
		TAP_CHECK(t, strcmp(e.tool_errs[1].file, "widget.ts") == 0 &&
		    e.tool_errs[1].line == 12 && e.tool_errs[1].col == 5);
		TAP_CHECK(t, strcmp(e.tool_errs[2].file, "app.py") == 0 &&
		    e.tool_errs[2].line == 42 && e.tool_errs[2].col == 0);
	}
	tool_free(&e);
	g_cfg = old;
	vedit_cfg_free(c);
	unlink(cfgpath);
}
/* The standalone binary's shell spawner: capture stdout, and the exit status. */
struct capbuf { char data[256]; size_t len; };

static void
cap_emit(void *sink, const char *buf, size_t n)
{
	struct capbuf *c = sink;

	if (c->len + n < sizeof(c->data)) {
		memcpy(c->data + c->len, buf, n);
		c->len += n;
		c->data[c->len] = '\0';
	}
}

static void
t_tool_run(Test *t)
{
	struct capbuf c = { {0}, 0 };
	int rc;

	rc = cli_run_capture(NULL, "printf 'hi:%s\\n' there", ".", cap_emit, &c);
	TAP_CHECKF(t, rc == 0, "printf exit %d", rc);
	TAP_CHECKF(t, strcmp(c.data, "hi:there\n") == 0, "out '%s'", c.data);

	/* the child's directory is the dir argument */
	c.len = 0;
	c.data[0] = '\0';
	rc = cli_run_capture(NULL, "basename \"$(pwd)\"", "/tmp", cap_emit, &c);
	TAP_CHECKF(t, rc == 0 && strcmp(c.data, "tmp\n") == 0, "pwd '%s'", c.data);

	/* a nonzero exit status is reported */
	c.len = 0;
	c.data[0] = '\0';
	rc = cli_run_capture(NULL, "exit 3", ".", cap_emit, &c);
	TAP_CHECKF(t, rc == 3, "exit-status %d", rc);
}

/* tool_strip_ctl drops CSI and OSC sequences and carriage returns. */
static void
t_tool_strip(Test *t)
{
	static const char in[] =
	    "\033[1m\033[Kx.c:1:2:\033[m \033]0;title\007y\r\n\033]2;t\033\\z\033Mq";
	char out[sizeof(in)];
	size_t n = tool_strip_ctl(in, sizeof(in) - 1, out);

	out[n] = '\0';
	TAP_CHECKF(t, strcmp(out, "x.c:1:2: y\nzq") == 0, "got '%s'", out);
	/* a truncated sequence at the end is dropped, not read past */
	n = tool_strip_ctl("ab\033[3", 5, out);
	out[n] = '\0';
	TAP_CHECKF(t, strcmp(out, "ab") == 0, "got '%s'", out);
}

/* Diagnostic severity is read from the word after "file:line:col: ". */
static void
t_tool_sev(Test *t)
{
	TAP_CHECK(t, tool_sev("error: 'x' undeclared") == TSEV_ERROR);
	TAP_CHECK(t, tool_sev("warning: unused") == TSEV_WARN);
	TAP_CHECK(t, tool_sev("note: expanded from") == TSEV_NOTE);
	TAP_CHECK(t, tool_sev("fatal error: no such file") == TSEV_ERROR);
	TAP_CHECK(t, tool_sev("  WARNING: C4244") == TSEV_WARN);	/* ci + ws */
	TAP_CHECK(t, tool_sev("undefined reference to foo") == TSEV_ERROR);
	TAP_CHECK(t, strcmp(tool_sev_name(TSEV_ERROR), "error") == 0);
	TAP_CHECK(t, strcmp(tool_sev_name(TSEV_WARN), "warning") == 0);
	TAP_CHECK(t, strcmp(tool_sev_name(TSEV_NOTE), "note") == 0);
}

/* The count, first-error, and nav-floor helpers over a diagnostics list. */
static void
t_tool_nav(Test *t)
{
	Editor e;
	Toolerr errs[3];
	int ne, nw;

	memset(&e, 0, sizeof(e));
	memset(errs, 0, sizeof(errs));
	errs[0].sev = TSEV_WARN;
	errs[1].sev = TSEV_ERROR;
	errs[2].sev = TSEV_NOTE;
	e.tool_errs = errs;
	e.tool_nerr = 3;

	tool_counts(&e, &ne, &nw);
	TAP_CHECKF(t, ne == 1 && nw == 1, "counts %d/%d", ne, nw);
	TAP_CHECKF(t, tool_first_error(&e) == 1, "first %d",
	    tool_first_error(&e));
	/* an error is present, so stepping floors at errors */
	TAP_CHECK(t, tool_nav_floor(&e) == TSEV_ERROR);

	/* with no errors, the floor drops to warnings */
	errs[1].sev = TSEV_WARN;
	TAP_CHECK(t, tool_first_error(&e) == -1);
	TAP_CHECK(t, tool_nav_floor(&e) == TSEV_WARN);
}
#endif /* VEDIT_NO_TOOLS */

/* Buffer de-duplication identity: the same file reached by a different spelling,
 * a symlink, or a hard link is one file; distinct or not-yet-saved names are not. */
static void
t_buf_same_file(Test *t)
{
	char dir[] = "/tmp/vedit_bufXXXXXX";
	char a[PATH_MAX], b[PATH_MAX], dot[PATH_MAX], sym[PATH_MAX], hard[PATH_MAX];
	FILE *f;

	TAP_ASSERT(t, mkdtemp(dir) != NULL);
	snprintf(a, sizeof(a), "%s/a.c", dir);
	snprintf(b, sizeof(b), "%s/b.c", dir);
	snprintf(dot, sizeof(dot), "%s/./a.c", dir);
	snprintf(sym, sizeof(sym), "%s/link.c", dir);
	snprintf(hard, sizeof(hard), "%s/hard.c", dir);

	f = fopen(a, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("x\n", f);
	fclose(f);
	f = fopen(b, "w");
	TAP_ASSERT(t, f != NULL);
	fputs("y\n", f);
	fclose(f);
	TAP_ASSERT(t, symlink(a, sym) == 0);
	TAP_ASSERT(t, link(a, hard) == 0);

	/* identical strings match without needing the disk */
	TAP_CHECK(t, buf_same_file(a, a) == 1);
	TAP_CHECK(t, buf_same_file("/no/such/x", "/no/such/x") == 1);

	/* different spellings of one file match by device + inode */
	TAP_CHECK(t, buf_same_file(a, dot) == 1);	/* a "./" detour */
	TAP_CHECK(t, buf_same_file(a, sym) == 1);	/* a symlink */
	TAP_CHECK(t, buf_same_file(a, hard) == 1);	/* a hard link */

	/* distinct files, or names not on disk, do not match */
	TAP_CHECK(t, buf_same_file(a, b) == 0);
	TAP_CHECK(t, buf_same_file(a, "/no/such/y") == 0);
	TAP_CHECK(t, buf_same_file("/no/such/x", "/no/such/y") == 0);

	unlink(hard);
	unlink(sym);
	unlink(b);
	unlink(a);
	rmdir(dir);
}

/* Switching buffers clears the outgoing buffer's transient status message, so a
 * message like a terminal's "Ctrl-W q to close" does not linger after the move.
 * buf_load is the single mirror point, so this also covers closing a buffer. */
static void
t_buf_switch_clears_status(Test *t)
{
	Editor e;
	Buf bufs[2];

	editor_init(&e);
	memset(bufs, 0, sizeof(bufs));
	e.bufs = bufs;
	e.nbuf = 2;
	e.cur = 0;
	e.swap_enabled = 0;

	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	bufs[0].t = e.t;
	bufs[1].t = text_new();
	TAP_ASSERT(t, bufs[1].t != NULL);

	set_status(&e, "stale message");
	TAP_CHECK(t, e.status[0] != '\0');

	buf_switch(&e, 1);
	TAP_CHECKF(t, e.status[0] == '\0', "status not cleared: %s", e.status);

	text_free(bufs[0].t);
	text_free(bufs[1].t);
}

static void
t_bufpick(Test *t)
{
	Editor e;
	Buf bufs[2];
	Bufpick bp;
	const char *l0, *l1;

	editor_init(&e);
	memset(bufs, 0, sizeof(bufs));
	e.bufs = bufs;
	e.nbuf = 2;
	e.cur = 0;

	/* buffer 0: active, named, edited (so dirty) */
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "hello", 5);
	e.has_name = 1;
	snprintf(e.path, sizeof(e.path), "/tmp/alpha.c");
	bufs[0].t = e.t;
	bufs[0].has_name = 1;
	snprintf(bufs[0].path, sizeof(bufs[0].path), "/tmp/alpha.c");

	/* buffer 1: parked, unnamed, untouched */
	bufs[1].t = text_new();
	TAP_ASSERT(t, bufs[1].t != NULL);
	bufs[1].has_name = 0;

	memset(&bp, 0, sizeof(bp));
	bp.e = &e;

	TAP_CHECK(t, bufpick_count(&bp) == 2);

	l0 = bufpick_label(&bp, 0);
	TAP_CHECKF(t, strstr(l0, "alpha.c") && strstr(l0, "*") &&
	    strstr(l0, "[+]"), "active label: %s", l0);

	l1 = bufpick_label(&bp, 1);
	TAP_CHECKF(t, strstr(l1, "[No Name]") && !strstr(l1, "*") &&
	    !strstr(l1, "[+]"), "parked label: %s", l1);

	/* choosing a valid row reports it; an out-of-range row stays open */
	bp.chosen = -1;
	TAP_CHECK(t, bufpick_choose(&bp, 1) == PICK_DONE && bp.chosen == 1);
	TAP_CHECK(t, bufpick_choose(&bp, 9) == PICK_STAY);

	text_free(bufs[0].t);
	text_free(bufs[1].t);
}

static char
classify(const char *s, char *name, size_t namesz)
{
	name[0] = '\0';
	return sym_classify(s, strlen(s), name, namesz);
}

static void
t_sym_classify(Test *t)
{
	char nm[80];

	/* functions: BSD split style (name at column 0) and same-line style */
	TAP_CHECKF(t, classify("jsf_line(const Jsf *j,", nm, sizeof(nm)) == 'f'
	    && strcmp(nm, "jsf_line") == 0, "bsd func: '%s'", nm);
	TAP_CHECKF(t, classify("int main(int argc, char **argv)", nm,
	    sizeof(nm)) == 'f' && strcmp(nm, "main") == 0, "inline func: '%s'",
	    nm);
	TAP_CHECKF(t, classify("foo() {", nm, sizeof(nm)) == 'f' &&
	    strcmp(nm, "foo") == 0, "shell/paren func: '%s'", nm);

	/* not functions */
	TAP_CHECK(t, classify("static int", nm, sizeof(nm)) == 0);
	TAP_CHECK(t, classify("int foo(void);", nm, sizeof(nm)) == 0);
	TAP_CHECK(t, classify("\tbar(void)", nm, sizeof(nm)) == 0);
	TAP_CHECK(t, classify("if (x) {", nm, sizeof(nm)) == 0);
	TAP_CHECK(t, classify("while (y)", nm, sizeof(nm)) == 0);

	/* macros */
	TAP_CHECKF(t, classify("#define MAX 10", nm, sizeof(nm)) == 'd' &&
	    strcmp(nm, "MAX") == 0, "define: '%s'", nm);
	TAP_CHECKF(t, classify("#  define FOO(x) (x)", nm, sizeof(nm)) == 'd' &&
	    strcmp(nm, "FOO") == 0, "define spaced: '%s'", nm);
	TAP_CHECK(t, classify("#ifndef GUARD_H", nm, sizeof(nm)) == 0);

	/* aggregates and typedef aliases */
	TAP_CHECKF(t, classify("typedef struct jsf_rule {", nm, sizeof(nm))
	    == 's' && strcmp(nm, "jsf_rule") == 0, "typedef struct: '%s'", nm);
	TAP_CHECKF(t, classify("struct point {", nm, sizeof(nm)) == 's' &&
	    strcmp(nm, "point") == 0, "struct: '%s'", nm);
	TAP_CHECK(t, classify("struct fwd;", nm, sizeof(nm)) == 0);
	TAP_CHECKF(t, classify("enum req {", nm, sizeof(nm)) == 's' &&
	    strcmp(nm, "req") == 0, "enum: '%s'", nm);
	TAP_CHECKF(t, classify("class Widget : public Base {", nm, sizeof(nm))
	    == 'c' && strcmp(nm, "Widget") == 0, "class: '%s'", nm);
	TAP_CHECKF(t, classify("} Jsfrule;", nm, sizeof(nm)) == 't' &&
	    strcmp(nm, "Jsfrule") == 0, "alias: '%s'", nm);
	TAP_CHECK(t, classify("};", nm, sizeof(nm)) == 0);
}

static void
t_symscan(Test *t)
{
	Editor e;
	Sympick sp;

	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "#define N 3", 11);
	lines_insert_at(e.t, 1, "struct point {", 14);
	lines_insert_at(e.t, 2, "\tint x;", 7);
	lines_insert_at(e.t, 3, "};", 2);
	lines_insert_at(e.t, 4, "int add(int a, int b)", 21);
	lines_insert_at(e.t, 5, "{", 1);

	memset(&sp, 0, sizeof(sp));
	sp.e = &e;
	symscan(&sp);

	TAP_CHECKF(t, sp.n == 3, "symbol count %d", sp.n);
	TAP_CHECKF(t, sp.ent[0].kind == 'd' && sp.ent[0].line == 0 &&
	    strcmp(sp.ent[0].name, "N") == 0, "sym0 %c L%zu %s",
	    sp.ent[0].kind, sp.ent[0].line, sp.ent[0].name);
	TAP_CHECKF(t, sp.ent[1].kind == 's' && sp.ent[1].line == 1 &&
	    strcmp(sp.ent[1].name, "point") == 0, "sym1 %c L%zu %s",
	    sp.ent[1].kind, sp.ent[1].line, sp.ent[1].name);
	TAP_CHECKF(t, sp.ent[2].kind == 'f' && sp.ent[2].line == 4 &&
	    strcmp(sp.ent[2].name, "add") == 0, "sym2 %c L%zu %s",
	    sp.ent[2].kind, sp.ent[2].line, sp.ent[2].name);

	free(sp.ent);
	text_free(e.t);
}

static void
t_isearch(Test *t)
{
	Editor e;
	size_t my, mx;

	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "foo bar", 7);
	lines_insert_at(e.t, 1, "baz foo", 7);

	/* from the very start, the first match is in place */
	TAP_CHECK(t, isearch_scan_dir(&e, "foo", 0, 0, 1, &my, &mx) &&
	    my == 0 && mx == 0);

	/* past the first match, the next is on line 2 */
	TAP_CHECKF(t, isearch_scan_dir(&e, "foo", 0, 1, 1, &my, &mx) &&
	    my == 1 && mx == 4, "forward: L%zu C%zu", my, mx);

	/* past the last match, it wraps back to the first */
	TAP_CHECKF(t, isearch_scan_dir(&e, "foo", 1, 5, 1, &my, &mx) &&
	    my == 0 && mx == 0, "wrap: L%zu C%zu", my, mx);

	/* a miss and an empty query both report nothing */
	TAP_CHECK(t, !isearch_scan_dir(&e, "zzz", 0, 0, 1, &my, &mx));
	TAP_CHECK(t, !isearch_scan_dir(&e, "", 0, 0, 1, &my, &mx));

	/* the pattern is a regex: anchors and classes work */
	TAP_CHECKF(t, isearch_scan_dir(&e, "^baz", 0, 0, 1, &my, &mx) &&
	    my == 1 && mx == 0, "anchor: L%zu C%zu", my, mx);
	TAP_CHECKF(t, isearch_scan_dir(&e, "b.r", 0, 0, 1, &my, &mx) &&
	    my == 0 && mx == 4, "class: L%zu C%zu", my, mx);
	/* a half-typed, invalid pattern matches nothing rather than erroring */
	TAP_CHECK(t, !isearch_scan_dir(&e, "(", 0, 0, 1, &my, &mx));

	/* backward: nearest match before the origin, then wrapping */
	TAP_CHECKF(t, isearch_scan_dir(&e, "foo", 1, 7, -1, &my, &mx) &&
	    my == 1 && mx == 4, "back from (1,7): L%zu C%zu", my, mx);
	TAP_CHECKF(t, isearch_scan_dir(&e, "foo", 1, 4, -1, &my, &mx) &&
	    my == 0 && mx == 0, "back from (1,4): L%zu C%zu", my, mx);
	TAP_CHECKF(t, isearch_scan_dir(&e, "foo", 0, 0, -1, &my, &mx) &&
	    my == 1 && mx == 4, "back wrap from (0,0): L%zu C%zu", my, mx);

	text_free(e.t);
}

/* ---- the table view's parser ---- */

static void
t_tbl_fields(Test *t)
{
	static const char rec[] = "a,\"b,c\",\"d\"\"e\",,f";
	Tblfield f[8];
	char val[32];
	int n;

	n = tbl_fields(',', rec, sizeof(rec) - 1, f, 8);
	TAP_CHECKF(t, n == 5, "%d fields", n);
	TAP_CHECK(t, f[0].off == 0 && f[0].len == 1 && !f[0].quoted);
	TAP_CHECK(t, f[1].off == 2 && f[1].len == 5 && f[1].quoted);
	TAP_CHECK(t, f[3].len == 0 && f[4].off == 16 && f[4].len == 1);
	TAP_CHECK(t, tbl_unquote(&f[1], rec, val, sizeof(val)) == 3 &&
	    strcmp(val, "b,c") == 0);
	TAP_CHECK(t, tbl_unquote(&f[2], rec, val, sizeof(val)) == 3 &&
	    strcmp(val, "d\"e") == 0);
	TAP_CHECK(t, tbl_unquote(&f[3], rec, val, sizeof(val)) == 0 && val[0] == '\0');

	/* the count is right even when the array is too small */
	TAP_CHECK(t, tbl_fields(',', rec, sizeof(rec) - 1, f, 2) == 5);
	/* an empty line is one empty field */
	TAP_CHECK(t, tbl_fields(',', "", 0, f, 8) == 1 && f[0].len == 0);
	/* a tab file never quotes */
	n = tbl_fields('\t', "\"x\ty\"\tz", 7, f, 8);
	TAP_CHECK(t, n == 3 && !f[0].quoted && f[0].len == 2);
	/* an unterminated quote runs to the end of the line */
	n = tbl_fields(',', "a,\"open,x", 9, f, 8);
	TAP_CHECK(t, n == 2 && f[1].len == 7);
	TAP_CHECK(t, tbl_unquote(&f[1], "a,\"open,x", val, sizeof(val)) == 6 &&
	    strcmp(val, "open,x") == 0);
	/* a short output buffer still reports the full length */
	TAP_CHECK(t, tbl_unquote(&f[1], "a,\"open,x", val, 3) == 6 &&
	    strcmp(val, "op") == 0);
}

static void
t_tbl_label(Test *t)
{
	static const struct { int col; const char *s; } cases[] = {
		{ 0, "A" }, { 1, "B" }, { 25, "Z" }, { 26, "AA" }, { 27, "AB" },
		{ 51, "AZ" }, { 52, "BA" }, { 701, "ZZ" }, { 702, "AAA" },
		{ 18277, "ZZZ" }, { 18278, "AAAA" },
	};
	char buf[TBL_LABEL_MAX];
	size_t i;

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		tbl_label(cases[i].col, buf, sizeof(buf));
		TAP_CHECKF(t, strcmp(buf, cases[i].s) == 0, "%d -> %s, want %s",
		    cases[i].col, buf, cases[i].s);
	}
	tbl_label(-1, buf, sizeof(buf));
	TAP_CHECK(t, buf[0] == '\0');
	tbl_label(27, buf, 2);			/* truncates, stays terminated */
	TAP_CHECK(t, strcmp(buf, "A") == 0);
}

static void
t_tbl_sniff(Test *t)
{
	static const char *const semi[] = { "a;b;c", "1;2;3", "x,y;z;w" };
	static const char *const tabs[] = { "a\tb", "1\t2", "", "3\t4" };
	static const char *const none[] = { "just text", "more" };
	static const char *const mixed[] = { "a,b;c", "1,2,3", "4,5" };
	Text *tx = text_new();

	TAP_ASSERT(t, tx != NULL);
	tx_fill(tx, semi, 3);
	TAP_CHECK(t, tbl_sniff(tx) == ';');
	text_free(tx);
	tx = text_new();
	tx_fill(tx, tabs, 4);
	TAP_CHECK(t, tbl_sniff(tx) == '\t');
	text_free(tx);
	tx = text_new();
	tx_fill(tx, none, 2);
	TAP_CHECK(t, tbl_sniff(tx) == ',');
	text_free(tx);
	tx = text_new();
	tx_fill(tx, mixed, 3);			/* commas: more, not consistent */
	TAP_CHECK(t, tbl_sniff(tx) == ',');
	text_free(tx);
}

static void
t_tbl_join(Test *t)
{
	static const char *const L[] = {
		"id,note", "1,\"first line", "second line\",x", "2,plain",
		"3,\"a \"\"quoted\"\" word\"", "4,a\"b,c" };
	Text *tx = text_new();
	size_t len;
	const char *s;
	int i;

	TAP_ASSERT(t, tx != NULL);
	tx_fill(tx, L, 6);
	text_set_eol(tx, EOL_CRLF);
	tx->dirty = 0;
	TAP_CHECK(t, tbl_join_records(tx, ',') == 0);
	TAP_CHECKF(t, text_lines(tx) == 5, "%zu lines after the join", text_lines(tx));
	s = text_line(tx, 1, &len);
	TAP_CHECKF(t, len == 29 && memcmp(s, "1,\"first line\r\nsecond line\",x", 29) == 0,
	    "joined [%.*s]", (int)len, s);
	TAP_CHECK(t, !text_dirty(tx));	/* a representation change, not an edit */
	/* a quote inside an unquoted field does not open one (line 4 stays) */
	s = text_line(tx, 4, &len);
	TAP_CHECK(t, len == 7 && memcmp(s, "4,a\"b,c", 7) == 0);
	/* joining again is a no-op */
	TAP_CHECK(t, tbl_join_records(tx, ',') == 0 && text_lines(tx) == 5);
	text_free(tx);

	/* a stray quote cannot swallow the file: the join stops at the cap */
	tx = text_new();
	TAP_ASSERT(t, tx != NULL);
	text_insert(tx, 0, 0, "a,\"stray", 8);
	for (i = 0; i < TBL_JOIN_MAX + 10; i++) {
		text_split(tx, (size_t)i, text_line_len(tx, (size_t)i));
		text_insert(tx, (size_t)i + 1, 0, "n,m", 3);
	}
	TAP_CHECK(t, tbl_join_records(tx, ',') == 1);
	TAP_CHECKF(t, text_lines(tx) == (size_t)(TBL_JOIN_MAX + 11) - (TBL_JOIN_MAX - 1),
	    "%zu lines left", text_lines(tx));
	text_free(tx);
}

/* Compute the display of cell (row, col) of a just-attached table into buf. */
static void
tbl_disp(Editor *e, size_t row, int col, char *buf, size_t n)
{
	tbl_cell_value(e, row, col, buf, n);
	tbl_cell_display(e, row, col, buf, n);
}

/* A cell beginning '=' is a formula over the shared evaluator: references name
 * other cells (A1 is column A, row 1), formulas chain, and the grid shows the
 * computed value while the buffer keeps the '=' text. Errors show as codes. */
static void
t_tbl_formula(Test *t)
{
	static const char *const L[] = {
		"10,20,=A1+B1", "=A1*2,=C1,=A2+1", "=1/0,=B1+Q9,=A3" };
	Editor e;
	char buf[64];

	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, L, 3);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);

	/* references and arithmetic: C1 = A1 + B1 = 30 */
	tbl_disp(&e, 0, 2, buf, sizeof(buf));
	TAP_CHECKF(t, strcmp(buf, "30") == 0, "C1 -> %s", buf);
	/* a formula reading a literal cell: A2 = A1 * 2 = 20 */
	tbl_disp(&e, 1, 0, buf, sizeof(buf));
	TAP_CHECKF(t, strcmp(buf, "20") == 0, "A2 -> %s", buf);
	/* a formula reading another formula: B2 = C1 = 30 */
	tbl_disp(&e, 1, 1, buf, sizeof(buf));
	TAP_CHECKF(t, strcmp(buf, "30") == 0, "B2 -> %s", buf);
	/* a chain: C2 = A2 + 1 = 21 */
	tbl_disp(&e, 1, 2, buf, sizeof(buf));
	TAP_CHECKF(t, strcmp(buf, "21") == 0, "C2 -> %s", buf);

	/* a literal cell is shown as itself */
	tbl_disp(&e, 0, 0, buf, sizeof(buf));
	TAP_CHECK(t, strcmp(buf, "10") == 0);

	/* errors: division by zero, an out-of-range reference */
	tbl_disp(&e, 2, 0, buf, sizeof(buf));
	TAP_CHECKF(t, strcmp(buf, "#DIV/0!") == 0, "A3 -> %s", buf);
	tbl_disp(&e, 2, 1, buf, sizeof(buf));	/* Q9 is out of range */
	TAP_CHECKF(t, strcmp(buf, "#REF!") == 0, "B3 -> %s", buf);

	/* with formulas off, the '=' text shows literally */
	e.tbl_formulas = 0;
	tbl_disp(&e, 0, 2, buf, sizeof(buf));
	TAP_CHECK(t, strcmp(buf, "=A1+B1") == 0);

	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);
}

/* A reference cycle is caught and shown as #CYCLE!, not a hang or a crash. */
static void
t_tbl_formula_cycle(Test *t)
{
	static const char *const L[] = { "=B1,=A1,=C1" };	/* A1->B1->A1 */
	Editor e;
	char buf[64];

	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, L, 1);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);

	tbl_disp(&e, 0, 0, buf, sizeof(buf));
	TAP_CHECKF(t, strcmp(buf, "#CYCLE!") == 0, "A1 -> %s", buf);
	tbl_disp(&e, 0, 2, buf, sizeof(buf));	/* C1 = C1 is a self-cycle */
	TAP_CHECKF(t, strcmp(buf, "#CYCLE!") == 0, "C1 -> %s", buf);

	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);
}

/* An A1:B3 range feeds SUM, AVG, COUNT, MIN, and MAX. The range spans a
 * bounding box; empty and text cells are skipped by the counting functions but
 * SUM treats them as nothing. A lone range used as a value is an error. */
static void
t_tbl_formula_range(Test *t)
{
	static const char *const L[] = {
		"1,2,=SUM(A1:B2)",		/* C1 = 1+2+3+4 = 10 */
		"3,4,=AVG(A1:B2)",		/* C2 = 10/4 = 2.5 */
		"=MAX(A1:B2),=MIN(A1:B2),=COUNT(A1:B4)",
		"5,x,=A1:B2" };			/* A4=5, B4 text; C4 misuses a range */
	Editor e;
	char buf[64];

	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, L, 4);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);

	tbl_disp(&e, 0, 2, buf, sizeof(buf));
	TAP_CHECKF(t, strcmp(buf, "10") == 0, "SUM(A1:B2) -> %s", buf);
	tbl_disp(&e, 1, 2, buf, sizeof(buf));
	TAP_CHECKF(t, strcmp(buf, "2.5") == 0, "AVG(A1:B2) -> %s", buf);
	tbl_disp(&e, 2, 0, buf, sizeof(buf));
	TAP_CHECKF(t, strcmp(buf, "4") == 0, "MAX(A1:B2) -> %s", buf);
	tbl_disp(&e, 2, 1, buf, sizeof(buf));
	TAP_CHECKF(t, strcmp(buf, "1") == 0, "MIN(A1:B2) -> %s", buf);
	/* COUNT(A1:B4) sees seven numbers; the text cell B4 ("x") is skipped */
	tbl_disp(&e, 2, 2, buf, sizeof(buf));
	TAP_CHECKF(t, strcmp(buf, "7") == 0, "COUNT(A1:B4) -> %s", buf);
	/* a bare range is not a single value */
	tbl_disp(&e, 3, 2, buf, sizeof(buf));
	TAP_CHECKF(t, strcmp(buf, "#ERR!") == 0, "=A1:B2 -> %s", buf);

	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);
}

/* Rewrite a formula's references for a structural edit and compare the text. */
static int
reloc_is(const char *src, int is_col, long at, int n, int del, const char *want)
{
	char out[128];

	if (tbl_reloc_formula(src, is_col, at, n, del, out, sizeof(out)) < 0)
		return 0;
	return strcmp(out, want) == 0;
}

/* Reference relocation relabels A1 references when rows or columns are inserted
 * or deleted: references past the edit shift, a range straddling it grows or
 * shrinks, a reference to a deleted cell becomes #REF!, and function names and
 * numbers are left alone. Indices are zero-based; A3 is row index 2. */
static void
t_tbl_reloc(Test *t)
{
	/* row insert: references at or past the point shift down by one */
	TAP_CHECK(t, reloc_is("=A1+A5", 0, 2, 1, 0, "=A1+A6"));
	TAP_CHECK(t, reloc_is("=A1", 0, 0, 1, 0, "=A2"));
	TAP_CHECK(t, reloc_is("=SUM(A1:A5)", 0, 2, 1, 0, "=SUM(A1:A6)"));
	/* an unrelated formula is returned byte-for-byte (rc 0) */
	TAP_CHECK(t, reloc_is("=A1", 0, 5, 1, 0, "=A1"));

	/* row delete: a reference into the band is #REF!, past it shifts up, a
	 * range straddling it shrinks */
	TAP_CHECK(t, reloc_is("=A3", 0, 2, 1, 1, "=#REF!"));
	TAP_CHECK(t, reloc_is("=A5", 0, 2, 1, 1, "=A4"));
	TAP_CHECK(t, reloc_is("=SUM(A1:A5)", 0, 2, 1, 1, "=SUM(A1:A4)"));

	/* column insert and delete, with labels A, B, C ... */
	TAP_CHECK(t, reloc_is("=A1+B1", 1, 1, 1, 0, "=A1+C1"));
	TAP_CHECK(t, reloc_is("=B1", 1, 1, 1, 1, "=#REF!"));
	TAP_CHECK(t, reloc_is("=C1", 1, 1, 1, 1, "=B1"));
	TAP_CHECK(t, reloc_is("=SUM(A1:C1)", 1, 1, 1, 1, "=SUM(A1:B1)"));

	/* function names and numbers (even in e-notation) are untouched */
	TAP_CHECK(t, reloc_is("=MAX(A6,1e5)", 0, 0, 1, 0, "=MAX(A7,1e5)"));
}

/* True when raw buffer line `row` equals want. */
static int
rawline_is(Editor *e, size_t row, const char *want)
{
	size_t len = 0;
	const char *s = text_line(e->t, row, &len);

	return s && len == strlen(want) && memcmp(s, want, len) == 0;
}

/* The structural table operations relabel formula references through the same
 * relocation, within one undo step. Insert a row and a range grows; delete a
 * referenced column and the reference becomes #REF!. */
static void
t_tbl_reloc_live(Test *t)
{
	static const char *const R[] = { "1,=SUM(A1:A3)", "2,", "3," };
	static const char *const C[] = { "=B1,10,20" };
	Editor e;

	/* a row inserted below row 1 grows the range B1 to A1:A4 */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, R, 3);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	e.cy = 0;
	e.tbl->cx = 0;
	tbl_row_add(&e, 1, 1);
	TAP_CHECK(t, rawline_is(&e, 0, "1,=SUM(A1:A4)"));
	/* deleting that blank row shrinks it back, and one undo reverts both */
	e.cy = 1;
	tbl_row_del(&e, 1);
	TAP_CHECK(t, rawline_is(&e, 0, "1,=SUM(A1:A3)"));
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);

	/* a column inserted left of B shifts a B reference to C */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, C, 1);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	e.tbl->cx = 1;
	tbl_col_add(&e, 1, 0);
	TAP_CHECK(t, rawline_is(&e, 0, "=C1,,10,20"));
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);

	/* deleting the referenced column makes the reference #REF! */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, C, 1);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	e.tbl->cx = 1;
	tbl_col_del(&e, 1);
	TAP_CHECK(t, rawline_is(&e, 0, "=#REF!,20"));
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);
}

/* Rewrite a formula through a sort's row permutation and compare the text. */
static int
sort_fmla_is(const char *src, size_t lo, size_t hi, const size_t *rowmap,
    const char *want)
{
	char out[128];

	if (tbl_sort_formula(src, lo, hi, rowmap, out, sizeof(out)) < 0)
		return 0;
	return strcmp(out, want) == 0;
}

/* A sort permutes rows, and single-cell references follow their moved cells
 * through the row map, while ranges and references outside the sorted block are
 * left alone (an aggregate is order-independent). Columns never move. */
static void
t_tbl_sort_reloc(Test *t)
{
	size_t rev[3] = { 2, 1, 0 };	/* rows 0,1,2 reversed */

	TAP_CHECK(t, sort_fmla_is("=A1", 0, 2, rev, "=A3"));
	TAP_CHECK(t, sort_fmla_is("=A3", 0, 2, rev, "=A1"));
	TAP_CHECK(t, sort_fmla_is("=A2", 0, 2, rev, "=A2"));
	TAP_CHECK(t, sort_fmla_is("=B1", 0, 2, rev, "=B3"));
	TAP_CHECK(t, sort_fmla_is("=A1+A3*2", 0, 2, rev, "=A3+A1*2"));
	/* a range is unchanged; a reference past the sorted block too */
	TAP_CHECK(t, sort_fmla_is("=SUM(A1:A3)", 0, 2, rev, "=SUM(A1:A3)"));
	TAP_CHECK(t, sort_fmla_is("=A5", 0, 2, rev, "=A5"));
}

/* End to end: sorting the table relabels a single-cell reference so it points
 * at the same datum after the rows move. */
static void
t_tbl_sort_live(Test *t)
{
	static const char *const L[] = { "3,=A3", "1,", "2," };
	Sortopt o;
	Editor e;

	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, L, 3);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);

	/* sort the three rows ascending by column A: 1, 2, 3. The formula
	 * =A3 (value 2) rode along from row 1 to row 3; its reference now
	 * reads A2, where that datum landed, so the cell still shows 2. */
	memset(&o, 0, sizeof(o));
	o.numeric = 1;
	o.tblcol = 0;
	TAP_ASSERT(t, sort_lines(&e, 0, 2, &o) >= 0);
	TAP_CHECK(t, rawline_is(&e, 0, "1,"));
	TAP_CHECK(t, rawline_is(&e, 2, "3,=A2"));

	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);
}

/* Pasting rows inserts them, so a reference in the rest of the sheet shifts
 * down as on a row insert, while a formula carried in on the clipboard keeps
 * its literal text (the clipboard has no source position to shift against). */
static void
t_tbl_paste_reloc(Test *t)
{
	static const char *const L[] = { "=A2", "5" };
	Editor e;

	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, L, 2);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);

	/* paste one formula row below row 0; the 5 it pointed at moves down */
	clip_set(&e, strdup("=A9"), 3);
	e.cy = 0;
	e.tbl->cx = 0;
	tbl_row_paste(&e, 1);
	TAP_CHECK(t, rawline_is(&e, 0, "=A3"));	/* ref to the 5 followed it */
	TAP_CHECK(t, rawline_is(&e, 1, "=A9"));	/* pasted text stays literal */
	TAP_CHECK(t, rawline_is(&e, 2, "5"));

	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);
}

/* A row copied with tbl_row_copy carries its source position, so pasting it
 * elsewhere shifts its references by the distance the rows moved: a relative
 * paste. A reference driven off the top of the sheet becomes #REF!. */
static void
t_tbl_paste_shift(Test *t)
{
	static const char *const L[] = { "10", "=A1", "20" };
	Editor e;

	/* copy row 1 (=A1, pointing at the 10) and paste it below row 2: the
	 * formula moves two rows down, so =A1 follows to =A3 (now the 20), while
	 * the source copy is left as it was */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, L, 3);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	e.cy = 1;
	e.tbl->cx = 0;
	tbl_row_copy(&e, 1);
	e.cy = 2;
	tbl_row_paste(&e, 1);
	TAP_CHECK(t, rawline_is(&e, 1, "=A1"));	/* source untouched */
	TAP_CHECK(t, rawline_is(&e, 3, "=A3"));	/* pasted, shifted down two */
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);

	/* paste the same copy above row 0: the formula moves up past the top of
	 * the sheet, so its reference falls off and becomes #REF! */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, L, 3);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	e.cy = 1;
	e.tbl->cx = 0;
	tbl_row_copy(&e, 1);
	e.cy = 0;
	tbl_row_paste(&e, 0);
	TAP_CHECK(t, rawline_is(&e, 0, "=#REF!"));
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);
}

/* A cell copied with tbl_copy_cell carries its row and column, so pasting its
 * formula into another cell shifts the references by the distance moved on both
 * axes: a relative paste. A reference pushed off the top or left edge is #REF!. */
static void
t_tbl_paste_cell_shift(Test *t)
{
	static const char *const L[] = { "=B2,x,y", "10,20,30" };
	static const char *const M[] = { "x,=A1" };
	Editor e;

	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, L, 2);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);

	/* copy A1 (=B2) and paste into B1: one column right, so =B2 -> =C2 */
	e.cy = 0;
	e.tbl->cx = 0;
	tbl_copy_cell(&e);
	e.tbl->cx = 1;
	tbl_paste_cell(&e);
	TAP_CHECK(t, rawline_is(&e, 0, "=B2,=C2,y"));
	/* paste the same copy into B2: one column right and one row down */
	e.cy = 1;
	e.tbl->cx = 1;
	tbl_paste_cell(&e);
	TAP_CHECK(t, rawline_is(&e, 1, "10,=C3,30"));
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);

	/* a reference pushed off the left edge becomes #REF! */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, M, 1);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	e.cy = 0;
	e.tbl->cx = 1;
	tbl_copy_cell(&e);		/* =A1 from column B */
	e.tbl->cx = 0;
	tbl_paste_cell(&e);		/* one column left: A falls off the edge */
	TAP_CHECK(t, rawline_is(&e, 0, "=#REF!,=A1"));
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);
}

/* Cutting rows and pasting them is a move. A reference from elsewhere to a cut
 * cell follows it to the pasted location instead of breaking, and a moved
 * formula keeps pointing at the same cells rather than shifting. */
static void
t_tbl_row_move(Test *t)
{
	static const char *const L[] = { "10", "20", "=A2" };
	static const char *const M[] = { "10", "=A1", "20" };
	Editor e;

	/* =A2 points at the 20 on row 1. Cut that row and paste it at the end;
	 * the reference follows the 20 down to =A3. */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, L, 3);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	e.cy = 1;
	e.tbl->cx = 0;
	tbl_row_del(&e, 1);			/* cut the 20 */
	/* meanwhile the reference is parked off-sheet and reads #REF! */
	TAP_CHECK(t, rawline_is(&e, 0, "10"));
	e.cy = text_lines(e.t) - 1;
	tbl_row_paste(&e, 1);			/* paste below the last row */
	TAP_CHECK(t, rawline_is(&e, 0, "10"));
	TAP_CHECK(t, rawline_is(&e, 1, "=A3"));	/* followed the 20 */
	TAP_CHECK(t, rawline_is(&e, 2, "20"));
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);

	/* A moved formula keeps its own references: =A1 points at the 10 above
	 * it, and after the move it still reads =A1 (not a relative shift). */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, M, 3);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	e.cy = 1;
	e.tbl->cx = 0;
	tbl_row_del(&e, 1);			/* cut =A1 */
	e.cy = text_lines(e.t) - 1;
	tbl_row_paste(&e, 1);			/* paste below the last row */
	TAP_CHECK(t, rawline_is(&e, 2, "=A1"));	/* reference preserved */
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);
}

/* Cutting a single cell and pasting it is a move too. A reference to the cut
 * cell follows it to where it lands, and a cut formula keeps its own references
 * rather than shifting the way a copy would. */
static void
t_tbl_cell_move(Test *t)
{
	static const char *const L[] = { "10,=A1", "," };
	static const char *const M[] = { "5,=A1", "," };
	Editor e;

	/* B1 (=A1) points at the 10 in A1. Cut A1 and paste it into A2; the
	 * reference follows the 10 down to =A2. */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, L, 2);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	e.cy = 0;
	e.tbl->cx = 0;
	tbl_cut_cell(&e);			/* cut A1 */
	e.cy = 1;
	e.tbl->cx = 0;
	tbl_paste_cell(&e);			/* paste into A2 */
	TAP_CHECK(t, rawline_is(&e, 0, ",=A2"));	/* B1 followed the 10 */
	TAP_CHECK(t, rawline_is(&e, 1, "10,"));
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);

	/* Cut the formula B1 (=A1) itself and paste it into B2: it keeps pointing
	 * at A1, not a relative =A2. */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, M, 2);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	e.cy = 0;
	e.tbl->cx = 1;
	tbl_cut_cell(&e);			/* cut B1 (=A1) */
	e.cy = 1;
	e.tbl->cx = 1;
	tbl_paste_cell(&e);			/* paste into B2 */
	TAP_CHECK(t, rawline_is(&e, 1, ",=A1"));	/* reference preserved */
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);
}

/* Pasting a copied column inserts it and shifts the references in its own
 * formulas by how far the column moved, a relative paste, while the references
 * in the rest of the sheet shift for the insertion. A reference pushed off the
 * left edge becomes #REF!. */
static void
t_tbl_col_paste_shift(Test *t)
{
	static const char *const L[] = { "=B1,10", "=B2,20" };
	static const char *const M[] = { "x,=A1" };
	Editor e;

	/* Copy column A (=B1 / =B2) and paste it to the right of column B, so the
	 * new column C sits two columns over: each formula's reference shifts two
	 * columns, B -> D. The sheet's own formulas (column A) point left of the
	 * insertion, so they are left untouched. */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, L, 2);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	e.cy = 0;
	e.tbl->cx = 0;
	tbl_col_copy(&e);
	e.tbl->cx = 1;
	tbl_col_paste(&e, 1);			/* new column C; dc = 2 */
	TAP_CHECK(t, rawline_is(&e, 0, "=B1,10,=D1"));
	TAP_CHECK(t, rawline_is(&e, 1, "=B2,20,=D2"));
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);

	/* Copy column B (=A1) and paste it to the left of column A. The inserted
	 * column shifts the sheet's own =A1 right to =B1, and the pasted formula,
	 * moved one column left, pushes its A reference off the edge to #REF!. */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, M, 1);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	e.cy = 0;
	e.tbl->cx = 1;
	tbl_col_copy(&e);
	e.tbl->cx = 0;
	tbl_col_paste(&e, 0);			/* new column A; dc = -1 */
	TAP_CHECK(t, rawline_is(&e, 0, "=#REF!,x,=B1"));
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);
}

/* Copying a rectangle of cells and pasting it overwrites the block at the
 * cursor, shifting the references in its formulas by how far the block moved on
 * both axes. Cutting a rectangle blanks the source cells. */
static void
t_tbl_range_paste_shift(Test *t)
{
	static const char *const L[] = { "1,2,=A1", "3,4,=A2" };
	static const char *const M[] = { "9,8,7", "6,5,4" };
	Editor e;

	/* Select the 2x2 block B1:C2 (the 2/4 column and the =A1/=A2 column) and
	 * copy it, then paste at D1: the block moves two columns right and no rows,
	 * so =A1 -> =C1 and =A2 -> =C2, while the plain numbers come along as-is.
	 * The original column C is overwrite-free, so it still reads =A1 / =A2. */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, L, 2);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	e.tbl->sel = 1;
	e.tbl->say = 0;
	e.tbl->sax = 1;			/* anchor B1 */
	e.cy = 1;
	e.tbl->cx = 2;			/* cell cursor C2: the rect is B1:C2 */
	tbl_copy_range(&e);
	e.cy = 0;
	e.tbl->cx = 3;			/* paste top-left at D1; dr = 0, dc = 2 */
	tbl_paste_range(&e);
	TAP_CHECK(t, rawline_is(&e, 0, "1,2,=A1,2,=C1"));
	TAP_CHECK(t, rawline_is(&e, 1, "3,4,=A2,4,=C2"));
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);

	/* Cut the 2x2 block A1:B2: it is copied and the source cells are blanked,
	 * a plain clearing rather than a structural delete. */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, M, 2);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	e.tbl->sel = 1;
	e.tbl->say = 0;
	e.tbl->sax = 0;			/* anchor A1 */
	e.cy = 1;
	e.tbl->cx = 1;			/* cell cursor B2: the rect is A1:B2 */
	tbl_cut_range(&e);
	TAP_CHECK(t, rawline_is(&e, 0, ",,7"));
	TAP_CHECK(t, rawline_is(&e, 1, ",,4"));
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);
}

static void
t_tbl_ext_range_paste_shift(Test *t)
{
	static const char *const L[] = { "1,2,3", "4,5,6" };
	Editor e;

	/* A grid pasted from outside the table has no recorded source, so its
	 * top-left is taken as cell A1 and its formulas shift by the paste
	 * coordinates. The clip "=A1<TAB>=B1" is one row of two formulas; pasted at
	 * B2 (dr = 1, dc = 1) it lands =A1 -> =B2 and =B1 -> =C2, overwriting B2 and
	 * C2. tbl_paste sees the tab and routes it as a range. */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, L, 2);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	clip_set(&e, strdup("=A1\t=B1"), 7);	/* external: clip_tbl_src stays 0 */
	e.cy = 1;
	e.tbl->cx = 1;				/* paste top-left at B2 */
	tbl_paste(&e);
	TAP_CHECK(t, rawline_is(&e, 0, "1,2,3"));
	TAP_CHECK(t, rawline_is(&e, 1, "4,=B2,=C2"));
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);

	/* A newline also makes a grid: "=B1<NL>=B2" is a single column of two rows.
	 * Pasted at A1 the shift is zero, so the formulas keep their columns and
	 * overwrite A1 and A2 down the first column. */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, L, 2);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	clip_set(&e, strdup("=B1\n=B2"), 7);
	e.cy = 0;
	e.tbl->cx = 0;				/* paste top-left at A1; dr = dc = 0 */
	tbl_paste(&e);
	TAP_CHECK(t, rawline_is(&e, 0, "=B1,2,3"));
	TAP_CHECK(t, rawline_is(&e, 1, "=B2,5,6"));
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);

	/* Plain single-line external text is not a grid: tbl_paste drops it into
	 * the one cell at the cursor, literally, with no shift. */
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	tx_fill(e.t, L, 2);
	e.tbl_formulas = 1;
	TAP_ASSERT(t, tbl_attach(&e, ',', 0) == 0);
	clip_set(&e, strdup("=A1"), 3);
	e.cy = 1;
	e.tbl->cx = 2;				/* cursor C2 */
	tbl_paste(&e);
	TAP_CHECK(t, rawline_is(&e, 1, "4,5,=A1"));	/* literal, one cell */
	free(e.clip);
	tbl_detach(&e);
	text_free(e.t);
}

/* The non-vi motion layer maps a position to where a modeless motion lands,
 * without touching the editor cursor. Left and right step by rune and wrap
 * across line ends; up and down clamp the column to the target line; the
 * line and buffer ends land where expected. */
static void
t_ed_pos(Test *t)
{
	size_t y, x;
	Editor e;

	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "hello", 5);
	text_split(e.t, 0, 5);
	text_insert(e.t, 1, 0, "hi", 2);		/* line 1 = "hi" */

	/* right at the end of line 0 wraps to the head of line 1 */
	y = 0; x = 5;
	ed_pos_right(&e, &y, &x);
	TAP_CHECKF(t, y == 1 && x == 0, "right wrap y=%zu x=%zu", y, x);

	/* left at the head of line 1 wraps back to the tail of line 0 */
	y = 1; x = 0;
	ed_pos_left(&e, &y, &x);
	TAP_CHECKF(t, y == 0 && x == 5, "left wrap y=%zu x=%zu", y, x);

	/* down from past the short line clamps the column */
	y = 0; x = 5;
	ed_pos_down(&e, &y, &x);
	TAP_CHECKF(t, y == 1 && x == 2, "down clamp y=%zu x=%zu", y, x);

	/* up stays put at the top line */
	y = 0; x = 3;
	ed_pos_up(&e, &y, &x);
	TAP_CHECKF(t, y == 0 && x == 3, "up at top y=%zu x=%zu", y, x);

	/* line begin and end */
	y = 1; x = 1;
	ed_pos_line_begin(&e, &y, &x);
	TAP_CHECK(t, x == 0);
	ed_pos_line_end(&e, &y, &x);
	TAP_CHECKF(t, x == 2, "line end x=%zu", x);

	/* buffer begin and end */
	y = 1; x = 1;
	ed_pos_buf_begin(&e, &y, &x);
	TAP_CHECK(t, y == 0 && x == 0);
	ed_pos_buf_end(&e, &y, &x);
	TAP_CHECKF(t, y == 1 && x == 2, "buf end y=%zu x=%zu", y, x);

	/* the cursor forms run the same transform over the live cursor */
	e.cy = 0; e.cx = 5;
	move_right(&e);
	TAP_CHECKF(t, e.cy == 1 && e.cx == 0, "move_right y=%zu x=%zu",
	    e.cy, e.cx);
	move_left(&e);
	TAP_CHECKF(t, e.cy == 0 && e.cx == 5, "move_left y=%zu x=%zu",
	    e.cy, e.cx);

	text_free(e.t);
}

/* The command-language parser: a program is commands separated by ';' or a
 * newline; a command is words; a word is bare text or a brace-quoted literal.
 * Braces group and nest, backslash escapes a reserved character, '#' at a
 * command start is a comment, and the unimplemented metacharacters are
 * errors. */
static void
t_cl_parse(Test *t)
{
	char err[64];
	ClProg *p;

	/* two commands, one word each */
	p = cl_parse("line-end ; newline", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	TAP_CHECKF(t, p->ncmds == 2, "ncmds=%d", p->ncmds);
	TAP_CHECK(t, p->cmds[0].nwords == 1 &&
	    strcmp(p->cmds[0].words[0].text, "line-end") == 0);
	TAP_CHECK(t, p->cmds[1].nwords == 1 &&
	    strcmp(p->cmds[1].words[0].text, "newline") == 0);
	cl_prog_free(p);

	/* a brace-quoted word groups spaces into one argument */
	p = cl_parse("{a b} c", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	TAP_CHECK(t, p->ncmds == 1 && p->cmds[0].nwords == 2);
	TAP_CHECK(t, strcmp(p->cmds[0].words[0].text, "a b") == 0);
	TAP_CHECK(t, strcmp(p->cmds[0].words[1].text, "c") == 0);
	cl_prog_free(p);

	/* a newline separates commands; a numeric argument is its own word */
	p = cl_parse("marker-goto 3\nnewline", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	TAP_CHECK(t, p->ncmds == 2 && p->cmds[0].nwords == 2);
	TAP_CHECK(t, strcmp(p->cmds[0].words[1].text, "3") == 0);
	cl_prog_free(p);

	/* nested braces balance and stay literal */
	p = cl_parse("{a{b}c}", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	TAP_CHECK(t, p->ncmds == 1 && p->cmds[0].nwords == 1 &&
	    strcmp(p->cmds[0].words[0].text, "a{b}c") == 0);
	cl_prog_free(p);

	/* a backslash escapes a reserved character into the word */
	p = cl_parse("a\\;b", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	TAP_CHECK(t, p->ncmds == 1 && p->cmds[0].nwords == 1 &&
	    strcmp(p->cmds[0].words[0].text, "a;b") == 0);
	cl_prog_free(p);

	/* a '#' at a command start is a comment to end of line */
	p = cl_parse("# a comment\nnewline", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	TAP_CHECK(t, p->ncmds == 1 &&
	    strcmp(p->cmds[0].words[0].text, "newline") == 0);
	cl_prog_free(p);

	/* an empty or all-comment source is a valid empty program */
	p = cl_parse("   \n # nothing \n", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	TAP_CHECK(t, p->ncmds == 0);
	cl_prog_free(p);

	/* a $variable is its own word, tagged, carrying the bare name */
	p = cl_parse("set x $y", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	TAP_CHECK(t, p->ncmds == 1 && p->cmds[0].nwords == 3);
	TAP_CHECK(t, p->cmds[0].words[2].type == CLW_VAR &&
	    strcmp(p->cmds[0].words[2].text, "y") == 0);
	cl_prog_free(p);

	/* a [substitution] parses to a sub-program carried on the word */
	p = cl_parse("marker-goto [set n 2]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	TAP_CHECK(t, p->ncmds == 1 && p->cmds[0].nwords == 2);
	TAP_ASSERT(t, p->cmds[0].words[1].type == CLW_SUB &&
	    p->cmds[0].words[1].sub != NULL);
	TAP_CHECK(t, p->cmds[0].words[1].sub->ncmds == 1 &&
	    p->cmds[0].words[1].sub->cmds[0].nwords == 3);
	cl_prog_free(p);

	/* errors: unterminated brace, a reserved metacharacter mid-word, a bad
	 * escape, a quote, an empty variable name, text after a whole-word
	 * variable or substitution, and an unterminated bracket */
	TAP_CHECK(t, cl_parse("{unterminated", err, sizeof(err)) == NULL);
	TAP_CHECK(t, cl_parse("a$b", err, sizeof(err)) == NULL);
	TAP_CHECK(t, cl_parse("a\\x", err, sizeof(err)) == NULL);
	TAP_CHECK(t, cl_parse("a\"b", err, sizeof(err)) == NULL);
	TAP_CHECK(t, cl_parse("$", err, sizeof(err)) == NULL);
	TAP_CHECK(t, cl_parse("$x[y]", err, sizeof(err)) == NULL);
	TAP_CHECK(t, cl_parse("[unterminated", err, sizeof(err)) == NULL);
}

/* The evaluator resolves $variables and [substitutions] into the values that
 * commands consume. A variable set earlier in a program, or a bracketed
 * sub-program's value, supplies an action's numeric argument. Unknown commands
 * and unset variables are reported, not crashes. */
static void
t_cl_eval(Test *t)
{
	const Cfg *old = g_cfg;
	ClProg *p;
	char err[64];
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "abc", 3);
	text_split(e.t, 0, 1);			/* "a" / "bc" */
	text_split(e.t, 1, 1);			/* "a" / "b" / "c" */

	/* a variable feeds an action's numeric argument through $ */
	e.cy = 2; e.cx = 0;
	p = cl_parse("marker-set 1 ; file-top ; set m 1 ; marker-goto $m",
	    err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	TAP_CHECKF(t, e.cy == 2, "after var goto cy=%zu", e.cy);
	cl_prog_free(p);

	/* a command substitution supplies the argument inline */
	e.cy = 1; e.cx = 0;
	p = cl_parse("marker-set 2 ; file-top ; marker-goto [set k 2]",
	    err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	TAP_CHECKF(t, e.cy == 1, "after subst goto cy=%zu", e.cy);
	cl_prog_free(p);

	/* an unknown command and an unset variable run without crashing */
	p = cl_parse("no-such-verb", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	p = cl_parse("marker-goto $nope", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);

	text_free(e.t);
	g_cfg = old;
}

/* The Phase 1 dialog builtins (ask/confirm/choose/pick-file) are registered and
 * reject bad arguments before any modal opens. The modals themselves need a
 * host event loop, so their interactive paths are exercised by the run-vedit
 * driver, not here. */
static void
t_cl_dialog_builtins(Test *t)
{
	Editor e;
	ClEval ev;
	ClVal argv[2], result;

	editor_init(&e);
	memset(&ev, 0, sizeof(ev));
	ev.e = &e;
	memset(argv, 0, sizeof(argv));
	memset(&result, 0, sizeof(result));

	TAP_CHECK(t, cl_builtin_find("ask") != NULL);
	TAP_CHECK(t, cl_builtin_find("confirm") != NULL);
	TAP_CHECK(t, cl_builtin_find("choose") != NULL);
	TAP_CHECK(t, cl_builtin_find("pick-file") != NULL);
	TAP_CHECK(t, cl_builtin_find("menu") != NULL);

	/* ask: zero args, or too many, is an error before a prompt opens */
	TAP_CHECK(t, bi_ask(&ev, 0, NULL, &result) == -1 && ev.err[0]);
	/* confirm: needs exactly one message */
	TAP_CHECK(t, bi_confirm(&ev, 0, NULL, &result) == -1);
	/* choose: a title and at least one item */
	TAP_CHECK(t, bi_choose(&ev, 1, argv, &result) == -1);
	/* pick-file: at most a mode and a start dir, and a known mode */
	TAP_CHECK(t, bi_pick_file(&ev, 3, argv, &result) == -1);
	argv[0].type = CLV_STR;
	argv[0].s = (char *)"nonsense";
	TAP_CHECK(t, bi_pick_file(&ev, 1, argv, &result) == -1);

	/* menu: a title plus label/body pairs; a dangling label is an error */
	TAP_CHECK(t, bi_menu(&ev, 1, argv, &result) == -1);	/* title only */
	TAP_CHECK(t, bi_menu(&ev, 2, argv, &result) == -1);	/* no body */

	TAP_CHECK(t, result.type == CLV_NONE);	/* no value left on an error */

	/* menu labels sit at even offsets, bodies at the odd ones between */
	{
		ClVal pairs[4];
		ClMenuCtx mc = { 0 };

		pairs[0].type = CLV_STR; pairs[0].s = (char *)"L0";
		pairs[1].type = CLV_STR; pairs[1].s = (char *)"B0";
		pairs[2].type = CLV_STR; pairs[2].s = (char *)"L1";
		pairs[3].type = CLV_STR; pairs[3].s = (char *)"B1";
		mc.pairs = pairs;
		mc.n = 2;
		TAP_CHECK(t, cl_menu_count(&mc) == 2);
		TAP_CHECK(t, strcmp(cl_menu_label(&mc, 0), "L0") == 0);
		TAP_CHECK(t, strcmp(cl_menu_label(&mc, 1), "L1") == 0);
		TAP_CHECK(t, cl_menu_label(&mc, 2)[0] == '\0');	/* out of range */
	}
}

/* The buffer currency: a region names a span, and the region-form verbs act on
 * it. region/delete removes whole lines; the dotted twin captures them; copy
 * grabs a region into the clip and put/$clip places it; pos builds positions
 * and replace swaps a region's content for the clip. */
static void
t_cl_region(Test *t)
{
	const Cfg *old = g_cfg;
	ClProg *p;
	char err[64];
	const char *s;
	size_t len;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "aaa", 3);
	text_split(e.t, 0, 3); text_insert(e.t, 1, 0, "bbb", 3);
	text_split(e.t, 1, 3); text_insert(e.t, 2, 0, "ccc", 3);
	text_split(e.t, 2, 3); text_insert(e.t, 3, 0, "ddd", 3);
	TAP_ASSERT(t, text_lines(e.t) == 4);

	/* a line region deleted removes whole rows */
	p = cl_parse("delete [region line 2 3]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, text_lines(e.t) == 2, "after delete lines=%zu",
	    text_lines(e.t));
	s = text_line(e.t, 0, &len);
	TAP_CHECK(t, len == 3 && memcmp(s, "aaa", 3) == 0);
	s = text_line(e.t, 1, &len);
	TAP_CHECK(t, len == 3 && memcmp(s, "ddd", 3) == 0);

	/* the dotted twin captures the removed line, newline included */
	p = cl_parse("delete. [region line 1 1]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.kill_n == 1, "kill_n=%d", e.kill_n);
	TAP_CHECK(t, e.kill[0].len == 4 &&
	    memcmp(e.kill[0].bytes, "aaa\n", 4) == 0);
	TAP_CHECKF(t, text_lines(e.t) == 1, "left lines=%zu", text_lines(e.t));

	/* copy a line into the clip, then place $clip at the top */
	p = cl_parse("copy [region line 1 1] ; put $clip at [pos 1 1]",
	    err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, text_lines(e.t) == 2, "after put lines=%zu",
	    text_lines(e.t));
	s = text_line(e.t, 0, &len);
	TAP_CHECK(t, len == 3 && memcmp(s, "ddd", 3) == 0);
	s = text_line(e.t, 1, &len);
	TAP_CHECK(t, len == 3 && memcmp(s, "ddd", 3) == 0);

	/* replace swaps a region's content for the clip */
	text_insert(e.t, 0, 0, "X", 1);			/* "Xddd" on line 0 */
	p = cl_parse("copy [region line 1 1] ; replace [region line 2 2]",
	    err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	s = text_line(e.t, 1, &len);
	TAP_CHECKF(t, len == 4 && memcmp(s, "Xddd", 4) == 0,
	    "replaced len=%zu", len);

	/* put a literal string at a position */
	p = cl_parse("put hi at [pos 1 1]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	s = text_line(e.t, 0, &len);
	TAP_CHECK(t, len == 6 && memcmp(s, "hiXddd", 6) == 0);

	free(e.clip);
	ed_kill_free(&e);
	text_free(e.t);
	g_cfg = old;
}

/* Run prog on a fresh three-line buffer (a / b / c) and join the surviving
 * lines with '/' into out, for the if tests below. */
static void
cl_if_run(const char *prog, char *out, size_t outsz)
{
	const Cfg *old = g_cfg;
	Editor e;
	ClProg *p;
	char err[64];
	size_t n, i, di = 0;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	text_insert(e.t, 0, 0, "a", 1); text_split(e.t, 0, 1);
	text_insert(e.t, 1, 0, "b", 1); text_split(e.t, 1, 1);
	text_insert(e.t, 2, 0, "c", 1);
	p = cl_parse(prog, err, sizeof(err));
	if (p) {
		cl_run(&e, p);
		cl_prog_free(p);
	}
	out[0] = '\0';
	n = text_lines(e.t);
	for (i = 0; i < n && di + 1 < outsz; i++) {
		const char *s;
		size_t len;

		s = text_line(e.t, i, &len);
		di += (size_t)snprintf(out + di, outsz - di, "%s%.*s",
		    i ? "/" : "", (int)len, s ? s : "");
	}
	text_free(e.t);
	g_cfg = old;
}

/* if runs the chosen branch's program. The condition's truth follows cl_truthy:
 * a non-empty, non-"0" string (or non-zero int) is true. The untaken branch and
 * its effects do not run, an else body is optional, and a body may nest. */
static void
t_cl_if(Test *t)
{
	char out[64];

	/* a true condition runs the body (delete line 1 -> "b/c") */
	cl_if_run("if 1 { delete [region line 1 1] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "if 1 -> %s", out);

	/* a false condition ("0") leaves the buffer untouched */
	cl_if_run("if 0 { delete [region line 1 1] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "a/b/c") == 0, "if 0 -> %s", out);

	/* an empty string is false; any other non-empty string is true */
	cl_if_run("if {} { delete [region line 1 1] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "a/b/c") == 0, "if empty -> %s", out);
	cl_if_run("if hi { delete [region line 1 1] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "if hi -> %s", out);

	/* else runs on the false path, and not on the true path */
	cl_if_run("if 0 { delete [region line 1 1] } else "
	    "{ delete [region line 3 3] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "a/b") == 0, "else taken -> %s", out);
	cl_if_run("if 1 { delete [region line 1 1] } else "
	    "{ delete [region line 3 3] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "then over else -> %s", out);

	/* a variable supplies the condition */
	cl_if_run("set x 0 ; if $x { delete [region line 1 1] } else "
	    "{ delete [region line 3 3] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "a/b") == 0, "var cond -> %s", out);

	/* branches nest: the inner else runs (delete line 2 -> "a/c") */
	cl_if_run("if 1 { if 0 { delete [region line 1 1] } else "
	    "{ delete [region line 2 2] } }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "a/c") == 0, "nested if -> %s", out);

	/* string equality: = and == are true on a match, != on a mismatch */
	cl_if_run("if foo = foo { delete [region line 1 1] }",
	    out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "= match -> %s", out);
	cl_if_run("if foo == bar { delete [region line 1 1] }",
	    out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "a/b/c") == 0, "== mismatch -> %s", out);
	cl_if_run("if foo != bar { delete [region line 1 1] }",
	    out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "!= mismatch -> %s", out);
	cl_if_run("set x hi ; if $x = hi { delete [region line 1 1] } else "
	    "{ delete [region line 3 3] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "var = match -> %s", out);

	/* numeric ordering: <, <=, >, >= read both operands as integers */
	cl_if_run("if 2 < 10 { delete [region line 1 1] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "2<10 -> %s", out);
	cl_if_run("if 10 < 2 { delete [region line 1 1] } else "
	    "{ delete [region line 3 3] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "a/b") == 0, "10<2 else -> %s", out);
	cl_if_run("if 5 >= 5 { delete [region line 1 1] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "5>=5 -> %s", out);
	cl_if_run("if 3 > 7 { delete [region line 1 1] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "a/b/c") == 0, "3>7 -> %s", out);

	/* a comparison result feeds another if as a plain condition would, and
	 * a lone operator-looking body is still a body, not a comparison */
	cl_if_run("if a = a { if 9 <= 9 { delete [region line 2 2] } }",
	    out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "a/c") == 0, "nested compare -> %s", out);
}

/* not/and/or combine truthiness, and cmp exposes a comparison as a value, so
 * compound conditions feed if. */
static void
t_cl_bool(Test *t)
{
	Editor e;
	ClEval ev;
	ClVal argv[3], result;
	char out[64];

	/* not negates truthiness */
	cl_if_run("if [not 0] { delete [region line 1 1] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "not 0 -> %s", out);
	cl_if_run("if [not foo] { delete [region line 1 1] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "a/b/c") == 0, "not foo -> %s", out);

	/* and is true only when every operand is */
	cl_if_run("if [and 1 1] { delete [region line 1 1] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "and 1 1 -> %s", out);
	cl_if_run("if [and 1 {}] { delete [region line 1 1] }",
	    out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "a/b/c") == 0, "and 1 empty -> %s", out);

	/* or is true when any operand is */
	cl_if_run("if [or 0 0] { delete [region line 1 1] } else "
	    "{ delete [region line 3 3] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "a/b") == 0, "or 0 0 else -> %s", out);
	cl_if_run("if [or 0 1] { delete [region line 1 1] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "or 0 1 -> %s", out);

	/* cmp yields a comparison as a value, and and/or/not compose them */
	cl_if_run("if [cmp 3 < 10] { delete [region line 1 1] }",
	    out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "cmp 3<10 -> %s", out);
	cl_if_run("set m raw ; if [and [cmp $m = raw] [cmp 2 < 9]] "
	    "{ delete [region line 1 1] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "and of cmps -> %s", out);
	cl_if_run("if [or [cmp 1 > 9] [not [cmp 1 > 9]]] "
	    "{ delete [region line 1 1] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "or with not -> %s", out);

	/* arity and operator errors, without touching a buffer */
	editor_init(&e);
	memset(&ev, 0, sizeof(ev));
	ev.e = &e;
	memset(argv, 0, sizeof(argv));
	memset(&result, 0, sizeof(result));
	TAP_CHECK(t, cl_builtin_find("and") && cl_builtin_find("or") &&
	    cl_builtin_find("not") && cl_builtin_find("cmp"));
	TAP_CHECK(t, bi_not(&ev, 0, NULL, &result) == -1);
	TAP_CHECK(t, bi_and(&ev, 0, NULL, &result) == -1);
	TAP_CHECK(t, bi_or(&ev, 0, NULL, &result) == -1);
	TAP_CHECK(t, bi_cmp(&ev, 2, argv, &result) == -1);	/* no operator */
	argv[0].type = argv[1].type = argv[2].type = CLV_STR;
	argv[0].s = (char *)"3"; argv[1].s = (char *)"nope"; argv[2].s = (char *)"4";
	TAP_CHECK(t, bi_cmp(&ev, 3, argv, &result) == -1);	/* bad operator */
}

/* for counts a variable over a range; while and until loop on a condition the
 * body changes (no arithmetic here, so a flag the body sets drives them). */
static void
t_cl_loop(Test *t)
{
	Editor e;
	ClEval ev;
	ClVal argv[4], result;
	char out[64];

	/* for runs the body once per step; two deletes leave the last line */
	cl_if_run("for i 1 2 { delete [region line 1 1] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "c") == 0, "for 1 2 -> %s", out);

	/* the loop variable takes each value: delete only when i is 2 */
	cl_if_run("for i 1 3 { if $i = 2 { delete [region line 1 1] } }",
	    out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "for var -> %s", out);

	/* counting down starts at the high end (i is 3 on the first pass) */
	cl_if_run("for i 3 1 { if $i = 3 { delete [region line 1 1] } }",
	    out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "for down -> %s", out);

	/* a single-step range runs exactly once */
	cl_if_run("for i 5 5 { delete [region line 1 1] }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "for 5 5 -> %s", out);

	/* while re-evaluates its condition: the body clears the flag, so it
	 * runs once */
	cl_if_run("set go 1 ; while { $go } { delete [region line 1 1] ; "
	    "set go 0 }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "while once -> %s", out);

	/* a false condition never enters the body */
	cl_if_run("set go 0 ; while { $go } { delete [region line 1 1] }",
	    out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "a/b/c") == 0, "while never -> %s", out);

	/* until loops while the condition is false; the body makes it true */
	cl_if_run("set go 0 ; until { $go } { delete [region line 1 1] ; "
	    "set go 1 }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "until once -> %s", out);

	/* a comparison condition, re-evaluated, also drives while */
	cl_if_run("set s go ; while { $s = go } { delete [region line 1 1] ; "
	    "set s stop }", out, sizeof(out));
	TAP_CHECKF(t, strcmp(out, "b/c") == 0, "while cmp -> %s", out);

	/* arity errors, without running a loop */
	editor_init(&e);
	memset(&ev, 0, sizeof(ev));
	ev.e = &e;
	memset(argv, 0, sizeof(argv));
	memset(&result, 0, sizeof(result));
	TAP_CHECK(t, cl_builtin_find("for") && cl_builtin_find("while") &&
	    cl_builtin_find("until"));
	TAP_CHECK(t, bi_while(&ev, 1, argv, &result) == -1);
	TAP_CHECK(t, bi_until(&ev, 1, argv, &result) == -1);
	TAP_CHECK(t, bi_for(&ev, 3, argv, &result) == -1);
}

/* Evaluate src with no environment and check the number, within tolerance. */
static int
expr_is(const char *src, double want)
{
	ExprVal out;
	char err[64];
	double d;

	if (expr_eval(src, NULL, &out, err, sizeof(err)) != 0)
		return 0;
	d = out.num - want;
	return (d < 0 ? -d : d) < 1e-9;
}

/* The expression evaluator: precedence, parentheses, comparison and logic,
 * the built-in functions, and the errors. Then the expr verb feeding a value
 * back into a program, including a while counter. */
static void
t_cl_expr(Test *t)
{
	ExprVal out;
	char err[64];
	char o[64];

	/* arithmetic and precedence */
	TAP_CHECK(t, expr_is("2+3*4", 14));
	TAP_CHECK(t, expr_is("(2+3)*4", 20));
	TAP_CHECK(t, expr_is("-5 + 2", -3));
	TAP_CHECK(t, expr_is("7/2", 3.5));
	TAP_CHECK(t, expr_is("7%3", 1));
	TAP_CHECK(t, expr_is("2*2*2", 8));

	/* comparison and logic yield 1 or 0 */
	TAP_CHECK(t, expr_is("10 > 3", 1));
	TAP_CHECK(t, expr_is("3 >= 3 && 2 < 1", 0));
	TAP_CHECK(t, expr_is("2 == 2", 1));
	TAP_CHECK(t, expr_is("1 != 1", 0));
	TAP_CHECK(t, expr_is("0 || 5", 1));
	TAP_CHECK(t, expr_is("!0", 1));
	TAP_CHECK(t, expr_is("!3", 0));

	/* built-in functions */
	TAP_CHECK(t, expr_is("abs(-4)", 4));
	TAP_CHECK(t, expr_is("min(3, 1, 2)", 1));
	TAP_CHECK(t, expr_is("max(3, 1, 2)", 3));
	TAP_CHECK(t, expr_is("int(7/2)", 3));
	TAP_CHECK(t, expr_is("mod(10, 3)", 1));

	/* errors: a dangling operator, division by zero, an unknown name with
	 * no environment, a bad function, and trailing input */
	TAP_CHECK(t, expr_eval("2 +", NULL, &out, err, sizeof(err)) == -1);
	TAP_CHECK(t, expr_eval("1/0", NULL, &out, err, sizeof(err)) == -1);
	TAP_CHECK(t, expr_eval("foo", NULL, &out, err, sizeof(err)) == -1);
	TAP_CHECK(t, expr_eval("nope(1)", NULL, &out, err, sizeof(err)) == -1);
	TAP_CHECK(t, expr_eval("2 3", NULL, &out, err, sizeof(err)) == -1);

	/* the expr verb computes a value a program places; a bare name reads a
	 * run variable */
	cl_if_run("put [expr 3 * 4] at [pos 1 1]", o, sizeof(o));
	TAP_CHECKF(t, strcmp(o, "12a/b/c") == 0, "expr const -> %s", o);
	cl_if_run("set i 5 ; put [expr $i + 1] at [pos 1 1]", o, sizeof(o));
	TAP_CHECKF(t, strcmp(o, "6a/b/c") == 0, "expr var -> %s", o);

	/* the point of it all: a while loop advancing an expr counter */
	cl_if_run("set i 0 ; while { $i < 3 } { put x at [pos 1 1] ; "
	    "set i [expr $i + 1] }", o, sizeof(o));
	TAP_CHECKF(t, strcmp(o, "xxxa/b/c") == 0, "while + expr -> %s", o);
}

/* A key bound to a {program} runs its commands in order. ^D here runs
 * line-end then newline, which opens a blank line below "hello" and lands on
 * it. */
static void
t_keymap_prog(Test *t)
{
	const Cfg *old = g_cfg, *c, *inc;
	char incpath[PATH_MAX], mainpath[PATH_MAX], text[512];
	struct tkbd_seq s;
	Editor e;

	inc = load_cfg_text(
	    "[keys \"pg\"]\n"
	    "\tbind = \"^D { line-end ; newline }\"\n",
	    incpath, sizeof(incpath));
	TAP_ASSERT(t, inc != NULL);
	vedit_cfg_free(inc);

	snprintf(text, sizeof(text),
	    "[include]\n\tpath = %s\n[keys]\n\tmodes = pg\n", incpath);
	c = load_cfg_text(text, mainpath, sizeof(mainpath));
	TAP_ASSERT(t, c != NULL);
	g_cfg = c;

	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "hello", 5);
	ed_apply_config(&e);

	TAP_ASSERT(t, e.kb_map != NULL && e.kb_map->n == 1);
	TAP_ASSERT(t, e.kb_map->b[0].prog != NULL);

	e.cy = e.cx = 0;
	s = kseq(TKBD_KEY_D, TKBD_MOD_CTRL, TKBD_CH_NONE);
	kb_keymap_dispatch(&e, &s);
	TAP_CHECKF(t, text_lines(e.t) == 2, "lines=%zu", text_lines(e.t));
	TAP_CHECKF(t, e.cy == 1 && e.cx == 0, "cursor y=%zu x=%zu", e.cy, e.cx);

	text_free(e.t);
	kb_free_maps(&e);
	g_cfg = old;
	vedit_cfg_free(c);
	unlink(incpath);
	unlink(mainpath);
}

/* The rect kind: a column box. Deleting one closes up the columns across
 * ragged rows; copying one grabs a blank-padded block that put places back as
 * columns, padding short rows. */
static void
t_cl_rect(Test *t)
{
	const Cfg *old = g_cfg;
	ClProg *p;
	char err[64];
	const char *s;
	size_t len;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "abcd", 4);
	text_split(e.t, 0, 4); text_insert(e.t, 1, 0, "ef", 2);
	text_split(e.t, 1, 2); text_insert(e.t, 2, 0, "ghij", 4);

	/* rect delete closes up columns 2..3 (1-based) across the ragged rows */
	p = cl_parse("delete [region rect [pos 1 2] [pos 3 3]]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	s = text_line(e.t, 0, &len);
	TAP_CHECKF(t, len == 2 && memcmp(s, "ad", 2) == 0, "r0 len=%zu", len);
	s = text_line(e.t, 1, &len);
	TAP_CHECK(t, len == 1 && memcmp(s, "e", 1) == 0);	/* short row */
	s = text_line(e.t, 2, &len);
	TAP_CHECK(t, len == 2 && memcmp(s, "gj", 2) == 0);

	/* rect copy then put places the block as columns, padding short rows */
	text_free(e.t);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "abcd", 4);
	text_split(e.t, 0, 4); text_insert(e.t, 1, 0, "ef", 2);
	p = cl_parse(
	    "copy [region rect [pos 1 1] [pos 2 2]] ; put $clip at [pos 1 5]",
	    err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	s = text_line(e.t, 0, &len);
	TAP_CHECKF(t, len == 6 && memcmp(s, "abcdab", 6) == 0,
	    "put r0 [%.*s]", (int)len, s);
	s = text_line(e.t, 1, &len);
	TAP_CHECKF(t, len == 6 && memcmp(s, "ef  ef", 6) == 0,
	    "put r1 [%.*s]", (int)len, s);

	free(e.clip);
	text_free(e.t);
	g_cfg = old;
}

/* The WordStar column block, once toggled to column mode, does real
 * rectangular edits: delete closes up the columns across the rows, and copy
 * grabs the rectangle and places it as columns at the cursor. */
static void
t_block_column(Test *t)
{
	const Cfg *old = g_cfg;
	const char *s;
	size_t len;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "abcd", 4);
	text_split(e.t, 0, 4); text_insert(e.t, 1, 0, "ef", 2);
	text_split(e.t, 1, 2); text_insert(e.t, 2, 0, "ghij", 4);

	/* mark a column block over columns 1..2 of rows 0..2, then delete it */
	e.cy = 0; e.cx = 1; kb_run_action(&e, ACT_BLOCK_BEGIN, -1, NULL);
	e.cy = 2; e.cx = 2; kb_run_action(&e, ACT_BLOCK_END, -1, NULL);
	kb_run_action(&e, ACT_BLOCK_COLUMN_TOGGLE, -1, NULL);
	TAP_ASSERT(t, e.blk_column);
	kb_run_action(&e, ACT_BLOCK_DELETE, -1, NULL);
	s = text_line(e.t, 0, &len);
	TAP_CHECKF(t, len == 2 && memcmp(s, "ad", 2) == 0, "r0 len=%zu", len);
	s = text_line(e.t, 1, &len);
	TAP_CHECK(t, len == 1 && memcmp(s, "e", 1) == 0);
	s = text_line(e.t, 2, &len);
	TAP_CHECK(t, len == 2 && memcmp(s, "gj", 2) == 0);

	/* column copy: grab a box and place it as columns at the cursor */
	text_free(e.t);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "abcd", 4);
	text_split(e.t, 0, 4); text_insert(e.t, 1, 0, "ef", 2);
	e.blk_bset = e.blk_eset = 0; e.blk_column = 0;
	e.cy = 0; e.cx = 0; kb_run_action(&e, ACT_BLOCK_BEGIN, -1, NULL);
	e.cy = 1; e.cx = 1; kb_run_action(&e, ACT_BLOCK_END, -1, NULL);
	kb_run_action(&e, ACT_BLOCK_COLUMN_TOGGLE, -1, NULL);
	e.cy = 0; e.cx = 4;			/* paste target: end of row 0 */
	kb_run_action(&e, ACT_BLOCK_COPY, -1, NULL);
	s = text_line(e.t, 0, &len);
	TAP_CHECKF(t, len == 6 && memcmp(s, "abcdab", 6) == 0,
	    "copy r0 [%.*s]", (int)len, s);
	s = text_line(e.t, 1, &len);
	TAP_CHECKF(t, len == 6 && memcmp(s, "ef  ef", 6) == 0,
	    "copy r1 [%.*s]", (int)len, s);

	free(e.clip);
	text_free(e.t);
	g_cfg = old;
}

/* Named registers: copy fills a register, put places it, a single-letter name
 * is vi's register of that letter (shared store), an arbitrary name gets its
 * own slot, and a rect remembers it is a block. */
static void
t_cl_reg(Test *t)
{
	const Cfg *old = g_cfg;
	ClProg *p;
	char err[64];
	const char *s;
	size_t len;
	Reg *rg;
	int i;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "hello", 5);
	text_split(e.t, 0, 5); text_insert(e.t, 1, 0, "world", 5);

	/* copy a line into register a; a is vi's "a (the shared store) */
	p = cl_parse("copy [region line 1 1] [reg a]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[0].len == 6 &&
	    memcmp(e.vi_regs[0].bytes, "hello\n", 6) == 0,
	    "reg a len=%zu", e.vi_regs[0].len);
	TAP_CHECK(t, e.vi_regs[0].linewise == 1);

	/* an arbitrary name lands in the added store */
	p = cl_parse("copy [region line 2 2] [reg scratch2]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	rg = reg_slot(&e, "scratch2");
	TAP_ASSERT(t, rg != NULL);
	TAP_CHECKF(t, rg->len == 6 && memcmp(rg->bytes, "world\n", 6) == 0,
	    "named len=%zu", rg->len);

	/* put a register back at a position */
	p = cl_parse("put [reg a] at [pos 2 1]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, text_lines(e.t) == 3, "lines=%zu", text_lines(e.t));
	s = text_line(e.t, 1, &len);
	TAP_CHECK(t, len == 5 && memcmp(s, "hello", 5) == 0);

	/* a rect copied into a register remembers it is a block */
	p = cl_parse("copy [region rect [pos 1 1] [pos 2 1]] [reg b]",
	    err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECK(t, e.vi_regs[1].block == 1);

	for (i = 0; i < 26; i++)
		free(e.vi_regs[i].bytes);
	for (i = 0; i < e.cl_nregs; i++) {
		free(e.cl_regs[i].name);
		free(e.cl_regs[i].reg.bytes);
	}
	free(e.cl_regs);
	free(e.clip);
	text_free(e.t);
	g_cfg = old;
}

/* run evaluates text as a program: a literal one, and one stored in a register
 * (a macro). The program shares the caller's run and acts on the buffer. */
static void
t_cl_run(Test *t)
{
	const Cfg *old = g_cfg;
	ClProg *p;
	char err[64];
	int i;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "line-end", 8);

	/* run a literal program: a newline splits the line */
	e.cy = 0; e.cx = 0;
	p = cl_parse("run {newline}", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, text_lines(e.t) == 2, "after run lines=%zu",
	    text_lines(e.t));

	/* store a program (buffer text) in a register, then run it: line 2 holds
	 * "line-end", so running it moves the cursor to the end of that line */
	e.cy = 1; e.cx = 0;
	p = cl_parse("copy [region line 2 2] [reg m] ; run [reg m]",
	    err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.cy == 1 && e.cx == 8, "after run reg cy=%zu cx=%zu",
	    e.cy, e.cx);

	for (i = 0; i < 26; i++)
		free(e.vi_regs[i].bytes);
	for (i = 0; i < e.cl_nregs; i++) {
		free(e.cl_regs[i].name);
		free(e.cl_regs[i].reg.bytes);
	}
	free(e.cl_regs);
	free(e.clip);
	text_free(e.t);
	g_cfg = old;
}

/* The mark bridge: a program sets and reads vi's marks as positions, and they
 * are vi's own marks (shared). A position from a mark feeds another verb. */
static void
t_cl_mark(Test *t)
{
	const Cfg *old = g_cfg;
	ClProg *p;
	char err[64];
	const char *s;
	size_t len;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	e.t->owner = &e;		/* so marks track edits, as in the editor */
	text_insert(e.t, 0, 0, "aaa", 3);
	text_split(e.t, 0, 3); text_insert(e.t, 1, 0, "bbbbb", 5);

	/* set mark a at row 2, column 3 (1-based), read back as vi's mark a */
	p = cl_parse("mark a [pos 2 3]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_ASSERT(t, e.vi_marks_set & ((uint64_t)1 << 0));
	TAP_CHECKF(t, e.vi_mark_y[0] == 1 && e.vi_mark_x[0] == 2,
	    "mark a y=%zu x=%zu", e.vi_mark_y[0], e.vi_mark_x[0]);

	/* a mark read back feeds a position: put a string at mark a */
	p = cl_parse("put X at [mark a]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	s = text_line(e.t, 1, &len);
	TAP_CHECKF(t, len == 6 && memcmp(s, "bbXbbb", 6) == 0,
	    "mark put [%.*s]", (int)len, s);

	/* an unset mark is an error, handled without a crash */
	p = cl_parse("put Y at [mark z]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECK(t, text_line_len(e.t, 1) == 6);	/* unchanged */

	/* go moves the cursor to a position; a mark is the jump-to-register form.
	 * Reset mark a first: the earlier put shifted it by tracking the edit. */
	p = cl_parse("mark a [pos 2 3]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	e.cy = 0; e.cx = 0;
	p = cl_parse("go [mark a]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.cy == 1 && e.cx == 2, "go mark cy=%zu cx=%zu",
	    e.cy, e.cx);
	TAP_CHECK(t, e.jump_n > 0);		/* the old spot was recorded */

	/* go [pos R C] is the go-to-line form, 1-based like the status bar */
	p = cl_parse("go [pos 1 2]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.cy == 0 && e.cx == 1, "go pos cy=%zu cx=%zu",
	    e.cy, e.cx);

	/* go needs a position, not a bare number; the error is reported, no move */
	p = cl_parse("go 3", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECK(t, e.cy == 0 && e.cx == 1);	/* unchanged */

	free(e.jumps);		/* go recorded jump-list entries */
	free(e.clip);
	text_free(e.t);
	g_cfg = old;
}

/* The capture suffix: a plain removing verb discards, its dotted twin also
 * pushes the removed text onto the kill stack, and kill-paste inserts the top
 * entry. The kill stack is separate from the clipboard and accumulates. */
static void
t_cl_capture(Test *t)
{
	const Cfg *old = g_cfg;
	const char *s;
	size_t len;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "hello world", 11);

	/* the plain verb discards: nothing reaches the kill stack */
	e.cy = 0; e.cx = 6;
	kb_run_action(&e, ACT_DELETE_TO_EOL, -1, NULL);
	TAP_CHECKF(t, e.kill_n == 0, "plain kill_n=%d", e.kill_n);
	TAP_CHECK(t, text_line_len(e.t, 0) == 6);		/* "hello " */

	/* the dotted verb captures the removed span */
	e.cx = 0;
	kb_run_action(&e, ACT_DELETE_TO_EOL_CAP, -1, NULL);
	TAP_CHECKF(t, e.kill_n == 1, "cap kill_n=%d", e.kill_n);
	TAP_CHECK(t, e.kill[0].len == 6 &&
	    memcmp(e.kill[0].bytes, "hello ", 6) == 0);
	TAP_CHECK(t, text_line_len(e.t, 0) == 0);		/* line cleared */

	/* kill-paste inserts the top entry at the cursor */
	kb_run_action(&e, ACT_KILL_PASTE, -1, NULL);
	s = text_line(e.t, 0, &len);
	TAP_CHECKF(t, len == 6 && memcmp(s, "hello ", 6) == 0,
	    "after paste len=%zu", len);

	/* a second capture accumulates, newest on top */
	text_insert(e.t, 0, 6, "world", 5);			/* "hello world" */
	e.cx = 0;
	kb_run_action(&e, ACT_DELETE_LINE_CAP, -1, NULL);
	TAP_CHECKF(t, e.kill_n == 2, "accum kill_n=%d", e.kill_n);
	TAP_CHECK(t, e.kill[1].len == 12 &&
	    memcmp(e.kill[1].bytes, "hello world\n", 12) == 0);

	ed_kill_free(&e);
	TAP_CHECK(t, e.kill_n == 0);
	text_free(e.t);
	g_cfg = old;
}

/* Open files as buffers: a region may name another open file (1-based), which
 * copy reads and put/delete edit in place, and go-file switches the focus. */
static void
t_cl_crossfile(Test *t)
{
	const Cfg *old = g_cfg;
	ClProg *p;
	char err[64];
	const char *s;
	size_t len;
	int i;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.swap_enabled = 0;	/* no swap files from this test */
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "alpha", 5);

	/* two open files: buffer 1 is current (e->t), buffer 2 is parked */
	TAP_ASSERT(t, buf_slot(&e) == 0);
	TAP_ASSERT(t, buf_slot(&e) == 1);
	memset(&e.bufs[0], 0, sizeof(e.bufs[0]));
	memset(&e.bufs[1], 0, sizeof(e.bufs[1]));
	e.cur = 0;
	e.bufs[0].t = e.t;
	e.bufs[1].t = text_new();
	TAP_ASSERT(t, e.bufs[1].t != NULL);
	text_insert(e.bufs[1].t, 0, 0, "bravo", 5);

	/* cross-file read: copy line 1 of file 2 into register a */
	p = cl_parse("copy [region line 1 1 file 2] [reg a]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[0].len == 6 &&
	    memcmp(e.vi_regs[0].bytes, "bravo\n", 6) == 0,
	    "xfile read len=%zu", e.vi_regs[0].len);

	/* cross-file write: insert a string at the head of file 2 */
	p = cl_parse("put INS at [pos 1 1] file 2", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	s = text_line(e.bufs[1].t, 0, &len);
	TAP_CHECKF(t, len == 8 && memcmp(s, "INSbravo", 8) == 0,
	    "xfile put [%.*s]", (int)len, s);
	/* the current file is untouched by edits aimed at file 2 */
	s = text_line(e.t, 0, &len);
	TAP_CHECK(t, len == 5 && memcmp(s, "alpha", 5) == 0);

	/* cross-file delete: remove the inserted span from file 2 */
	p = cl_parse("delete [region char [pos 1 1] [pos 1 4] file 2]",
	    err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	s = text_line(e.bufs[1].t, 0, &len);
	TAP_CHECKF(t, len == 5 && memcmp(s, "bravo", 5) == 0,
	    "xfile delete [%.*s]", (int)len, s);

	/* go-file switches the focus to file 2 */
	p = cl_parse("go-file 2", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECK(t, e.cur == 1 && e.t == e.bufs[1].t);

	/* an out-of-range file number is an error, not a crash or a switch */
	p = cl_parse("go-file 9", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECK(t, e.cur == 1);

	for (i = 0; i < 26; i++)
		free(e.vi_regs[i].bytes);
	for (i = 0; i < e.cl_nregs; i++) {
		free(e.cl_regs[i].name);
		free(e.cl_regs[i].reg.bytes);
	}
	free(e.cl_regs);
	free(e.clip);
	text_free(e.bufs[0].t);
	text_free(e.bufs[1].t);
	free(e.bufs);
	g_cfg = old;
}

/* to and span borrow vi's motions and text objects: to yields the position a
 * motion lands on, span a text object as a region, so operators reach "the
 * word" and "to end of line" without naming coordinates. */
static void
t_cl_motion(Test *t)
{
	const Cfg *old = g_cfg;
	ClProg *p;
	char err[64];
	int i;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "hello world foo", 15);

	/* to word: the next word start; a char region to it is dw-like */
	e.cy = 0; e.cx = 0;
	p = cl_parse("copy [region char [cursor] [to word]] [reg a]",
	    err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[0].len == 6 &&
	    memcmp(e.vi_regs[0].bytes, "hello ", 6) == 0,
	    "to word [%.*s]", (int)e.vi_regs[0].len, e.vi_regs[0].bytes);

	/* to word-end lands on the last rune, so the exclusive region stops short */
	e.cy = 0; e.cx = 0;
	p = cl_parse("copy [region char [cursor] [to word-end]] [reg b]",
	    err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[1].len == 4 &&
	    memcmp(e.vi_regs[1].bytes, "hell", 4) == 0,
	    "to word-end [%.*s]", (int)e.vi_regs[1].len, e.vi_regs[1].bytes);

	/* to line-end reaches the line's end (the end position is past the last
	 * rune, so the region includes it) */
	e.cy = 0; e.cx = 0;
	p = cl_parse("copy [region char [cursor] [to line-end]] [reg c]",
	    err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[2].len == 15 &&
	    memcmp(e.vi_regs[2].bytes, "hello world foo", 15) == 0,
	    "to line-end len=%zu", e.vi_regs[2].len);

	/* span inner word is the word under the cursor */
	e.cy = 0; e.cx = 0;
	p = cl_parse("copy [span inner word] [reg d]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[3].len == 5 &&
	    memcmp(e.vi_regs[3].bytes, "hello", 5) == 0,
	    "span iw [%.*s]", (int)e.vi_regs[3].len, e.vi_regs[3].bytes);

	/* span around word takes the trailing whitespace too */
	e.cy = 0; e.cx = 0;
	p = cl_parse("copy [span around word] [reg e]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[4].len == 6 &&
	    memcmp(e.vi_regs[4].bytes, "hello ", 6) == 0,
	    "span aw [%.*s]", (int)e.vi_regs[4].len, e.vi_regs[4].bytes);

	/* go accepts a motion position: jump to the next word start */
	e.cy = 0; e.cx = 0;
	p = cl_parse("go [to word]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.cy == 0 && e.cx == 6, "go to word cx=%zu", e.cx);

	/* an unknown motion is an error, not a move */
	p = cl_parse("go [to sideways]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECK(t, e.cx == 6);		/* unchanged */

	/* extra lines for the bracket, quote, indent, and big-word motions:
	 * 1 "  indented", 2 "a(bc)d", 3 x "q" y, 4 "foo.bar baz" */
	text_split(e.t, 0, 15); text_insert(e.t, 1, 0, "  indented", 10);
	text_split(e.t, 1, 10); text_insert(e.t, 2, 0, "a(bc)d", 6);
	text_split(e.t, 2, 6);  text_insert(e.t, 3, 0, "x \"q\" y", 7);
	text_split(e.t, 3, 7);  text_insert(e.t, 4, 0, "foo.bar baz", 11);

	/* to line-begin and to first-nonblank on the indented line */
	e.cy = 1; e.cx = 6;
	p = cl_parse("go [to line-begin]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p); cl_prog_free(p);
	TAP_CHECKF(t, e.cy == 1 && e.cx == 0, "to line-begin cx=%zu", e.cx);
	p = cl_parse("go [to first-nonblank]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p); cl_prog_free(p);
	TAP_CHECKF(t, e.cy == 1 && e.cx == 2, "to first-nonblank cx=%zu", e.cx);

	/* to file-top and file-bottom land on the first non-blank of each end */
	e.cy = 2; e.cx = 0;
	p = cl_parse("go [to file-top]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p); cl_prog_free(p);
	TAP_CHECKF(t, e.cy == 0 && e.cx == 0, "to file-top %zu,%zu", e.cy, e.cx);
	p = cl_parse("go [to file-bottom]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p); cl_prog_free(p);
	TAP_CHECKF(t, e.cy == 4 && e.cx == 0, "to file-bottom %zu,%zu",
	    e.cy, e.cx);

	/* to matching-bracket on "a(bc)d": from '(' (col 1) to ')' (col 4) */
	e.cy = 2; e.cx = 1;
	p = cl_parse("go [to matching-bracket]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p); cl_prog_free(p);
	TAP_CHECKF(t, e.cy == 2 && e.cx == 4, "to match cx=%zu", e.cx);

	/* span inner/around paren inside "a(bc)d" */
	e.cy = 2; e.cx = 2;
	p = cl_parse("copy [span inner paren] [reg f]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p); cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[5].len == 2 &&
	    memcmp(e.vi_regs[5].bytes, "bc", 2) == 0,
	    "span i paren [%.*s]", (int)e.vi_regs[5].len, e.vi_regs[5].bytes);
	e.cy = 2; e.cx = 2;
	p = cl_parse("copy [span around paren] [reg g]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p); cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[6].len == 4 &&
	    memcmp(e.vi_regs[6].bytes, "(bc)", 4) == 0,
	    "span a paren [%.*s]", (int)e.vi_regs[6].len, e.vi_regs[6].bytes);

	/* span inner double-quote inside x "q" y */
	e.cy = 3; e.cx = 3;
	p = cl_parse("copy [span inner double-quote] [reg h]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p); cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[7].len == 1 && e.vi_regs[7].bytes[0] == 'q',
	    "span i dquote [%.*s]", (int)e.vi_regs[7].len, e.vi_regs[7].bytes);

	/* big-word skips the punctuation that word stops on: "foo.bar baz" */
	e.cy = 4; e.cx = 0;
	p = cl_parse("go [to big-word]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p); cl_prog_free(p);
	TAP_CHECKF(t, e.cy == 4 && e.cx == 8, "to big-word cx=%zu", e.cx);

	free(e.jumps);
	for (i = 0; i < 26; i++)
		free(e.vi_regs[i].bytes);
	free(e.clip);
	text_free(e.t);
	g_cfg = old;
}

/* The selection form turns the live selection into a region, with its kind
 * following the selection's shape (char run, whole lines, or a block). */
static void
t_cl_selection(Test *t)
{
	const Cfg *old = g_cfg;
	ClProg *p;
	char err[64];
	const char *s;
	size_t len;
	int i;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "hello world", 11);
	text_split(e.t, 0, 11); text_insert(e.t, 1, 0, "foo bar", 7);

	/* a charwise selection of "hello" (anchor 0,0 to cursor 0,5) */
	e.sel_active = 1;
	e.vi_visual = 'v';
	e.sel_block = 0;
	e.ay = 0; e.ax = 0; e.cy = 0; e.cx = 5;
	p = cl_parse("copy [selection] [reg r]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[17].len == 5 &&
	    memcmp(e.vi_regs[17].bytes, "hello", 5) == 0,
	    "sel char [%.*s]", (int)e.vi_regs[17].len, e.vi_regs[17].bytes);

	/* a linewise selection spans whole rows, each with its newline */
	e.vi_visual = 'V';
	e.ay = 0; e.ax = 0; e.cy = 1; e.cx = 0;
	p = cl_parse("copy [selection] [reg s]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[18].len == 20 &&
	    memcmp(e.vi_regs[18].bytes, "hello world\nfoo bar\n", 20) == 0,
	    "sel line len=%zu", e.vi_regs[18].len);
	TAP_CHECK(t, e.vi_regs[18].linewise == 1);

	/* a block selection is a rect: columns 0..2 of both rows */
	e.vi_visual = VI_VBLOCK;
	e.sel_block = 1;
	e.ay = 0; e.ax = 0; e.cy = 1; e.cx = 2;
	p = cl_parse("copy [selection] [reg t]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[19].len == 7 &&
	    memcmp(e.vi_regs[19].bytes, "hel\nfoo", 7) == 0,
	    "sel block [%.*s]", (int)e.vi_regs[19].len, e.vi_regs[19].bytes);
	TAP_CHECK(t, e.vi_regs[19].block == 1);

	/* delete through the selection removes the span */
	e.vi_visual = 'v';
	e.sel_block = 0;
	e.ay = 0; e.ax = 0; e.cy = 0; e.cx = 6;	/* "hello " */
	p = cl_parse("delete [selection]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	s = text_line(e.t, 0, &len);
	TAP_CHECKF(t, len == 5 && memcmp(s, "world", 5) == 0,
	    "after sel delete [%.*s]", (int)len, s);

	/* deselect drops the selection state */
	e.sel_active = 1;
	e.vi_visual = VI_VBLOCK;
	e.sel_block = 1;
	p = cl_parse("deselect", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECK(t, e.sel_active == 0 && e.vi_visual == 0 && e.sel_block == 0);

	/* with no selection, the form is an error, not a crash */
	e.sel_active = 0;
	p = cl_parse("copy [selection] [reg u]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECK(t, e.vi_regs['u' - 'a'].bytes == NULL);

	for (i = 0; i < 26; i++)
		free(e.vi_regs[i].bytes);
	free(e.clip);
	text_free(e.t);
	g_cfg = old;
}

/* The block form turns the WordStar block markers into a region, a char run or,
 * for a column block, a rect, parallel to the selection form. */
static void
t_cl_block(Test *t)
{
	const Cfg *old = g_cfg;
	ClProg *p;
	char err[64];
	int i;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "hello world", 11);
	text_split(e.t, 0, 11); text_insert(e.t, 1, 0, "foo bar", 7);

	/* a char block from (0,0) to (0,5) is "hello" */
	e.blk_bset = e.blk_eset = 1;
	e.blk_column = 0;
	e.blk_by = 0; e.blk_bx = 0; e.blk_ey = 0; e.blk_ex = 5;
	p = cl_parse("copy [block] [reg a]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[0].len == 5 &&
	    memcmp(e.vi_regs[0].bytes, "hello", 5) == 0,
	    "block char [%.*s]", (int)e.vi_regs[0].len, e.vi_regs[0].bytes);

	/* a column block spanning columns 0..2 of both rows is a rect */
	e.blk_column = 1;
	e.blk_by = 0; e.blk_bx = 0; e.blk_ey = 1; e.blk_ex = 2;
	p = cl_parse("copy [block] [reg b]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[1].len == 7 &&
	    memcmp(e.vi_regs[1].bytes, "hel\nfoo", 7) == 0,
	    "block column [%.*s]", (int)e.vi_regs[1].len, e.vi_regs[1].bytes);
	TAP_CHECK(t, e.vi_regs[1].block == 1);

	/* deleting through a char block removes the span */
	e.blk_column = 0;
	e.blk_by = 0; e.blk_bx = 0; e.blk_ey = 0; e.blk_ex = 6;	/* "hello " */
	p = cl_parse("delete [block]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	{
		const char *s;
		size_t len;

		s = text_line(e.t, 0, &len);
		TAP_CHECKF(t, len == 5 && memcmp(s, "world", 5) == 0,
		    "after block delete [%.*s]", (int)len, s);
	}

	/* with no block marked, the form is an error, not a crash */
	e.blk_bset = e.blk_eset = 0;
	p = cl_parse("copy [block] [reg c]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECK(t, e.vi_regs['c' - 'a'].bytes == NULL);

	for (i = 0; i < 26; i++)
		free(e.vi_regs[i].bytes);
	free(e.clip);
	text_free(e.t);
	g_cfg = old;
}

/* select REGION lights a region up as the live selection, so its kind sets the
 * selection shape, the cursor lands at the far end, and reading [selection]
 * back gives the same span. An anchored region drives it, so marks become a
 * visible highlight. */
static void
t_cl_select(Test *t)
{
	const Cfg *old = g_cfg;
	ClProg *p;
	char err[64];
	int i;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	e.t->owner = &e;
	text_insert(e.t, 0, 0, "hello world", 11);
	text_split(e.t, 0, 11); text_insert(e.t, 1, 0, "foo bar", 7);

	/* an anchored char region a..b brackets "hello" (row 0, cols 0..5) */
	vi_mark_set(&e, 0, 0, 0);
	vi_mark_set(&e, 1, 0, 5);
	p = cl_parse("select [region char mark a b]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.sel_active && e.vi_visual == 0 && !e.sel_block &&
	    e.ay == 0 && e.ax == 0 && e.cy == 0 && e.cx == 5,
	    "char sel a=%zu,%zu c=%zu,%zu vis=%d blk=%d",
	    e.ay, e.ax, e.cy, e.cx, e.vi_visual, e.sel_block);
	/* [selection] reads the same span back out */
	p = cl_parse("copy [selection] [reg a]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[0].len == 5 &&
	    memcmp(e.vi_regs[0].bytes, "hello", 5) == 0,
	    "selection round-trip [%.*s]",
	    (int)e.vi_regs[0].len, e.vi_regs[0].bytes);

	/* a line region makes a linewise selection spanning rows 0..1 */
	p = cl_parse("select [region line 1 2]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.sel_active && e.vi_visual == 'V' && !e.sel_block &&
	    e.ay == 0 && e.cy == 1, "line sel a=%zu c=%zu vis=%d",
	    e.ay, e.cy, e.vi_visual);

	/* a rect region makes a block selection with inclusive corners */
	p = cl_parse("select [region rect [pos 1 1] [pos 2 3]]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.sel_active && e.sel_block && e.vi_visual == 0 &&
	    e.ay == 0 && e.ax == 0 && e.cy == 1 && e.cx == 2,
	    "rect sel a=%zu,%zu c=%zu,%zu blk=%d",
	    e.ay, e.ax, e.cy, e.cx, e.sel_block);

	/* a non-text value (the clipboard) is an error and leaves the selection */
	e.sel_active = 0;
	p = cl_parse("select $clip", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECK(t, e.sel_active == 0);

	for (i = 0; i < 26; i++)
		free(e.vi_regs[i].bytes);
	free(e.clip);
	free(e.jumps);		/* select records a jump-back origin */
	text_free(e.t);
	g_cfg = old;
}

/* span inner|around paragraph is a line object: it spans whole rows the way vi
 * ip/ap do, inner the run of text lines under the cursor, around the trailing
 * blank lines too. */
static void
t_cl_span_para(Test *t)
{
	const Cfg *old = g_cfg;
	ClProg *p;
	char err[64];
	int i;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	/* rows: 0 "line a", 1 "line b", 2 "", 3 "line c" */
	text_insert(e.t, 0, 0, "line a", 6);
	text_split(e.t, 0, 6); text_insert(e.t, 1, 0, "line b", 6);
	text_split(e.t, 1, 6);			/* row 2 is the empty tail */
	text_split(e.t, 2, 0); text_insert(e.t, 3, 0, "line c", 6);

	/* inner: the two text lines holding the cursor, as a line region */
	e.cy = 0; e.cx = 0;
	p = cl_parse("copy [span inner paragraph] [reg a]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[0].len == 14 &&
	    memcmp(e.vi_regs[0].bytes, "line a\nline b\n", 14) == 0,
	    "span ip [%.*s]", (int)e.vi_regs[0].len, e.vi_regs[0].bytes);

	/* around: the blank line after the paragraph is taken too */
	e.cy = 0; e.cx = 0;
	p = cl_parse("copy [span around paragraph] [reg b]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[1].len == 15 &&
	    memcmp(e.vi_regs[1].bytes, "line a\nline b\n\n", 15) == 0,
	    "span ap [%.*s]", (int)e.vi_regs[1].len, e.vi_regs[1].bytes);

	/* deleting through the inner paragraph removes those whole rows */
	e.cy = 0; e.cx = 0;
	p = cl_parse("delete [span inner paragraph]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	{
		const char *s;
		size_t len;

		s = text_line(e.t, 0, &len);
		TAP_CHECKF(t, len == 0, "after para delete row0 len=%zu", len);
	}

	for (i = 0; i < 26; i++)
		free(e.vi_regs[i].bytes);
	free(e.clip);
	text_free(e.t);
	g_cfg = old;
}

/* An anchored region names its endpoints by mark, so it tracks edits: a region
 * set up before an edit still spans the right text after lines move. */
static void
t_cl_anchored(Test *t)
{
	const Cfg *old = g_cfg;
	ClProg *p;
	char err[64];
	const char *s;
	size_t len;
	int i;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	e.t->owner = &e;
	text_insert(e.t, 0, 0, "one", 3);
	text_split(e.t, 0, 3); text_insert(e.t, 1, 0, "two", 3);
	text_split(e.t, 1, 3); text_insert(e.t, 2, 0, "three", 5);

	/* marks a and b bracket "two" on line 2 (0-based row 1, cols 0..3) */
	vi_mark_set(&e, 0, 1, 0);
	vi_mark_set(&e, 1, 1, 3);

	/* insert a blank line at the top; the tracking marks move down a row */
	text_split(e.t, 0, 0);
	TAP_CHECKF(t, e.vi_mark_y[0] == 2 && e.vi_mark_y[1] == 2,
	    "marks tracked to row %zu,%zu", e.vi_mark_y[0], e.vi_mark_y[1]);

	/* the anchored char region still spans "two" at its new place */
	p = cl_parse("copy [region char mark a b] [reg c]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[2].len == 3 &&
	    memcmp(e.vi_regs[2].bytes, "two", 3) == 0,
	    "anchored char [%.*s]", (int)e.vi_regs[2].len, e.vi_regs[2].bytes);

	/* the line form spans the whole row the marks sit on, with a newline */
	p = cl_parse("copy [region line mark a b] [reg d]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[3].len == 4 &&
	    memcmp(e.vi_regs[3].bytes, "two\n", 4) == 0,
	    "anchored line [%.*s]", (int)e.vi_regs[3].len, e.vi_regs[3].bytes);

	/* deleting through an anchored region removes the tracked span */
	p = cl_parse("delete [region char mark a b]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	s = text_line(e.t, 2, &len);
	TAP_CHECKF(t, len == 0, "after anchored delete row2 len=%zu", len);

	/* an unset endpoint mark is an error, not a crash */
	p = cl_parse("copy [region char mark a z] [reg e]", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECK(t, e.vi_regs['e' - 'a'].bytes == NULL);	/* never filled */

	for (i = 0; i < 26; i++)
		free(e.vi_regs[i].bytes);
	free(e.clip);
	text_free(e.t);
	g_cfg = old;
}

/* An anchored region can name another open file: its endpoint marks live in
 * that file and track its edits, so a span bracketed in file 2 stays right
 * even as file 2 changes. */
static void
t_cl_anchored_xfile(Test *t)
{
	const Cfg *old = g_cfg;
	ClProg *p;
	char err[64];
	int i;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.swap_enabled = 0;
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	text_insert(e.t, 0, 0, "alpha", 5);

	/* file 1 current, file 2 parked holding "aa bb cc" */
	TAP_ASSERT(t, buf_slot(&e) == 0);
	TAP_ASSERT(t, buf_slot(&e) == 1);
	memset(&e.bufs[0], 0, sizeof(e.bufs[0]));
	memset(&e.bufs[1], 0, sizeof(e.bufs[1]));
	e.cur = 0;
	e.bufs[0].t = e.t;
	e.bufs[1].t = text_new();
	TAP_ASSERT(t, e.bufs[1].t != NULL);
	text_insert(e.bufs[1].t, 0, 0, "aa bb cc", 8);

	/* marks a and b bracket "bb" (cols 3..5) in the parked file's own slot */
	e.bufs[1].vi_mark_y[0] = 0; e.bufs[1].vi_mark_x[0] = 3;
	e.bufs[1].vi_mark_y[1] = 0; e.bufs[1].vi_mark_x[1] = 5;
	e.bufs[1].vi_marks_set = ((uint64_t)1 << 0) | ((uint64_t)1 << 1);

	/* anchored char region over file 2 grabs "bb" */
	p = cl_parse("copy [region char mark a b file 2] [reg a]",
	    err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[0].len == 2 &&
	    memcmp(e.vi_regs[0].bytes, "bb", 2) == 0,
	    "xfile anchored [%.*s]", (int)e.vi_regs[0].len, e.vi_regs[0].bytes);

	/* an edit at the head of file 2 shifts those marks right; the anchored
	 * region still spans "bb" at its new columns */
	p = cl_parse("put XX at [pos 1 1] file 2", err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.bufs[1].vi_mark_x[0] == 5 && e.bufs[1].vi_mark_x[1] == 7,
	    "xfile marks tracked to %zu,%zu",
	    e.bufs[1].vi_mark_x[0], e.bufs[1].vi_mark_x[1]);
	p = cl_parse("copy [region char mark a b file 2] [reg b]",
	    err, sizeof(err));
	TAP_ASSERT(t, p != NULL);
	cl_run(&e, p);
	cl_prog_free(p);
	TAP_CHECKF(t, e.vi_regs[1].len == 2 &&
	    memcmp(e.vi_regs[1].bytes, "bb", 2) == 0,
	    "xfile anchored after edit [%.*s]",
	    (int)e.vi_regs[1].len, e.vi_regs[1].bytes);

	/* the current file never moved under these file-2 operations */
	TAP_CHECK(t, e.cur == 0 && e.t == e.bufs[0].t);

	for (i = 0; i < 26; i++)
		free(e.vi_regs[i].bytes);
	for (i = 0; i < e.cl_nregs; i++) {
		free(e.cl_regs[i].name);
		free(e.cl_regs[i].reg.bytes);
	}
	free(e.cl_regs);
	free(e.clip);
	text_free(e.bufs[0].t);
	text_free(e.bufs[1].t);
	free(e.bufs);
	g_cfg = old;
}

/* Marks ride edits instead of going stale: an edit before a mark shifts it,
 * with right gravity at the mark itself, across inserts, deletes, and the
 * line split and join. editor_init registers the editor for tracking. */
static void
t_mark_track(Test *t)
{
	const Cfg *old = g_cfg;
	Editor e;

	g_cfg = NULL;
	editor_init(&e);
	e.t = text_new();
	TAP_ASSERT(t, e.t != NULL);
	e.t->owner = &e;		/* edits adjust this editor's marks */
	text_insert(e.t, 0, 0, "hello", 5);
	text_split(e.t, 0, 5); text_insert(e.t, 1, 0, "world", 5);

	/* mark on line 2 at column 3 (0-based row 1, col 2) */
	vi_mark_set(&e, 0, 1, 2);

	/* inserting earlier on the same line shifts the column right */
	text_insert(e.t, 1, 0, "XY", 2);		/* "XYworld" */
	TAP_CHECKF(t, e.vi_mark_y[0] == 1 && e.vi_mark_x[0] == 4,
	    "after insert y=%zu x=%zu", e.vi_mark_y[0], e.vi_mark_x[0]);

	/* right gravity: an insert exactly at the mark pushes it along */
	text_insert(e.t, 1, 4, "Z", 1);			/* at the mark */
	TAP_CHECKF(t, e.vi_mark_x[0] == 5, "right gravity x=%zu",
	    e.vi_mark_x[0]);

	/* deleting earlier on the line shifts the column back */
	text_delete(e.t, 1, 0, 2);			/* remove "XY" */
	TAP_CHECKF(t, e.vi_mark_x[0] == 3, "after delete x=%zu",
	    e.vi_mark_x[0]);

	/* inserting a line above shifts the row down (split on line 1) */
	text_split(e.t, 0, 0);				/* a blank line above */
	TAP_CHECKF(t, e.vi_mark_y[0] == 2 && e.vi_mark_x[0] == 3,
	    "after split y=%zu x=%zu", e.vi_mark_y[0], e.vi_mark_x[0]);

	/* joining the blank line back lifts the row up again */
	text_join(e.t, 0);
	TAP_CHECKF(t, e.vi_mark_y[0] == 1 && e.vi_mark_x[0] == 3,
	    "after join y=%zu x=%zu", e.vi_mark_y[0], e.vi_mark_x[0]);

	/* a mark on a joined-away line folds onto the join point. Set mark b at
	 * the head of line 2, join line 1 with it; b lands after line 1's text. */
	vi_mark_set(&e, 1, 1, 0);			/* line 2, col 0 */
	text_join(e.t, 0);				/* "hello" + "Zworld" */
	TAP_CHECKF(t, e.vi_mark_y[1] == 0 && e.vi_mark_x[1] == 5,
	    "join fold y=%zu x=%zu", e.vi_mark_y[1], e.vi_mark_x[1]);

	text_free(e.t);
	g_cfg = old;
}

const Case tap_cases[] = {
	{ "ed_pos", t_ed_pos },
	{ "cl_parse", t_cl_parse },
	{ "cl_eval", t_cl_eval },
	{ "cl_dialog_builtins", t_cl_dialog_builtins },
	{ "cl_if", t_cl_if },
	{ "cl_bool", t_cl_bool },
	{ "cl_loop", t_cl_loop },
	{ "cl_expr", t_cl_expr },
	{ "cl_region", t_cl_region },
	{ "cl_rect", t_cl_rect },
	{ "block_column", t_block_column },
	{ "cl_reg", t_cl_reg },
	{ "cl_run", t_cl_run },
	{ "cl_mark", t_cl_mark },
	{ "cl_capture", t_cl_capture },
	{ "cl_crossfile", t_cl_crossfile },
	{ "cl_motion", t_cl_motion },
	{ "cl_selection", t_cl_selection },
	{ "cl_block", t_cl_block },
	{ "cl_select", t_cl_select },
	{ "cl_span_para", t_cl_span_para },
	{ "cl_anchored", t_cl_anchored },
	{ "cl_anchored_xfile", t_cl_anchored_xfile },
	{ "mark_track", t_mark_track },
	{ "keymap_prog", t_keymap_prog },
	{ "utf8_roundtrip", t_utf8_roundtrip },
	{ "rune_width", t_rune_width },
	{ "disp_cols", t_disp_cols },
	{ "color256_to_16", t_color256_to_16 },
	{ "rgb_to_ansi16", t_rgb_to_ansi16 },
	{ "wrap_next", t_wrap_next },
	{ "line_rows", t_line_rows },
	{ "seg_index_of", t_seg_index_of },
	{ "syntax_c", t_syntax_c },
	{ "syntax_block_comment_carry", t_syntax_block_comment_carry },
	{ "syntax_refine", t_syntax_refine },
	{ "syntax_md", t_syntax_md },
	{ "syntax_md_embed", t_syntax_md_embed },
	{ "syntax_js", t_syntax_js },
	{ "syntax_html", t_syntax_html },
	{ "syntax_ini", t_syntax_ini },
	{ "syntax_gitcommit", t_syntax_gitcommit },
	{ "syntax_pascal", t_syntax_pascal },
	{ "syntax_basic", t_syntax_basic },
	{ "mkdir_p", t_mkdir_p },
	{ "cli_config_path", t_cli_config_path },
	{ "tkbd_modother", t_tkbd_modother },
#ifndef VEDIT_NO_MOUSE
	{ "tkbd_mouse", t_tkbd_mouse },
	{ "mouse_default", t_mouse_default },
#endif
#ifdef VEDIT_MAIL
	{ "mail_parse", t_mail_parse },
	{ "mail_words", t_mail_words },
	{ "maildir", t_maildir },
#endif
	{ "entry_scroll", t_entry_scroll },
	{ "text_fp_roundtrip", t_text_fp_roundtrip },
	{ "tbl_fields", t_tbl_fields },
	{ "tbl_label", t_tbl_label },
	{ "tbl_sniff", t_tbl_sniff },
	{ "tbl_join", t_tbl_join },
	{ "tbl_formula", t_tbl_formula },
	{ "tbl_formula_cycle", t_tbl_formula_cycle },
	{ "tbl_formula_range", t_tbl_formula_range },
	{ "tbl_reloc", t_tbl_reloc },
	{ "tbl_reloc_live", t_tbl_reloc_live },
	{ "tbl_sort_reloc", t_tbl_sort_reloc },
	{ "tbl_sort_live", t_tbl_sort_live },
	{ "tbl_paste_reloc", t_tbl_paste_reloc },
	{ "tbl_paste_shift", t_tbl_paste_shift },
	{ "tbl_paste_cell_shift", t_tbl_paste_cell_shift },
	{ "tbl_row_move", t_tbl_row_move },
	{ "tbl_cell_move", t_tbl_cell_move },
	{ "tbl_col_paste_shift", t_tbl_col_paste_shift },
	{ "tbl_range_paste_shift", t_tbl_range_paste_shift },
	{ "tbl_ext_range_paste_shift", t_tbl_ext_range_paste_shift },
	{ "swap_paths", t_swap_paths },
	{ "atomic_save", t_atomic_save },
	{ "save_rodir_fallback", t_save_rodir_fallback },
	{ "backup_save", t_backup_save },
	{ "map_load", t_map_load },
	{ "map_remap", t_map_remap },
	{ "lines_gap", t_lines_gap },
#ifdef __linux__
	{ "map_torn", t_map_torn },
#endif
	{ "swap_write_clear", t_swap_write_clear },
	{ "swap_flush_all", t_swap_flush_all },
	{ "text_edit_undo", t_text_edit_undo },
	{ "edit_roundtrip", t_edit_roundtrip },
	{ "multiline_buffer", t_multiline_buffer },
	{ "pick_fit", t_pick_fit },
	{ "filepick_cmp", t_filepick_cmp },
	{ "pick_jump", t_pick_jump },
	{ "filepick_load", t_filepick_load },
	{ "filepick_start_dir", t_filepick_start_dir },
	{ "filepick_submit", t_filepick_submit },
	{ "filepick_crumbs", t_filepick_crumbs },
	{ "pick_fit_crumb", t_pick_fit_crumb },
	{ "cfg_parse", t_cfg_parse },
	{ "cfg_include_resolve", t_cfg_include_resolve },
	{ "cfg_resolve", t_cfg_resolve },
	{ "keymap_cycle", t_keymap_cycle },
	{ "keymap_bind", t_keymap_bind },
	{ "keymap_block", t_keymap_block },
	{ "keymap_format", t_keymap_format },
	{ "keymap_help", t_keymap_help },
	{ "cfg_env", t_cfg_env },
	{ "cfg_color", t_cfg_color },
	{ "cfg_theme", t_cfg_theme },
	{ "jsf_charset", t_jsf_charset },
	{ "jsf_highlight", t_jsf_highlight },
	{ "jsf_color_only", t_jsf_color_only },
	{ "jsf_embed", t_jsf_embed },
	{ "jsf_linecomment", t_jsf_linecomment },
	{ "jsf_recolormark", t_jsf_recolormark },
	{ "jsf_include", t_jsf_include },
	{ "replace", t_replace },
	{ "regex_engine", t_regex_engine },
	{ "base64", t_base64 },
	{ "eol", t_eol },
	{ "indent", t_indent },
	{ "retab", t_retab },
	{ "tags", t_tags },
	{ "ex_abbrev", t_ex_abbrev },
	{ "ex_subst", t_ex_subst },
	{ "path_normalize", t_path_normalize },
	{ "include_target", t_include_target },
	{ "cc_split", t_cc_split },
	{ "cc_db", t_cc_db },
	{ "cc_cache", t_cc_cache },
#ifndef VEDIT_NO_TOOLS
	{ "tool_sev", t_tool_sev },
	{ "tool_nav", t_tool_nav },
	{ "tool_expand", t_tool_expand },
	{ "tool_parse", t_tool_parse },
	{ "tool_pattern", t_tool_pattern },
	{ "tool_run", t_tool_run },
	{ "tool_strip", t_tool_strip },
#endif
	{ "buf_same_file", t_buf_same_file },
	{ "buf_switch_clears_status", t_buf_switch_clears_status },
	{ "bufpick", t_bufpick },
	{ "sym_classify", t_sym_classify },
	{ "symscan", t_symscan },
	{ "isearch", t_isearch },
	{ NULL, NULL },
};
