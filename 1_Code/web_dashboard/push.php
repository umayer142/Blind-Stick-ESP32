<?php
// Called by the stick every few seconds. Body and answer are JSON.
require __DIR__ . '/lib.php';

if ($_SERVER['REQUEST_METHOD'] !== 'POST') fail('POST only', 405);
if (strlen(DEVICE_KEY) < 16 || DEVICE_KEY === 'change-me-device-key') fail('Set DEVICE_KEY in config.php', 503);
if (!hash_equals(DEVICE_KEY, $_SERVER['HTTP_X_DEVICE_KEY'] ?? '')) fail('Wrong device key', 401);
$raw = file_get_contents('php://input', false, null, 0, 16384);
$d = json_decode($raw, true);
if (!is_array($d)) fail('Bad JSON');

$now = time();
$g = is_array($d['gps'] ?? null) ? $d['gps'] : [];
$lat = num($g['lat'] ?? null, -90, 90);
$lng = num($g['lng'] ?? null, -180, 180);
$hasPos = $lat !== null && $lng !== null;
$age = (int)(num($g['age'] ?? null, 0, 1e9) ?? 0);
$live = $hasPos && $age < 30;                 // a real, current fix
$demo = !empty($d['demo']);

$latest = [
    't' => $now, 'demo' => $demo,
    'cm' => num($d['cm'] ?? null, 0, 1000), 'mm' => num($d['mm'] ?? null, 0, 9000),
    'tof_ok' => !empty($d['tof_ok']), 'clock_ok' => !empty($d['clock_ok']), 'voice_ok' => !empty($d['voice_ok']),
    'fire' => !empty($d['fire']), 'drop' => !empty($d['drop']), 'obstacle' => !empty($d['obstacle']), 'water' => !empty($d['water']),
    'flame_raw' => num($d['flame'] ?? null, 0, 4095), 'soil_raw' => num($d['soil'] ?? null, 0, 4095), 'soil_dry' => num($d['dry'] ?? null, 0, 4095),
    'hazard' => (int)(num($d['hazard'] ?? null, 0, 4) ?? 0),
    'gps' => [
        'lat' => $hasPos ? $lat : null, 'lng' => $hasPos ? $lng : null, 'age' => $age, 'live' => $live,
        'alt' => num($g['alt'] ?? null, -500, 9000), 'speed' => num($g['speed'] ?? null, 0, 500),
        'course' => num($g['course'] ?? null, 0, 360), 'hdop' => num($g['hdop'] ?? null, 0, 100),
        'sats' => (int)(num($g['sats'] ?? null, 0, 99) ?? 0),
        'utc' => preg_match('/^[\d\-T:Z]{8,20}$/', (string)($g['utc'] ?? '')) ? $g['utc'] : null,
    ],
    'rssi' => num($d['rssi'] ?? null, -127, 0), 'rtt' => num($d['rtt'] ?? null, 0, 60000),
    'up' => (int)(num($d['up'] ?? null, 0, 4e9) ?? 0), 'fw' => substr(preg_replace('/[^\w.\-]/', '', (string)($d['fw'] ?? '')), 0, 20),
];

db()->beginTransaction();
$prev = kv('latest');
if (!$hasPos && ($prev['gps']['lat'] ?? null) !== null) {     // stick restarted without a fix: keep the last known place
    $latest['gps']['lat'] = $prev['gps']['lat'];
    $latest['gps']['lng'] = $prev['gps']['lng'];
    $latest['gps']['age'] = $prev['gps']['age'] + $now - $prev['t'];
}
kvSet('latest', $latest);
q('INSERT INTO telemetry(t,cm,mm,fire,water,hazard,lat,lng,speed,sats,hdop,rssi,rtt,demo) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)',
    [$now, $latest['cm'], $latest['mm'], (int)$latest['fire'], (int)$latest['water'], $latest['hazard'],
     $live ? $lat : null, $live ? $lng : null, $live ? $latest['gps']['speed'] : null,
     $latest['gps']['sats'], $latest['gps']['hdop'], $latest['rssi'], $latest['rtt'], (int)$demo]);

// Events recorded by the stick, including those saved while it had no internet
$stored = [];
foreach (array_slice(is_array($d['events'] ?? null) ? $d['events'] : [], 0, 20) as $e) {
    $type = (string)($e['type'] ?? '');
    $id = (string)($e['id'] ?? '');
    if (!in_array($type, ['sos', 'fire', 'drop', 'obstacle', 'water', 'tof_lost', 'boot'], true) || !preg_match('/^[\w\-]{1,40}$/', $id)) continue;
    $ago = (int)(num($e['ago'] ?? null, 0, 864000) ?? 0);
    addEvent($id, $now - $ago, $type, num($e['lat'] ?? null, -90, 90), num($e['lng'] ?? null, -180, 180),
        $ago > 15 ? "Delivered {$ago} s late (no internet)" : '', in_array($type, ['sos', 'fire'], true));
    $stored[] = $id;
}

// Safe zone
$s = settings();
if ($s['zone_on'] && $live) {
    $dist = metres($s['zone_lat'], $s['zone_lng'], $lat, $lng);
    $out = kv('zone_out', 0);
    $margin = max(15, $s['zone_r'] * 0.1);     // so that GPS drift at the edge does not flood the family
    if (!$out && $dist > $s['zone_r'] + $margin) {
        kvSet('zone_out', 1);
        addEvent("zone-$now", $now, 'zone_out', $lat, $lng, round($dist) . ' m from the centre', true);
    } elseif ($out && $dist < $s['zone_r']) {
        kvSet('zone_out', 0);
        addEvent("zone-$now", $now, 'zone_in', $lat, $lng, '', true);
    }
}
if (kv('was_offline', 0)) {
    kvSet('was_offline', 0);
    addEvent("online-$now", $now, 'online', $hasPos ? $lat : null, $hasPos ? $lng : null, '', true);
}
if (random_int(1, 500) === 1) q('DELETE FROM telemetry WHERE t<?', [$now - KEEP_DAYS * 86400]);

// Answer: which events are safely stored, settings, and commands from the family
$done = (int)(num($d['cmd_done'] ?? null, 0, 4e9) ?? 0);
$cmd = kv('command');
if ($cmd && ($cmd['id'] <= $done || $now - $cmd['t'] > 120)) { kvSet('command', null); $cmd = null; }
db()->commit();

$answer = json_encode(['ok' => true, 'stored' => $stored,
    'cfg' => array_intersect_key($s, array_flip(['version', 'obstacle_cm', 'drop_mm', 'water_delta', 'volume'])),
    'cmd' => $cmd ? ['id' => $cmd['id'], 'do' => $cmd['do']] : null]);
header('Content-Type: application/json');
header('Content-Length: ' . strlen($answer));
echo $answer;
if (function_exists('fastcgi_finish_request')) fastcgi_finish_request();   // the stick need not wait for Telegram
sendAlerts();
