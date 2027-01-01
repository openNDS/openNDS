/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file imgcheck.c
    @brief Checks for the brand pictures: format, size and embedded markup
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "imgcheck.h"

/* Text that must not be found in the text a picture carries */
static const char *const BAD_MARKERS[] = {
	"<script",
	"<svg",
	"<iframe",
	"<html",
	"javascript:",
	NULL
};

static int reject(struct imgcheck_result *result, const char *format, ...)
{
	va_list args;

	va_start(args, format);
	vsnprintf(result->reason, sizeof(result->reason), format, args);
	va_end(args);
	return -1;
}

static unsigned long be16(const unsigned char *p)
{
	return ((unsigned long)p[0] << 8) | p[1];
}

static unsigned long be32(const unsigned char *p)
{
	return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) | ((unsigned long)p[2] << 8) | p[3];
}

static unsigned long le16(const unsigned char *p)
{
	return ((unsigned long)p[1] << 8) | p[0];
}

static unsigned long le24(const unsigned char *p)
{
	return ((unsigned long)p[2] << 16) | ((unsigned long)p[1] << 8) | p[0];
}

static unsigned long le32(const unsigned char *p)
{
	return ((unsigned long)p[3] << 24) | ((unsigned long)p[2] << 16) | ((unsigned long)p[1] << 8) | p[0];
}

/* 1 if one of the BAD_MARKERS is in data (any case), otherwise 0 */
static int has_bad_marker(const unsigned char *data, size_t len)
{
	size_t i;
	size_t j;
	size_t marker_len;
	int m;

	for (m = 0; BAD_MARKERS[m] != NULL; m++) {
		marker_len = strlen(BAD_MARKERS[m]);

		if (marker_len > len) {
			continue;
		}

		for (i = 0; i + marker_len <= len; i++) {
			for (j = 0; j < marker_len; j++) {
				if (tolower(data[i + j]) != BAD_MARKERS[m][j]) {
					break;
				}
			}

			if (j == marker_len) {
				return 1;
			}
		}
	}

	return 0;
}

/* 1 if the file starts (after white space) like markup: '<' then a letter, '!', '?' or '/' */
static int starts_like_markup(const unsigned char *data, size_t len)
{
	size_t i = 0;

	while (i < len && (data[i] == ' ' || data[i] == '\t' || data[i] == '\r' || data[i] == '\n')) {
		i++;
	}

	if (i + 1 >= len || data[i] != '<') {
		return 0;
	}

	if (isalpha(data[i + 1]) || data[i + 1] == '!' || data[i + 1] == '?' || data[i + 1] == '/') {
		return 1;
	}

	return 0;
}

static int check_png(const unsigned char *data, size_t len, struct imgcheck_result *result)
{
	size_t pos = 8;
	unsigned long chunk_len;
	const unsigned char *type;
	const unsigned char *body;
	int seen_end = 0;

	if (len < 33 || be32(data + 8) != 13 || memcmp(data + 12, "IHDR", 4) != 0) {
		return reject(result, "PNG has no IHDR header");
	}

	result->width = be32(data + 16);
	result->height = be32(data + 20);

	while (pos + 12 <= len) {
		chunk_len = be32(data + pos);
		type = data + pos + 4;
		body = data + pos + 8;

		if (chunk_len > len - pos - 12) {
			return reject(result, "PNG chunk runs past the end of the file");
		}

		if (memcmp(type, "tEXt", 4) == 0 || memcmp(type, "zTXt", 4) == 0 || memcmp(type, "iTXt", 4) == 0) {
			if (has_bad_marker(body, chunk_len)) {
				return reject(result, "PNG text has script or markup in it");
			}
		}

		if (memcmp(type, "acTL", 4) == 0 && chunk_len >= 4) {
			result->frames = be32(body);
		}

		pos += 12 + chunk_len;

		if (memcmp(type, "IEND", 4) == 0) {
			seen_end = 1;
			break;
		}
	}

	if (!seen_end) {
		return reject(result, "PNG is cut short (no IEND)");
	}

	return 0;
}

/* SOFn markers, which carry the size: C0 to CF, but not C4 (DHT), C8 (JPG) or CC (DAC) */
static int jpeg_is_sof(unsigned char marker)
{
	if (marker < 0xc0 || marker > 0xcf) {
		return 0;
	}

	if (marker == 0xc4 || marker == 0xc8 || marker == 0xcc) {
		return 0;
	}

	return 1;
}

