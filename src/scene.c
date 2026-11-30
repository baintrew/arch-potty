/*
 * scene.c - a porta potty with the Arch Linux emblem on its door.
 *
 * This is a real (if tiny) 3D scene seen through a pinhole camera with a
 * 50 mm lens on a 36 x 24 mm "full frame" sensor:
 *
 *  - World units are metres. +X points right, +Y up, and +Z from the potty
 *    towards the viewer. The ground is the plane y = 0 and the potty stands
 *    on the origin.
 *
 *  - The camera sits at the STATION POINT (the viewer's eye) and looks
 *    straight down -Z, perfectly level. Because the picture plane is
 *    vertical, vertical edges stay vertical, and each family of parallel
 *    horizontal edges converges on its own vanishing point on the horizon
 *    line. This is two-point perspective.
 *
 *  - The potty is turned (yaw) so that its door recedes to the left. The
 *    door's top and bottom edges converge right to left towards the left
 *    vanishing point, and the side wall recedes towards the right one.
 *
 *  - The station point is slightly to the right of the potty's center. The
 *    center of vision (CV, the middle of the frame) therefore lands just to
 *    the right of the potty.
 *
 * Projection is the classic pinhole formula:
 *
 *     screen_x = cx + f * (X - eye.x) / depth
 *     screen_y = cy - f * (Y - eye.y) / depth,     depth = eye.z - Z
 *
 * f is the focal length in pixels. The 36 x 24 mm frame is fitted into the
 * window, so f = focal_mm * pixels_per_mm.
 *
 * Hidden surfaces use the painter's algorithm. First the background (sky,
 * trees, grass and the potty's shadow) is shaded per pixel. Then the
 * potty's faces are drawn from back to front: each face is back-face culled
 * and filled by the anti-aliased rasteriser in canvas.c. Faces that need
 * texture, such as the ribbed walls, are shaded per pixel by casting each
 * pixel's ray back onto the face's plane.
 */
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "arch_logo.h"
#include "font.h"
#include "scene.h"

#define DEG(d) ((d) * (PI_F / 180.0f))

/* --- potty dimensions in metres (about the size of a standard unit) ----- */

#define BASE_TOP 0.10f /* the moulded skid the cabin stands on */
#define WALL_TOP 2.12f
#define ROOF_TOP 2.19f /* top of the overhanging roof slab */
#define DOME_TOP 2.31f

#define WALL_HX 0.56f /* half width (door side) */
#define WALL_HZ 0.60f /* half depth */
#define WALL_CHAMFER 0.045f
#define BASE_HX 0.59f
#define BASE_HZ 0.63f
#define BASE_CHAMFER 0.05f
#define ROOF_HX 0.61f
#define ROOF_HZ 0.65f
#define ROOF_CHAMFER 0.06f

#define DOOR_X0 -0.35f
#define DOOR_X1 0.35f
#define DOOR_Y0 0.20f
#define DOOR_Y1 1.98f
#define DOOR_T 0.015f /* the door stands this far proud of the wall */

#define EMBLEM_SIZE 0.42f
#define EMBLEM_Y 1.42f /* height of the emblem's center */

#define VENT_X 0.36f /* vent stack, back right corner of the roof */
#define VENT_Z -0.44f
#define VENT_R 0.05f
#define VENT_Y0 2.15f
#define VENT_Y1 2.50f
#define VENT_CAP_R 0.07f
#define VENT_CAP_Y1 2.56f

#define TREELINE_Z -350.0f /* a line of trees far behind the potty */

struct palette {
	vec3 plastic_blue, plastic_white, plastic_dark, decal, metal, red;
	vec3 grass, grass_dry, dirt, tree, sky_zenith, sky_horizon, haze, cloud, cloud_shade;
};

struct ctx {
	struct canvas *cv;
	const struct scene_params *p;
	float ui;          /* UI scale for text and guide lines */
	struct path path;  /* scratch path */

	/* camera */
	vec3 eye;          /* the station point */
	float f;           /* focal length in pixels */
	float px_per_mm;   /* sensor millimetres -> screen pixels */
	float cx, cy;      /* center of vision on screen */
	float frame_w, frame_h;

	/* potty orientation */
	float cos_yaw, sin_yaw;

	/* light */
	vec3 sun_dir;      /* unit vector towards the sun */
	vec2 sun_flat;     /* its horizontal part as (x, z), normalised */
	vec3 sun_col, sky_col, bounce_col;
	struct palette pal;

	/* the potty's shadow on the ground: a convex polygon in world (x, z) */
	vec2 shadow[32], shadow_n[32];
	int shadow_count;
	vec2 vent_shadow_a, vent_shadow_b;

	float *tree_top;   /* per column: screen y of the tree line's top */
};

void scene_default_params(struct scene_params *p)
{
	/* The prompt: 50 mm lens, station point slightly off center to the right,
	 * perspective converging right to left. */
	*p = (struct scene_params){
		.focal_mm = 50.0f,
		.sensor_w_mm = 36.0f,
		.sensor_h_mm = 24.0f,
		.sp_x = 0.45f,
		.sp_dist = 8.5f,
		.eye_height = 1.5f,
		.yaw_deg = 30.0f,
	};
}

void scene_clamp_params(struct scene_params *p)
{
	p->focal_mm = clampf(p->focal_mm, 8.0f, 400.0f);
	p->sp_x = clampf(p->sp_x, -3.0f, 3.0f);
	p->sp_dist = clampf(p->sp_dist, 3.0f, 60.0f);
	p->eye_height = clampf(p->eye_height, 0.5f, 2.0f); /* stays below the roof */
	p->yaw_deg = clampf(p->yaw_deg, -80.0f, 80.0f);
}

/* ------------------------------------------------------------ geometry */

/* potty-local -> world: a rotation about the vertical axis */
static vec3 to_world(const struct ctx *c, vec3 l)
{
	return v3(l.x * c->cos_yaw - l.z * c->sin_yaw, l.y, l.x * c->sin_yaw + l.z * c->cos_yaw);
}

/* world (x, z) -> potty-local (x, z) */
static vec2 to_local_xz(const struct ctx *c, float wx, float wz)
{
	return v2(wx * c->cos_yaw + wz * c->sin_yaw, -wx * c->sin_yaw + wz * c->cos_yaw);
}

static vec2 project(const struct ctx *c, vec3 w)
{
	float depth = c->eye.z - w.z;
	if (depth < 0.01f)
		depth = 0.01f;
	return v2(c->cx + c->f * (w.x - c->eye.x) / depth, c->cy - c->f * (w.y - c->eye.y) / depth);
}

/* The (unnormalised) direction of the ray through a screen position. */
static vec3 pixel_ray(const struct ctx *c, float sx, float sy)
{
	return v3((sx - c->cx) / c->f, -(sy - c->cy) / c->f, -1.0f);
}

static bool faces_camera(const struct ctx *c, vec3 point, vec3 normal)
{
	return v3_dot(normal, v3_sub(c->eye, point)) > 0.0f;
}

/* The vanishing point of a family of parallel lines with direction d: the
 * projection of the point at infinity along d. Fails if the lines are
 * parallel to the picture plane (they never converge). */
static bool vanishing_point(const struct ctx *c, vec3 d, vec2 *out)
{
	if (fabsf(d.z) < 1e-4f)
		return false;
	if (d.z > 0.0f)
		d = v3_scale(d, -1.0f); /* the end that goes away from the viewer */
	out->x = c->cx + c->f * d.x / -d.z;
	out->y = c->cy - c->f * d.y / -d.z;
	return true;
}

/* Footprint of a box with chamfered vertical edges, as eight (x, z) points
 * (vec2.y holds z). Edge i runs from point i to i + 1: 0 is the front (door)
 * side, 2 the right, 4 the back and 6 the left; odd edges are chamfers. */
