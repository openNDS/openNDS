<?php
/* Test only: a level 3/4 FAS poll handler using the bridge. */
define('OPENNDS_FAS_PRIVATE', rtrim((string)require __DIR__ . '/config.php', '/'));
require OPENNDS_FAS_PRIVATE . '/lib/fas_bridge.php';
opennds_enrol_dispatch();   // E12: enrolment requests sent to the FAS url
$key = opennds_enrolled_poll_key($_POST);
$ok = hash_equals(hash_hmac('sha256', $_POST['auth_get'] . "\n" . $_POST['gatewayhash'] . "\n" . $_POST['payload'], $key), (string)$_POST['authmac']);
echo $ok ? "* \n" : "bad authmac\n";
