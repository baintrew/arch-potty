/*
 * font.c - see font.h.
 *
 * Each glyph lives on a 4 x 6 grid (x to the right, y down, cap height 6,
 * descenders reach y = 7). A glyph is a list of polylines separated by '|',
 * and every point is two digits "xy". For example "062046|1333" is an 'A':
 * (0,6) -> (2,0) -> (4,6), plus the cross bar (1,3) -> (3,3). Every segment
 * is drawn as a round-capped stroke.
 */
#include <stddef.h>
#include <stdint.h>

#include "font.h"

#define GRID_ADVANCE 5.0f /* 4 units of glyph + 1 unit of spacing */
#define STROKE 0.55f      /* stroke half-width in grid units */

static const char *const ascii_glyphs[96] = {
	/* ' ' */ "",
	/* '!' */ "2024|2626",
	/* '"' */ "1112|3132",
	/* '#' */ "1016|3036|0242|0444",
	/* '$' */ "4130100102133344453616|2027",
	/* '%' */ "0640|1111|3535",
	/* '&' */ "4636010110302132",
	/* ''' */ "2021",
	/* '(' */ "30121436",
	/* ')' */ "10323416",
	/* '*' */ "2125|1234|3214",
	/* '+' */ "0343|2125",
	/* ',' */ "2617",
	/* '-' */ "1333",
	/* '.' */ "2626",
	/* '/' */ "0640",
	/* '0' */ "103041453616050110|3115",
	/* '1' */ "112026|1636",
	/* '2' */ "01103041420646",
	/* '3' */ "0110304142334445361605|1333",
	/* '4' */ "36300444",
	/* '5' */ "400003334445361605",
	/* '6' */ "30100105163645443303",
	/* '7' */ "004016",
	/* '8' */ "13020110304142331304051636454433",
	/* '9' */ "43130201103041453616",
	/* ':' */ "2222|2525",
	/* ';' */ "2222|2516",
	/* '<' */ "311335",
	/* '=' */ "1232|1434",
	/* '>' */ "113315",
	/* '?' */ "0110304142332324|2626",
	/* '@' */ "3423323445413010010516364645",
	/* 'A' */ "062046|1333",
	/* 'B' */ "06003041423303|3344453606",
	/* 'C' */ "4130100105163645",
	/* 'D' */ "00304145360600",
	/* 'E' */ "40000646|0333",
	/* 'F' */ "400006|0333",
	/* 'G' */ "41301001051636454323",
	/* 'H' */ "0006|4046|0343",
	/* 'I' */ "1030|2026|1636",
	/* 'J' */ "4045361605",
	/* 'K' */ "0006|4004|1346",
	/* 'L' */ "000646",
	/* 'M' */ "0600234046",
	/* 'N' */ "06004640",
	/* 'O' */ "103041453616050110",
	/* 'P' */ "06003041423303",
	/* 'Q' */ "103041453616050110|2446",
	/* 'R' */ "06003041423303|2346",
	/* 'S' */ "413010010213334445361605",
	/* 'T' */ "0040|2026",
	/* 'U' */ "000516364540",
	/* 'V' */ "002640",
	/* 'W' */ "0016233640",
	/* 'X' */ "0046|4006",
	/* 'Y' */ "002340|2326",
	/* 'Z' */ "00400646",
	/* '[' */ "30101636",
	/* '\' */ "0046",
	/* ']' */ "10303616",
	/* '^' */ "122032",
	/* '_' */ "0747",
	/* '`' */ "1021",
	/* lower case is mapped to upper case before lookup */
	"", "", "", "", "", "", "", "", "", "", "", "", "", "",
	"", "", "", "", "", "", "", "", "", "", "", "",
	/* '{' */ "30202213242636",
	/* '|' */ "2027",
	/* '}' */ "10202233242616",
	/* '~' */ "03123443",
	/* DEL */ "",
};

static const struct {
	uint32_t codepoint;
	const char *strokes;
} specials[] = {
	{ 0x00B0, "2031221120" },  /* ° */
	{ 0x00B1, "0242|2024|0646" }, /* ± */
	{ 0x00B7, "2323" },        /* · */
	{ 0x00D7, "1234|3214" },   /* × */
	{ 0x2190, "0343|210325" }, /* ← */
	{ 0x2191, "2026|022042" }, /* ↑ */
	{ 0x2192, "0343|214325" }, /* → */
	{ 0x2193, "2026|042644" }, /* ↓ */
	{ 0x2212, "1333" },        /* − (minus sign) */
};

static uint32_t utf8_next(const char **s)
{
	const unsigned char *p = (const unsigned char *)*s;
	uint32_t cp;
	int extra;
	if (p[0] < 0x80) {
		cp = p[0];
		extra = 0;
	} else if ((p[0] & 0xe0) == 0xc0) {
		cp = p[0] & 0x1f;
		extra = 1;
	} else if ((p[0] & 0xf0) == 0xe0) {
		cp = p[0] & 0x0f;
		extra = 2;
	} else {
		cp = p[0] & 0x07;
		extra = 3;
	}
	int i = 1;
	for (; i <= extra && (p[i] & 0xc0) == 0x80; i++)
		cp = (cp << 6) | (p[i] & 0x3f);
	*s += i;
	return cp;
}

static const char *glyph_for(uint32_t cp)
{
	if (cp >= 'a' && cp <= 'z')
		cp -= 'a' - 'A';
	if (cp >= 32 && cp < 128)
		return ascii_glyphs[cp - 32];
	for (size_t i = 0; i < sizeof(specials) / sizeof(specials[0]); i++)
		if (specials[i].codepoint == cp)
			return specials[i].strokes;
	return ascii_glyphs['?' - 32];
}

float font_text_width(const char *text, float size)
{
	int n = 0;
	while (*text) {
		utf8_next(&text);
		n++;
	}
	return n ? ((float)n * GRID_ADVANCE - 1.0f) * size / 6.0f : 0.0f;
}

static void add_glyph(struct path *p, const char *g, float ox, float oy, float unit, float r)
{
	vec2 prev = v2(0, 0);
	int have_prev = 0;
	while (*g) {
		if (*g == '|') {
			have_prev = 0;
			g++;
			continue;
		}
		if (!g[1])
			break;
		vec2 pt = v2(ox + (float)(g[0] - '0') * unit, oy + (float)(g[1] - '0') * unit);
		if (have_prev)
			path_add_capsule(p, prev, pt, r);
		prev = pt;
		have_prev = 1;
		g += 2;
	}
}

static void draw_text(struct canvas *c, const char *text, float x, float y, float size,
		      vec3 color, float alpha, float extra_radius)
{
	struct path p;
	path_init(&p);
	float unit = size / 6.0f;
	float r = STROKE * unit + extra_radius;
	while (*text) {
		const char *g = glyph_for(utf8_next(&text));
		if (*g) {
			path_clear(&p);
			add_glyph(&p, g, x, y, unit, r);
			canvas_fill_color(c, &p, color, alpha);
		}
		x += GRID_ADVANCE * unit;
	}
	path_free(&p);
}

void font_draw(struct canvas *c, const char *text, float x, float y, float size, vec3 color,
	       float alpha)
{
	draw_text(c, text, x, y, size, color, alpha, 0.0f);
}

void font_draw_halo(struct canvas *c, const char *text, float x, float y, float size, vec3 color,
		    float alpha)
{
	draw_text(c, text, x, y, size, v3(0.0f, 0.0f, 0.0f), alpha * 0.55f, size * 0.12f + 0.6f);
	draw_text(c, text, x, y, size, color, alpha, 0.0f);
}
