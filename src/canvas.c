/*
 * canvas.c - anti-aliased polygon rasteriser (see canvas.h).
 *
 * How the filling works, for the curious:
 *
 *   For every pixel row, the polygon is sampled along SUBSAMPLES horizontal
 *   "sub-scanlines". On each one we compute where the polygon's edges cross
 *   it, sort the crossings and walk them left to right while tracking the
 *   winding number. Wherever we are "inside", the span [xa, xb) adds
 *   1/SUBSAMPLES of coverage to the pixels it touches. Partially covered
 *   pixels at the span ends get exact fractional coverage. Fully covered
 *   pixels in the middle are added in O(1) with a difference array (accum),
 *   which is turned back into coverage with a running sum at the end of the
 *   row. Each touched pixel is then blended once with its coverage as alpha.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "canvas.h"

#define SUBSAMPLES 16

struct raster_edge {
	float x0, y0, y1, dxdy;
	int dir; /* +1 if the original edge went down the screen, -1 if up */
};

struct raster_crossing {
	float x;
	int dir;
};

static void *xgrow(void *ptr, int *cap, int need, size_t elem)
{
	if (need <= *cap)
		return ptr;
	int ncap = *cap ? *cap : 32;
	while (ncap < need)
		ncap *= 2;
	void *n = realloc(ptr, (size_t)ncap * elem);
	if (!n) {
		fprintf(stderr, "arch-potty: out of memory\n");
		abort();
	}
	*cap = ncap;
	return n;
}

/* ------------------------------------------------------------------ paths */

void path_init(struct path *p)
{
	memset(p, 0, sizeof(*p));
}

void path_free(struct path *p)
{
	free(p->pts);
	free(p->ends);
	memset(p, 0, sizeof(*p));
}

void path_clear(struct path *p)
{
	p->npts = 0;
	p->nconts = 0;
}

void path_move_to(struct path *p, vec2 pt)
{
	p->ends = xgrow(p->ends, &p->conts_cap, p->nconts + 1, sizeof(*p->ends));
	p->ends[p->nconts++] = p->npts;
	path_line_to(p, pt);
}

void path_line_to(struct path *p, vec2 pt)
{
	if (p->nconts == 0) {
		path_move_to(p, pt);
		return;
	}
	p->pts = xgrow(p->pts, &p->pts_cap, p->npts + 1, sizeof(*p->pts));
	p->pts[p->npts++] = pt;
	p->ends[p->nconts - 1] = p->npts;
}

void path_add_polygon(struct path *p, const vec2 *pts, int n)
{
	if (n < 1)
		return;
	path_move_to(p, pts[0]);
	for (int i = 1; i < n; i++)
		path_line_to(p, pts[i]);
}

void path_add_rect(struct path *p, float x, float y, float w, float h)
{
	vec2 r[4] = { v2(x, y), v2(x + w, y), v2(x + w, y + h), v2(x, y + h) };
	path_add_polygon(p, r, 4);
}

static int arc_segments(float r, int lo, int hi)
{
	int n = (int)(r * 0.9f);
	return n < lo ? lo : (n > hi ? hi : n);
}

void path_add_circle(struct path *p, vec2 c, float r)
{
	int n = arc_segments(r * 2.0f, 12, 96);
	for (int i = 0; i < n; i++) {
		float t = 2.0f * PI_F * (float)i / (float)n;
		vec2 pt = v2(c.x + r * cosf(t), c.y + r * sinf(t));
		if (i == 0)
			path_move_to(p, pt);
		else
			path_line_to(p, pt);
	}
}

