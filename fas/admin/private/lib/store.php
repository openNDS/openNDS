<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS admin: storage.
 *
 * A tiny record store: tables of JSON records by id. Two backends with the
 * same behaviour:
 *   - SQLite through PDO (pdo_sqlite), one table kv(tbl, id, data);
 *   - flat files, one guarded file per record, with flock on a lock file.
 * Every change runs inside fas_tx(), which holds an exclusive lock (flock,
 * or BEGIN IMMEDIATE) so two requests never interleave.
 */

if (!defined('OPENNDS_FAS')) {
	http_response_code(404);
	exit;
}

interface FasStore
{
	public function tx(callable $fn);
	public function get(string $table, string $id): ?array;
	public function put(string $table, string $id, array $rec): void;
	public function del(string $table, string $id): void;
	/** @return array<string,array> */
	public function all(string $table): array;
	public function name(): string;
}

function fas_valid_id(string $table, string $id): void
{
	if (!preg_match('/^[a-z_]{1,32}$/', $table) || !preg_match('/^[A-Za-z0-9_.-]{1,128}$/', $id) || $id[0] === '.') {
		throw new InvalidArgumentException('bad store id');
	}
}

final class FasSqliteStore implements FasStore
{
	private $db;
	private $depth = 0;

	public function __construct(string $file)
	{
		$this->db = new PDO('sqlite:' . $file, null, null, [PDO::ATTR_ERRMODE => PDO::ERRMODE_EXCEPTION]);
		$this->db->exec('PRAGMA busy_timeout = 10000');
		$this->db->exec('CREATE TABLE IF NOT EXISTS kv (tbl TEXT NOT NULL, id TEXT NOT NULL, data TEXT NOT NULL, PRIMARY KEY (tbl, id))');
		@chmod($file, 0600);
	}

	public function name(): string
	{
		return 'sqlite';
	}

	public function tx(callable $fn)
	{
		if ($this->depth > 0) {
			$this->depth++;
			try {
				return $fn($this);
			} finally {
				$this->depth--;
			}
		}
		$this->db->exec('BEGIN IMMEDIATE');
		$this->depth = 1;
		try {
			$r = $fn($this);
			$this->db->exec('COMMIT');
			return $r;
		} catch (Throwable $e) {
			$this->db->exec('ROLLBACK');
			throw $e;
		} finally {
			$this->depth = 0;
		}
	}

	public function get(string $table, string $id): ?array
	{
		fas_valid_id($table, $id);
		$q = $this->db->prepare('SELECT data FROM kv WHERE tbl = ? AND id = ?');
		$q->execute([$table, $id]);
		$s = $q->fetchColumn();

		return $s === false ? null : json_decode($s, true);
	}

	public function put(string $table, string $id, array $rec): void
	{
		fas_valid_id($table, $id);
		$q = $this->db->prepare('INSERT OR REPLACE INTO kv (tbl, id, data) VALUES (?, ?, ?)');
		$q->execute([$table, $id, json_encode($rec, JSON_UNESCAPED_SLASHES | JSON_UNESCAPED_UNICODE | JSON_INVALID_UTF8_SUBSTITUTE)]);
	}

	public function del(string $table, string $id): void
	{
		fas_valid_id($table, $id);
		$this->db->prepare('DELETE FROM kv WHERE tbl = ? AND id = ?')->execute([$table, $id]);
	}

	public function all(string $table): array
	{
		$q = $this->db->prepare('SELECT id, data FROM kv WHERE tbl = ?');
		$q->execute([$table]);
		$out = [];
		foreach ($q->fetchAll(PDO::FETCH_NUM) as $row) {
			$out[$row[0]] = json_decode($row[1], true);
		}

		return $out;
	}
}

final class FasFileStore implements FasStore
{
	private $dir;
	private $lock = null;
	private $depth = 0;

	public function __construct(string $dir)
	{
		$this->dir = $dir;
		if (!fas_private_mkdir($dir)) {
			throw new RuntimeException('data folder not writable');
		}
	}

	public function name(): string
	{
		return 'files';
	}

	private function lock(int $how): void
	{
		$this->lock = fopen($this->dir . '/.lock', 'c');
		if ($this->lock === false || !flock($this->lock, $how)) {
			throw new RuntimeException('cannot lock the data folder');
		}
	}

