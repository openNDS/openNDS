/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file imgcheck.h
    @brief Checks for the brand pictures: format, size and embedded markup
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    A brand picture (brand_logo, brand_banner, brand_background_image) is
    used only if it passes these checks. They are made on a local file
    under the web root, and on a picture downloaded by prefetch_resources.

    The format is found from the first bytes of the file (the "magic
    bytes"), never from the file name or a Content-Type. Only PNG, JPEG,
    GIF and WebP are allowed. SVG, HTML and anything else are rejected.

    The width and height are read from the picture's own headers. Nothing
    is decoded, so a picture cannot use up the router's memory.

    Text that a picture carries (PNG text chunks, JPEG comments and APPn
    segments, GIF comment and application extensions, WebP EXIF and XMP
    chunks) is searched for <script, <svg, <iframe, <html and javascript:.
    Compressed text (PNG zTXt, compressed iTXt) is searched as it is, not
    decompressed.
*/

#ifndef _NDS_IMGCHECK_H_
#define _NDS_IMGCHECK_H_

#include <stddef.h>

/** @brief The largest brand picture, in bytes */
#define IMGCHECK_MAX_BYTES (1024 * 1024)

/** @brief The most that all downloaded brand pictures together may use, in bytes */
#define IMGCHECK_CACHE_MAX_BYTES (3 * 1024 * 1024)

/** @brief The smallest width or height, in pixels */
#define IMGCHECK_MIN_SIDE 16

/** @brief The largest width or height, in pixels */
#define IMGCHECK_MAX_SIDE 4096

/** @brief The most pixels (width times height): 8 megapixels */
#define IMGCHECK_MAX_PIXELS 8000000UL

/** @brief The longer side may be at most this many times the shorter side */
#define IMGCHECK_MAX_ASPECT 6

/** @brief The most frames in an animated picture */
#define IMGCHECK_MAX_FRAMES 100

#define IMGCHECK_UNKNOWN 0
#define IMGCHECK_PNG 1
#define IMGCHECK_JPEG 2
#define IMGCHECK_GIF 3
#define IMGCHECK_WEBP 4

/** @brief What the checks found */
struct imgcheck_result {
	int format;			/**< IMGCHECK_PNG, ... or IMGCHECK_UNKNOWN */
	unsigned long width;		/**< in pixels, or 0 if not found */
	unsigned long height;		/**< in pixels, or 0 if not found */
	unsigned long frames;		/**< 1 for a still picture */
	char reason[96];		/**< why the picture was rejected, or "" */
};

/** @brief Check a picture in memory
 *  @return 0 if it passes, -1 if not (result->reason says why)
 */
int imgcheck_buffer(const unsigned char *data, size_t len, struct imgcheck_result *result);

/** @brief Check a picture file
 *  @return 0 if it passes, -1 if not (result->reason says why)
 */
int imgcheck_file(const char *path, struct imgcheck_result *result);

/** @brief The file extension for a format: "png", "jpg", "gif", "webp", or NULL */
const char *imgcheck_extension(int format);

#endif /* _NDS_IMGCHECK_H_ */
