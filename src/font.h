/*
 * font.h - a tiny built-in vector ("stroke") font for labels.
 *
 * Upper-case letters, digits, some punctuation and a few UTF-8 symbols
 * (° ± · × ← ↑ → ↓ −). Lower-case letters are drawn as upper case.
 */
#ifndef ARCH_POTTY_FONT_H
#define ARCH_POTTY_FONT_H

#include "canvas.h"

/* Width in pixels of `text` drawn with cap height `size`. */
float font_text_width(const char *text, float size);

/* Draws text with its top-left corner at (x, y); size is the cap height in px. */
void font_draw(struct canvas *c, const char *text, float x, float y, float size, vec3 color,
	       float alpha);

/* Same, with a dark outline so the text stays readable over anything. */
void font_draw_halo(struct canvas *c, const char *text, float x, float y, float size, vec3 color,
		    float alpha);

#endif
