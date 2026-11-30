/*
 * arch_logo.c - the Arch Linux emblem as a list of Bézier segments.
 *
 * The outline is adapted from the Arch Linux icon in Simple Icons
 * (https://simpleicons.org), which is released under CC0 1.0. "Arch Linux"
 * and the Arch Linux logo are trademarks of their respective owners; this
 * is an unofficial fan project.
 *
 * Coordinates are SVG units in a 24 x 24 box (y points down). The outline
 * has three notable features: the thin "swoosh" notch on the upper left,
 * the arch-shaped opening at the bottom, and the small notch on the lower
 * right leg.
 */
#include <stddef.h>

#include "arch_logo.h"

struct segment {
	char kind;     /* 'C' = cubic Bézier, 'L' = straight line */
	vec2 c1, c2;   /* control points (cubic only) */
	vec2 end;
};

static const vec2 logo_start = { 11.390f, 0.605f }; /* the apex */

static const struct segment logo_segments[] = {
	/* left edge down to the swoosh notch */
	{ 'C', { 10.376f, 3.092f }, { 9.764f, 4.720f }, { 8.635f, 7.132f } },
	{ 'C', { 9.328f, 7.866f }, { 10.178f, 8.721f }, { 11.558f, 9.686f } },
	{ 'C', { 10.074f, 9.076f }, { 9.062f, 8.462f }, { 8.306f, 7.826f } },
	/* rest of the left edge down to the bottom-left tip */
	{ 'C', { 6.860f, 10.842f }, { 4.596f, 15.138f }, { 0.000f, 23.395f } },
	/* inner side of the left leg up into the arch */
	{ 'C', { 3.612f, 21.310f }, { 6.412f, 20.025f }, { 9.021f, 19.533f } },
	{ 'L', { 0, 0 }, { 0, 0 }, { 8.850f, 17.986f } }, /* (tiny arc in the original) */
	{ 'L', { 0, 0 }, { 0, 0 }, { 8.853f, 17.871f } },
	/* the arch */
	{ 'C', { 8.911f, 15.556f }, { 10.114f, 13.776f }, { 11.540f, 13.898f } },
	{ 'C', { 12.966f, 14.018f }, { 14.074f, 15.994f }, { 14.018f, 18.307f } },
	{ 'L', { 0, 0 }, { 0, 0 }, { 13.872f, 19.550f } }, /* (tiny arc in the original) */
	/* inner side of the right leg down to the bottom-right tip */
	{ 'C', { 16.452f, 20.055f }, { 19.224f, 21.337f }, { 22.786f, 23.394f } },
	/* right edge up to the lower notch */
	{ 'C', { 22.084f, 22.101f }, { 21.456f, 20.935f }, { 20.857f, 19.824f } },
	{ 'C', { 19.914f, 19.094f }, { 18.931f, 18.142f }, { 16.924f, 17.111f } },
	{ 'C', { 18.304f, 17.470f }, { 19.291f, 17.883f }, { 20.061f, 18.345f } },
	/* and back up to the apex */
	{ 'C', { 13.971f, 7.011f }, { 13.479f, 5.505f }, { 11.391f, 0.605f } },
};

#define LOGO_MIN_Y 0.605f
#define LOGO_SIZE 22.79f /* height of the outline; the width is 22.786 */
#define CURVE_STEPS 14

static vec2 normalise(vec2 p)
{
	return v2(p.x / LOGO_SIZE, (p.y - LOGO_MIN_Y) / LOGO_SIZE);
}

static vec2 cubic(vec2 p0, vec2 c1, vec2 c2, vec2 p3, float t)
{
	float u = 1.0f - t;
	float a = u * u * u, b = 3.0f * u * u * t, c = 3.0f * u * t * t, d = t * t * t;
	return v2(a * p0.x + b * c1.x + c * c2.x + d * p3.x, a * p0.y + b * c1.y + c * c2.y + d * p3.y);
}

int arch_logo_outline(vec2 *out)
{
	int n = 0;
	vec2 cur = logo_start;
	out[n++] = normalise(cur);

	for (size_t i = 0; i < sizeof(logo_segments) / sizeof(logo_segments[0]); i++) {
		const struct segment *s = &logo_segments[i];
		if (s->kind == 'L') {
			if (n < ARCH_LOGO_MAX_POINTS)
				out[n++] = normalise(s->end);
		} else {
			for (int k = 1; k <= CURVE_STEPS && n < ARCH_LOGO_MAX_POINTS; k++)
				out[n++] = normalise(cubic(cur, s->c1, s->c2, s->end,
							   (float)k / CURVE_STEPS));
		}
		cur = s->end;
	}

	/* the outline ends where it started; drop the duplicate point */
	vec2 d = v2_sub(out[n - 1], out[0]);
	if (n > 1 && v2_dot(d, d) < 1e-8f)
		n--;
	return n;
}