void path_add_capsule(struct path *p, vec2 a, vec2 b, float r)
{
	/* Same orientation as path_add_circle/path_add_rect so that overlapping
	 * shapes in one path merge under the non-zero fill rule. */
	vec2 d = v2_sub(b, a);
	float len = v2_len(d);
	d = len > 1e-6f ? v2_scale(d, 1.0f / len) : v2(1.0f, 0.0f);
	vec2 n = v2(-d.y, d.x);
	int k = arc_segments(r, 3, 24);

	for (int i = 0; i <= k; i++) { /* half circle around a */
		float t = PI_F * (float)i / (float)k;
		vec2 off = v2_sub(v2_scale(n, cosf(t)), v2_scale(d, sinf(t)));
		vec2 pt = v2_add(a, v2_scale(off, r));
		if (i == 0)
			path_move_to(p, pt);
		else
			path_line_to(p, pt);
	}
	for (int i = 0; i <= k; i++) { /* half circle around b */
		float t = PI_F * (float)i / (float)k;
		vec2 off = v2_add(v2_scale(n, -cosf(t)), v2_scale(d, sinf(t)));
		path_line_to(p, v2_add(b, v2_scale(off, r)));
	}
}

/* ----------------------------------------------------------------- canvas */

bool canvas_init(struct canvas *c, int width, int height)
{
	memset(c, 0, sizeof(*c));
	c->px = calloc((size_t)width * (size_t)height, sizeof(*c->px));
	c->cover = calloc((size_t)width + 2, sizeof(*c->cover));
	c->accum = calloc((size_t)width + 2, sizeof(*c->accum));
	if (!c->px || !c->cover || !c->accum) {
		canvas_free(c);
		return false;
	}
	c->width = width;
	c->height = height;
	canvas_unclip(c);
	return true;
}

void canvas_free(struct canvas *c)
{
	free(c->px);
	free(c->cover);
	free(c->accum);
	free(c->edges);
	free(c->xs);
	free(c->active);
	memset(c, 0, sizeof(*c));
}

void canvas_clip(struct canvas *c, int x0, int y0, int x1, int y1)
{
	c->clip_x0 = x0 < 0 ? 0 : x0;
	c->clip_y0 = y0 < 0 ? 0 : y0;
	c->clip_x1 = x1 > c->width ? c->width : x1;
	c->clip_y1 = y1 > c->height ? c->height : y1;
}

void canvas_unclip(struct canvas *c)
{
	canvas_clip(c, 0, 0, c->width, c->height);
}

static int cmp_edge(const void *a, const void *b)
{
	const struct raster_edge *ea = a, *eb = b;
	return (ea->y0 > eb->y0) - (ea->y0 < eb->y0);
}

/* Adds one sub-scanline span [xa, xb) of weight w to the row accumulators. */
static inline void add_span(struct canvas *c, float xa, float xb, float w, int *rx0, int *rx1)
{
	int ia = (int)xa, ib = (int)xb;
	if (ia == ib) {
		c->cover[ia] += (xb - xa) * w;
	} else {
		c->cover[ia] += ((float)(ia + 1) - xa) * w;
		c->accum[ia + 1] += w; /* pixels ia+1 .. ib-1 are fully covered */
		c->accum[ib] -= w;
		c->cover[ib] += (xb - (float)ib) * w;
	}
	if (ia < *rx0)
		*rx0 = ia;
	if (ib > *rx1)
		*rx1 = ib;
}

void canvas_fill(struct canvas *c, const struct path *p, const struct paint *paint,
		 enum fill_rule rule)
{
	if (p->nconts == 0 || paint->alpha <= 0.0f)
		return;

	/* 1. Turn the contours into a list of non-horizontal edges. */
	int old_cap = c->edges_cap;
	c->edges = xgrow(c->edges, &c->edges_cap, p->npts, sizeof(*c->edges));
	if (c->edges_cap != old_cap) {
		/* crossings and active edges never outnumber the edges */
		void *xs = realloc(c->xs, (size_t)c->edges_cap * sizeof(*c->xs));
		void *active = xs ? realloc(c->active, (size_t)c->edges_cap * sizeof(*c->active))
				  : NULL;
		if (!xs || !active) {
			fprintf(stderr, "arch-potty: out of memory\n");
			abort();
		}
		c->xs = xs;
		c->active = active;
	}

