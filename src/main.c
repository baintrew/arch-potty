/*
 * main.c - the Wayland client.
 *
 * What happens, in protocol terms:
 *
 *  1. wl_display_connect() opens the Unix socket named by $WAYLAND_DISPLAY.
 *     The wl_display object always exists; we create every other object.
 *
 *  2. wl_display.get_registry gives us the wl_registry. It announces every
 *     "global" the compositor offers (wl_compositor, wl_shm, xdg_wm_base,
 *     wl_seat, ...) and we bind the ones we want.
 *
 *  3. We create a wl_surface: a rectangle of pixels with no meaning yet. We
 *     give it the xdg_toplevel role (xdg_wm_base -> xdg_surface ->
 *     xdg_toplevel), which makes it an ordinary desktop window.
 *
 *  4. We commit the surface without any content. The compositor replies
 *     with xdg_toplevel.configure (a suggested size and states such as
 *     "fullscreen") followed by xdg_surface.configure (a serial number). We
 *     must ack_configure that serial before showing a buffer of that size.
 *
 *  5. To show pixels, we draw into shared memory (wl_shm_pool -> wl_buffer),
 *     then wl_surface.attach the buffer, mark it damaged, and commit. The
 *     compositor sends wl_buffer.release once it no longer reads a buffer.
 *     We keep two buffers and always draw into one that is free.
 *
 *  6. wl_surface.frame asks the compositor to tell us when it is a good
 *     time to draw the next frame. All animation is driven by these
 *     callbacks, so we never draw frames that nobody will see, and an idle
 *     window uses no CPU at all.
 *
 *  7. Input arrives through a wl_seat as wl_keyboard and wl_pointer events.
 *     Key codes are turned into symbols with libxkbcommon and the keymap
 *     the compositor gives us.
 *
 * Wayland itself never draws anything for us: the compositor composites our
 * buffer with everybody else's. All the pixels are produced by the software
 * renderer in scene.c / canvas.c.
 *
 * Tip: run with WAYLAND_DEBUG=1 to see every request and event on the wire.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>

#include "canvas.h"
#include "png.h"
#include "scene.h"
#include "shm.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#ifdef __linux__
#include <linux/input-event-codes.h> /* BTN_LEFT */
#else
#define BTN_LEFT 0x110 /* same evdev code on the BSDs */
#endif

#define DEFAULT_WIDTH 1200 /* 3:2, the shape of a 36 x 24 mm frame */
#define DEFAULT_HEIGHT 800
#define NUM_BUFFERS 2
#define DOLLY_SECONDS 8.0f

/*
 * Always bind the lowest version of a global that has what you need: newer
 * versions can send events that older code doesn't know how to handle.
 * wl_compositor v4 gives us wl_surface.damage_buffer, and v6 lets the
 * compositor tell us the preferred buffer scale for HiDPI screens (when our
 * libwayland headers are new enough to know about that event).
 */
#ifdef WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION
#define COMPOSITOR_VERSION 6
#else
#define COMPOSITOR_VERSION 4
#endif

struct app;

/* things that keep happening for as long as their key is held down */
enum hold { HOLD_LEFT, HOLD_RIGHT, HOLD_UP, HOLD_DOWN, HOLD_TURN_LEFT, HOLD_TURN_RIGHT, HOLD_COUNT };
struct buffer {
	struct app *app;
	struct wl_buffer *wl_buffer;
	uint32_t *pixels; /* mmap()ed shared memory, XRGB8888 */
	size_t size;
	int width, height;
	bool busy; /* attached to the surface and not yet released */
};

struct app {
	/* globals */
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	uint32_t compositor_version;
	struct wl_shm *shm;
	struct xdg_wm_base *wm_base;
	struct wl_seat *seat;
	struct zxdg_decoration_manager_v1 *decoration_manager;

	/* the window */
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	struct zxdg_toplevel_decoration_v1 *decoration;
	struct buffer buffers[NUM_BUFFERS];
	struct wl_callback *frame_callback;
	int width, height;                 /* logical size, in surface coordinates */
	int pending_width, pending_height; /* from the latest xdg_toplevel.configure */
	int scale;                         /* buffer pixels per logical pixel */
	bool configured, fullscreen, running, needs_redraw;

	/* input */
	struct wl_keyboard *keyboard;
	struct xkb_context *xkb_context;
	struct xkb_keymap *xkb_keymap;
	struct xkb_state *xkb_state;
	uint32_t held[HOLD_COUNT]; /* key code holding each action down, 0 = none */
	struct wl_pointer *pointer;
	struct wl_cursor_theme *cursor_theme;
	struct wl_surface *cursor_surface;
	int cursor_scale;
	uint32_t pointer_serial;
	bool pointer_inside;
	double scroll;