	private function unlock(): void
	{
		if ($this->lock) {
			flock($this->lock, LOCK_UN);
			fclose($this->lock);
			$this->lock = null;
		}
	}

	public function tx(callable $fn)
	{
		if ($this->depth > 0) {
			$this->depth++;
			try {
				return $fn($this);
			} finally {
				$this->depth--;
			}
		}
		$this->lock(LOCK_EX);
		$this->depth = 1;
		try {
			return $fn($this);
		} finally {
			$this->depth = 0;
			$this->unlock();
		}
	}

	/* Reads outside a transaction take a shared lock. */
	private function read(callable $fn)
	{
		if ($this->depth > 0) {
			return $fn();
		}
		$this->lock(LOCK_SH);
		try {
			return $fn();
		} finally {
			$this->unlock();
		}
	}

	private function path(string $table, string $id): string
	{
		fas_valid_id($table, $id);

		return $this->dir . '/' . $table . '/' . $id . '.php';
	}

	public function get(string $table, string $id): ?array
	{
		$p = $this->path($table, $id);

		return $this->read(function () use ($p) {
			$s = fas_guarded_read($p);
			return $s === null ? null : json_decode($s, true);
		});
	}

	public function put(string $table, string $id, array $rec): void
	{
		$p = $this->path($table, $id);
		$this->tx(function () use ($p, $rec) {
			fas_private_mkdir(dirname($p));
			if (!fas_guarded_write($p, json_encode($rec, JSON_UNESCAPED_SLASHES | JSON_UNESCAPED_UNICODE | JSON_INVALID_UTF8_SUBSTITUTE))) {
				throw new RuntimeException('cannot write the data folder');
			}
		});
	}

	public function del(string $table, string $id): void
	{
		$p = $this->path($table, $id);
		$this->tx(function () use ($p) {
			@unlink($p);
		});
	}

	public function all(string $table): array
	{
		if (!preg_match('/^[a-z_]{1,32}$/', $table)) {
			throw new InvalidArgumentException('bad table');
		}
		$dir = $this->dir . '/' . $table;

		return $this->read(function () use ($dir) {
			$out = [];
			foreach (glob($dir . '/*.php') ?: [] as $f) {
				$id = basename($f, '.php');
				if ($id === 'index') {
					continue;
				}
				$s = fas_guarded_read($f);
				if ($s !== null && ($rec = json_decode($s, true)) !== null) {
					$out[$id] = $rec;
				}
			}
			return $out;
		});
	}
}

function fas_sqlite_available(): bool
{
	return class_exists('PDO') && in_array('sqlite', PDO::getAvailableDrivers(), true);
}

/* Which backend to use. SQLite files cannot carry the PHP guard, so a data
 * folder inside the web root always uses flat files. */
function fas_storage_choice(): string
{
	$want = (string)fas_cfg('storage', 'auto');
	$inside = fas_inside_web_root(fas_data_dir()) !== null;

	if ($want === 'sqlite' && fas_sqlite_available() && !$inside) {
		return 'sqlite';
	}
	if ($want === 'auto' && fas_sqlite_available() && !$inside) {
		return 'sqlite';
	}

	return 'files';
}

function fas_store(): FasStore
{
	static $store = null;

	if ($store === null) {
		$dir = fas_data_dir();
		if (!fas_private_mkdir($dir)) {
			throw new RuntimeException('data folder not writable');
		}
		$store = fas_storage_choice() === 'sqlite'
			? new FasSqliteStore($dir . '/fas.sqlite')
			: new FasFileStore($dir . '/db');
	}

	return $store;
}

function fas_tx(callable $fn)
{
	return fas_store()->tx($fn);
}

/* ---- Rate limits and failure counters (tables rl and fail) ---- */

/* At most $max events per $window seconds for $key. Returns true if allowed. */
function fas_rate_ok(string $key, int $max, int $window): bool
{
	$id = hash('sha256', $key);

	return fas_tx(function (FasStore $s) use ($id, $max, $window) {
		$now = fas_now();
		$r = $s->get('rl', $id) ?? ['t' => []];
		$r['t'] = array_values(array_filter($r['t'], function ($t) use ($now, $window) {
			return $t > $now - $window;
		}));
		if (count($r['t']) >= $max) {
			return false;
		}
		$r['t'][] = $now;
		$r['exp'] = $now + $window;
		$s->put('rl', $id, $r);
		return true;
	});
}
