/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_brand.c
    @brief Host tests for src/lib/imgcheck.c and src/lib/brand.c
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "test_common.h"
#include "lib/imgcheck.h"
#include "lib/brand.h"

static unsigned char buf[2 * 1024 * 1024];

static size_t put_be32(unsigned char *p, unsigned long v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
	return 4;
}

static size_t put_le32(unsigned char *p, unsigned long v)
{
	p[0] = (unsigned char)v;
	p[1] = (unsigned char)(v >> 8);
	p[2] = (unsigned char)(v >> 16);
	p[3] = (unsigned char)(v >> 24);
	return 4;
}

/* A PNG chunk: length, type, data and a CRC (not checked, so 0) */
static size_t png_chunk(unsigned char *p, const char *type, const void *data, size_t len)
{
	size_t n = 0;

	n += put_be32(p + n, (unsigned long)len);
	memcpy(p + n, type, 4);
	n += 4;

	if (len > 0) {
		memcpy(p + n, data, len);
	}

	n += len;
	n += put_be32(p + n, 0);
	return n;
}

/* A PNG of width x height, with an optional text chunk and an optional acTL frame count */
static size_t make_png(unsigned long width, unsigned long height, const char *text, unsigned long frames, int with_end)
{
	static const unsigned char magic[8] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
	unsigned char ihdr[13] = {0};
	unsigned char actl[8] = {0};
	unsigned char idat[4] = { 1, 2, 3, 4 };
	size_t n = 0;

	memcpy(buf, magic, 8);
	n = 8;
	put_be32(ihdr, width);
	put_be32(ihdr + 4, height);
	ihdr[8] = 8;
	ihdr[9] = 6;
	n += png_chunk(buf + n, "IHDR", ihdr, sizeof(ihdr));

	if (frames > 0) {
		put_be32(actl, frames);
		n += png_chunk(buf + n, "acTL", actl, sizeof(actl));
	}

	if (text != NULL) {
		n += png_chunk(buf + n, "tEXt", text, strlen(text));
	}

	n += png_chunk(buf + n, "IDAT", idat, sizeof(idat));

	if (with_end) {
		n += png_chunk(buf + n, "IEND", NULL, 0);
	}

	return n;
}

/* A JPEG with an optional comment and a SOF0 of width x height */
static size_t make_jpeg(unsigned long width, unsigned long height, const char *comment)
{
	size_t n = 0;
	size_t len;

	buf[n++] = 0xff;
	buf[n++] = 0xd8;
	buf[n++] = 0xff;
	buf[n++] = 0xe0;
	buf[n++] = 0;
	buf[n++] = 16;
	memcpy(buf + n, "JFIF\0\1\1\0\0\1\0\1\0\0", 14);
	n += 14;

	if (comment != NULL) {
		len = strlen(comment) + 2;
		buf[n++] = 0xff;
		buf[n++] = 0xfe;
		buf[n++] = (unsigned char)(len >> 8);
		buf[n++] = (unsigned char)len;
		memcpy(buf + n, comment, len - 2);
		n += len - 2;
	}

	buf[n++] = 0xff;
	buf[n++] = 0xc0;
	buf[n++] = 0;
	buf[n++] = 11;
	buf[n++] = 8;
	buf[n++] = (unsigned char)(height >> 8);
	buf[n++] = (unsigned char)height;
	buf[n++] = (unsigned char)(width >> 8);
	buf[n++] = (unsigned char)width;
	buf[n++] = 1;
	buf[n++] = 1;
	buf[n++] = 0x11;
	buf[n++] = 0;
	buf[n++] = 0xff;
	buf[n++] = 0xda;
	buf[n++] = 0;
	buf[n++] = 8;
	memset(buf + n, 0, 6);
	n += 6;
	buf[n++] = 0x12;
	buf[n++] = 0x34;
	buf[n++] = 0xff;
	buf[n++] = 0xd9;
	return n;
}