	/* animation */
	uint32_t last_frame_ms;
	bool have_last_frame;
	bool dolly;
	float dolly_t, dolly_focal0, dolly_dist0;

	/* rendering */
	struct canvas canvas;
	struct scene_params params;
};

static void redraw(struct app *app);

/* Draw now if we may, otherwise as soon as the next frame callback arrives. */
static void request_redraw(struct app *app)
{
	app->needs_redraw = true;
	if (app->configured && !app->frame_callback)
		redraw(app);
}

/* --------------------------------------------------------------- buffers */

static void buffer_release(void *data, struct wl_buffer *wl_buffer)
{
	struct buffer *buf = data;
	(void)wl_buffer;
	buf->busy = false;
	/* a redraw may have been waiting for a free buffer */
	if (buf->app->needs_redraw && buf->app->configured && !buf->app->frame_callback)
		redraw(buf->app);
}

static const struct wl_buffer_listener buffer_listener = {
	.release = buffer_release,
};

static void buffer_destroy(struct buffer *buf)
{
	if (buf->wl_buffer)
		wl_buffer_destroy(buf->wl_buffer);
	if (buf->pixels)
		munmap(buf->pixels, buf->size);
	buf->wl_buffer = NULL;
	buf->pixels = NULL;
	buf->busy = false;
}

static bool buffer_create(struct app *app, struct buffer *buf, int width, int height)
{
	int stride = width * 4;
	size_t size = (size_t)stride * (size_t)height;
	int fd = shm_create_file(size);
	if (fd < 0) {
		fprintf(stderr, "arch-potty: can't create a shared memory file: %s\n", strerror(errno));
		return false;
	}
	void *pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (pixels == MAP_FAILED) {
		fprintf(stderr, "arch-potty: mmap failed: %s\n", strerror(errno));
		close(fd);
		return false;
	}

	/* A pool is a chunk of shared memory; buffers are views into it. We use
	 * one pool per buffer, which keeps resizing simple. */
	struct wl_shm_pool *pool = wl_shm_create_pool(app->shm, fd, (int32_t)size);
	buf->wl_buffer = wl_shm_pool_create_buffer(pool, 0, width, height, stride,
						   WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool); /* the buffer keeps the memory alive */
	close(fd);                 /* libwayland already sent the compositor its own copy */
	wl_buffer_add_listener(buf->wl_buffer, &buffer_listener, buf);

	buf->app = app;
	buf->pixels = pixels;
	buf->size = size;
	buf->width = width;
	buf->height = height;
	buf->busy = false;
	return true;
}

/* Returns a buffer the compositor isn't using, (re)allocated to the given size. */
static struct buffer *get_free_buffer(struct app *app, int width, int height)
{
	for (int i = 0; i < NUM_BUFFERS; i++) {
		struct buffer *buf = &app->buffers[i];
		if (buf->busy)
			continue;
		if (buf->wl_buffer && (buf->width != width || buf->height != height))
			buffer_destroy(buf);
		if (!buf->wl_buffer && !buffer_create(app, buf, width, height))
			return NULL;
		return buf;
	}
	return NULL; /* both are on screen; buffer_release() will call us again */
}

/* ------------------------------------------------------------- drawing */

static void frame_done(void *data, struct wl_callback *callback, uint32_t time_ms);

static const struct wl_callback_listener frame_listener = {
	.done = frame_done,
};

static void redraw(struct app *app)
{
	int width = app->width * app->scale, height = app->height * app->scale;
	struct buffer *buf = get_free_buffer(app, width, height);
	if (!buf) {
		app->needs_redraw = true;
		return;
	}
	if (app->canvas.width != width || app->canvas.height != height) {
		canvas_free(&app->canvas);
		if (!canvas_init(&app->canvas, width, height)) {
			fprintf(stderr, "arch-potty: out of memory\n");
			app->running = false;
			return;
		}
	}

	scene_render(&app->canvas, &app->params, (float)app->scale);
	canvas_to_xrgb8888(&app->canvas, buf->pixels, width);

	/* Everything below is double-buffered state that takes effect atomically
	 * on wl_surface.commit. */
	if (app->compositor_version >= 3)
		wl_surface_set_buffer_scale(app->surface, app->scale);
	wl_surface_attach(app->surface, buf->wl_buffer, 0, 0);
	if (app->compositor_version >= 4)
		wl_surface_damage_buffer(app->surface, 0, 0, INT32_MAX, INT32_MAX);
	else
		wl_surface_damage(app->surface, 0, 0, INT32_MAX, INT32_MAX);
	if (!app->frame_callback) {
		app->frame_callback = wl_surface_frame(app->surface);
		wl_callback_add_listener(app->frame_callback, &frame_listener, app);
	}
	wl_surface_commit(app->surface);
	buf->busy = true;
	app->needs_redraw = false;
}