	float minx = INFINITY, maxx = -INFINITY, miny = INFINITY, maxy = -INFINITY;
	int ne = 0, start = 0;
	for (int ci = 0; ci < p->nconts; ci++) {
		int end = p->ends[ci], n = end - start;
		for (int i = 0; i < n && n >= 2; i++) {
			vec2 a = p->pts[start + i];
			vec2 b = p->pts[start + (i + 1) % n];
			minx = fminf(minx, a.x);
			maxx = fmaxf(maxx, a.x);
			miny = fminf(miny, a.y);
			maxy = fmaxf(maxy, a.y);
			if (a.y == b.y || !isfinite(a.x + a.y + b.x + b.y))
				continue;
			struct raster_edge *e = &c->edges[ne++];
			if (a.y < b.y) {
				e->x0 = a.x, e->y0 = a.y, e->y1 = b.y, e->dir = 1;
				e->dxdy = (b.x - a.x) / (b.y - a.y);
			} else {
				e->x0 = b.x, e->y0 = b.y, e->y1 = a.y, e->dir = -1;
				e->dxdy = (a.x - b.x) / (a.y - b.y);
			}
		}
		start = end;
	}
	if (ne == 0)
		return;

	/* 2. Clip the bounding box against the canvas/clip rectangle. */
	int y0 = (int)floorf(fmaxf(miny, (float)c->clip_y0));
	int y1 = (int)ceilf(fminf(maxy, (float)c->clip_y1));
	float cx0 = fmaxf(minx, (float)c->clip_x0);
	float cx1 = fminf(maxx, (float)c->clip_x1);
	if (y0 >= y1 || cx0 >= cx1)
		return;

	/* 3. Scan convert. */
	qsort(c->edges, (size_t)ne, sizeof(*c->edges), cmp_edge);
	const float w = 1.0f / SUBSAMPLES;
	int next = 0, nactive = 0;

	for (int py = y0; py < y1; py++) {
		int rx0 = c->width + 1, rx1 = -1;

		for (int s = 0; s < SUBSAMPLES; s++) {
			float sy = (float)py + ((float)s + 0.5f) * w;

			while (next < ne && c->edges[next].y0 <= sy)
				c->active[nactive++] = next++;

			int nx = 0;
			for (int k = 0; k < nactive;) {
				const struct raster_edge *e = &c->edges[c->active[k]];
				if (e->y1 <= sy) {
					c->active[k] = c->active[--nactive];
					continue;
				}
				c->xs[nx].x = e->x0 + (sy - e->y0) * e->dxdy;
				c->xs[nx].dir = e->dir;
				nx++;
				k++;
			}

			/* insertion sort: there are usually only a handful of crossings */
			for (int i = 1; i < nx; i++) {
				struct raster_crossing t = c->xs[i];
				int j = i - 1;
				while (j >= 0 && c->xs[j].x > t.x) {
					c->xs[j + 1] = c->xs[j];
					j--;
				}
				c->xs[j + 1] = t;
			}

			int wind = 0;
			for (int i = 0; i + 1 < nx; i++) {
				wind += c->xs[i].dir;
				bool inside = rule == FILL_NONZERO ? wind != 0 : (wind & 1) != 0;
				if (!inside)
					continue;
				float xa = fmaxf(c->xs[i].x, cx0);
				float xb = fminf(c->xs[i + 1].x, cx1);
				if (xa < xb)
					add_span(c, xa, xb, w, &rx0, &rx1);
			}
		}

		if (rx1 < rx0)
			continue;

		/* 4. Blend the accumulated coverage of this row into the image. */
		vec3 *row = c->px + (size_t)py * (size_t)c->width;
		float run = 0.0f;
		int xend = rx1 < c->width ? rx1 : c->width - 1;
		for (int x = rx0; x <= xend; x++) {
			run += c->accum[x];
			float cov = c->cover[x] + run;
			c->accum[x] = 0.0f;
			c->cover[x] = 0.0f;
			if (cov < 1.0f / 512.0f)
				continue;
			float a = (cov > 1.0f ? 1.0f : cov) * paint->alpha;
			vec3 col = paint->shader
					   ? paint->shader(paint->user, (float)x + 0.5f, (float)py + 0.5f)
					   : paint->color;
			vec3 *d = &row[x];
			d->x += (col.x - d->x) * a;
			d->y += (col.y - d->y) * a;
			d->z += (col.z - d->z) * a;
		}
		for (int x = xend + 1; x <= rx1 + 1 && x <= c->width + 1; x++) {
			c->accum[x] = 0.0f;
			c->cover[x] = 0.0f;
		}
	}
}

