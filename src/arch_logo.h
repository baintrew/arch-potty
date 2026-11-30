/*
 * arch_logo.h - the Arch Linux emblem outline.
 */
#ifndef ARCH_POTTY_ARCH_LOGO_H
#define ARCH_POTTY_ARCH_LOGO_H

#include "vec.h"

#define ARCH_LOGO_MAX_POINTS 256

/*
 * Flattens the emblem outline into a single closed polygon, normalised so
 * that it fits the unit square [0,1] x [0,1] (x right, y down). Returns the
 * number of points written to `out` (at most ARCH_LOGO_MAX_POINTS).
 */
int arch_logo_outline(vec2 *out);

#endif
