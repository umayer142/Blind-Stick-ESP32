#!/usr/bin/env python3
"""Pretends to be the stick, to test the server and dashboard without hardware.

    python3 simulator.py http://localhost:8000/push.php YOUR_DEVICE_KEY [--state walk|obstacle|hole|water|fire|sos|nofix]

Everything it sends is marked as demo data, and the dashboard shows that.
Never use its numbers as results in a report or paper.
"""
import argparse, json, math, random, time, urllib.request

p = argparse.ArgumentParser()
p.add_argument('url'); p.add_argument('key')
p.add_argument('--state', default='walk')
p.add_argument('--lat', type=float, default=22.9006); p.add_argument('--lng', type=float, default=89.5024)
p.add_argument('--count', type=int, default=0, help='stop after this many messages (0 = run forever)')
p.add_argument('--every', type=float, default=3)
a = p.parse_args()

boot = f'{random.getrandbits(32):x}'
start = time.time(); number = 0; cmd_done = 0; waiting = []; rtt = None; previous = 0
HAZ = {'walk': 0, 'nofix': 0, 'water': 1, 'obstacle': 2, 'hole': 3, 'fire': 4, 'sos': 0}
NAMES = ['', 'water', 'obstacle', 'drop', 'fire']

def event(kind, pos):
    global number
    number += 1
    waiting.append({'id': f'{boot}-{number}', 'type': kind, 'at': time.time(), **pos})

n = 0
while not a.count or n < a.count:
    t = time.time() - start
    hazard = HAZ[a.state]
    pos = {'lat': round(a.lat + t * 6e-6, 7), 'lng': round(a.lng + 0.00012 * math.sin(t / 25), 7)}
    if n == 0: event('boot', {})
    if a.state == 'sos' and n == 2: event('sos', pos)
    if hazard and hazard != previous: event(NAMES[hazard], pos)
    previous = hazard
    gps = {'sats': 0} if a.state == 'nofix' else {
        **pos, 'age': 0, 'sats': random.randint(7, 10), 'hdop': round(random.uniform(.9, 1.4), 1), 'speed': round(random.uniform(2.2, 3.8), 1),
        'alt': round(random.uniform(8, 10), 1), 'course': 12, 'utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())}
    body = {'demo': True, 'fw': 'simulator', 'up': int(t), 'tof_ok': True, 'clock_ok': True, 'voice_ok': True, 'cmd_done': cmd_done,
            'cm': round(random.uniform(18, 32), 1) if hazard == 2 else round(110 + 50 * math.sin(t / 9) + random.uniform(-6, 6), 1),
            'flame': 12 if hazard == 4 else 4095, 'soil': 0 if hazard == 1 else 4095, 'dry': 4095,
            'obstacle': hazard == 2, 'drop': hazard == 3, 'fire': hazard == 4, 'water': hazard == 1, 'hazard': hazard,
            'rssi': random.randint(-68, -58), 'gps': gps,
            'events': [{**{k: v for k, v in e.items() if k != 'at'}, 'ago': int(time.time() - e['at'])} for e in waiting]}
    if hazard != 3: body['mm'] = random.randint(118, 132)
    if rtt is not None: body['rtt'] = rtt
    try:
        t0 = time.time()
        r = urllib.request.Request(a.url, json.dumps(body).encode(), {'Content-Type': 'application/json', 'X-Device-Key': a.key})
        reply = json.load(urllib.request.urlopen(r, timeout=8)); rtt = int((time.time() - t0) * 1000)
        waiting = [e for e in waiting if e['id'] not in reply['stored']]
        if reply.get('cmd') and reply['cmd']['id'] > cmd_done:
            cmd_done = reply['cmd']['id']; print('Command from the family:', reply['cmd']['do'])
        print(time.strftime('%H:%M:%S'), 'sent,', rtt, 'ms')
    except Exception as e:
        print('Failed:', e)
    n += 1
    if not a.count or n < a.count: time.sleep(a.every)