static int check_jpeg(const unsigned char *data, size_t len, struct imgcheck_result *result)
{
	size_t pos = 2;
	unsigned char marker;
	unsigned long seg_len;
	const unsigned char *body;

	while (pos < len) {
		if (data[pos] != 0xff) {
			return reject(result, "JPEG segment does not start with a marker");
		}

		while (pos < len && data[pos] == 0xff) {
			pos++;
		}

		if (pos >= len) {
			break;
		}

		marker = data[pos];
		pos++;

		if (marker == 0xd9) {
			break;
		}

		if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7)) {
			continue;
		}

		if (pos + 2 > len) {
			return reject(result, "JPEG is cut short");
		}

		seg_len = be16(data + pos);

		if (seg_len < 2 || seg_len > len - pos) {
			return reject(result, "JPEG segment runs past the end of the file");
		}

		body = data + pos + 2;

		if (marker == 0xfe || (marker >= 0xe0 && marker <= 0xef)) {
			if (has_bad_marker(body, seg_len - 2)) {
				return reject(result, "JPEG comment or metadata has script or markup in it");
			}
		}

		if (jpeg_is_sof(marker) && result->width == 0) {
			if (seg_len < 7) {
				return reject(result, "JPEG frame header is too short");
			}

			result->height = be16(body + 1);
			result->width = be16(body + 3);
		}

		pos += seg_len;

		/* The picture data follows the start of scan: the headers are done */
		if (marker == 0xda) {
			break;
		}
	}

	if (result->width == 0 || result->height == 0) {
		return reject(result, "JPEG has no frame header with the size");
	}

	return 0;
}

/* Skip GIF sub-blocks from *pos; with scan set, search their data for markers. -1 if cut short or bad */
static int gif_sub_blocks(const unsigned char *data, size_t len, size_t *pos, int scan)
{
	size_t block_len;

	while (*pos < len) {
		block_len = data[*pos];
		*pos += 1;

		if (block_len == 0) {
			return 0;
		}

		if (block_len > len - *pos) {
			return -1;
		}

		if (scan && has_bad_marker(data + *pos, block_len)) {
			return -2;
		}

		*pos += block_len;
	}

	return -1;
}

static int check_gif(const unsigned char *data, size_t len, struct imgcheck_result *result)
{
	size_t pos = 13;
	unsigned char packed;
	unsigned char label;
	int rc;

	if (len < 13) {
		return reject(result, "GIF is cut short");
	}

	result->width = le16(data + 6);
	result->height = le16(data + 8);
	result->frames = 0;
	packed = data[10];

	if (packed & 0x80) {
		pos += 3 * (1u << ((packed & 0x07) + 1));
	}

	while (pos < len) {
		if (data[pos] == 0x3b) {
			return 0;
		}

		if (data[pos] == 0x21) {
			if (pos + 2 > len) {
				break;
			}

			label = data[pos + 1];
			pos += 2;
			rc = gif_sub_blocks(data, len, &pos, label == 0xfe || label == 0xff);

			if (rc == -2) {
				return reject(result, "GIF comment or extension has script or markup in it");
			}

			if (rc < 0) {
				break;
			}

			continue;
		}

		if (data[pos] == 0x2c) {
			if (pos + 10 > len) {
				break;
			}

			result->frames++;

			if (result->frames > IMGCHECK_MAX_FRAMES) {
				return reject(result, "GIF has more than %d frames", IMGCHECK_MAX_FRAMES);
			}

			packed = data[pos + 9];
			pos += 10;

			if (packed & 0x80) {
				pos += 3 * (1u << ((packed & 0x07) + 1));
			}

			/* The LZW code size, then the picture data */
			pos++;

			if (pos > len || gif_sub_blocks(data, len, &pos, 0) < 0) {
				break;
			}

			continue;
		}

		return reject(result, "GIF has an unknown block");
	}

	return reject(result, "GIF is cut short (no trailer)");
}

static int check_webp(const unsigned char *data, size_t len, struct imgcheck_result *result)
{
	size_t pos = 12;
	unsigned long chunk_len;
	unsigned long riff_len;
	const unsigned char *type;
	const unsigned char *body;
	unsigned long bits;
	int first = 1;
	int animated = 0;
	unsigned long anmf = 0;

	riff_len = le32(data + 4);

	if (riff_len + 8 < len) {
		len = riff_len + 8;
	}

	while (pos + 8 <= len) {
		type = data + pos;
		chunk_len = le32(data + pos + 4);
		body = data + pos + 8;

		if (chunk_len > len - pos - 8) {
			return reject(result, "WebP chunk runs past the end of the file");
		}

		if (first) {
			first = 0;

			if (memcmp(type, "VP8 ", 4) == 0) {
				if (chunk_len < 10 || body[3] != 0x9d || body[4] != 0x01 || body[5] != 0x2a) {
					return reject(result, "WebP VP8 header is bad");
				}

				result->width = le16(body + 6) & 0x3fff;
				result->height = le16(body + 8) & 0x3fff;
			} else if (memcmp(type, "VP8L", 4) == 0) {
				if (chunk_len < 5 || body[0] != 0x2f) {
					return reject(result, "WebP VP8L header is bad");
				}

				bits = le32(body + 1);
				result->width = (bits & 0x3fff) + 1;
				result->height = ((bits >> 14) & 0x3fff) + 1;
			} else if (memcmp(type, "VP8X", 4) == 0) {
				if (chunk_len < 10) {
					return reject(result, "WebP VP8X header is bad");
				}

				animated = (body[0] & 0x02) != 0;
				result->width = le24(body + 4) + 1;
				result->height = le24(body + 7) + 1;
			} else {
				return reject(result, "WebP has no VP8, VP8L or VP8X header");
			}
		}

		if (memcmp(type, "ANMF", 4) == 0) {
			anmf++;

			if (anmf > IMGCHECK_MAX_FRAMES) {
				return reject(result, "WebP has more than %d frames", IMGCHECK_MAX_FRAMES);
			}
		}

		if (memcmp(type, "EXIF", 4) == 0 || memcmp(type, "XMP ", 4) == 0) {
			if (has_bad_marker(body, chunk_len)) {
				return reject(result, "WebP metadata has script or markup in it");
			}
		}

		pos += 8 + chunk_len + (chunk_len & 1);
	}

	if (first) {
		return reject(result, "WebP has no picture");
	}

	if (animated) {
		result->frames = anmf;
	}

	return 0;
}

