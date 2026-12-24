<?php
require __DIR__ . '/config.php';
date_default_timezone_set(TIMEZONE);

const HAZARDS = ['Clear', 'Water', 'Obstacle', 'Hole or step', 'Fire'];
const DEFAULT_SETTINGS = [
    'obstacle_cm' => 40, 'drop_mm' => 200, 'water_delta' => 600, 'volume' => 25,
    'zone_on' => 0, 'zone_lat' => 0, 'zone_lng' => 0, 'zone_r' => 200, 'version' => 1,
];
const LIMITS = [                       // settings the dashboard may change: [min, max]
    'obstacle_cm' => [10, 200], 'drop_mm' => [50, 1000], 'water_delta' => [100, 3500], 'volume' => [0, 30],
    'zone_on' => [0, 1], 'zone_lat' => [-90, 90], 'zone_lng' => [-180, 180], 'zone_r' => [30, 20000],
];

function db(): PDO {
    static $db;
    if ($db) return $db;
    $dir = __DIR__ . '/data';
    if (!is_dir($dir)) mkdir($dir, 0700, true);
    // The name cannot be guessed, in case the web server ignores .htaccess
    $db = new PDO('sqlite:' . $dir . '/stick-' . substr(hash('sha256', 'db' . DEVICE_KEY), 0, 24) . '.sqlite');
    $db->setAttribute(PDO::ATTR_ERRMODE, PDO::ERRMODE_EXCEPTION);
    $db->setAttribute(PDO::ATTR_DEFAULT_FETCH_MODE, PDO::FETCH_ASSOC);
    $db->exec('PRAGMA busy_timeout=3000; PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL');
    $db->exec('CREATE TABLE IF NOT EXISTS telemetry(
        id INTEGER PRIMARY KEY, t INTEGER, cm REAL, mm INTEGER, fire INTEGER, water INTEGER, hazard INTEGER,
        lat REAL, lng REAL, speed REAL, sats INTEGER, hdop REAL, rssi INTEGER, rtt INTEGER, demo INTEGER)');
    $db->exec('CREATE INDEX IF NOT EXISTS telemetry_t ON telemetry(t)');
    $db->exec('CREATE TABLE IF NOT EXISTS events(
        id INTEGER PRIMARY KEY, uid TEXT UNIQUE, t INTEGER, type TEXT, lat REAL, lng REAL, detail TEXT,
        received INTEGER, notify INTEGER DEFAULT 0, tries INTEGER DEFAULT 0, ack INTEGER)');
    $db->exec('CREATE INDEX IF NOT EXISTS events_t ON events(t)');
    $db->exec('CREATE TABLE IF NOT EXISTS kv(k TEXT PRIMARY KEY, v TEXT)');
    return $db;
}
function q(string $sql, array $p = []): PDOStatement { $s = db()->prepare($sql); $s->execute($p); return $s; }
function kv(string $k, $default = null) {
    $v = q('SELECT v FROM kv WHERE k=?', [$k])->fetchColumn();
    return $v === false ? $default : json_decode($v, true);
}
function kvSet(string $k, $v): void {
    q('INSERT INTO kv(k,v) VALUES(?,?) ON CONFLICT(k) DO UPDATE SET v=excluded.v', [$k, json_encode($v)]);
}
function settings(): array { return array_merge(DEFAULT_SETTINGS, kv('settings', [])); }

function out($data, int $code = 200): never {
    http_response_code($code);
    header('Content-Type: application/json');
    header('Cache-Control: no-store');
    echo json_encode($data);
    exit;
}
function fail(string $msg, int $code = 400): never { out(['error' => $msg], $code); }

function num($v, float $min, float $max): ?float {
    if (!is_int($v) && !is_float($v)) return null;
    return $v >= $min && $v <= $max ? (float)$v : null;
}

function metres(float $a, float $b, float $c, float $d): float {   // haversine
    $x = sin(deg2rad($c - $a) / 2) ** 2 + cos(deg2rad($a)) * cos(deg2rad($c)) * sin(deg2rad($d - $b) / 2) ** 2;
    return 12742000 * asin(min(1, sqrt($x)));
}

/** Stores an event once. $notify = tell the family. Returns false if it was already stored. */
function addEvent(string $uid, int $t, string $type, ?float $lat, ?float $lng, string $detail = '', bool $notify = false): bool {
    $s = q('INSERT OR IGNORE INTO events(uid,t,type,lat,lng,detail,received,notify) VALUES(?,?,?,?,?,?,?,?)',
        [$uid, $t, $type, $lat, $lng, $detail, time(), $notify ? 1 : 0]);
    return $s->rowCount() > 0;
}

/** Sends waiting alerts to Telegram, SOS first. notify: 0 no, 1 waiting, 2 sent, 3 gave up after an hour. */
function sendAlerts(): void {
    if (TELEGRAM_TOKEN === '' || !TELEGRAM_CHATS || !function_exists('curl_init')) return;
    $lock = fopen(__DIR__ . '/data/alerts.lock', 'c');
    if (!$lock || !flock($lock, LOCK_EX | LOCK_NB)) return;         // another request is already sending
    q('UPDATE events SET notify=3 WHERE notify=1 AND received<?', [time() - 3600]);
    if (time() < kv('telegram_wait', 0)) return;                    // it failed a moment ago
    $text = [
        'sos' => 'SOS! The stick user pressed the emergency button.', 'fire' => 'Fire detected near the stick user.',
        'zone_out' => 'The stick user has left the safe zone.', 'zone_in' => 'The stick user is back in the safe zone.',
        'offline' => 'The stick stopped sending data.', 'online' => 'The stick is online again.',
    ];
    foreach (q("SELECT * FROM events WHERE notify=1 ORDER BY type='sos' DESC, id DESC LIMIT 5")->fetchAll() as $e) {
        $msg = STICK_NAME . ': ' . ($text[$e['type']] ?? $e['type']) . "\n" . date('j M Y, g:i:s A', $e['t']);
        if ($e['lat'] !== null) $msg .= "\nhttps://maps.google.com/?q={$e['lat']},{$e['lng']}";
        if ($e['detail'] !== '') $msg .= "\n" . $e['detail'];
        $ok = false;
        foreach (TELEGRAM_CHATS as $chat) {
            $c = curl_init('https://api.telegram.org/bot' . TELEGRAM_TOKEN . '/sendMessage');
            curl_setopt_array($c, [CURLOPT_POSTFIELDS => ['chat_id' => $chat, 'text' => $msg],
                CURLOPT_RETURNTRANSFER => true, CURLOPT_CONNECTTIMEOUT => 3, CURLOPT_TIMEOUT => 5]);
            curl_exec($c);
            if (curl_getinfo($c, CURLINFO_HTTP_CODE) === 200) $ok = true;
        }
        q('UPDATE events SET notify=?, tries=tries+1 WHERE id=?', [$ok ? 2 : 1, $e['id']]);
        if (!$ok) { kvSet('telegram_wait', time() + 10); break; }   // network problem: try again in 10 s
    }
    flock($lock, LOCK_UN);
}

/** Notices a stick that went silent. Runs on every request, and from cron.php if you set it up. */
function checkOffline(): void {
    $last = kv('latest');
    if (!$last || time() - $last['t'] < OFFLINE_ALERT_AFTER) return;
    $lat = $last['gps']['lat'] ?? null;
    if (addEvent('offline-' . $last['t'], time(), 'offline', $lat, $last['gps']['lng'] ?? null, 'Last seen ' . date('g:i A', $last['t']), true))
        kvSet('was_offline', 1);
}
