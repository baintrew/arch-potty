/*
 * snapshot.c - render the scene straight to an image file, no compositor
 * needed. Handy for screenshots, CI, or machines without Wayland.
 *
 *   arch-potty-snapshot [-o out.png] [-s 1500x1000] [--guides] [--focal 50]
 *                       [--sp-x 0.45] [--dist 8.5] [--eye 1.5] [--yaw 30]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "canvas.h"
#include "png.h"
#include "scene.h"

static void usage(const char *argv0)
{
	fprintf(stderr,
		"usage: %s [options]\n"
		"  -o FILE        output file, .png or .ppm (default arch-potty.png)\n"
		"  -s WxH         image size in pixels (default 1500x1000)\n"
		"  --guides       draw the perspective construction overlay\n"
		"  --focal MM     lens focal length (default 50)\n"
		"  --sp-x M       station point offset, + = right (default 0.45)\n"
		"  --dist M       station point distance (default 8.5)\n"
		"  --eye M        eye level (default 1.5)\n"
		"  --yaw DEG      potty rotation (default 30)\n"
		"  --ui SCALE     text/line scale (default: height / 800)\n",
		argv0);
}

int main(int argc, char **argv)
{
	struct scene_params p;
	scene_default_params(&p);
	const char *out = "arch-potty.png";
	int w = 1500, h = 1000;
	float ui = 0.0f;

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		const char *v = i + 1 < argc ? argv[i + 1] : NULL;
		if (strcmp(a, "--guides") == 0) {
			p.guides = true;
			continue;
		}
		if (!v || strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
			usage(argv[0]);
			return strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0 ? 0 : 1;
		}
		i++;
		if (strcmp(a, "-o") == 0)
			out = v;
		else if (strcmp(a, "-s") == 0) {
			if (sscanf(v, "%dx%d", &w, &h) != 2 || w < 16 || h < 16 || w > 16384 || h > 16384) {
				fprintf(stderr, "bad size '%s'\n", v);
				return 1;
			}
		} else if (strcmp(a, "--focal") == 0)
			p.focal_mm = strtof(v, NULL);
		else if (strcmp(a, "--sp-x") == 0)
			p.sp_x = strtof(v, NULL);
		else if (strcmp(a, "--dist") == 0)
			p.sp_dist = strtof(v, NULL);
		else if (strcmp(a, "--eye") == 0)
			p.eye_height = strtof(v, NULL);
		else if (strcmp(a, "--yaw") == 0)
			p.yaw_deg = strtof(v, NULL);
		else if (strcmp(a, "--ui") == 0)
			ui = strtof(v, NULL);
		else {
			usage(argv[0]);
			return 1;
		}
	}
	scene_clamp_params(&p);
	if (ui <= 0.0f)
		ui = (float)h / 800.0f;

	struct canvas c;
	uint8_t *rgb = malloc((size_t)w * (size_t)h * 3);
	if (!rgb || !canvas_init(&c, w, h)) {
		fprintf(stderr, "out of memory\n");
		return 1;
	}
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	scene_render(&c, &p, ui);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	double ms = (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
	canvas_to_rgb24(&c, rgb);
	if (!image_write_rgb(out, rgb, w, h)) {
		perror(out);
		return 1;
	}
	printf("wrote %s (%dx%d, rendered in %.0f ms)\n", out, w, h, ms);
	canvas_free(&c);
	free(rgb);
	return 0;
}
