<?php if (!defined('OPENNDS_FAS')) { http_response_code(404); exit; }
/* openNDS v12 FAS admin users.
 *
 * 1. Copy this file to credentials.php in the same folder (the private
 *    folder, next to config.php) and edit it on your computer.
 * 2. For each admin: a user name (2 to 32 characters: a-z, 0-9, . - _),
 *    an email address (REQUIRED: every login needs a code sent to it),
 *    and EITHER
 *      'password' => 'a password of 12 characters or more',
 *    OR
 *      'password_hash' => '$argon2id$...',
 *    Use single quotes. A plain password is replaced by its hash, and
 *    removed from this file, the first time the admin page is opened.
 *    If PHP cannot rewrite this file, logins are refused until you put
 *    the hash in yourself: make it with the form on the admin page (only
 *    there until setup is complete) or, with a shell:
 *      php -r 'echo password_hash($argv[1], PASSWORD_DEFAULT), "\n";' 'your password'
 * 3. Upload credentials.php by SFTP and open the admin page. Then delete
 *    your local copy if it still holds the plain password.
 *
 * Keep the first line exactly as it is: it stops this file being read
 * over the web. The values below are samples and are refused as they are.
 * To remove an admin, delete their entry; their session ends at their
 * next page.
 */
return [
	[
		'username' => 'yourname',
		'email' => 'you@example.org',
		'password' => 'change this to a long password of your own',
	],
	// A second admin, with a hash instead of a password:
	// [
	// 	'username' => 'portia',
	// 	'email' => 'portia@your-domain.example',
	// 	'password_hash' => '$argon2id$v=19$m=65536,t=4,p=1$...',
	// ],
];
