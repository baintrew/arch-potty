/*
 * scene.h - the porta potty "photograph".
 */
#ifndef ARCH_POTTY_SCENE_H
#define ARCH_POTTY_SCENE_H

#include <stdbool.h>

#include "canvas.h"

/*
 * Everything that describes the picture: where the station point (the
 * viewer's eye, i.e. the camera) is, which lens is on the camera and how
 * the porta potty is turned. Distances are in metres, the lens and sensor
 * in millimetres.
 */
struct scene_params {
	float focal_mm;    /* 50 mm is the classic "normal" lens */
	float sensor_w_mm; /* 36 x 24 mm: full frame / 35 mm film */
	float sensor_h_mm;
	float sp_x;        /* station point: metres right (+) of the potty's center */
	float sp_dist;     /* station point: metres in front of the potty's center */
	float eye_height;  /* station point: eye level above the ground */
	float yaw_deg;     /* potty rotation; > 0 makes the door recede to the left */
	bool guides;       /* draw the perspective construction overlay */
	bool hint;         /* show "press G for guides" */
	bool keys;         /* list the keyboard controls in guides mode */
};

void scene_default_params(struct scene_params *p);
void scene_clamp_params(struct scene_params *p);

/* Renders the scene into the canvas. ui_scale scales text and line widths. */
void scene_render(struct canvas *c, const struct scene_params *p, float ui_scale);

#endif
