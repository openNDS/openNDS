/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_remotes.c
    @brief Host tests for src/lib/remotes.c
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <string.h>

#include "test_common.h"
#include "lib/remotes.h"

int main(void)
{
	char file[64];
	char url[256];
	char tiny[6];

	check(remotes_parse("logo_png=https://example.com/a.png", file, sizeof(file), url, sizeof(url)) == 0, "parse: an image entry");
	check(strcmp(file, "logo.png") == 0, "parse: the file name");
	check(strcmp(url, "https://example.com/a.png") == 0, "parse: the address");
	check(remotes_parse("advert-1_htm=http://x/y=z", file, sizeof(file), url, sizeof(url)) == 0 && strcmp(file, "advert-1.htm") == 0 && strcmp(url, "http://x/y=z") == 0, "parse: '-' in the name, '=' in the address");
	check(remotes_parse("logo=https://x/", file, sizeof(file), url, sizeof(url)) != 0, "parse: no extension refused");
	check(remotes_parse("_png=https://x/", file, sizeof(file), url, sizeof(url)) != 0, "parse: no name refused");
	check(remotes_parse("logo_=https://x/", file, sizeof(file), url, sizeof(url)) != 0, "parse: empty extension refused");
	check(remotes_parse("a_b_png=https://x/", file, sizeof(file), url, sizeof(url)) != 0, "parse: two '_' refused");
	check(remotes_parse("../x_png=https://x/", file, sizeof(file), url, sizeof(url)) != 0, "parse: a path refused");
	check(remotes_parse("lo$go_png=https://x/", file, sizeof(file), url, sizeof(url)) != 0, "parse: a shell character refused");
	check(remotes_parse("logo_png=", file, sizeof(file), url, sizeof(url)) != 0, "parse: no address refused");
	check(remotes_parse("logo_png", file, sizeof(file), url, sizeof(url)) != 0, "parse: no '=' refused");
	check(remotes_parse("longname_png=https://x/", tiny, sizeof(tiny), url, sizeof(url)) != 0, "parse: a name too long for the buffer refused");

	check(remotes_scheme("http://example.com/") == REMOTES_HTTP, "scheme: http");
	check(remotes_scheme("https://example.com/") == REMOTES_HTTP, "scheme: https");
	check(remotes_scheme("file:///etc/opennds/logo.png") == REMOTES_LOCAL, "scheme: file");
	check(remotes_scheme("file://relative") == REMOTES_UNSUPPORTED, "scheme: a file address without an absolute path refused");
	check(remotes_scheme("ftp://example.com/") == REMOTES_UNSUPPORTED, "scheme: ftp refused");
	check(remotes_scheme("https://") == REMOTES_UNSUPPORTED, "scheme: no host refused");

	return finish("remotes");
}
