/*
 * png.c - a deliberately minimal PNG writer.
 *
 * PNG wraps its pixels in a zlib stream, but zlib allows "stored"
 * (uncompressed) blocks. So we can write a valid PNG without a compression
 * library; the file is just as big as the raw pixels. Each chunk needs a
 * CRC-32 and the zlib stream needs an Adler-32 checksum.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "png.h"

static uint32_t crc_table[256];

static void crc_init(void)
{
	for (uint32_t n = 0; n < 256; n++) {
		uint32_t c = n;
		for (int k = 0; k < 8; k++)
			c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
		crc_table[n] = c;
	}
}

static uint32_t crc_update(uint32_t crc, const uint8_t *buf, size_t len)
{
	for (size_t i = 0; i < len; i++)
		crc = crc_table[(crc ^ buf[i]) & 0xff] ^ (crc >> 8);
	return crc;
}

static void put_u32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static bool write_chunk(FILE *f, const char type[4], const uint8_t *data, uint32_t len)
{
	uint8_t head[8], tail[4];
	put_u32(head, len);
	memcpy(head + 4, type, 4);
	uint32_t crc = crc_update(0xffffffffu, head + 4, 4);
	crc = crc_update(crc, data, len) ^ 0xffffffffu;
	put_u32(tail, crc);
	return fwrite(head, 1, 8, f) == 8 && (len == 0 || fwrite(data, 1, len, f) == len) &&
	       fwrite(tail, 1, 4, f) == 4;
}

static bool write_png(FILE *f, const uint8_t *rgb, int w, int h)
{
	static const uint8_t signature[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
	uint8_t ihdr[13];
	put_u32(ihdr, (uint32_t)w);
	put_u32(ihdr + 4, (uint32_t)h);
	ihdr[8] = 8;  /* bits per channel */
	ihdr[9] = 2;  /* color type: RGB */
	ihdr[10] = 0; /* compression: deflate */
	ihdr[11] = 0; /* filter method */
	ihdr[12] = 0; /* no interlacing */

	/* the raw image: every row starts with filter type 0 ("none") */
	size_t row = (size_t)w * 3 + 1, raw_len = row * (size_t)h;
	size_t blocks = (raw_len + 65534) / 65535;
	size_t z_len = 2 + raw_len + blocks * 5 + 4;
	if (z_len > 0x7fffffffu)
		return false;
	uint8_t *z = malloc(z_len);
	if (!z)
		return false;

	uint8_t *o = z;
	*o++ = 0x78; /* zlib header: deflate, 32K window, no preset dictionary */
	*o++ = 0x01;
	uint32_t a = 1, b = 0; /* Adler-32 */
	size_t pos = 0;        /* position within the raw image */
	for (size_t blk = 0; blk < blocks; blk++) {
		size_t n = raw_len - pos < 65535 ? raw_len - pos : 65535;
		*o++ = blk + 1 == blocks ? 1 : 0; /* BFINAL flag, BTYPE = 00 (stored) */
		*o++ = (uint8_t)n;
		*o++ = (uint8_t)(n >> 8);
		*o++ = (uint8_t)~n;
		*o++ = (uint8_t)(~n >> 8);
		for (size_t i = 0; i < n; i++, pos++) {
			size_t y = pos / row, x = pos % row;
			uint8_t v = x == 0 ? 0 : rgb[y * (size_t)w * 3 + x - 1];
			*o++ = v;
			a = (a + v) % 65521;
			b = (b + a) % 65521;
		}
	}
	put_u32(o, (b << 16) | a);

	crc_init();
	bool ok = fwrite(signature, 1, 8, f) == 8 && write_chunk(f, "IHDR", ihdr, 13) &&
		  write_chunk(f, "IDAT", z, (uint32_t)z_len) && write_chunk(f, "IEND", NULL, 0);
	free(z);
	return ok;
}

bool image_write_rgb(const char *path, const uint8_t *rgb, int width, int height)
{
	FILE *f = fopen(path, "wb");
	if (!f)
		return false;
	size_t len = strlen(path);
	bool ppm = len >= 4 && strcmp(path + len - 4, ".ppm") == 0;
	bool ok;
	if (ppm) {
		size_t n = (size_t)width * (size_t)height * 3;
		ok = fprintf(f, "P6\n%d %d\n255\n", width, height) > 0 && fwrite(rgb, 1, n, f) == n;
	} else {
		ok = write_png(f, rgb, width, height);
	}
	return fclose(f) == 0 && ok;
}