static void octagon(vec2 out[8], float hx, float hz, float ch)
{
	out[0] = v2(-hx + ch, hz);
	out[1] = v2(hx - ch, hz);
	out[2] = v2(hx, hz - ch);
	out[3] = v2(hx, -hz + ch);
	out[4] = v2(hx - ch, -hz);
	out[5] = v2(-hx + ch, -hz);
	out[6] = v2(-hx, -hz + ch);
	out[7] = v2(-hx, hz - ch);
}

static vec3 edge_normal(vec2 a, vec2 b)
{
	return v3_norm(v3(-(b.y - a.y), 0.0f, b.x - a.x));
}

/* ------------------------------------------------------------- shading */

static inline float hash2(int x, int y)
{
	uint32_t h = (uint32_t)x * 0x8da6b343u ^ (uint32_t)y * 0xd8163841u;
	h ^= h >> 13;
	h *= 0x5bd1e995u;
	h ^= h >> 15;
	return (float)(h & 0xffffffu) / 16777215.0f;
}

static float value_noise(float x, float y)
{
	float fx = floorf(x), fy = floorf(y);
	int ix = (int)fx, iy = (int)fy;
	float tx = x - fx, ty = y - fy;
	tx = tx * tx * (3.0f - 2.0f * tx);
	ty = ty * ty * (3.0f - 2.0f * ty);
	return mixf(mixf(hash2(ix, iy), hash2(ix + 1, iy), tx),
		    mixf(hash2(ix, iy + 1), hash2(ix + 1, iy + 1), tx), ty);
}

static float fbm(float x, float y, int octaves)
{
	float sum = 0.0f, amp = 0.5f, norm = 0.0f;
	for (int i = 0; i < octaves; i++) {
		sum += amp * value_noise(x, y);
		norm += amp;
		x = x * 2.03f + 17.17f;
		y = y * 2.03f - 9.71f;
		amp *= 0.5f;
	}
	return sum / norm;
}

/* Sun + sky light on a surface with normal n (Lambert + a little Blinn-Phong). */
static vec3 shade(const struct ctx *c, vec3 albedo, vec3 n, vec3 pos, float sun_vis, float ao,
		  float gloss)
{
	float up = 0.5f + 0.5f * n.y;
	vec3 ambient = v3_lerp(c->bounce_col, c->sky_col, up);
	/* the sky is brighter on the sun's side, which keeps faces in shade readable */
	float sunward = n.x * c->sun_flat.x + n.z * c->sun_flat.y;
	ambient = v3_scale(ambient, (0.82f + 0.18f * sunward) * ao);

	float ndl = v3_dot(n, c->sun_dir);
	vec3 light = ambient;
	if (ndl > 0.0f)
		light = v3_add(light, v3_scale(c->sun_col, ndl * sun_vis));
	vec3 col = v3_mul(albedo, light);

	if (gloss > 0.0f && ndl > 0.0f) {
		vec3 view = v3_norm(v3_sub(c->eye, pos));
		vec3 h = v3_norm(v3_add(view, c->sun_dir));
		float s = powf(fmaxf(v3_dot(n, h), 0.0f), 60.0f) * gloss * sun_vis;
		col = v3_add(col, v3_scale(c->sun_col, s));
	}
	return col;
}

enum {
	FX_RIBS = 1 << 0,        /* vertical moulded ribs */
	FX_WALL_AO = 1 << 1,     /* darker near the ground and under the roof */
	FX_EAVE_SHADOW = 1 << 2, /* shadow of the overhanging roof */
};

/* A planar face that is shaded per pixel. */
struct surface {
	const struct ctx *c;
	vec3 o, u, n;   /* plane through o; u = horizontal unit axis, n = outward normal */
	vec3 albedo;
	float gloss;
	float overhang; /* how far the roof sticks out beyond this face */
	int fx;
};

static float bump(float x, float center, float width)
{
	float d = (x - center) / width;
	return expf(-d * d);
}

/* Is a point on a vertical face in the shadow of the overhanging roof? Follow
 * the ray towards the sun up to the underside of the roof: if it has moved
 * less than `overhang` away from the face by then, the roof is in the way. */
static float eave_visibility(const struct ctx *c, vec3 pos, vec3 n, float overhang)
{
	float out = v3_dot(c->sun_dir, n);
	if (out <= 0.0f)
		return 1.0f;
	float run = (WALL_TOP - pos.y) / c->sun_dir.y * out;
	return smoothstepf(overhang - 0.012f, overhang + 0.012f, run);
}

static vec3 surface_shader(const void *user, float sx, float sy)
{
	const struct surface *s = user;
	const struct ctx *c = s->c;

	/* intersect the pixel's ray with the face's plane */
	vec3 d = pixel_ray(c, sx, sy);
	float denom = v3_dot(d, s->n);
	if (fabsf(denom) < 1e-6f)
		denom = -1e-6f;
	float t = v3_dot(v3_sub(s->o, c->eye), s->n) / denom;
	vec3 pos = v3_add(c->eye, v3_scale(d, t));

	vec3 n = s->n;
	if (s->fx & FX_RIBS) {
		/* raised vertical ribs: tilt the normal on their two flanks */
		float a = v3_dot(v3_sub(pos, s->o), s->u) / 0.14f;
		float ph = a - floorf(a);
		float slope = 0.8f * (bump(ph, 0.22f, 0.07f) - bump(ph, 0.78f, 0.07f));
		n = v3_norm(v3_sub(n, v3_scale(s->u, slope)));
	}
	float ao = 1.0f;
	if (s->fx & FX_WALL_AO) {
		ao *= 1.0f - 0.40f * expf(-(pos.y - BASE_TOP) / 0.16f);
		ao *= 1.0f - 0.30f * expf(-(WALL_TOP - pos.y) / 0.08f);
	}
	float vis = (s->fx & FX_EAVE_SHADOW) ? eave_visibility(c, pos, s->n, s->overhang) : 1.0f;
	return shade(c, s->albedo, n, pos, vis, ao, s->gloss);
}

/* -------------------------------------------------- drawing 3D polygons */

static void build_path(struct ctx *c, const vec3 *w, int n)
{
	path_clear(&c->path);
	for (int i = 0; i < n; i++) {
		vec2 s = project(c, w[i]);
		if (i == 0)
			path_move_to(&c->path, s);
		else
			path_line_to(&c->path, s);
	}
}

static void fill_flat(struct ctx *c, const vec3 *w, int n, vec3 color)
{
	build_path(c, w, n);
	canvas_fill_color(c->cv, &c->path, color, 1.0f);
}

static void fill_surface(struct ctx *c, const vec3 *w, int n, const struct surface *s)
{
	build_path(c, w, n);
	struct paint paint = { .alpha = 1.0f, .shader = surface_shader, .user = s };
	canvas_fill(c->cv, &c->path, &paint, FILL_NONZERO);
}

static void prism_side(const struct ctx *c, vec2 a, vec2 b, float y0, float y1, vec3 q[4])
{
	q[0] = to_world(c, v3(a.x, y0, a.y));
	q[1] = to_world(c, v3(b.x, y0, b.y));
	q[2] = to_world(c, v3(b.x, y1, b.y));
	q[3] = to_world(c, v3(a.x, y1, a.y));
}

/* The visible sides of a chamfered box, flat shaded. A convex shape's
 * front faces never overlap, so their drawing order doesn't matter. */
static void draw_prism_sides(struct ctx *c, float hx, float hz, float ch, float y0, float y1,
			     vec3 albedo, float gloss)
{
	vec2 oct[8];
	octagon(oct, hx, hz, ch);
	for (int i = 0; i < 8; i++) {
		vec2 a = oct[i], b = oct[(i + 1) % 8];
		vec3 n = to_world(c, edge_normal(a, b)), q[4];
		prism_side(c, a, b, y0, y1, q);
		if (!faces_camera(c, q[0], n))
			continue;
		vec3 mid = v3_scale(v3_add(q[0], q[2]), 0.5f);
		fill_flat(c, q, 4, shade(c, albedo, n, mid, 1.0f, 1.0f, gloss));
	}
}

