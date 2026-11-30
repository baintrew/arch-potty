/*
 * canvas.h - a tiny software 2D rasteriser.
 *
 * Everything is drawn into a floating-point, linear-light RGB image. Shapes
 * are paths made of closed, straight-edged contours. They are filled with
 * exact horizontal coverage and 16 vertical sub-samples per pixel, which
 * gives smooth anti-aliased edges. Blending happens in linear light, so
 * anti-aliased edges don't look too dark. The image is converted to 8-bit
 * sRGB only at the very end, for the Wayland buffer or a PNG file.
 */
#ifndef ARCH_POTTY_CANVAS_H
#define ARCH_POTTY_CANVAS_H

#include <stdbool.h>
#include <stdint.h>

#include "vec.h"

/* A list of closed polygons ("contours"). Contours are implicitly closed. */
struct path {
	vec2 *pts;
	int npts, pts_cap;
	int *ends; /* ends[i] = index one past the last point of contour i */
	int nconts, conts_cap;
};

void path_init(struct path *p);
void path_free(struct path *p);
void path_clear(struct path *p);
void path_move_to(struct path *p, vec2 pt); /* starts a new contour */
void path_line_to(struct path *p, vec2 pt);
void path_add_polygon(struct path *p, const vec2 *pts, int n);
void path_add_rect(struct path *p, float x, float y, float w, float h);
void path_add_circle(struct path *p, vec2 center, float r);
/* A thick line segment with round caps. Union several with FILL_NONZERO. */
void path_add_capsule(struct path *p, vec2 a, vec2 b, float r);

/* Called once per covered pixel to color it (pixel center in canvas px). */
typedef vec3 (*shader_fn)(const void *user, float x, float y);

struct paint {
	vec3 color;       /* linear RGB, used when shader is NULL */
	float alpha;      /* overall opacity, 0..1 */
	shader_fn shader; /* optional per-pixel color callback */
	const void *user; /* passed to shader */
};

enum fill_rule { FILL_NONZERO, FILL_EVENODD };

struct raster_edge;
struct raster_crossing;

struct canvas {
	int width, height;
	vec3 *px; /* width * height linear-light RGB pixels, row-major */
	int clip_x0, clip_y0, clip_x1, clip_y1;

	/* scratch memory reused by every fill */
	float *cover, *accum;
	struct raster_edge *edges;
	struct raster_crossing *xs;
	int *active;
	int edges_cap;
};

bool canvas_init(struct canvas *c, int width, int height);
void canvas_free(struct canvas *c);
void canvas_clip(struct canvas *c, int x0, int y0, int x1, int y1);
void canvas_unclip(struct canvas *c);

void canvas_fill(struct canvas *c, const struct path *p, const struct paint *paint,
		 enum fill_rule rule);
void canvas_fill_color(struct canvas *c, const struct path *p, vec3 color, float alpha);

/* Convert to 8-bit sRGB with a soft highlight roll-off and ordered dithering. */
void canvas_to_xrgb8888(const struct canvas *c, uint32_t *dst, int dst_stride_px);
void canvas_to_rgb24(const struct canvas *c, uint8_t *dst);

/* 0xRRGGBB sRGB hex color -> linear RGB */
vec3 rgb_hex(uint32_t hex);

#endif
