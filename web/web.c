/*
 * web.c - the browser "platform layer".
 *
 * Browsers don't speak Wayland, so this is the very same renderer (scene.c,
 * canvas.c, font.c, arch_logo.c) compiled to WebAssembly with Emscripten.
 * This file plays the part that main.c plays on Linux:
 *
 *     Wayland (main.c)                browser (web.c + index.html)
 *     ----------------------------    ------------------------------
 *     wl_surface + wl_shm buffer      <canvas> + ImageData
 *     wl_surface.frame callback       requestAnimationFrame()
 *     wl_keyboard + xkbcommon         KeyboardEvent.key
 *     xdg_toplevel.configure          the window's resize event
 *
 * index.html calls the functions marked EMSCRIPTEN_KEEPALIVE.
 */
#include <emscripten/emscripten.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "canvas.h"
#include "scene.h"

/* key codes shared with index.html */
enum {
	KEY_LEFT,
	KEY_RIGHT,
	KEY_UP,
	KEY_DOWN,
	KEY_TURN_LEFT,
	KEY_TURN_RIGHT,
	HELD_KEYS, /* the keys above act for as long as they are held */
	KEY_GUIDES = HELD_KEYS,
	KEY_LENS_LONGER,
	KEY_LENS_SHORTER,
	KEY_DOLLY,
	KEY_RESET,
};

#define DOLLY_SECONDS 8.0f

static struct scene_params params;
static struct canvas canvas;
static uint32_t *pixels;
static bool held[HELD_KEYS];
static bool dolly;
static float dolly_t, dolly_focal0, dolly_dist0;

static const float lens_primes[] = { 14, 20, 24, 28, 35, 50, 85, 105, 135, 200 };

static void step_lens(int dir)
{
	const int n = sizeof(lens_primes) / sizeof(lens_primes[0]);
	float f = params.focal_mm, next = dir > 0 ? lens_primes[n - 1] : lens_primes[0];
	for (int i = 0; i < n; i++) {
		int k = dir > 0 ? i : n - 1 - i;
		if (dir > 0 ? lens_primes[k] > f + 0.5f : lens_primes[k] < f - 0.5f) {
			next = lens_primes[k];
			break;
		}
	}
	params.focal_mm = next;
	dolly = false;
}

EMSCRIPTEN_KEEPALIVE void potty_init(void)
{
	/* index.html lists the controls, so the in-picture hints stay off */
	scene_default_params(&params);
}

EMSCRIPTEN_KEEPALIVE void potty_key(int key, int down)
{
	if (key >= 0 && key < HELD_KEYS) {
		held[key] = down;
		if (down)
			params.hint = false;
		return;
	}
	if (!down)
		return;
	params.hint = false;
	switch (key) {
	case KEY_GUIDES:
		params.guides = !params.guides;
		break;
	case KEY_LENS_LONGER:
		step_lens(1);
		break;
	case KEY_LENS_SHORTER:
		step_lens(-1);
		break;
	case KEY_DOLLY:
		if (dolly) {
			params.focal_mm = dolly_focal0;
			params.sp_dist = dolly_dist0;
			dolly = false;
		} else {
			dolly = true;
			dolly_t = 0.0f;
			dolly_focal0 = params.focal_mm;
			dolly_dist0 = params.sp_dist;
		}
		break;
	case KEY_RESET: {
		bool guides = params.guides;
		scene_default_params(&params);
		params.guides = guides;
		dolly = false;
		break;
	}
	}
}

/* Dragging on the page moves the station point and turns the potty. */
EMSCRIPTEN_KEEPALIVE void potty_move(float sp_dx, float eye_dy, float yaw_d)
{
	params.sp_x += sp_dx;
	params.eye_height += eye_dy;
	params.yaw_deg += yaw_d;
	params.hint = false;
	scene_clamp_params(&params);
}

/* Advances held keys and the dolly zoom by dt seconds (same rules as
 * animate() in main.c). Returns 1 while something is moving. */
EMSCRIPTEN_KEEPALIVE int potty_tick(float dt)
{
	bool moving = false;
	if (held[KEY_LEFT] != held[KEY_RIGHT]) {
		params.sp_x += (held[KEY_RIGHT] ? 1.0f : -1.0f) * 1.0f * dt;
		moving = true;
	}
	if (held[KEY_UP] != held[KEY_DOWN]) {
		params.eye_height += (held[KEY_UP] ? 1.0f : -1.0f) * 0.5f * dt;
		moving = true;
	}
	if (held[KEY_TURN_LEFT] != held[KEY_TURN_RIGHT]) {
		params.yaw_deg += (held[KEY_TURN_RIGHT] ? 1.0f : -1.0f) * 25.0f * dt;
		moving = true;
	}
	if (dolly) {
		dolly_t += dt / DOLLY_SECONDS;
		if (dolly_t >= 1.0f) {
			params.focal_mm = dolly_focal0;
			params.sp_dist = dolly_dist0;
			dolly = false;
		} else {
			float s = sinf(2.0f * PI_F * dolly_t);
			float stops = s > 0.0f ? s * logf(135.0f / 50.0f) : s * logf(50.0f / 24.0f);
			params.focal_mm = dolly_focal0 * expf(stops);
			params.sp_dist = dolly_dist0 * params.focal_mm / dolly_focal0;
		}
		moving = true;
	}
	if (moving)
		scene_clamp_params(&params);
	return moving;
}

/* Renders a frame; returns RGBA pixels for an ImageData, or NULL. */
EMSCRIPTEN_KEEPALIVE uint32_t *potty_render(int width, int height, float ui_scale)
{
	if (canvas.width != width || canvas.height != height) {
		canvas_free(&canvas);
		free(pixels);
		pixels = malloc((size_t)width * (size_t)height * 4);
		if (!pixels || !canvas_init(&canvas, width, height))
			return NULL;
	}
	scene_render(&canvas, &params, ui_scale);
	canvas_to_xrgb8888(&canvas, pixels, width);
	/* XRGB8888 is 0xffRRGGBB, stored little-endian as the bytes B G R A;
	 * ImageData wants R G B A, so swap red and blue. */
	for (size_t i = 0, n = (size_t)width * (size_t)height; i < n; i++) {
		uint32_t p = pixels[i];
		pixels[i] = (p & 0xff00ff00u) | ((p >> 16) & 0xffu) | ((p & 0xffu) << 16);
	}
	return pixels;
}
