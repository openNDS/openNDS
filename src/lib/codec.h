/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file codec.h
    @brief URL and HTML entity encoding, base64 and string padding
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    The codec_legacy_* functions give exactly the output of the
    libopennds.sh functions of the same name (urlencode, urldecode,
    htmlentityencode and htmlentitydecode), including their quirks, because
    existing themespecs and FAS scripts depend on it. They only encode some
    characters. New code (the v12 FAS API) uses the RFC 3986 functions.

    All functions write a NUL terminated string to out and return 0, or -1
    if the result does not fit in out_size bytes.
*/

#ifndef _NDS_CODEC_H_
#define _NDS_CODEC_H_

#include <stddef.h>

/** @brief libopennds.sh urlencode: % whitespace " > < ' ` and $ */
int codec_legacy_urlencode(const char *src, char *out, size_t out_size);

/** @brief libopennds.sh urldecode: the reverse of urlencode, in the same order as the script */
int codec_legacy_urldecode(const char *src, char *out, size_t out_size);

/** @brief libopennds.sh htmlentityencode: the injection guard for themespec pages */
int codec_legacy_htmlentityencode(const char *src, char *out, size_t out_size);

/** @brief libopennds.sh htmlentitydecode */
int codec_legacy_htmlentitydecode(const char *src, char *out, size_t out_size);

/** @brief RFC 3986 percent encoding: everything except A-Z a-z 0-9 - . _ ~ */
int codec_url_encode(const char *src, char *out, size_t out_size);

/** @brief RFC 3986 percent decoding. Invalid % sequences are copied unchanged. */
int codec_url_decode(const char *src, char *out, size_t out_size);

/** @brief Standard base64 (RFC 4648) of len bytes, with = padding */
int codec_b64encode(const unsigned char *src, size_t len, char *out, size_t out_size);

/** @brief base64 decoding as ndsctl b64decode does it: characters outside the alphabet are skipped.
 *
 * out_len, if not NULL, receives the number of decoded bytes.
 */
int codec_b64decode(const char *src, unsigned char *out, size_t out_size, size_t *out_len);

/** @brief libopennds.sh pad_string: pad str to the length of pad with the rest of pad.
 *
 * hand is "left" or "right". For example left, "00000000", "1a2b" gives "00001a2b".
 * A str as long as pad, or longer, is returned unchanged.
 */
int codec_pad_string(const char *hand, const char *pad, const char *str, char *out, size_t out_size);

/** @brief Is str a custom name/value pair: a name, sep, and a value, both not empty?
 *
 * As the v11 awk check (awk -F sep 'NF>1 && $1!="" && $2!=""'): the text
 * before the first sep and the text between it and the next sep (or the
 * end) must not be empty. Returns 1 if so, 0 if not.
 */
int codec_pair_ok(const char *str, const char *sep);

#endif /* _NDS_CODEC_H_ */