/* Moves things around while keys are held and runs the dolly zoom. Returns
 * true while anything is still moving. */
static bool animate(struct app *app, uint32_t time_ms)
{
	struct scene_params *p = &app->params;
	float dt = app->have_last_frame ? (float)(uint32_t)(time_ms - app->last_frame_ms) / 1000.0f
					: 0.0f;
	if (dt > 0.1f)
		dt = 0.1f; /* e.g. after the window was hidden for a while */
	app->last_frame_ms = time_ms;
	app->have_last_frame = true;

	bool moving = false;
	const uint32_t *held = app->held;
	if (!held[HOLD_LEFT] != !held[HOLD_RIGHT]) {
		p->sp_x += (held[HOLD_RIGHT] ? 1.0f : -1.0f) * 1.0f * dt; /* metres per second */
		moving = true;
	}
	if (!held[HOLD_UP] != !held[HOLD_DOWN]) {
		p->eye_height += (held[HOLD_UP] ? 1.0f : -1.0f) * 0.5f * dt;
		moving = true;
	}
	if (!held[HOLD_TURN_LEFT] != !held[HOLD_TURN_RIGHT]) {
		p->yaw_deg += (held[HOLD_TURN_RIGHT] ? 1.0f : -1.0f) * 25.0f * dt; /* degrees/second */
		moving = true;
	}
	if (app->dolly) {
		/* Dolly zoom ("Vertigo effect"): change the focal length and move the
		 * station point so the potty keeps its size. The perspective changes
		 * because only the station point determines perspective; the lens
		 * just decides how much of it ends up in the frame. */
		app->dolly_t += dt / DOLLY_SECONDS;
		if (app->dolly_t >= 1.0f) { /* done: land exactly where we started */
			p->focal_mm = app->dolly_focal0;
			p->sp_dist = app->dolly_dist0;
			app->dolly = false;
		} else {
			float s = sinf(2.0f * PI_F * app->dolly_t);
			float stops = s > 0.0f ? s * logf(135.0f / 50.0f) : s * logf(50.0f / 24.0f);
			p->focal_mm = app->dolly_focal0 * expf(stops);
			p->sp_dist = app->dolly_dist0 * p->focal_mm / app->dolly_focal0;
		}
		moving = true;
	}
	if (moving)
		scene_clamp_params(p);
	else
		app->have_last_frame = false;
	return moving;
}

static void frame_done(void *data, struct wl_callback *callback, uint32_t time_ms)
{
	struct app *app = data;
	wl_callback_destroy(callback);
	app->frame_callback = NULL;
	if (animate(app, time_ms))
		app->needs_redraw = true;
	if (app->needs_redraw)
		redraw(app);
}

/* --------------------------------------------------------- xdg-shell */

