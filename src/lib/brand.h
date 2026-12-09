/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file brand.h
    @brief Extended branding: colours, the footer text and the brand picture cache
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    brand_colour and brand_background_colour are "#rgb" or "#rrggbb".
    The text on the buttons is black or white, whichever reads better on
    brand_colour (WCAG relative luminance: above 0.179 is light).

    With prefetch_resources set to 1, a brand picture given as an http(s)
    address is downloaded into the RAM cache <tmpfs>/ndsremote/brand/ as
    <name>.<ext> (name is logo, banner or background), with the address it
    came from in <name>.url. A cached picture is used only while its .url
    matches the option.
*/

#ifndef _NDS_BRAND_H_
#define _NDS_BRAND_H_

#include <stddef.h>

/** @brief The cache directory under the tmpfs mountpoint, and its address under the web root */
#define BRAND_CACHE_DIR "ndsremote/brand"

/** @brief The longest brand_footer_text, in characters */
#define BRAND_FOOTER_MAX_CHARS 200

/** @brief Parse "#rgb" or "#rrggbb"
 *  @return 0 and the colour as "#rrggbb" in out (8 bytes or more), or -1
 */
int brand_colour_parse(const char *text, char *out, size_t out_size);

/** @brief 1 if a "#rrggbb" colour is light (relative luminance above 0.179), 0 if dark */
int brand_colour_is_light(const char *rrggbb);

/** @brief The text colour for a background: "#000000" on a light one, "#ffffff" on a dark one */
const char *brand_text_colour(const char *rrggbb);

/** @brief Cut text at max_chars characters, on a UTF-8 character boundary, into out
 *  @return 1 if it was cut, 0 if not
 */
int brand_text_cut(const char *text, size_t max_chars, char *out, size_t out_size);

/** @brief The cached picture for name (logo, banner or background) downloaded from url
 *  @param cache_dir the full cache directory, <tmpfs>/ndsremote/brand
 *  @param file set to "<name>.<ext>" if found
 *  @return 1 if there is a cached picture whose .url matches url, 0 if not
 */
int brand_cached(const char *cache_dir, const char *name, const char *url, char *file, size_t file_size);

/** @brief Remove the cached picture and .url for name */
void brand_cache_remove(const char *cache_dir, const char *name);

/** @brief The bytes used by the cached pictures, leaving out name (or none left out if NULL) */
long long brand_cache_bytes(const char *cache_dir, const char *skip_name);

/** @brief Check a picture file with imgcheck, remembering the answer while its size and time are the same
 *  @param fresh set to 1 if the file was checked now (not remembered), so a warning can be logged once
 *  @return 0 if it passes, -1 if not (reason says why)
 */
int brand_picture_check(const char *path, char *reason, size_t reason_size, int *fresh);

#endif /* _NDS_BRAND_H_ */
