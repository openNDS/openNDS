/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file remotes.h
    @brief Remote images and files for themespecs and status page scripts
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    The C version of download_resources.sh and the libopennds.sh
    get_image_file and get_data_file downloads.

    fas_custom_images_list and fas_custom_files_list entries look like
    "logo_png=https://example.com/logo.png". The name before '=' gives the
    file name: the last '_' becomes '.', so logo_png is saved as logo.png.
    Images go to <tmpfs>/ndsremote (linked from <webroot>/ndsremote),
    files to <tmpfs>/ndsdata.
*/

#ifndef _NDS_REMOTES_H_
#define _NDS_REMOTES_H_

#include <stddef.h>

/** @brief The largest file downloaded (they are kept in RAM, in the tmpfs) */
#define REMOTES_MAX_BYTES (2 * 1024 * 1024)

/** @brief How long one download may take, in milliseconds */
#define REMOTES_TIMEOUT_MS 15000

#define REMOTES_UNSUPPORTED 0
#define REMOTES_HTTP 1
#define REMOTES_LOCAL 2

/**
 * @brief Split one list entry into the file name and the source
 *
 * The name must be letters, digits and '-', then '_' and an extension of
 * letters and digits (for example logo_png or advert-1_htm). Returns 0,
 * or -1 if the entry is not valid.
 */
int remotes_parse(const char *entry, char *file, size_t file_size, char *url, size_t url_size);

/**
 * @brief How a source is fetched
 *
 * REMOTES_HTTP for http:// and https:// addresses, REMOTES_LOCAL for
 * file:///<absolute path> (copied), REMOTES_UNSUPPORTED for anything else.
 */
int remotes_scheme(const char *url);

#endif /* _NDS_REMOTES_H_ */