static void wm_base_ping(void *data, struct xdg_wm_base *wm_base, uint32_t serial)
{
	(void)data;
	/* answer, or the compositor decides we're frozen */
	xdg_wm_base_pong(wm_base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {
	.ping = wm_base_ping,
};

static void xdg_surface_configure(void *data, struct xdg_surface *xdg_surface, uint32_t serial)
{
	struct app *app = data;
	xdg_surface_ack_configure(xdg_surface, serial);

	/* 0 x 0 means "pick your own size" */
	int width = app->pending_width > 0 ? app->pending_width : app->width;
	int height = app->pending_height > 0 ? app->pending_height : app->height;
	bool resized = width != app->width || height != app->height;
	app->width = width;
	app->height = height;

	if (!app->configured || resized || app->needs_redraw) {
		app->configured = true;
		redraw(app); /* respond to a configure with a matching buffer right away */
	}
}

static const struct xdg_surface_listener xdg_surface_listener = {
	.configure = xdg_surface_configure,
};

static void toplevel_configure(void *data, struct xdg_toplevel *toplevel, int32_t width,
			       int32_t height, struct wl_array *states)
{
	struct app *app = data;
	(void)toplevel;
	app->pending_width = width;
	app->pending_height = height;
	app->fullscreen = false;
	uint32_t *state;
	wl_array_for_each(state, states) {
		if (*state == XDG_TOPLEVEL_STATE_FULLSCREEN)
			app->fullscreen = true;
	}
}

static void toplevel_close(void *data, struct xdg_toplevel *toplevel)
{
	struct app *app = data;
	(void)toplevel;
	app->running = false; /* the user clicked the close button */
}

static const struct xdg_toplevel_listener toplevel_listener = {
	.configure = toplevel_configure,
	.close = toplevel_close,
};

static void decoration_configure(void *data, struct zxdg_toplevel_decoration_v1 *decoration,
				 uint32_t mode)
{
	(void)data;
	(void)decoration;
	/* Server-side means the compositor draws our title bar and borders. If
	 * it insists on client-side, we simply stay borderless: drag anywhere
	 * in the window to move it. */
	if (mode != ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE)
		fprintf(stderr, "arch-potty: no server-side decorations; drag the window to move it\n");
}

static const struct zxdg_toplevel_decoration_v1_listener decoration_listener = {
	.configure = decoration_configure,
};

/* ------------------------------------------------------ wl_surface */

static void set_cursor(struct app *app);

static void surface_enter(void *data, struct wl_surface *surface, struct wl_output *output)
{
	(void)data, (void)surface, (void)output;
}

static void surface_leave(void *data, struct wl_surface *surface, struct wl_output *output)
{
	(void)data, (void)surface, (void)output;
}

#ifdef WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION
static void surface_preferred_buffer_scale(void *data, struct wl_surface *surface, int32_t factor)
{
	struct app *app = data;
	(void)surface;
	if (factor < 1)
		factor = 1;
	if (factor > 4)
		factor = 4;
	if (factor != app->scale) {
		app->scale = factor; /* render with more pixels on HiDPI screens */
		if (app->pointer_inside)
			set_cursor(app);
		request_redraw(app);
	}
}

static void surface_preferred_buffer_transform(void *data, struct wl_surface *surface,
					       uint32_t transform)
{
	(void)data, (void)surface, (void)transform;
}
#endif

static const struct wl_surface_listener surface_listener = {
	.enter = surface_enter,
	.leave = surface_leave,
#ifdef WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION
	.preferred_buffer_scale = surface_preferred_buffer_scale,
	.preferred_buffer_transform = surface_preferred_buffer_transform,
#endif
};

/* ------------------------------------------------------------ input */

static const float lens_primes[] = { 14, 20, 24, 28, 35, 50, 85, 105, 135, 200 };

static void step_lens(struct app *app, int dir)
{
	const int n = sizeof(lens_primes) / sizeof(lens_primes[0]);
	float f = app->params.focal_mm;
	float next = dir > 0 ? lens_primes[n - 1] : lens_primes[0];
	for (int i = 0; i < n; i++) {
		int k = dir > 0 ? i : n - 1 - i;
		if (dir > 0 ? lens_primes[k] > f + 0.5f : lens_primes[k] < f - 0.5f) {
			next = lens_primes[k];
			break;
		}
	}
	app->params.focal_mm = next;
	app->dolly = false;
}

static void save_png(struct app *app)
{
	const struct canvas *c = &app->canvas;
	uint8_t *rgb = malloc((size_t)c->width * (size_t)c->height * 3);
	if (!rgb)
		return;
	char name[64];
	snprintf(name, sizeof(name), "arch-potty-%ld.png", (long)time(NULL));
	canvas_to_rgb24(c, rgb);
	if (image_write_rgb(name, rgb, c->width, c->height))
		printf("saved %s\n", name);
	else
		fprintf(stderr, "arch-potty: can't write %s: %s\n", name, strerror(errno));
	fflush(stdout);
	free(rgb);
}

/*
 * Wayland sends raw key codes (the Linux evdev numbers), which identify
 * physical keys, not letters. What a key means depends on the user's
 * layout, so the compositor also sends a keymap. libxkbcommon compiles that
 * keymap and turns (key code + modifier state) into a keysym such as
 * XKB_KEY_q, so 'Q' works on QWERTY, AZERTY and Dvorak alike.
 */
static void handle_key(struct app *app, uint32_t code, xkb_keysym_t sym, bool pressed)
{
	struct scene_params *p = &app->params;

	if (!pressed) {
		/* Stop whatever this physical key started. Match by key code: the
		 * keysym may differ now if a modifier changed in between. */
		for (int i = 0; i < HOLD_COUNT; i++)
			if (app->held[i] == code)
				app->held[i] = 0;
		return;
	}

	switch (sym) { /* things that last for as long as the key is held */
	case XKB_KEY_Left:
		app->held[HOLD_LEFT] = code;
		break;
	case XKB_KEY_Right:
		app->held[HOLD_RIGHT] = code;
		break;
	case XKB_KEY_Up:
		app->held[HOLD_UP] = code;
		break;
	case XKB_KEY_Down:
		app->held[HOLD_DOWN] = code;
		break;
	case XKB_KEY_bracketleft:
		app->held[HOLD_TURN_LEFT] = code;
		break;
	case XKB_KEY_bracketright:
		app->held[HOLD_TURN_RIGHT] = code;
		break;
	}

	p->hint = false;
	switch (xkb_keysym_to_lower(sym)) {
	case XKB_KEY_Escape:
	case XKB_KEY_q:
		app->running = false;
		return;
	case XKB_KEY_g:
		p->guides = !p->guides;
		break;
	case XKB_KEY_plus:
	case XKB_KEY_equal:
	case XKB_KEY_KP_Add:
		step_lens(app, 1);
		break;
	case XKB_KEY_minus:
	case XKB_KEY_underscore:
	case XKB_KEY_KP_Subtract:
		step_lens(app, -1);
		break;
	case XKB_KEY_v:
		if (app->dolly) { /* pressing V again stops it */
			p->focal_mm = app->dolly_focal0;
			p->sp_dist = app->dolly_dist0;
			app->dolly = false;
		} else {
			app->dolly = true;
			app->dolly_t = 0.0f;
			app->dolly_focal0 = p->focal_mm;
			app->dolly_dist0 = p->sp_dist;
		}
		break;
	case XKB_KEY_r: {
		bool guides = p->guides;
		scene_default_params(p);
		p->guides = guides;
		p->keys = true;
		app->dolly = false;
		break;
	}
	case XKB_KEY_f:
		/* we only ask; the answer comes back as a configure event */
		if (app->fullscreen)
			xdg_toplevel_unset_fullscreen(app->toplevel);
		else
			xdg_toplevel_set_fullscreen(app->toplevel, NULL);
		break;
	case XKB_KEY_s:
		save_png(app);
		return;
	}
	request_redraw(app);
}

static void keyboard_keymap(void *data, struct wl_keyboard *keyboard, uint32_t format, int32_t fd,
			    uint32_t size)
{
	struct app *app = data;
	(void)keyboard;
	if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		close(fd);
		return;
	}
	/* The keymap is a text file in shared memory. Map it, compile it. */
	char *text = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (text == MAP_FAILED)
		return;
	struct xkb_keymap *keymap = xkb_keymap_new_from_buffer(
		app->xkb_context, text, strnlen(text, size), XKB_KEYMAP_FORMAT_TEXT_V1,
		XKB_KEYMAP_COMPILE_NO_FLAGS);
	munmap(text, size);
	struct xkb_state *state = keymap ? xkb_state_new(keymap) : NULL;
	if (!state) {
		fprintf(stderr, "arch-potty: can't compile the keymap\n");
		xkb_keymap_unref(keymap);
		return;
	}
	xkb_state_unref(app->xkb_state);
	xkb_keymap_unref(app->xkb_keymap);
	app->xkb_keymap = keymap;
	app->xkb_state = state;
}

static void keyboard_enter(void *data, struct wl_keyboard *keyboard, uint32_t serial,
			   struct wl_surface *surface, struct wl_array *keys)
{
	(void)data, (void)keyboard, (void)serial, (void)surface, (void)keys;
}

static void keyboard_leave(void *data, struct wl_keyboard *keyboard, uint32_t serial,
			   struct wl_surface *surface)
{
	struct app *app = data;
	(void)keyboard, (void)serial, (void)surface;
	memset(app->held, 0, sizeof(app->held)); /* we won't see the key releases */
}

static void keyboard_key(void *data, struct wl_keyboard *keyboard, uint32_t serial, uint32_t time,
			 uint32_t key, uint32_t state)
{
	struct app *app = data;
	(void)keyboard, (void)serial, (void)time;
	/* XKB key codes are the evdev codes plus 8 (a historical X11 quirk) */
	xkb_keysym_t sym = app->xkb_state ? xkb_state_key_get_one_sym(app->xkb_state, key + 8)
					  : XKB_KEY_NoSymbol;
	handle_key(app, key + 8, sym, state == WL_KEYBOARD_KEY_STATE_PRESSED);
}

static void keyboard_modifiers(void *data, struct wl_keyboard *keyboard, uint32_t serial,
			       uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group)
{
	struct app *app = data;
	(void)keyboard, (void)serial;
	if (app->xkb_state)
		xkb_state_update_mask(app->xkb_state, depressed, latched, locked, 0, 0, group);
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *keyboard, int32_t rate,
				 int32_t delay)
{
	/* Key repeat is the client's job in Wayland. We don't need it: held keys
	 * animate smoothly, driven by frame callbacks. */
	(void)data, (void)keyboard, (void)rate, (void)delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
	.keymap = keyboard_keymap,
	.enter = keyboard_enter,
	.leave = keyboard_leave,
	.key = keyboard_key,
	.modifiers = keyboard_modifiers,
	.repeat_info = keyboard_repeat_info,
};

/* With Wayland, the client picks the cursor image whenever the pointer
 * enters its surface. libwayland-cursor loads it from the XCursor theme. */
static void set_cursor(struct app *app)
{
	if (!app->pointer)
		return;
	if (!app->cursor_theme || app->cursor_scale != app->scale) {
		if (app->cursor_theme)
			wl_cursor_theme_destroy(app->cursor_theme);
		const char *env = getenv("XCURSOR_SIZE");
		int size = env ? atoi(env) : 0;
		if (size <= 0 || size > 256)
			size = 24;
		app->cursor_theme = wl_cursor_theme_load(getenv("XCURSOR_THEME"), size * app->scale,
							 app->shm);
		app->cursor_scale = app->scale;
	}
	if (!app->cursor_theme)
		return;
	struct wl_cursor *cursor = wl_cursor_theme_get_cursor(app->cursor_theme, "default");
	if (!cursor)
		cursor = wl_cursor_theme_get_cursor(app->cursor_theme, "left_ptr");
	if (!cursor || cursor->image_count == 0)
		return;
	struct wl_cursor_image *image = cursor->images[0];
	if (!app->cursor_surface)
		app->cursor_surface = wl_compositor_create_surface(app->compositor);
	if (app->compositor_version >= 3)
		wl_surface_set_buffer_scale(app->cursor_surface, app->scale);
	wl_surface_attach(app->cursor_surface, wl_cursor_image_get_buffer(image), 0, 0);
	wl_surface_damage(app->cursor_surface, 0, 0, INT32_MAX, INT32_MAX);
	wl_surface_commit(app->cursor_surface);
	wl_pointer_set_cursor(app->pointer, app->pointer_serial, app->cursor_surface,
			      (int32_t)image->hotspot_x / app->scale,
			      (int32_t)image->hotspot_y / app->scale);
}

static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial,
			  struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y)
{
	struct app *app = data;
	(void)pointer, (void)surface, (void)x, (void)y;
	app->pointer_serial = serial;
	app->pointer_inside = true;
	set_cursor(app);
}

