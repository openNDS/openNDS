<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS: the enrolment script routers talk to (no login).
 * POST, form encoded: enrol, gatewayhash, payload[, authmac].
 * Replies: one line of plain text (design note section 7).
 */
define('OPENNDS_FAS_PRIVATE', rtrim((string)require __DIR__ . '/config.php', '/'));
require OPENNDS_FAS_PRIVATE . '/lib/bootstrap.php';

fas_enrol_serve();