int imgcheck_buffer(const unsigned char *data, size_t len, struct imgcheck_result *result)
{
	static const unsigned char png_magic[8] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
	unsigned long longer;
	unsigned long shorter;
	int rc;

	memset(result, 0, sizeof(*result));
	result->frames = 1;

	if (data == NULL || len == 0) {
		return reject(result, "the file is empty");
	}

	if (len > IMGCHECK_MAX_BYTES) {
		return reject(result, "the file is larger than %d bytes", IMGCHECK_MAX_BYTES);
	}

	if (starts_like_markup(data, len)) {
		return reject(result, "the file is markup (SVG or HTML), not a picture");
	}

	if (len >= 8 && memcmp(data, png_magic, 8) == 0) {
		result->format = IMGCHECK_PNG;
		rc = check_png(data, len, result);
	} else if (len >= 3 && data[0] == 0xff && data[1] == 0xd8 && data[2] == 0xff) {
		result->format = IMGCHECK_JPEG;
		rc = check_jpeg(data, len, result);
	} else if (len >= 6 && (memcmp(data, "GIF87a", 6) == 0 || memcmp(data, "GIF89a", 6) == 0)) {
		result->format = IMGCHECK_GIF;
		rc = check_gif(data, len, result);
	} else if (len >= 12 && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WEBP", 4) == 0) {
		result->format = IMGCHECK_WEBP;
		rc = check_webp(data, len, result);
	} else {
		return reject(result, "not a PNG, JPEG, GIF or WebP picture");
	}

	if (rc != 0) {
		return rc;
	}

	if (result->frames > IMGCHECK_MAX_FRAMES) {
		return reject(result, "more than %d frames", IMGCHECK_MAX_FRAMES);
	}

	if (result->width < IMGCHECK_MIN_SIDE || result->height < IMGCHECK_MIN_SIDE) {
		return reject(result, "%lux%lu is smaller than %d pixels a side", result->width, result->height, IMGCHECK_MIN_SIDE);
	}

	if (result->width > IMGCHECK_MAX_SIDE || result->height > IMGCHECK_MAX_SIDE) {
		return reject(result, "%lux%lu is larger than %d pixels a side", result->width, result->height, IMGCHECK_MAX_SIDE);
	}

	if (result->width * result->height > IMGCHECK_MAX_PIXELS) {
		return reject(result, "%lux%lu is more than %lu pixels", result->width, result->height, IMGCHECK_MAX_PIXELS);
	}

	longer = result->width;
	shorter = result->height;

	if (shorter > longer) {
		longer = result->height;
		shorter = result->width;
	}

	if (longer > shorter * IMGCHECK_MAX_ASPECT) {
		return reject(result, "%lux%lu is wider or taller than %d to 1", result->width, result->height, IMGCHECK_MAX_ASPECT);
	}

	return 0;
}

int imgcheck_file(const char *path, struct imgcheck_result *result)
{
	struct stat st;
	unsigned char *data;
	size_t done = 0;
	ssize_t got;
	int fd;
	int rc;

	memset(result, 0, sizeof(*result));

	fd = open(path, O_RDONLY | O_CLOEXEC);

	if (fd < 0) {
		return reject(result, "cannot open the file: %s", strerror(errno));
	}

	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		return reject(result, "not a regular file");
	}

	if (st.st_size == 0) {
		close(fd);
		return reject(result, "the file is empty");
	}

	if (st.st_size > IMGCHECK_MAX_BYTES) {
		close(fd);
		return reject(result, "the file is larger than %d bytes", IMGCHECK_MAX_BYTES);
	}

	data = malloc((size_t)st.st_size);

	if (data == NULL) {
		close(fd);
		return reject(result, "out of memory");
	}

	while (done < (size_t)st.st_size) {
		got = read(fd, data + done, (size_t)st.st_size - done);

		if (got < 0 && errno == EINTR) {
			continue;
		}

		if (got <= 0) {
			break;
		}

		done += (size_t)got;
	}

	close(fd);
	rc = imgcheck_buffer(data, done, result);
	free(data);
	return rc;
}

const char *imgcheck_extension(int format)
{
	switch (format) {
	case IMGCHECK_PNG:
		return "png";
	case IMGCHECK_JPEG:
		return "jpg";
	case IMGCHECK_GIF:
		return "gif";
	case IMGCHECK_WEBP:
		return "webp";
	default:
		return NULL;
	}
}