static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial,
			  struct wl_surface *surface)
{
	struct app *app = data;
	(void)pointer, (void)serial, (void)surface;
	app->pointer_inside = false;
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time, wl_fixed_t x,
			   wl_fixed_t y)
{
	(void)data, (void)pointer, (void)time, (void)x, (void)y;
}

static void pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial, uint32_t time,
			   uint32_t button, uint32_t state)
{
	struct app *app = data;
	(void)pointer, (void)time;
	/* Clients can't move their own windows (they don't even know where they
	 * are). Instead they ask the compositor to start an interactive move,
	 * quoting the serial of the button press as proof the user asked. */
	if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_PRESSED)
		xdg_toplevel_move(app->toplevel, app->seat, serial);
}

static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis,
			 wl_fixed_t value)
{
	struct app *app = data;
	(void)pointer, (void)time;
	if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL)
		return;
	app->scroll += wl_fixed_to_double(value); /* about 10 per mouse wheel click */
	bool changed = false;
	for (; app->scroll <= -10.0; app->scroll += 10.0, changed = true)
		step_lens(app, 1); /* wheel up: longer lens */
	for (; app->scroll >= 10.0; app->scroll -= 10.0, changed = true)
		step_lens(app, -1);
	if (changed) {
		app->params.hint = false;
		request_redraw(app);
	}
}