void canvas_fill_color(struct canvas *c, const struct path *p, vec3 color, float alpha)
{
	struct paint paint = { .color = color, .alpha = alpha };
	canvas_fill(c, p, &paint, FILL_NONZERO);
}

/* ------------------------------------------------------------- conversion */

static float srgb_lut[4097];
static bool srgb_lut_ready;

static void init_srgb_lut(void)
{
	if (srgb_lut_ready)
		return;
	for (int i = 0; i <= 4096; i++) {
		float v = (float)i / 4096.0f;
		float s = v <= 0.0031308f ? 12.92f * v : 1.055f * powf(v, 1.0f / 2.4f) - 0.055f;
		srgb_lut[i] = s * 255.0f;
	}
	srgb_lut_ready = true;
}

/* 4x4 Bayer matrix: tiny ordered dither that hides banding in gradients. */
static const float bayer4[4][4] = {
	{ 0.0f / 16, 8.0f / 16, 2.0f / 16, 10.0f / 16 },
	{ 12.0f / 16, 4.0f / 16, 14.0f / 16, 6.0f / 16 },
	{ 3.0f / 16, 11.0f / 16, 1.0f / 16, 9.0f / 16 },
	{ 15.0f / 16, 7.0f / 16, 13.0f / 16, 5.0f / 16 },
};

static inline uint32_t encode(float v, float dither)
{
	if (!(v > 0.0f)) /* also catches NaN */
		v = 0.0f;
	const float knee = 0.8f; /* soft roll-off instead of hard clipping */
	if (v > knee)
		v = knee + (1.0f - knee) * (1.0f - expf(-(v - knee) / (1.0f - knee)));
	float s = srgb_lut[(int)(v * 4096.0f + 0.5f)] + dither;
	if (s <= 0.0f)
		return 0;
	if (s >= 255.0f)
		return 255;
	return (uint32_t)(s + 0.5f);
}

void canvas_to_xrgb8888(const struct canvas *c, uint32_t *dst, int dst_stride_px)
{
	init_srgb_lut();
	for (int y = 0; y < c->height; y++) {
		const vec3 *src = c->px + (size_t)y * (size_t)c->width;
		uint32_t *out = dst + (size_t)y * (size_t)dst_stride_px;
		for (int x = 0; x < c->width; x++) {
			float d = bayer4[y & 3][x & 3] - 0.5f;
			out[x] = 0xff000000u | encode(src[x].x, d) << 16 | encode(src[x].y, d) << 8 |
				 encode(src[x].z, d);
		}
	}
}

void canvas_to_rgb24(const struct canvas *c, uint8_t *dst)
{
	init_srgb_lut();
	for (int y = 0; y < c->height; y++) {
		const vec3 *src = c->px + (size_t)y * (size_t)c->width;
		uint8_t *out = dst + (size_t)y * (size_t)c->width * 3;
		for (int x = 0; x < c->width; x++) {
			float d = bayer4[y & 3][x & 3] - 0.5f;
			out[3 * x + 0] = (uint8_t)encode(src[x].x, d);
			out[3 * x + 1] = (uint8_t)encode(src[x].y, d);
			out[3 * x + 2] = (uint8_t)encode(src[x].z, d);
		}
	}
}

vec3 rgb_hex(uint32_t hex)
{
	float ch[3] = { (float)((hex >> 16) & 0xff) / 255.0f, (float)((hex >> 8) & 0xff) / 255.0f,
			(float)(hex & 0xff) / 255.0f };
	for (int i = 0; i < 3; i++)
		ch[i] = ch[i] <= 0.04045f ? ch[i] / 12.92f : powf((ch[i] + 0.055f) / 1.055f, 2.4f);
	return v3(ch[0], ch[1], ch[2]);
}
