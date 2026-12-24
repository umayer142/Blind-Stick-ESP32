<?php
// Data for the dashboard. Everything except login needs a session.
require __DIR__ . '/lib.php';

session_name('stick');
session_set_cookie_params(['lifetime' => 30 * 86400, 'httponly' => true, 'samesite' => 'Strict',
    'secure' => !empty($_SERVER['HTTPS']) && $_SERVER['HTTPS'] !== 'off', 'path' => '/']);
ini_set('session.gc_maxlifetime', (string)(30 * 86400));
session_start();
$a = $_GET['a'] ?? '';
$post = $_SERVER['REQUEST_METHOD'] === 'POST';
$in = $post ? (json_decode(file_get_contents('php://input', false, null, 0, 8192), true) ?: []) : [];
if ($post && ($_SERVER['HTTP_X_REQUESTED_WITH'] ?? '') !== 'dashboard') fail('Bad request', 403);   // blocks cross-site forms

if ($a === 'login' && $post) {
    if (DASH_PASSWORD === 'change-me' || strlen(DASH_PASSWORD) < 6) fail('Set DASH_PASSWORD in config.php first (6+ characters)', 503);
    $tries = kv('logins', ['n' => 0, 't' => 0]);
    if (time() - $tries['t'] > 300) $tries = ['n' => 0, 't' => 0];
    if ($tries['n'] >= 10) fail('Too many attempts. Try again in 5 minutes.', 429);
    if (!hash_equals(hash('sha256', DASH_PASSWORD), hash('sha256', (string)($in['password'] ?? '')))) {
        kvSet('logins', ['n' => $tries['n'] + 1, 't' => time()]);
        fail('Wrong password', 401);
    }
    session_regenerate_id(true);
    $_SESSION['ok'] = hash('sha256', DASH_PASSWORD);        // changing the password signs everyone out
    out(['ok' => true]);
}
if ($a === 'logout' && $post) { $_SESSION = []; session_destroy(); out(['ok' => true]); }
if (!hash_equals(hash('sha256', DASH_PASSWORD), $_SESSION['ok'] ?? '')) fail('Sign in', 401);
session_write_close();

$dayStart = fn(string $d) => preg_match('/^\d{4}-\d\d-\d\d$/', $d) ? (strtotime($d . ' 00:00:00') ?: strtotime('today')) : strtotime('today');

switch ($a) {
    case 'state':
        checkOffline();
        sendAlerts();
        $l = kv('latest');
        $since = (int)($_GET['since'] ?? 0);
        out([
            'name' => STICK_NAME, 'now' => time(), 'online' => $l && time() - $l['t'] <= OFFLINE_AFTER,
            'latest' => $l, 'settings' => settings(), 'zone_out' => (bool)kv('zone_out', 0),
            'sos' => q("SELECT * FROM events WHERE type='sos' AND ack IS NULL ORDER BY id DESC LIMIT 1")->fetch() ?: null,
            'events' => array_reverse(q('SELECT id,t,type,lat,lng,detail,notify,ack,received FROM events WHERE id>? ORDER BY id DESC LIMIT 50', [$since])->fetchAll()),
            'command' => kv('command'), 'telegram' => TELEGRAM_TOKEN !== '' && TELEGRAM_CHATS,
        ]);
    case 'history':
        $from = $dayStart($_GET['day'] ?? '');
        $to = $from + 86400;
        $step = max(1, (int)ceil(q('SELECT COUNT(*) FROM telemetry WHERE t>=? AND t<? AND lat IS NOT NULL', [$from, $to])->fetchColumn() / 1500));
        $track = q('SELECT t,lat,lng,speed FROM (SELECT *, ROW_NUMBER() OVER (ORDER BY t,id) n FROM telemetry WHERE t>=? AND t<? AND lat IS NOT NULL) WHERE n % ? = 0', [$from, $to, $step])->fetchAll();
        $dist = 0;
        $p = null;
        foreach ($track as $r) {
            if (!$p) { $p = $r; continue; }
            $m = metres($p['lat'], $p['lng'], $r['lat'], $r['lng']);
            if ($m < 5) continue;                       // standing still: GPS drift is not walking
            if ($m / max(1, $r['t'] - $p['t']) < 5) $dist += $m;   // faster than 5 m/s: a jump, not walking
            $p = $r;
        }
        $hours = array_fill(0, 24, ['obstacle' => 0, 'drop' => 0, 'water' => 0, 'fire' => 0, 'sos' => 0]);
        $ev = q('SELECT id,t,type,lat,lng,detail,notify,ack,received FROM events WHERE t>=? AND t<? ORDER BY t DESC', [$from, $to])->fetchAll();
        foreach ($ev as $e) { $h = (int)date('G', $e['t']); if (isset($hours[$h][$e['type']])) $hours[$h][$e['type']]++; }
        $n = q('SELECT COUNT(*) n, AVG(rtt) rtt, AVG(rssi) rssi, MIN(t) a, MAX(t) b, MAX(demo) demo FROM telemetry WHERE t>=? AND t<?', [$from, $to])->fetch();
        out(['track' => $track, 'distance' => round($dist), 'hours' => $hours, 'events' => array_slice($ev, 0, 300), 'stats' => $n]);
    case 'series':
        $min = max(1, min(60, (int)($_GET['min'] ?? 5)));
        out(q('SELECT t,cm,mm,hazard,rtt FROM telemetry WHERE t>? ORDER BY t,id', [time() - $min * 60])->fetchAll());
    case 'ack':
        if (!$post) fail('POST only', 405);
        q("UPDATE events SET ack=? WHERE type='sos' AND ack IS NULL", [time()]);
        kvSet('command', ['id' => time(), 't' => time(), 'do' => 'help_coming']);
        out(['ok' => true]);
    case 'ring':
        if (!$post) fail('POST only', 405);
        kvSet('command', ['id' => time(), 't' => time(), 'do' => 'ring']);
        out(['ok' => true]);
    case 'settings':
        if (!$post) fail('POST only', 405);
        $s = settings();
        foreach (LIMITS as $k => [$lo, $hi]) {
            if (!array_key_exists($k, $in)) continue;
            $v = num($in[$k], $lo, $hi);
            if ($v === null) fail("$k must be between $lo and $hi");
            $s[$k] = str_starts_with($k, 'zone_l') ? $v : (int)round($v);
        }
        $s['version']++;
        kvSet('settings', $s);
        if (array_intersect(['zone_on', 'zone_lat', 'zone_lng', 'zone_r'], array_keys($in))) kvSet('zone_out', 0);
        out($s);
    case 'csv':
        $kind = ($_GET['kind'] ?? '') === 'events' ? 'events' : 'telemetry';
        $from = $dayStart($_GET['day'] ?? '');
        header('Content-Type: text/csv; charset=utf-8');
        header('Content-Disposition: attachment; filename="' . $kind . '-' . date('Y-m-d', $from) . '.csv"');
        $f = fopen('php://output', 'w');
        $cols = $kind === 'events' ? 'id,t,type,lat,lng,detail,received,ack' : 'id,t,cm,mm,fire,water,hazard,lat,lng,speed,sats,hdop,rssi,rtt,demo';
        fputcsv($f, array_merge(['time'], explode(',', $cols)), escape: '');
        foreach (q("SELECT $cols FROM $kind WHERE t>=? AND t<? ORDER BY t", [$from, $from + 86400]) as $r)
            fputcsv($f, array_merge([date('Y-m-d H:i:s', $r['t'])], array_values($r)), escape: '');
        exit;
}
fail('Unknown action', 404);