/* A GIF of width x height with frames image blocks and an optional comment */
static size_t make_gif(unsigned long width, unsigned long height, int frames, const char *comment, int with_trailer)
{
	size_t n = 0;
	size_t len;
	int i;

	memcpy(buf, "GIF89a", 6);
	n = 6;
	buf[n++] = (unsigned char)width;
	buf[n++] = (unsigned char)(width >> 8);
	buf[n++] = (unsigned char)height;
	buf[n++] = (unsigned char)(height >> 8);
	buf[n++] = 0x80;
	buf[n++] = 0;
	buf[n++] = 0;
	memset(buf + n, 0, 6);
	n += 6;

	if (comment != NULL) {
		len = strlen(comment);
		buf[n++] = 0x21;
		buf[n++] = 0xfe;
		buf[n++] = (unsigned char)len;
		memcpy(buf + n, comment, len);
		n += len;
		buf[n++] = 0;
	}

	for (i = 0; i < frames; i++) {
		buf[n++] = 0x2c;
		memset(buf + n, 0, 8);
		n += 8;
		buf[n++] = 0;
		buf[n++] = 2;
		buf[n++] = 2;
		buf[n++] = 0x4c;
		buf[n++] = 0x01;
		buf[n++] = 0;
	}

	if (with_trailer) {
		buf[n++] = 0x3b;
	}

	return n;
}

/* A WebP: VP8L still, or VP8X with frames ANMF chunks */
static size_t make_webp(unsigned long width, unsigned long height, int frames, const char *xmp)
{
	size_t n = 12;
	unsigned long bits;
	size_t len;
	int i;

	memcpy(buf, "RIFF", 4);
	memcpy(buf + 8, "WEBP", 4);

	if (frames == 0) {
		memcpy(buf + n, "VP8L", 4);
		n += 4;
		n += put_le32(buf + n, 6);
		buf[n++] = 0x2f;
		bits = (width - 1) | ((height - 1) << 14);
		n += put_le32(buf + n, bits);
		buf[n++] = 0;
	} else {
		memcpy(buf + n, "VP8X", 4);
		n += 4;
		n += put_le32(buf + n, 10);
		buf[n++] = 0x02;
		buf[n++] = 0;
		buf[n++] = 0;
		buf[n++] = 0;
		buf[n++] = (unsigned char)(width - 1);
		buf[n++] = (unsigned char)((width - 1) >> 8);
		buf[n++] = (unsigned char)((width - 1) >> 16);
		buf[n++] = (unsigned char)(height - 1);
		buf[n++] = (unsigned char)((height - 1) >> 8);
		buf[n++] = (unsigned char)((height - 1) >> 16);

		for (i = 0; i < frames; i++) {
			memcpy(buf + n, "ANMF", 4);
			n += 4;
			n += put_le32(buf + n, 2);
			buf[n++] = 0;
			buf[n++] = 0;
		}
	}

	if (xmp != NULL) {
		len = strlen(xmp);
		memcpy(buf + n, "XMP ", 4);
		n += 4;
		n += put_le32(buf + n, (unsigned long)len);
		memcpy(buf + n, xmp, len);
		n += len;

		if (len & 1) {
			buf[n++] = 0;
		}
	}

	put_le32(buf + 4, (unsigned long)(n - 8));
	return n;
}

static int passes(size_t len)
{
	struct imgcheck_result r;

	return imgcheck_buffer(buf, len, &r) == 0;
}

