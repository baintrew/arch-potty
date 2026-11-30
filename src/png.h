/*
 * png.h - write 8-bit RGB images as PNG (uncompressed) or binary PPM files.
 */
#ifndef ARCH_POTTY_PNG_H
#define ARCH_POTTY_PNG_H

#include <stdbool.h>
#include <stdint.h>

/* Picks the format from the file extension: ".ppm" -> PPM, anything else -> PNG. */
bool image_write_rgb(const char *path, const uint8_t *rgb, int width, int height);

#endif