/* A horizontal chamfered rectangle (the top or underside of a prism). */
static void draw_octagon_cap(struct ctx *c, float hx, float hz, float ch, float y, bool up,
			     vec3 albedo, float ao)
{
	vec2 oct[8];
	vec3 q[8], n = v3(0.0f, up ? 1.0f : -1.0f, 0.0f);
	octagon(oct, hx, hz, ch);
	for (int i = 0; i < 8; i++)
		q[i] = to_world(c, v3(oct[i].x, y, oct[i].y));
	if (faces_camera(c, q[0], n))
		fill_flat(c, q, 8, shade(c, albedo, n, q[0], 1.0f, ao, 0.0f));
}

/* An axis-aligned box in the potty's frame; skip_front leaves out its +Z face. */
static void draw_box(struct ctx *c, vec3 lo, vec3 hi, vec3 albedo, float gloss, bool skip_front)
{
	const vec3 corners[6][4] = {
		{ { hi.x, lo.y, lo.z }, { hi.x, lo.y, hi.z }, { hi.x, hi.y, hi.z }, { hi.x, hi.y, lo.z } },
		{ { lo.x, lo.y, lo.z }, { lo.x, hi.y, lo.z }, { lo.x, hi.y, hi.z }, { lo.x, lo.y, hi.z } },
		{ { lo.x, hi.y, lo.z }, { hi.x, hi.y, lo.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z } },
		{ { lo.x, lo.y, lo.z }, { lo.x, lo.y, hi.z }, { hi.x, lo.y, hi.z }, { hi.x, lo.y, lo.z } },
		{ { lo.x, lo.y, hi.z }, { hi.x, lo.y, hi.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z } },
		{ { lo.x, lo.y, lo.z }, { lo.x, hi.y, lo.z }, { hi.x, hi.y, lo.z }, { hi.x, lo.y, lo.z } },
	};
	const vec3 normals[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 },
				  { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
	for (int f = 0; f < 6; f++) {
		if (skip_front && f == 4)
			continue;
		vec3 q[4], n = to_world(c, normals[f]);
		for (int i = 0; i < 4; i++)
			q[i] = to_world(c, corners[f][i]);
		if (faces_camera(c, q[0], n))
			fill_flat(c, q, 4, shade(c, albedo, n, q[0], 1.0f, 1.0f, gloss));
	}
}

/* ----------------------------------------------------- the porta potty */

static void draw_vent(struct ctx *c)
{
	enum { SEGMENTS = 28 };
	vec3 base = to_world(c, v3(VENT_X, 0.0f, VENT_Z));
	vec3 dark = c->pal.plastic_dark;

	/* underside of the cap (a ring), only visible from below */
	path_clear(&c->path);
	for (int ring = 0; ring < 2; ring++) {
		float r = ring ? VENT_R : VENT_CAP_R;
		for (int i = 0; i < SEGMENTS; i++) {
			float a = 2.0f * PI_F * (float)i / SEGMENTS;
			vec2 s = project(c, v3(base.x + r * cosf(a), VENT_Y1, base.z + r * sinf(a)));
			if (i == 0)
				path_move_to(&c->path, s);
			else
				path_line_to(&c->path, s);
		}
	}
	struct paint paint = { .alpha = 1.0f,
			       .color = shade(c, dark, v3(0, -1, 0), base, 1.0f, 0.7f, 0.0f) };
	canvas_fill(c->cv, &c->path, &paint, FILL_EVENODD);

	/* the pipe, then the cap: each a ring of flat facets */
	for (int part = 0; part < 2; part++) {
		float r = part ? VENT_CAP_R : VENT_R;
		float y0 = part ? VENT_Y1 : VENT_Y0, y1 = part ? VENT_CAP_Y1 : VENT_Y1;
		for (int i = 0; i < SEGMENTS; i++) {
			float a0 = 2.0f * PI_F * (float)i / SEGMENTS;
			float a1 = 2.0f * PI_F * (float)(i + 1) / SEGMENTS;
			float am = 0.5f * (a0 + a1);
			vec3 n = v3(cosf(am), 0.0f, sinf(am));
			vec3 q[4] = {
				v3(base.x + r * cosf(a0), y0, base.z + r * sinf(a0)),
				v3(base.x + r * cosf(a1), y0, base.z + r * sinf(a1)),
				v3(base.x + r * cosf(a1), y1, base.z + r * sinf(a1)),
				v3(base.x + r * cosf(a0), y1, base.z + r * sinf(a0)),
			};
			if (faces_camera(c, q[0], n))
				fill_flat(c, q, 4, shade(c, dark, n, q[0], 1.0f, 1.0f, 0.25f));
		}
	}
}

static void draw_base(struct ctx *c)
{
	draw_octagon_cap(c, BASE_HX, BASE_HZ, BASE_CHAMFER, BASE_TOP, true, c->pal.plastic_dark,
			 0.75f);
	draw_prism_sides(c, BASE_HX, BASE_HZ, BASE_CHAMFER, 0.0f, BASE_TOP, c->pal.plastic_dark,
			 0.05f);
}

/* Returns true if the front (door) wall faces the camera. */
static bool draw_walls(struct ctx *c)
{
	vec2 oct[8];
	bool front_visible = false;
	octagon(oct, WALL_HX, WALL_HZ, WALL_CHAMFER);
	for (int i = 0; i < 8; i++) {
		vec2 a = oct[i], b = oct[(i + 1) % 8];
		vec3 q[4];
		prism_side(c, a, b, BASE_TOP, WALL_TOP, q);
		struct surface s = {
			.c = c,
			.o = q[0],
			.u = v3_norm(v3_sub(q[1], q[0])),
			.n = to_world(c, edge_normal(a, b)),
			.albedo = c->pal.plastic_blue,
			.gloss = 0.10f,
			.overhang = ROOF_HX - WALL_HX,
			.fx = FX_WALL_AO | FX_EAVE_SHADOW,
		};
		if (!faces_camera(c, q[0], s.n))
			continue;
		if (i == 2 || i == 4 || i == 6)
			s.fx |= FX_RIBS;
		if (i == 0)
			front_visible = true;
		fill_surface(c, q, 4, &s);
	}
	return front_visible;
}

/* A point on the front wall: x across, y up, dz out of the wall. */
static vec3 door_pt(const struct ctx *c, float x, float y, float dz)
{
	return to_world(c, v3(x, y, WALL_HZ + dz));
}

static void door_rect(struct ctx *c, float x0, float y0, float x1, float y1, float dz, vec3 color)
{
	vec3 q[4] = { door_pt(c, x0, y0, dz), door_pt(c, x1, y0, dz), door_pt(c, x1, y1, dz),
		      door_pt(c, x0, y1, dz) };
	fill_flat(c, q, 4, color);
}

static void draw_door(struct ctx *c)
{
	const struct palette *pal = &c->pal;
	vec3 n = to_world(c, v3(0.0f, 0.0f, 1.0f));
	vec3 mid = door_pt(c, 0.0f, 1.1f, DOOR_T);
	vec3 lit_blue = shade(c, pal->plastic_blue, n, mid, 1.0f, 1.0f, 0.0f);

	/* the shadowy gap around the door */
	door_rect(c, DOOR_X0 - 0.012f, DOOR_Y0 - 0.012f, DOOR_X1 + 0.012f, DOOR_Y1 + 0.012f, 0.0f,
		  v3_scale(lit_blue, 0.22f));

	/* the door slab: its edges, then its face */
	draw_box(c, v3(DOOR_X0, DOOR_Y0, WALL_HZ), v3(DOOR_X1, DOOR_Y1, WALL_HZ + DOOR_T),
		 pal->plastic_blue, 0.05f, true);
	vec3 q[4] = { door_pt(c, DOOR_X0, DOOR_Y0, DOOR_T), door_pt(c, DOOR_X1, DOOR_Y0, DOOR_T),
		      door_pt(c, DOOR_X1, DOOR_Y1, DOOR_T), door_pt(c, DOOR_X0, DOOR_Y1, DOOR_T) };
	struct surface s = {
		.c = c,
		.o = q[0],
		.u = to_world(c, v3(1.0f, 0.0f, 0.0f)),
		.n = n,
		.albedo = pal->plastic_blue,
		.gloss = 0.12f,
		.overhang = ROOF_HZ - WALL_HZ - DOOR_T,
		.fx = FX_EAVE_SHADOW,
	};
	fill_surface(c, q, 4, &s);

	/* ventilation louvres near the top: a dark slot with a lit lip below */
	for (int i = 0; i < 5; i++) {
		float y = 1.79f + 0.028f * (float)i;
		door_rect(c, -0.17f, y - 0.006f, 0.17f, y, DOOR_T, v3_scale(lit_blue, 1.3f));
		door_rect(c, -0.17f, y, 0.17f, y + 0.013f, DOOR_T, v3_scale(lit_blue, 0.16f));
	}

	/* the Arch Linux emblem, mapped onto the door's plane */
	vec2 logo[ARCH_LOGO_MAX_POINTS];
	vec3 pts[ARCH_LOGO_MAX_POINTS];
	int count = arch_logo_outline(logo);
	for (int i = 0; i < count; i++)
		pts[i] = door_pt(c, (logo[i].x - 0.5f) * EMBLEM_SIZE,
				 EMBLEM_Y + (0.5f - logo[i].y) * EMBLEM_SIZE, DOOR_T);
	fill_flat(c, pts, count, shade(c, pal->decal, n, mid, 1.0f, 1.0f, 0.0f));

	/* hinges on the left */
	for (int i = 0; i < 2; i++) {
		float y = i ? 1.62f : 0.42f;
		draw_box(c, v3(DOOR_X0 - 0.025f, y, WALL_HZ), v3(DOOR_X0 + 0.05f, y + 0.12f,
				WALL_HZ + DOOR_T + 0.008f), pal->metal, 0.4f, false);
	}

	/* occupancy indicator: it's OCCUPIED (someone is in there compiling a kernel) */
	door_rect(c, 0.232f, 1.135f, 0.308f, 1.197f, DOOR_T,
		  shade(c, pal->plastic_dark, n, mid, 1.0f, 1.0f, 0.0f));
	door_rect(c, 0.241f, 1.145f, 0.299f, 1.187f, DOOR_T,
		  shade(c, pal->red, n, mid, 1.0f, 1.0f, 0.0f));

	/* handle: a mounting plate and a pull bar that sticks out */
	door_rect(c, 0.247f, 0.86f, 0.293f, 1.10f, DOOR_T,
		  shade(c, pal->plastic_dark, n, mid, 1.0f, 1.0f, 0.0f));
	draw_box(c, v3(0.259f, 0.89f, WALL_HZ + DOOR_T), v3(0.281f, 1.07f, WALL_HZ + DOOR_T + 0.035f),
		 pal->plastic_dark, 0.3f, false);
}

static void draw_roof_underside(struct ctx *c)
{
	draw_octagon_cap(c, ROOF_HX, ROOF_HZ, ROOF_CHAMFER, WALL_TOP, false, c->pal.plastic_white,
			 0.75f);
}

/* The translucent dome on top of the roof slab, as rings of flat facets. */
static void draw_dome(struct ctx *c)
{
	static const float rings[][2] = { /* inset from the slab's edge, height */
		{ 0.025f, ROOF_TOP }, { 0.065f, 2.250f }, { 0.13f, 2.288f }, { 0.23f, DOME_TOP },
	};
	const int nrings = sizeof(rings) / sizeof(rings[0]);
	for (int r = 0; r + 1 < nrings; r++) {
		vec2 lo[8], hi[8];
		octagon(lo, ROOF_HX - rings[r][0], ROOF_HZ - rings[r][0], ROOF_CHAMFER);
		octagon(hi, ROOF_HX - rings[r + 1][0], ROOF_HZ - rings[r + 1][0], ROOF_CHAMFER);
		for (int i = 0; i < 8; i++) {
			int j = (i + 1) % 8;
			vec3 q[4] = {
				to_world(c, v3(lo[i].x, rings[r][1], lo[i].y)),
				to_world(c, v3(lo[j].x, rings[r][1], lo[j].y)),
				to_world(c, v3(hi[j].x, rings[r + 1][1], hi[j].y)),
				to_world(c, v3(hi[i].x, rings[r + 1][1], hi[i].y)),
			};
			vec3 n = v3_norm(v3_cross(v3_sub(q[1], q[0]), v3_sub(q[3], q[0])));
			if (n.y < 0.0f)
				n = v3_scale(n, -1.0f);
			if (faces_camera(c, q[0], n))
				fill_flat(c, q, 4, shade(c, c->pal.plastic_white, n, q[0], 1.0f, 1.0f,
							0.15f));
		}
	}
	vec2 top[8];
	vec3 q[8];
	octagon(top, ROOF_HX - rings[nrings - 1][0], ROOF_HZ - rings[nrings - 1][0], ROOF_CHAMFER);
	for (int i = 0; i < 8; i++)
		q[i] = to_world(c, v3(top[i].x, DOME_TOP, top[i].y));
	if (faces_camera(c, q[0], v3(0, 1, 0)))
		fill_flat(c, q, 8, shade(c, c->pal.plastic_white, v3(0, 1, 0), q[0], 1, 1, 0));
}

/* ---------------------------------------------- ground, trees and sky */

static vec2 shadow_on_ground(const struct ctx *c, vec3 w)
{
	float k = w.y / c->sun_dir.y;
	return v2(w.x - c->sun_dir.x * k, w.z - c->sun_dir.z * k);
}

static int cmp_vec2(const void *pa, const void *pb)
{
	const vec2 *a = pa, *b = pb;
	if (a->x != b->x)
		return (a->x > b->x) - (a->x < b->x);
	return (a->y > b->y) - (a->y < b->y);
}

static float cross2(vec2 o, vec2 a, vec2 b)
{
	return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

/* The shadow of the cabin is the convex hull of its corners projected onto
 * the ground along the sun's direction (Andrew's monotone chain). */
static void setup_shadow(struct ctx *c)
{
	vec2 pts[16], oct[8];
	int n = 0;
	octagon(oct, BASE_HX, BASE_HZ, BASE_CHAMFER);
	for (int i = 0; i < 8; i++)
		pts[n++] = shadow_on_ground(c, to_world(c, v3(oct[i].x, 0.0f, oct[i].y)));
	octagon(oct, ROOF_HX, ROOF_HZ, ROOF_CHAMFER);
	for (int i = 0; i < 8; i++)
		pts[n++] = shadow_on_ground(c, to_world(c, v3(oct[i].x, 2.25f, oct[i].y)));

	qsort(pts, (size_t)n, sizeof(pts[0]), cmp_vec2);
	int k = 0;
	for (int i = 0; i < n; i++) {
		while (k >= 2 && cross2(c->shadow[k - 2], c->shadow[k - 1], pts[i]) <= 0.0f)
			k--;
		c->shadow[k++] = pts[i];
	}
	for (int i = n - 2, lower = k + 1; i >= 0; i--) {
		while (k >= lower && cross2(c->shadow[k - 2], c->shadow[k - 1], pts[i]) <= 0.0f)
			k--;
		c->shadow[k++] = pts[i];
	}
	c->shadow_count = k - 1;
	for (int i = 0; i < c->shadow_count; i++) {
		vec2 d = v2_sub(c->shadow[i + 1], c->shadow[i]);
		float len = v2_len(d);
		c->shadow_n[i] = v2(d.y / len, -d.x / len); /* outward */
	}

	vec3 vent = to_world(c, v3(VENT_X, 0.0f, VENT_Z));
	c->vent_shadow_a = shadow_on_ground(c, v3(vent.x, ROOF_TOP, vent.z));
	c->vent_shadow_b = shadow_on_ground(c, v3(vent.x, VENT_CAP_Y1, vent.z));
}

/* 1 = in sunlight, 0 = in the potty's shadow, with soft edges. */
static float sun_visibility(const struct ctx *c, vec2 g, float dist_from_potty)
{
	float sd = -INFINITY; /* signed distance to the shadow polygon, < 0 inside */
	for (int i = 0; i < c->shadow_count; i++)
		sd = fmaxf(sd, v2_dot(v2_sub(g, c->shadow[i]), c->shadow_n[i]));

	vec2 ab = v2_sub(c->vent_shadow_b, c->vent_shadow_a), ag = v2_sub(g, c->vent_shadow_a);
	float h = clampf(v2_dot(ag, ab) / fmaxf(v2_dot(ab, ab), 1e-6f), 0.0f, 1.0f);
	sd = fminf(sd, v2_len(v2_sub(ag, v2_scale(ab, h))) - VENT_R);

	float penumbra = 0.02f + 0.03f * dist_from_potty;
	return smoothstepf(-penumbra, penumbra, sd);
}

static vec3 ground_color(const struct ctx *c, vec3 d)
{
	if (d.y > -1e-4f)
		d.y = -1e-4f;
	float t = c->eye.y / -d.y;
	vec3 pos = v3_add(c->eye, v3_scale(d, t));
	float dist = t * v3_len(d);
	vec2 local = to_local_xz(c, pos.x, pos.z);

	/* grass, with detail that fades out in the distance to avoid shimmer */
	float detail = expf(-dist / 25.0f);
	float n1 = fbm(pos.x * 0.35f, pos.z * 0.35f, 3);
	float n2 = value_noise(pos.x * 5.0f, pos.z * 5.0f);
	vec3 albedo = v3_lerp(c->pal.grass, c->pal.grass_dry, smoothstepf(0.35f, 0.8f, n1));
	albedo = v3_scale(albedo, 1.0f + detail * 0.45f * (n2 - 0.5f));

	/* a trampled dirt patch in front of the door */
	float ex = local.x / 0.85f, ez = (local.y - 1.05f) / 0.62f;
	float patch = 1.0f - smoothstepf(0.55f, 1.15f, sqrtf(ex * ex + ez * ez) +
							     0.45f * (n2 - 0.5f) * detail);
	albedo = v3_lerp(albedo, c->pal.dirt, patch * 0.85f);

	/* contact shadow around the base (ambient occlusion) */
	float ox = fmaxf(fabsf(local.x) - BASE_HX, 0.0f), oz = fmaxf(fabsf(local.y) - BASE_HZ, 0.0f);
	float near = sqrtf(ox * ox + oz * oz);
	float ao = (1.0f - 0.6f * expf(-near / 0.06f)) * (1.0f - 0.25f * expf(-near / 0.4f));

	vec3 col = shade(c, albedo, v3(0, 1, 0), pos, sun_visibility(c, v2(pos.x, pos.z), near), ao,
			 0.0f);
	return v3_lerp(col, c->pal.haze, 1.0f - expf(-dist / 700.0f)); /* aerial perspective */
}

/* Height (m) of the tree line at world x: overlapping, slightly tall
 * elliptical crowns of random size, one per 7 m cell. */
static float tree_height(float x)
{
	const float cell = 7.0f;
	int k0 = (int)floorf(x / cell);
	float h = 3.0f;
	for (int k = k0 - 1; k <= k0 + 1; k++) {
		float r = 3.0f + 3.5f * hash2(k, 7);
		float center = ((float)k + hash2(k, 3)) * cell;
		float top = 9.0f + 7.0f * hash2(k, 11) + 5.0f * value_noise((float)k * 0.15f, 5.0f);
		float dx = (x - center) / r;
		if (dx * dx < 1.0f)
			h = fmaxf(h, top - 1.3f * r * (1.0f - sqrtf(1.0f - dx * dx)));
	}
	return h;
}

static vec3 tree_color(const struct ctx *c, vec3 d)
{
	float depth = c->eye.z - TREELINE_Z;
	float wx = c->eye.x + d.x * depth, wy = c->eye.y + d.y * depth;
	float n = fbm(wx * 0.35f, wy * 0.35f, 3);
	vec3 col = v3_scale(c->pal.tree, 0.55f + 0.9f * n * smoothstepf(-2.0f, 14.0f, wy));
	return v3_lerp(col, c->pal.haze, 0.33f);
}

static vec3 sky_color(const struct ctx *c, vec3 d)
{
	float elev = atan2f(d.y, sqrtf(d.x * d.x + d.z * d.z));
	float t = smoothstepf(-0.02f, 0.5f, elev);
	vec3 col = v3_lerp(c->pal.sky_horizon, c->pal.sky_zenith, sqrtf(t));

	/* clouds on a flat layer 1.2 km up; perspective squashes them towards the horizon */
	if (d.y > 0.003f) {
		float k = (1200.0f - c->eye.y) / d.y;
		float px = c->eye.x + d.x * k, pz = c->eye.z + d.z * k;
		float dens = fbm(px / 900.0f + 3.1f, pz / 500.0f, 4);
		float cover = smoothstepf(0.52f, 0.78f, dens) * expf(-k / 25000.0f);
		vec3 cloud = v3_lerp(c->pal.cloud_shade, c->pal.cloud, smoothstepf(0.5f, 0.85f, dens));
		col = v3_lerp(col, cloud, cover * 0.92f);
	}
	return col;
}

struct band {
	struct ctx *c;
	int y0, y1;
};

static void *draw_background_band(void *arg)
{
	const struct band *b = arg;
	struct ctx *c = b->c;
	struct canvas *cv = c->cv;
	float tree_depth = c->eye.z - TREELINE_Z;
	float tree_base = c->cy + c->f * c->eye.y / tree_depth; /* where the trees meet the ground */

	for (int y = b->y0; y < b->y1; y++) {
		vec3 *row = cv->px + (size_t)y * (size_t)cv->width;
		/* fraction of this pixel row that lies below where the trees meet the ground */
		float ground = clampf((float)y + 1.0f - tree_base, 0.0f, 1.0f);
		for (int x = 0; x < cv->width; x++) {
			vec3 d = pixel_ray(c, (float)x + 0.5f, (float)y + 0.5f);
			float below_tops = clampf((float)y + 1.0f - c->tree_top[x], 0.0f, 1.0f);
			vec3 col = v3(0.0f, 0.0f, 0.0f);
			if (below_tops < 1.0f)
				col = v3_scale(sky_color(c, d), 1.0f - below_tops);
			if (below_tops > ground)
				col = v3_add(col, v3_scale(tree_color(c, d), below_tops - ground));
			if (ground > 0.0f)
				col = v3_add(col, v3_scale(ground_color(c, d), ground));
			row[x] = col;
		}
	}
	return NULL;
}

/* The sky, trees and ground are shaded per pixel, which is the most expensive
 * part of a frame. Every row is independent, so the rows are split into
 * bands that are rendered on several threads. */
static void draw_background(struct ctx *c)
{
	struct canvas *cv = c->cv;
	float tree_depth = c->eye.z - TREELINE_Z;
	for (int x = 0; x < cv->width; x++) {
		float wx = c->eye.x + ((float)x + 0.5f - c->cx) / c->f * tree_depth;
		c->tree_top[x] = c->cy - c->f * (tree_height(wx) - c->eye.y) / tree_depth;
	}

	enum { MAX_THREADS = 16 };
	long cpus = 4;
#ifdef _SC_NPROCESSORS_ONLN
	cpus = sysconf(_SC_NPROCESSORS_ONLN);
#endif
	int n = cpus < 1 ? 1 : (cpus > MAX_THREADS ? MAX_THREADS : (int)cpus);
	pthread_t threads[MAX_THREADS];
	struct band bands[MAX_THREADS];
	bool started[MAX_THREADS] = { false };
	for (int i = 0; i < n; i++) {
		bands[i] = (struct band){ c, cv->height * i / n, cv->height * (i + 1) / n };
		if (i > 0)
			started[i] = pthread_create(&threads[i], NULL, draw_background_band,
						    &bands[i]) == 0;
	}
	draw_background_band(&bands[0]);
	for (int i = 1; i < n; i++) {
		if (started[i])
			pthread_join(threads[i], NULL);
		else
			draw_background_band(&bands[i]); /* no thread? do it here */
	}
}

/* ----------------------------------------- perspective guides overlay */

static void label(struct ctx *c, const char *text, float x, float y, float size, vec3 color)
{
	font_draw_halo(c->cv, text, x, y, size, color, 1.0f);
}

static void draw_line(struct ctx *c, vec2 a, vec2 b, float width, vec3 color, float alpha)
{
	path_clear(&c->path);
	path_add_capsule(&c->path, a, b, width * 0.5f);
	canvas_fill_color(c->cv, &c->path, color, alpha);
}

/* Liang-Barsky: clip segment a-b to a rectangle. */
static bool clip_segment(vec2 *a, vec2 *b, float x0, float y0, float x1, float y1)
{
	float t0 = 0.0f, t1 = 1.0f, dx = b->x - a->x, dy = b->y - a->y;
	const float p[4] = { -dx, dx, -dy, dy };
	const float q[4] = { a->x - x0, x1 - a->x, a->y - y0, y1 - a->y };
	for (int i = 0; i < 4; i++) {
		if (p[i] == 0.0f) {
			if (q[i] < 0.0f)
				return false;
			continue;
		}
		float r = q[i] / p[i];
		if (p[i] < 0.0f) {
			if (r > t1)
				return false;
			if (r > t0)
				t0 = r;
		} else {
			if (r < t0)
				return false;
			if (r < t1)
				t1 = r;
		}
	}
	vec2 start = *a;
	*a = v2(start.x + dx * t0, start.y + dy * t0);
	*b = v2(start.x + dx * t1, start.y + dy * t1);
	return true;
}

static void draw_dashed(struct ctx *c, vec2 a, vec2 b, float width, vec3 color, float alpha)
{
	const float dash = 7.0f * c->ui, gap = 5.0f * c->ui, m = 4.0f * width;
	if (!clip_segment(&a, &b, -m, -m, (float)c->cv->width + m, (float)c->cv->height + m))
		return;
	vec2 d = v2_sub(b, a);
	float len = v2_len(d);
	if (len < 0.5f)
		return;
	d = v2_scale(d, 1.0f / len);
	path_clear(&c->path);
	for (float s = 0.0f; s < len; s += dash + gap)
		path_add_capsule(&c->path, v2_add(a, v2_scale(d, s)),
				 v2_add(a, v2_scale(d, fminf(s + dash, len))), width * 0.5f);
	canvas_fill_color(c->cv, &c->path, color, alpha);
}

static void draw_ring(struct ctx *c, vec2 at, float r, float width, vec3 color, float alpha)
{
	path_clear(&c->path);
	path_add_circle(&c->path, at, r + width * 0.5f);
	path_add_circle(&c->path, at, r - width * 0.5f);
	struct paint paint = { .color = color, .alpha = alpha };
	canvas_fill(c->cv, &c->path, &paint, FILL_EVENODD);
}

static void draw_dot(struct ctx *c, vec2 at, float r, vec3 color)
{
	path_clear(&c->path);
	path_add_circle(&c->path, at, r);
	canvas_fill_color(c->cv, &c->path, color, 1.0f);
}

static void draw_panel(struct ctx *c, float x, float y, float w, float h)
{
	path_clear(&c->path);
	path_add_rect(&c->path, x, y, w, h);
	canvas_fill_color(c->cv, &c->path, v3(0.004f, 0.006f, 0.012f), 0.74f);
}

/* Marks a vanishing point, or an arrow at the frame edge if it is outside. */
static void draw_vp_marker(struct ctx *c, vec2 vp, vec3 color, const char *name, float size)
{
	const float ui = c->ui, W = (float)c->cv->width;
	float tw = font_text_width(name, size);
	if (vp.x >= 12.0f * ui && vp.x <= W - 12.0f * ui) {
		draw_ring(c, vp, 7.0f * ui, 2.0f * ui, color, 1.0f);
		/* one-point perspective puts the VP on the CV: label it above instead */
		bool on_cv = fabsf(vp.x - c->cx) < 30.0f * ui;
		label(c, name, vp.x - tw * 0.5f, on_cv ? vp.y - 13.0f * ui - size : vp.y + 13.0f * ui,
		      size, color);
		return;
	}
	bool left = vp.x < 0.0f;
	float edge = left ? 3.0f * ui : W - 3.0f * ui, dir = left ? 1.0f : -1.0f;
	vec2 tri[3] = { v2(edge, vp.y), v2(edge + dir * 15.0f * ui, vp.y - 7.0f * ui),
			v2(edge + dir * 15.0f * ui, vp.y + 7.0f * ui) };
	path_clear(&c->path);
	path_add_polygon(&c->path, tri, 3);
	canvas_fill_color(c->cv, &c->path, color, 1.0f);
	label(c, name, left ? edge + 4.0f * ui : edge - 4.0f * ui - tw, vp.y + 12.0f * ui, size,
	      color);
}

/* A top-down diagram of the classic two-point construction: lines from the
 * station point parallel to the potty's sides hit the picture plane at the
 * vanishing points. */
static void draw_plan(struct ctx *c, const vec3 dirs[2], const bool has_vp[2],
		      const vec3 colors[2], const char *const names[2])
{
	struct canvas *cv = c->cv;
	const float ui = c->ui, text = 9.0f * ui;
	float iw = fminf(390.0f * ui, (float)cv->width * 0.42f);
	float ih = fminf(225.0f * ui, (float)cv->height * 0.42f);
	float ix = (float)cv->width - iw - 12.0f * ui, iy = (float)cv->height - ih - 12.0f * ui;
	draw_panel(c, ix, iy, iw, ih);
	label(c, "PLAN VIEW (FROM ABOVE)", ix + 8.0f * ui, iy + 8.0f * ui, text,
	      v3(0.8f, 0.8f, 0.8f));

	/* plan coordinates are world (x, z); the viewer is at the bottom */
	vec2 foot[4], sp = v2(c->eye.x, c->eye.z);
	const float sx[4] = { -1, 1, 1, -1 }, sz[4] = { 1, 1, -1, -1 };
	float pp_z = -INFINITY, minx = sp.x, maxx = sp.x, minz = INFINITY, maxz = sp.y;
	for (int i = 0; i < 4; i++) {
		vec3 w = to_world(c, v3(sx[i] * WALL_HX, 0.0f, sz[i] * WALL_HZ));
		foot[i] = v2(w.x, w.z);
		pp_z = fmaxf(pp_z, w.z); /* the picture plane touches the nearest corner */
		minx = fminf(minx, w.x);
		maxx = fmaxf(maxx, w.x);
		minz = fminf(minz, w.z);
	}
	vec2 vps[2];
	float reach = 2.2f * (sp.y - pp_z);
	for (int i = 0; i < 2; i++) {
		if (!has_vp[i])
			continue;
		vec2 d = v2(dirs[i].x, dirs[i].z);
		if (d.y > 0.0f)
			d = v2_scale(d, -1.0f);
		vps[i] = v2_add(sp, v2_scale(d, (pp_z - sp.y) / d.y));
		minx = fminf(minx, fmaxf(vps[i].x, sp.x - reach));
		maxx = fmaxf(maxx, fminf(vps[i].x, sp.x + reach));
	}
	minx -= 0.8f;
	maxx += 0.8f;
	minz -= 0.8f;
	maxz += 0.5f;
	float top = iy + 22.0f * ui, avail_w = iw - 16.0f * ui, avail_h = ih - 30.0f * ui;
	float scale = fminf(avail_w / (maxx - minx), avail_h / (maxz - minz));
	float ox = ix + 8.0f * ui + (avail_w - (maxx - minx) * scale) * 0.5f - minx * scale;
	float oy = top + (avail_h - (maxz - minz) * scale) * 0.5f - minz * scale;
#define MAP(p) v2(ox + (p).x * scale, oy + (p).y * scale)

	canvas_clip(cv, (int)ix, (int)iy, (int)(ix + iw), (int)(iy + ih));

	/* cone of vision of the lens */
	float half = atanf(c->p->sensor_w_mm / (2.0f * c->p->focal_mm));
	float far = sp.y - minz;
	vec2 cone[3] = { MAP(sp), MAP(v2(sp.x - tanf(half) * far, minz)),
			 MAP(v2(sp.x + tanf(half) * far, minz)) };
	path_clear(&c->path);
	path_add_polygon(&c->path, cone, 3);
	canvas_fill_color(cv, &c->path, v3(1, 1, 1), 0.08f);
	draw_line(c, cone[0], cone[1], 1.0f * ui, v3(1, 1, 1), 0.35f);
	draw_line(c, cone[0], cone[2], 1.0f * ui, v3(1, 1, 1), 0.35f);

	/* picture plane and the central visual ray */
	draw_line(c, MAP(v2(minx - 50.0f, pp_z)), MAP(v2(maxx + 50.0f, pp_z)), 1.2f * ui,
		  v3(0.85f, 0.85f, 0.85f), 0.7f);
	label(c, "PP", ix + iw - 8.0f * ui - font_text_width("PP", text),
	      MAP(v2(0, pp_z)).y + 5.0f * ui, text, v3(0.85f, 0.85f, 0.85f));
	draw_dashed(c, MAP(sp), MAP(v2(sp.x, pp_z)), 1.2f * ui, v3(1.0f, 0.7f, 0.15f), 0.9f);
	draw_dot(c, MAP(v2(sp.x, pp_z)), 2.5f * ui, v3(1.0f, 0.7f, 0.15f));

	/* station point -> vanishing points, parallel to the potty's sides */
	for (int i = 0; i < 2; i++) {
		if (!has_vp[i])
			continue;
		vec2 a = MAP(sp), b = MAP(vps[i]);
		draw_line(c, a, b, 1.5f * ui, colors[i], 0.9f);
		draw_dot(c, b, 3.0f * ui, colors[i]);
		float tw = font_text_width(names[i], text);
		float lx = clampf(b.x - tw * 0.5f, ix + 6.0f * ui, ix + iw - tw - 6.0f * ui);
		label(c, names[i], lx, b.y - text - 7.0f * ui, text, colors[i]);
	}

	/* the potty, with its door side in white */
	vec2 poly[4];
	for (int i = 0; i < 4; i++)
		poly[i] = MAP(foot[i]);
	path_clear(&c->path);
	path_add_polygon(&c->path, poly, 4);
	canvas_fill_color(cv, &c->path, c->pal.plastic_blue, 1.0f);
	vec3 d0 = to_world(c, v3(DOOR_X0, 0, WALL_HZ)), d1 = to_world(c, v3(DOOR_X1, 0, WALL_HZ));
	draw_line(c, MAP(v2(d0.x, d0.z)), MAP(v2(d1.x, d1.z)), 2.5f * ui, v3(1, 1, 1), 1.0f);

	draw_dot(c, MAP(sp), 3.5f * ui, v3(1, 1, 1));
	label(c, "SP", MAP(sp).x + 7.0f * ui, MAP(sp).y - text * 0.5f, text, v3(1, 1, 1));
#undef MAP
	canvas_unclip(cv);
}

static void draw_guides(struct ctx *c)
{
	const struct scene_params *p = c->p;
	const float ui = c->ui, W = (float)c->cv->width, H = (float)c->cv->height;
	const float fit = fminf(1.0f, W / (1120.0f * ui)); /* shrink text in narrow windows */
	const float lw = 1.5f * ui, text = 10.5f * ui * fit, line_h = 17.0f * ui * fit;
	const vec3 amber = v3(1.0f, 0.70f, 0.15f), white = v3(1.0f, 1.0f, 1.0f);
	const vec3 colors[2] = { v3(1.0f, 0.30f, 0.62f), v3(0.25f, 0.85f, 1.0f) };
	char buf[256];

	/* the 36 x 24 frame, if the window has a different shape */
	if (W - c->frame_w > 2.0f || H - c->frame_h > 2.0f) {
		float fx = c->cx - c->frame_w * 0.5f, fy = c->cy - c->frame_h * 0.5f;
		path_clear(&c->path);
		path_add_rect(&c->path, fx - lw, fy - lw, c->frame_w + 2.0f * lw, c->frame_h + 2.0f * lw);
		path_add_rect(&c->path, fx, fy, c->frame_w, c->frame_h);
		struct paint paint = { .color = white, .alpha = 0.55f };
		canvas_fill(c->cv, &c->path, &paint, FILL_EVENODD);
		snprintf(buf, sizeof(buf), "%.0f×%.0f MM FRAME", (double)p->sensor_w_mm,
			 (double)p->sensor_h_mm);
		label(c, buf, fx + 6.0f * ui, fy + c->frame_h - text - 6.0f * ui, text, white);
	}

	/* the two families of horizontal edges and their vanishing points */
	const vec3 dirs[2] = { to_world(c, v3(1, 0, 0)), to_world(c, v3(0, 0, 1)) };
	vec2 vps[2];
	bool has_vp[2];
	for (int i = 0; i < 2; i++)
		has_vp[i] = vanishing_point(c, dirs[i], &vps[i]);
	const char *names[2] = { "VP L", "VP R" };
	if (has_vp[0] && has_vp[1] && vps[0].x > vps[1].x) {
		names[0] = "VP R";
		names[1] = "VP L";
	} else if (has_vp[0] != has_vp[1]) {
		names[0] = names[1] = "VP";
	}

	/* receding edges, from the corner nearest the viewer towards the VPs */
	float best = INFINITY, csx = 1.0f, csz = 1.0f;
	for (int i = 0; i < 4; i++) {
		float sx = (i & 1) ? 1.0f : -1.0f, sz = (i & 2) ? 1.0f : -1.0f;
		vec3 w = to_world(c, v3(sx * WALL_HX, 0.0f, sz * WALL_HZ));
		float dist = v3_len(v3_sub(w, c->eye));
		if (dist < best) {
			best = dist;
			csx = sx;
			csz = sz;
		}
	}
	for (int fam = 0; fam < 2; fam++) {
		if (!has_vp[fam])
			continue;
		float heights[5] = { 0.0f, WALL_TOP, ROOF_TOP, DOOR_Y0, DOOR_Y1 };
		int count = (fam == 0 && csz > 0.0f) ? 5 : 3; /* door edges are on the front */
		for (int i = 0; i < count; i++) {
			float h = heights[i];
			float hx = h == ROOF_TOP ? ROOF_HX : WALL_HX, hz = h == ROOF_TOP ? ROOF_HZ : WALL_HZ;
			vec3 near = to_world(c, v3(csx * hx, h, csz * hz));
			vec3 far = fam == 0 ? to_world(c, v3(-csx * hx, h, csz * hz))
					    : to_world(c, v3(csx * hx, h, -csz * hz));
			if (i >= 3) { /* the door's own top and bottom edges */
				near = to_world(c, v3(csx * DOOR_X1, h, WALL_HZ + DOOR_T));
				far = to_world(c, v3(-csx * DOOR_X1, h, WALL_HZ + DOOR_T));
			}
			vec2 a = project(c, near), b = project(c, far);
			draw_line(c, a, b, lw * 1.3f, colors[fam], 0.95f);
			draw_dashed(c, b, vps[fam], lw, colors[fam], 0.8f);
			if (v2_dot(v2_sub(b, a), v2_sub(vps[fam], a)) < 0.0f) /* far end is the near one */
				draw_dashed(c, a, vps[fam], lw, colors[fam], 0.8f);
		}
	}

	/* horizon line (eye level) and center of vision */
	draw_line(c, v2(0.0f, c->cy), v2(W, c->cy), lw, amber, 0.95f);
	snprintf(buf, sizeof(buf), "HORIZON LINE = EYE LEVEL (%.2f M)", (double)p->eye_height);
	label(c, buf, 24.0f * ui, c->cy - text - 6.0f * ui, text, amber);
	draw_ring(c, v2(c->cx, c->cy), 6.0f * ui, lw, white, 1.0f);
	label(c, "CV", c->cx - font_text_width("CV", text) * 0.5f, c->cy + 11.0f * ui, text, white);
	for (int i = 0; i < 2; i++)
		if (has_vp[i])
			draw_vp_marker(c, vps[i], colors[i], names[i], text);

	/* the numbers */
	float x = 14.0f * ui, y = 14.0f * ui;
	float hfov = 2.0f * atanf(p->sensor_w_mm / (2.0f * p->focal_mm)) * 180.0f / PI_F;
	float vfov = 2.0f * atanf(p->sensor_h_mm / (2.0f * p->focal_mm)) * 180.0f / PI_F;
	snprintf(buf, sizeof(buf), "%.0f MM LENS ON A %.0f×%.0f MM FRAME · HFOV %.1f° · VFOV %.1f°",
		 (double)p->focal_mm, (double)p->sensor_w_mm, (double)p->sensor_h_mm, (double)hfov,
		 (double)vfov);
	label(c, buf, x, y, text, white);
	snprintf(buf, sizeof(buf), "STATION POINT %.2f M %s OF CENTER, %.2f M AWAY · EYE LEVEL %.2f M",
		 (double)fabsf(p->sp_x), p->sp_x >= 0.0f ? "RIGHT" : "LEFT", (double)p->sp_dist,
		 (double)p->eye_height);
	label(c, buf, x, y + line_h, text, white);
	if (has_vp[0] && has_vp[1]) {
		snprintf(buf, sizeof(buf),
			 "DOOR EDGES CONVERGE %s TO %s (%+.1f MM) · SIDE WALL TO %s (%+.1f MM)",
			 vps[0].x < c->cx ? "RIGHT → LEFT" : "LEFT → RIGHT", names[0],
			 (double)((vps[0].x - c->cx) / c->px_per_mm), names[1],
			 (double)((vps[1].x - c->cx) / c->px_per_mm));
	} else {
		snprintf(buf, sizeof(buf), "ONE FAMILY OF EDGES IS PARALLEL TO THE PICTURE PLANE: "
					   "ONE-POINT PERSPECTIVE");
	}
	label(c, buf, x, y + 2.0f * line_h, text, white);
	snprintf(buf, sizeof(buf), "FRAME EDGES AT ±%.0f MM · CAMERA LEVEL, SO VERTICALS STAY "
				   "VERTICAL",
		 (double)(p->sensor_w_mm * 0.5f));
	label(c, buf, x, y + 3.0f * line_h, text, white);

	if (p->keys) {
		float ky = H - 14.0f * ui - 2.0f * line_h + 4.0f * ui;
		label(c, "G GUIDES · ←→ STATION POINT · ↑↓ EYE LEVEL · +− LENS · [ ] TURN POTTY", x, ky,
		      text, v3(0.85f, 0.85f, 0.85f));
		label(c, "V DOLLY ZOOM · F FULLSCREEN · S SAVE PNG · R RESET · Q QUIT", x, ky + line_h,
		      text, v3(0.85f, 0.85f, 0.85f));
	}

	draw_plan(c, dirs, has_vp, colors, names);
}

/* Natural vignetting: a lens dims the image towards the corners, roughly by
 * cos^4 of the angle off its axis (about -0.5 stop in the corners for a
 * 50 mm lens on full frame). Applied at half strength, as most lenses and
 * cameras partly correct for it. */
static void apply_vignette(struct ctx *c)
{
	struct canvas *cv = c->cv;
	float f2 = c->f * c->f;
	for (int y = 0; y < cv->height; y++) {
		float dy = (float)y + 0.5f - c->cy;
		vec3 *row = cv->px + (size_t)y * (size_t)cv->width;
		for (int x = 0; x < cv->width; x++) {
			float dx = (float)x + 0.5f - c->cx;
			float cos2 = f2 / (f2 + dx * dx + dy * dy);
			row[x] = v3_scale(row[x], 1.0f - 0.5f * (1.0f - cos2 * cos2));
		}
	}
}

/* ------------------------------------------------------------- render */

void scene_render(struct canvas *cv, const struct scene_params *p, float ui_scale)
{
	struct ctx c;
	memset(&c, 0, sizeof(c));
	c.cv = cv;
	c.p = p;
	c.ui = ui_scale;
	path_init(&c.path);

	/* the camera: fit the 36 x 24 mm frame into the canvas */
	c.px_per_mm = fminf((float)cv->width / p->sensor_w_mm, (float)cv->height / p->sensor_h_mm);
	c.f = p->focal_mm * c.px_per_mm;
	c.frame_w = p->sensor_w_mm * c.px_per_mm;
	c.frame_h = p->sensor_h_mm * c.px_per_mm;
	c.cx = (float)cv->width * 0.5f;
	c.cy = (float)cv->height * 0.5f;
	c.eye = v3(p->sp_x, p->eye_height, p->sp_dist);
	c.cos_yaw = cosf(DEG(p->yaw_deg));
	c.sin_yaw = sinf(DEG(p->yaw_deg));

	/* afternoon sun from behind the viewer's left shoulder */
	const float elevation = DEG(38.0f);
	c.sun_flat = v2(-0.8f, 0.6f);
	c.sun_dir = v3_norm(v3(c.sun_flat.x * cosf(elevation), sinf(elevation),
			       c.sun_flat.y * cosf(elevation)));
	c.sun_col = v3(1.05f, 0.96f, 0.84f);
	c.sky_col = v3(0.30f, 0.38f, 0.52f);
	c.bounce_col = v3(0.13f, 0.14f, 0.08f);

	c.pal = (struct palette){
		.plastic_blue = rgb_hex(0x1793d1), /* Arch blue */
		.plastic_white = rgb_hex(0xe9e7e0),
		.plastic_dark = rgb_hex(0x2c2f34),
		.decal = rgb_hex(0xf5f7f9),
		.metal = rgb_hex(0xa3a8ad),
		.red = rgb_hex(0xd8322a),
		.grass = rgb_hex(0x5d7f2f),
		.grass_dry = rgb_hex(0x8d8a48),
		.dirt = rgb_hex(0x8a7558),
		.tree = rgb_hex(0x2b5228),
		.sky_zenith = rgb_hex(0x3f7fcf),
		.sky_horizon = rgb_hex(0xc9dcef),
		.haze = rgb_hex(0xc0d3e5),
		.cloud = v3(1.0f, 0.99f, 0.97f),
		.cloud_shade = rgb_hex(0xb5c2d6),
	};

	c.tree_top = malloc((size_t)cv->width * sizeof(*c.tree_top));
	if (!c.tree_top) {
		path_free(&c.path);
		return;
	}
	setup_shadow(&c);

	/* painter's algorithm: back to front */
	draw_background(&c);
	draw_vent(&c);
	draw_roof_underside(&c);
	draw_base(&c);
	if (draw_walls(&c))
		draw_door(&c);
	draw_dome(&c);
	draw_prism_sides(&c, ROOF_HX, ROOF_HZ, ROOF_CHAMFER, WALL_TOP, ROOF_TOP,
			 c.pal.plastic_white, 0.1f);
	apply_vignette(&c);
	if (p->guides)
		draw_guides(&c);
	else if (p->hint)
		label(&c, "PRESS G FOR PERSPECTIVE GUIDES", 14.0f * c.ui,
		      (float)cv->height - 25.0f * c.ui, 10.5f * c.ui, v3(1.0f, 1.0f, 1.0f));

	free(c.tree_top);
	path_free(&c.path);
}