static void test_imgcheck(void)
{
	struct imgcheck_result r;
	const char *svg = "<?xml version=\"1.0\"?><svg xmlns=\"http://www.w3.org/2000/svg\"></svg>";
	const char *html = "  <html><script>alert(1)</script></html>";
	size_t len;

	len = make_png(200, 100, NULL, 0, 1);
	check(imgcheck_buffer(buf, len, &r) == 0 && r.format == IMGCHECK_PNG && r.width == 200 && r.height == 100, "png: 200x100 passes");
	check(strcmp(imgcheck_extension(r.format), "png") == 0, "png: extension");
	check(!passes(make_png(200, 100, NULL, 0, 0)), "png: no IEND refused");
	check(!passes(make_png(15, 100, NULL, 0, 1)), "png: 15 pixels wide refused");
	check(passes(make_png(16, 16, NULL, 0, 1)), "png: 16x16 passes");
	check(passes(make_png(4096, 1953, NULL, 0, 1)), "png: 4096x1953 passes (8 megapixels or less)");
	check(!passes(make_png(4097, 1000, NULL, 0, 1)), "png: 4097 pixels wide refused");
	check(!passes(make_png(4000, 2001, NULL, 0, 1)), "png: more than 8 megapixels refused");
	check(passes(make_png(600, 100, NULL, 0, 1)), "png: 6 to 1 passes");
	check(!passes(make_png(601, 100, NULL, 0, 1)), "png: wider than 6 to 1 refused");
	check(!passes(make_png(100, 601, NULL, 0, 1)), "png: taller than 1 to 6 refused");
	check(passes(make_png(200, 100, "Comment\0A logo", 0, 1)), "png: plain text chunk passes");
	check(!passes(make_png(200, 100, "Comment <SCRIPT>alert(1)</script>", 0, 1)), "png: <script in a text chunk refused (any case)");
	check(!passes(make_png(200, 100, "x javascript:alert(1)", 0, 1)), "png: javascript: in a text chunk refused");
	check(!passes(make_png(200, 100, "x <svg onload=y>", 0, 1)), "png: <svg in a text chunk refused");
	check(passes(make_png(200, 100, NULL, 100, 1)), "png: 100 animation frames pass");
	check(!passes(make_png(200, 100, NULL, 101, 1)), "png: 101 animation frames refused");
	len = make_png(200, 100, NULL, 0, 1);
	put_be32(buf + 33, 0x7fffffff);
	check(!passes(len), "png: a chunk running past the end refused");

	len = make_jpeg(640, 480, NULL);
	check(imgcheck_buffer(buf, len, &r) == 0 && r.format == IMGCHECK_JPEG && r.width == 640 && r.height == 480, "jpeg: 640x480 passes");
	check(passes(make_jpeg(640, 480, "Made with a camera")), "jpeg: a plain comment passes");
	check(!passes(make_jpeg(640, 480, "<iframe src=x>")), "jpeg: <iframe in a comment refused");
	check(!passes(make_jpeg(5000, 480, NULL)), "jpeg: too wide refused");
	check(!passes(make_jpeg(640, 10, NULL)), "jpeg: too short refused");

	len = make_gif(100, 50, 1, NULL, 1);
	check(imgcheck_buffer(buf, len, &r) == 0 && r.format == IMGCHECK_GIF && r.width == 100 && r.height == 50 && r.frames == 1, "gif: 100x50 passes");
	check(passes(make_gif(100, 50, 100, NULL, 1)), "gif: 100 frames pass");
	check(!passes(make_gif(100, 50, 101, NULL, 1)), "gif: 101 frames refused");
	check(!passes(make_gif(100, 50, 1, "<HTML>", 1)), "gif: <html in a comment refused");
	check(passes(make_gif(100, 50, 1, "hello", 1)), "gif: a plain comment passes");
	check(!passes(make_gif(100, 50, 1, NULL, 0)), "gif: no trailer refused");

	len = make_webp(300, 200, 0, NULL);
	check(imgcheck_buffer(buf, len, &r) == 0 && r.format == IMGCHECK_WEBP && r.width == 300 && r.height == 200, "webp: VP8L 300x200 passes");
	check(strcmp(imgcheck_extension(r.format), "webp") == 0, "webp: extension");
	len = make_webp(300, 200, 3, NULL);
	check(imgcheck_buffer(buf, len, &r) == 0 && r.frames == 3, "webp: VP8X with 3 frames passes");
	check(!passes(make_webp(300, 200, 101, NULL)), "webp: 101 frames refused");
	check(!passes(make_webp(300, 200, 0, "<x:xmpmeta>javascript:void(0)</x:xmpmeta>")), "webp: javascript: in XMP refused");
	check(passes(make_webp(300, 200, 0, "<x:xmpmeta></x:xmpmeta>")), "webp: plain XMP passes");

	memcpy(buf, svg, strlen(svg));
	check(imgcheck_buffer(buf, strlen(svg), &r) != 0 && strstr(r.reason, "markup") != NULL, "svg refused as markup");
	memcpy(buf, html, strlen(html));
	check(imgcheck_buffer(buf, strlen(html), &r) != 0, "html refused");
	memcpy(buf, "BM\0\0\0\0\0\0\0\0", 10);
	check(imgcheck_buffer(buf, 10, &r) != 0 && strstr(r.reason, "not a PNG") != NULL, "bmp refused");
	check(imgcheck_buffer(buf, 0, &r) != 0, "empty refused");

	len = make_png(200, 100, NULL, 0, 1);
	memset(buf + len, 0, IMGCHECK_MAX_BYTES);
	check(!passes(IMGCHECK_MAX_BYTES + 1), "larger than 1MB refused");

	check(imgcheck_file("resources/htdocs/images/logo.png", &r) == 0, "the shipped logo.png passes");
	check(imgcheck_file("resources/htdocs/images/splash.jpg", &r) == 0, "the shipped splash.jpg passes");
	check(imgcheck_file("tests/no-such-file.png", &r) != 0, "a missing file refused");
}

