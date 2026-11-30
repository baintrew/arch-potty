/*
 * vec.h - tiny header-only vector maths used by the renderer.
 *
 * vec3 doubles as a linear-light RGB color (x = red, y = green, z = blue).
 */
#ifndef ARCH_POTTY_VEC_H
#define ARCH_POTTY_VEC_H

#include <math.h>

#define PI_F 3.14159265358979f

typedef struct { float x, y; } vec2;
typedef struct { float x, y, z; } vec3;

static inline vec2 v2(float x, float y) { return (vec2){ x, y }; }
static inline vec2 v2_add(vec2 a, vec2 b) { return v2(a.x + b.x, a.y + b.y); }
static inline vec2 v2_sub(vec2 a, vec2 b) { return v2(a.x - b.x, a.y - b.y); }
static inline vec2 v2_scale(vec2 a, float s) { return v2(a.x * s, a.y * s); }
static inline float v2_dot(vec2 a, vec2 b) { return a.x * b.x + a.y * b.y; }
static inline float v2_len(vec2 a) { return sqrtf(v2_dot(a, a)); }
static inline vec2 v2_lerp(vec2 a, vec2 b, float t)
{
	return v2(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t);
}

static inline vec3 v3(float x, float y, float z) { return (vec3){ x, y, z }; }
static inline vec3 v3_add(vec3 a, vec3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline vec3 v3_sub(vec3 a, vec3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline vec3 v3_mul(vec3 a, vec3 b) { return v3(a.x * b.x, a.y * b.y, a.z * b.z); }
static inline vec3 v3_scale(vec3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
static inline float v3_dot(vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline vec3 v3_cross(vec3 a, vec3 b)
{
	return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static inline float v3_len(vec3 a) { return sqrtf(v3_dot(a, a)); }
static inline vec3 v3_norm(vec3 a)
{
	float l = v3_len(a);
	return l > 0.0f ? v3_scale(a, 1.0f / l) : a;
}
static inline vec3 v3_lerp(vec3 a, vec3 b, float t)
{
	return v3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t);
}

static inline float clampf(float v, float lo, float hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}
static inline float mixf(float a, float b, float t) { return a + (b - a) * t; }
static inline float smoothstepf(float e0, float e1, float x)
{
	float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

#endif