static void pointer_frame(void *data, struct wl_pointer *pointer)
{
	(void)data, (void)pointer;
}

static void pointer_axis_source(void *data, struct wl_pointer *pointer, uint32_t source)
{
	(void)data, (void)pointer, (void)source;
}

static void pointer_axis_stop(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis)
{
	(void)data, (void)pointer, (void)time, (void)axis;
}

static void pointer_axis_discrete(void *data, struct wl_pointer *pointer, uint32_t axis,
				  int32_t discrete)
{
	(void)data, (void)pointer, (void)axis, (void)discrete;
}

static const struct wl_pointer_listener pointer_listener = {
	.enter = pointer_enter,
	.leave = pointer_leave,
	.motion = pointer_motion,
	.button = pointer_button,
	.axis = pointer_axis,
	.frame = pointer_frame,
	.axis_source = pointer_axis_source,
	.axis_stop = pointer_axis_stop,
	.axis_discrete = pointer_axis_discrete,
};

/* Release requests were added in later protocol versions. Sending a request
 * the object's version doesn't have makes libwayland abort, so check. */
static void release_keyboard(struct wl_keyboard *keyboard)
{
	if (wl_keyboard_get_version(keyboard) >= WL_KEYBOARD_RELEASE_SINCE_VERSION)
		wl_keyboard_release(keyboard);
	else
		wl_keyboard_destroy(keyboard);
}

