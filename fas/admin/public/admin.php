<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS: the admin page (router enrolment).
 * All code and data live in the private folder named in config.php.
 */
define('OPENNDS_FAS_PRIVATE', rtrim((string)require __DIR__ . '/config.php', '/'));
require OPENNDS_FAS_PRIVATE . '/lib/bootstrap.php';
require OPENNDS_FAS_PRIVATE . '/lib/app.php';
fas_admin_main();