static void test_colours(void)
{
	char out[8];

	check(brand_colour_parse("#1B4F86", out, sizeof(out)) == 0 && strcmp(out, "#1b4f86") == 0, "colour: #rrggbb");
	check(brand_colour_parse("#fA0", out, sizeof(out)) == 0 && strcmp(out, "#ffaa00") == 0, "colour: #rgb expanded");
	check(brand_colour_parse("1b4f86", out, sizeof(out)) != 0, "colour: no # refused");
	check(brand_colour_parse("#1b4f8", out, sizeof(out)) != 0, "colour: 5 digits refused");
	check(brand_colour_parse("#1b4f8g", out, sizeof(out)) != 0, "colour: not hex refused");
	check(brand_colour_parse("red", out, sizeof(out)) != 0, "colour: a name refused");
	check(brand_colour_parse("#fff;}", out, sizeof(out)) != 0, "colour: CSS after it refused");
	check(brand_colour_parse(NULL, out, sizeof(out)) != 0, "colour: NULL refused");

	check(strcmp(brand_text_colour("#ffffff"), "#000000") == 0, "text: black on white");
	check(strcmp(brand_text_colour("#000000"), "#ffffff") == 0, "text: white on black");
	check(strcmp(brand_text_colour("#1b4f86"), "#ffffff") == 0, "text: white on dark blue");
	check(strcmp(brand_text_colour("#ffcc00"), "#000000") == 0, "text: black on yellow");
	check(strcmp(brand_text_colour("#a3226f"), "#ffffff") == 0, "text: white on magenta");
	check(strcmp(brand_text_colour("#2ecc71"), "#000000") == 0, "text: black on a light green");
	check(brand_colour_is_light("#757575") == 0, "luminance: #757575 (0.1779) is dark");
	check(brand_colour_is_light("#767676") == 1, "luminance: #767676 (0.1812) is light");
}

static void test_cut(void)
{
	char out[64];

	check(brand_text_cut("hello", 200, out, sizeof(out)) == 0 && strcmp(out, "hello") == 0, "cut: short text kept");
	check(brand_text_cut("hello", 3, out, sizeof(out)) == 1 && strcmp(out, "hel") == 0, "cut: at 3 characters");
	check(brand_text_cut("caf\xc3\xa9 ok", 4, out, sizeof(out)) == 1 && strcmp(out, "caf\xc3\xa9") == 0, "cut: a two byte character counts once");
	check(brand_text_cut("ab\xe2\x82\xac", 3, out, 5) == 1 && strcmp(out, "ab") == 0, "cut: never splits a character to fit the buffer");
}

static void test_cache(void)
{
	char dir[] = "/tmp/test_brand_XXXXXX";
	char path[256];
	char file[64];
	char reason[96];
	FILE *f;
	size_t len;
	int fresh;

	check(mkdtemp(dir) != NULL, "cache: a test directory");
	check(brand_cached(dir, "logo", "https://x.example/a.png", file, sizeof(file)) == 0, "cache: nothing cached");

	len = make_png(200, 100, NULL, 0, 1);
	snprintf(path, sizeof(path), "%s/logo.png", dir);
	f = fopen(path, "wb");
	fwrite(buf, 1, len, f);
	fclose(f);
	check(brand_cached(dir, "logo", "https://x.example/a.png", file, sizeof(file)) == 0, "cache: no .url, not used");

	snprintf(path, sizeof(path), "%s/logo.url", dir);
	f = fopen(path, "w");
	fprintf(f, "https://x.example/a.png\n");
	fclose(f);
	check(brand_cached(dir, "logo", "https://x.example/a.png", file, sizeof(file)) == 1 && strcmp(file, "logo.png") == 0, "cache: found with a matching .url");
	check(brand_cached(dir, "logo", "https://x.example/b.png", file, sizeof(file)) == 0, "cache: a changed address is not used");
	check(brand_cache_bytes(dir, NULL) == (long long)len, "cache: bytes used");
	check(brand_cache_bytes(dir, "logo") == 0, "cache: bytes used, leaving out the logo");

	snprintf(path, sizeof(path), "%s/logo.png", dir);
	check(brand_picture_check(path, reason, sizeof(reason), &fresh) == 0 && fresh == 1, "check: passes, checked now");
	check(brand_picture_check(path, reason, sizeof(reason), &fresh) == 0 && fresh == 0, "check: remembered the second time");

	brand_cache_remove(dir, "logo");
	check(brand_cached(dir, "logo", "https://x.example/a.png", file, sizeof(file)) == 0, "cache: removed");
	check(brand_picture_check(path, reason, sizeof(reason), &fresh) != 0, "check: a removed file fails");
	rmdir(dir);
}

int main(void)
{
	test_imgcheck();
	test_colours();
	test_cut();
	test_cache();
	return finish("brand");
}