static void release_pointer(struct wl_pointer *pointer)
{
	if (wl_pointer_get_version(pointer) >= WL_POINTER_RELEASE_SINCE_VERSION)
		wl_pointer_release(pointer);
	else
		wl_pointer_destroy(pointer);
}

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps)
{
	struct app *app = data;
	bool keyboard = caps & WL_SEAT_CAPABILITY_KEYBOARD;
	bool pointer = caps & WL_SEAT_CAPABILITY_POINTER;

	if (keyboard && !app->keyboard) {
		app->keyboard = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(app->keyboard, &keyboard_listener, app);
	} else if (!keyboard && app->keyboard) {
		release_keyboard(app->keyboard);
		app->keyboard = NULL;
		memset(app->held, 0, sizeof(app->held));
	}
	if (pointer && !app->pointer) {
		app->pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(app->pointer, &pointer_listener, app);
	} else if (!pointer && app->pointer) {
		release_pointer(app->pointer);
		app->pointer = NULL;
		app->pointer_inside = false;
	}
}

static void seat_name(void *data, struct wl_seat *seat, const char *name)
{
	(void)data, (void)seat, (void)name;
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = seat_capabilities,
	.name = seat_name,
};

/* --------------------------------------------------------- registry */

static void registry_global(void *data, struct wl_registry *registry, uint32_t name,
			    const char *interface, uint32_t version)
{
	struct app *app = data;
	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		app->compositor_version = version < COMPOSITOR_VERSION ? version : COMPOSITOR_VERSION;
		app->compositor = wl_registry_bind(registry, name, &wl_compositor_interface,
						   app->compositor_version);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		app->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
		app->wm_base = wl_registry_bind(registry, name, &xdg_wm_base_interface, 1);
		xdg_wm_base_add_listener(app->wm_base, &wm_base_listener, app);
	} else if (strcmp(interface, wl_seat_interface.name) == 0 && !app->seat) {
		/* v5 is the newest wl_seat whose pointer events we all handle */
		app->seat = wl_registry_bind(registry, name, &wl_seat_interface,
					     version < 5 ? version : 5);
		wl_seat_add_listener(app->seat, &seat_listener, app);
	} else if (strcmp(interface, zxdg_decoration_manager_v1_interface.name) == 0) {
		app->decoration_manager = wl_registry_bind(registry, name,
							   &zxdg_decoration_manager_v1_interface, 1);
	}
}

static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
	/* globals such as monitors or seats can disappear; we don't track any
	 * that are likely to */
	(void)data, (void)registry, (void)name;
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_global_remove,
};

/* -------------------------------------------------------------- main */

static void print_help(void)
{
	printf("arch-potty: a porta potty with the Arch Linux emblem on its door,\n"
	       "drawn in two-point perspective through a 50 mm lens.\n\n"
	       "usage: arch-potty [--guides]\n\n"
	       "  G           toggle the perspective guides\n"
	       "  Left/Right  move the station point (hold)\n"
	       "  Up/Down     raise/lower the eye level (hold)\n"
	       "  [ ]         turn the potty (hold)\n"
	       "  + - wheel   change lens: 14 20 24 28 35 50 85 105 135 200 mm\n"
	       "  V           dolly zoom (\"Vertigo effect\")\n"
	       "  F           fullscreen\n"
	       "  S           save a PNG screenshot\n"
	       "  R           reset to the prompt's settings\n"
	       "  Q, Esc      quit\n");
}

static void report_connection_error(struct wl_display *display)
{
	int err = wl_display_get_error(display);
	if (!err)
		return;
	const struct wl_interface *iface = NULL;
	uint32_t id = 0;
	uint32_t code = err == EPROTO ? wl_display_get_protocol_error(display, &iface, &id) : 0;
	if (iface)
		fprintf(stderr, "arch-potty: protocol error %u on %s@%u\n", code, iface->name, id);
	else
		fprintf(stderr, "arch-potty: lost the connection to the compositor: %s\n",
			strerror(err));
}

int main(int argc, char **argv)
{
	struct app app = {
		.width = DEFAULT_WIDTH,
		.height = DEFAULT_HEIGHT,
		.scale = 1,
		.running = true,
	};
	scene_default_params(&app.params);
	app.params.hint = true;
	app.params.keys = true;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--guides") == 0) {
			app.params.guides = true;
			app.params.hint = false;
		} else {
			print_help();
			return strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0 ? 0 : 1;
		}
	}

	app.display = wl_display_connect(NULL);
	if (!app.display) {
		fprintf(stderr, "arch-potty: can't connect to a Wayland compositor "
				"(is WAYLAND_DISPLAY set?)\n");
		return 1;
	}
	app.xkb_context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	if (!app.xkb_context) {
		fprintf(stderr, "arch-potty: can't create an xkb context\n");
		return 1;
	}

	/* Ask for the globals, then wait until the compositor has announced them
	 * all: a roundtrip sends our requests and waits for everything up to
	 * the reply to be processed. */
	app.registry = wl_display_get_registry(app.display);
	wl_registry_add_listener(app.registry, &registry_listener, &app);
	wl_display_roundtrip(app.display);
	if (!app.compositor || !app.shm || !app.wm_base) {
		fprintf(stderr, "arch-potty: the compositor lacks wl_compositor, wl_shm or "
				"xdg_wm_base\n");
		return 1;
	}

	/* create the window */
	app.surface = wl_compositor_create_surface(app.compositor);
	wl_surface_add_listener(app.surface, &surface_listener, &app);
	app.xdg_surface = xdg_wm_base_get_xdg_surface(app.wm_base, app.surface);
	xdg_surface_add_listener(app.xdg_surface, &xdg_surface_listener, &app);
	app.toplevel = xdg_surface_get_toplevel(app.xdg_surface);
	xdg_toplevel_add_listener(app.toplevel, &toplevel_listener, &app);
	xdg_toplevel_set_title(app.toplevel, "Arch Linux porta potty (I use Arch btw)");
	xdg_toplevel_set_app_id(app.toplevel, "arch-potty");
	xdg_toplevel_set_min_size(app.toplevel, 360, 240);
	if (app.decoration_manager) {
		/* please draw a title bar for us (must happen before the first buffer) */
		app.decoration = zxdg_decoration_manager_v1_get_toplevel_decoration(
			app.decoration_manager, app.toplevel);
		zxdg_toplevel_decoration_v1_add_listener(app.decoration, &decoration_listener, &app);
		zxdg_toplevel_decoration_v1_set_mode(app.decoration,
						     ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	}
	/* The first commit has no buffer: it asks the compositor to configure us. */
	wl_surface_commit(app.surface);

	print_help();
	fflush(stdout);

	/* The whole program is now driven by events: configure, frame callbacks,
	 * input... wl_display_dispatch() blocks until some arrive and calls our
	 * listeners. */
	while (app.running && wl_display_dispatch(app.display) != -1) {
	}
	report_connection_error(app.display);

	/* tidy up (the compositor would clean up after us anyway) */
	for (int i = 0; i < NUM_BUFFERS; i++)
		buffer_destroy(&app.buffers[i]);
	if (app.frame_callback)
		wl_callback_destroy(app.frame_callback);
	if (app.decoration)
		zxdg_toplevel_decoration_v1_destroy(app.decoration);
	xdg_toplevel_destroy(app.toplevel);
	xdg_surface_destroy(app.xdg_surface);
	wl_surface_destroy(app.surface);
	if (app.cursor_surface)
		wl_surface_destroy(app.cursor_surface);
	if (app.cursor_theme)
		wl_cursor_theme_destroy(app.cursor_theme);
	if (app.keyboard)
		release_keyboard(app.keyboard);
	if (app.pointer)
		release_pointer(app.pointer);
	if (app.seat) {
		if (wl_seat_get_version(app.seat) >= WL_SEAT_RELEASE_SINCE_VERSION)
			wl_seat_release(app.seat);
		else
			wl_seat_destroy(app.seat);
	}
	if (app.decoration_manager)
		zxdg_decoration_manager_v1_destroy(app.decoration_manager);
	xdg_wm_base_destroy(app.wm_base);
	wl_shm_destroy(app.shm);
	wl_compositor_destroy(app.compositor);
	wl_registry_destroy(app.registry);
	wl_display_disconnect(app.display);
	xkb_state_unref(app.xkb_state);
	xkb_keymap_unref(app.xkb_keymap);
	xkb_context_unref(app.xkb_context);
	canvas_free(&app.canvas);
	return 0;
}
