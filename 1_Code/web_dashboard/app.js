const $ = id => document.getElementById(id);
const store = { get(k){ try { return localStorage.getItem(k) } catch { return null } }, set(k,v){ try { localStorage.setItem(k,v) } catch {} } };
let lang = store.get('lang') || 'en', S = null, view = 'live', timer, events = [], lastEvent = 0, alertsOn = false, fails = 0;
const t = k => TEXT[lang][k] ?? k;
const el = (tag, cls, text) => { const e = document.createElement(tag); if (cls) e.className = cls; if (text != null) e.textContent = text; return e };
const css = v => getComputedStyle(document.documentElement).getPropertyValue(v).trim();
const loc = () => lang === 'bn' ? 'bn-BD' : 'en-GB';
const clock = s => new Date(s * 1000).toLocaleTimeString(loc(), { hour:'numeric', minute:'2-digit', second:'2-digit', hour12:true });
const n = (v, d = 0) => v == null ? '–' : Number(v).toLocaleString(loc(), { minimumFractionDigits:d, maximumFractionDigits:d, useGrouping:false });
const ago = s => s < 90 ? n(s) + ' s' : s < 5400 ? n(Math.round(s / 60)) + ' min' : n(Math.round(s / 3600)) + ' h';
const gmap = (a, b) => `https://maps.google.com/?q=${a},${b}`;

async function api(a, body) {
  const c = new AbortController(), k = setTimeout(() => c.abort(), 12000);
  try {
    const r = await fetch('api.php?a=' + a, body === undefined ? { signal:c.signal } :
      { method:'POST', headers:{ 'Content-Type':'application/json', 'X-Requested-With':'dashboard' }, body:JSON.stringify(body), signal:c.signal });
    const j = await r.json();
    if (r.status === 401 && !a.startsWith('login')) { showLogin(); throw new Error('login') }
    if (!r.ok) throw new Error(j.error || 'Error');
    return j;
  } finally { clearTimeout(k) }
}

// ---------------------------------------------------------------- language, tabs, login
function translate() {
  document.documentElement.lang = lang;
  document.querySelectorAll('[data-t]').forEach(e => e.textContent = t(e.dataset.t));
  $('lang').textContent = t('other');
  buildFields();
  if (S) { render(); if (view === 'history') loadHistory() }
}
$('lang').onclick = () => { lang = lang === 'en' ? 'bn' : 'en'; store.set('lang', lang); translate() };
document.querySelectorAll('nav button').forEach(b => b.onclick = () => show(b.dataset.view));
function show(v) {
  view = v;
  for (const m of ['live','history','settings']) $(m).hidden = m !== v;
  document.querySelectorAll('nav button').forEach(b => b.setAttribute('aria-selected', b.dataset.view === v));
  if (v === 'history') loadHistory();
  if (v === 'settings') openSettings();
  if (v === 'live' && live.map) live.map.invalidateSize();
}
function showLogin() { clearTimeout(timer); $('app').hidden = true; $('login').hidden = false }
$('login').onsubmit = async e => {
  e.preventDefault(); $('loginErr').textContent = '';
  try { await api('login', { password:$('pw').value }); $('pw').value = ''; start() } catch (x) { $('loginErr').textContent = x.message }
};
$('logout').onclick = async () => { await api('logout', {}).catch(() => {}); location.reload() };

// ---------------------------------------------------------------- maps
function newMap(id, at, z = 17) {
  const m = L.map(id).setView(at, z);
  L.tileLayer('https://tile.openstreetmap.org/{z}/{x}/{y}.png', { maxZoom:19, attribution:'&copy; OpenStreetMap contributors' }).addTo(m);
  return m;
}
const live = { map:null, dot:null, trail:null, zone:null, points:[] };
function drawLive() {
  if (!window.L) return;
  const g = S.latest?.gps, s = S.settings, has = g?.lat != null;
  if (!live.map) {
    if (!has) return;
    live.map = newMap('map', [g.lat, g.lng]);
    live.trail = L.polyline([], { color:css('--s1'), weight:4, opacity:.8 }).addTo(live.map);
    live.dot = L.circleMarker([g.lat, g.lng], { radius:10, weight:3, color:'#fff', fillOpacity:1 }).addTo(live.map);
  }
  if (has) {
    const p = [g.lat, g.lng], q = live.points.at(-1);
    if (g.live && (!q || q[0] !== p[0] || q[1] !== p[1])) { live.points.push(p); if (live.points.length > 500) live.points.shift(); live.trail.setLatLngs(live.points) }
    live.dot.setLatLng(p).setStyle({ fillColor: S.sos ? '#b3231f' : g.live && S.online ? css('--s1') : '#7b8794' });
    if (!live.map.getBounds().pad(-.15).contains(p)) live.map.panTo(p);
  }
  if (live.zone) { live.zone.remove(); live.zone = null }
  if (s.zone_on) live.zone = L.circle([s.zone_lat, s.zone_lng], { radius:s.zone_r, color:css('--good'), weight:2, fillOpacity:.06 }).addTo(live.map);
}

// ---------------------------------------------------------------- live view
function dl(node, rows) { node.replaceChildren(...rows.map(([k, v]) => { const d = el('div'); d.append(el('dt', '', k), el('dd', '', v)); return d })) }
function render() {
  const l = S.latest, on = S.online, now = S.now;
  $('name').textContent = document.title = S.name;
  $('online').textContent = t(on ? 'online' : 'offline'); $('online').className = 'pill' + (on ? ' on' : '');
  $('demo').hidden = !l?.demo;

  const x = S.sos; $('sos').hidden = !x;
  if (x) {
    $('sosText').textContent = `${t('pressedAt')} ${clock(x.t)}. ` + (x.lat == null ? t('noPos') : `${x.lat.toFixed(6)}, ${x.lng.toFixed(6)}`);
    const p = l?.gps?.lat != null ? l.gps : x; $('sosMap').hidden = p.lat == null; $('sosMap').href = gmap(p.lat, p.lng);
  }

  const st = $('state');
  if (!l) { st.className = 'panel state'; $('stateText').textContent = t('noData'); $('stateSub').textContent = t('noDataSub') }
  else if (!on) { st.className = 'panel state'; $('stateText').textContent = t('offline'); $('stateSub').textContent = `${t('lastSeen')} ${ago(now - l.t)} ${t('ago')}` }
  else {
    const bad = x || l.hazard > 0 || !l.tof_ok || S.zone_out; st.className = 'panel state ' + (bad ? 'bad' : 'ok');
    $('stateText').textContent = x ? t('e_sos') : l.hazard ? t('h' + l.hazard) : !l.tof_ok ? t('e_tof_lost') : S.zone_out ? t('zoneOutSub') : t('h0');
    $('stateSub').textContent = `${t('updated')} ${clock(l.t)}`;
  }

  const g = l?.gps, has = g?.lat != null;
  dl($('gps'), [[t('lat'), has ? g.lat.toFixed(6) : '–'], [t('lng'), has ? g.lng.toFixed(6) : '–'],
    [t('speed'), g?.live && g.speed != null ? n(g.speed, 1) + ' km/h' : '–'], [t('alt'), g?.live && g.alt != null ? n(g.alt, 1) + ' m' : '–'],
    [t('sats'), g ? n(g.sats) : '–'], [t('hdop'), g?.hdop != null ? n(g.hdop, 1) : '–'],
    [t('gpsTime'), g?.utc ? g.utc.slice(11, 19) : '–'], [t('fixAge'), has ? ago(g.age + now - l.t) : '–']]);
  $('nofix').hidden = !l || !!g.live;
  if (l && !g.live) $('nofix').textContent = has ? `${t('oldFix')} ${ago(g.age + now - l.t)} ${t('ago')}.` : t('noFix');

  if (l) $('sensors').replaceChildren(...[
    [t('front'), l.cm == null ? t('clear') : n(l.cm) + ' cm', l.obstacle], [t('ground'), !l.tof_ok ? t('fault') : l.mm == null ? t('noGround') : n(l.mm) + ' mm', l.drop || !l.tof_ok],
    [t('flame'), t(l.fire ? 'fire' : 'clear'), l.fire], [t('water'), t(l.water ? 'wet' : 'dry'), l.water],
    [t('wifi'), l.rssi == null ? '–' : n(l.rssi) + ' dBm'], [t('delay'), l.rtt == null ? '–' : n(l.rtt) + ' ms']
  ].map(([k, v, bad]) => { const li = el('li'); li.append(el('span', '', k), el('b', on && bad ? 'bad' : '', v)); return li }));

  $('recent').replaceChildren(...(events.length ? events.slice(-30).reverse().map(eventItem) : [el('li', 'hint', t('noEvents'))]));
  drawLive();
}
const critical = e => ['sos','fire','zone_out','offline'].includes(e.type);
const note = e => [e.detail, e.ack && `${t('answered')} ${clock(e.ack)}`, e.notify == 2 && t('phoneSent')].filter(Boolean).join('. ');
function eventItem(e) {
  const li = el('li'); li.append(el('time', '', clock(e.t)), el('span', critical(e) ? 'crit' : '', t('e_' + e.type)));
  if (note(e)) li.append(el('small', '', note(e)));
  return li;
}

async function tick() {
  clearTimeout(timer);
  try {
    const s = await api('state&since=' + lastEvent); fails = 0;
    const first = !S; S = s;
    if (s.events.length) { lastEvent = s.events.at(-1).id; events = events.concat(s.events).slice(-60); if (!first) s.events.filter(critical).forEach(notify) }
    // an answer or a phone delivery changes events we already have
    if (!s.sos) events.forEach(e => { if (e.type === 'sos' && !e.ack) e.ack = s.now });
    render(); alarm(!!s.sos);
    if (view === 'live') drawLine();
  } catch (x) {
    if (x.message === 'login') return;
    if (++fails > 2) { $('online').className = 'pill'; $('online').textContent = t('offline'); $('actionMsg').textContent = t('lost') }
  }
  timer = setTimeout(tick, 2000);
}

// ---------------------------------------------------------------- alerts on this device
let audio, siren;
function alarm(on) {
  if (!on || !alertsOn) { clearInterval(siren); siren = null; return }
  if (siren) return;
  const beep = () => { const o = audio.createOscillator(), g = audio.createGain(); o.frequency.value = 880; g.gain.value = .25; o.connect(g).connect(audio.destination); o.start(); o.frequency.setValueAtTime(660, audio.currentTime + .25); o.stop(audio.currentTime + .5) };
  beep(); siren = setInterval(beep, 1000);
}
$('notif').onclick = async () => {
  audio ??= new AudioContext(); audio.resume(); alertsOn = true;
  const p = 'Notification' in window ? await Notification.requestPermission() : 'denied';
  $('actionMsg').textContent = t(p === 'granted' ? 'alertsOn' : 'alertsNo'); $('notif').disabled = true;
};
function notify(e) { if (alertsOn && 'Notification' in window && Notification.permission === 'granted') try { new Notification(S.name + ': ' + t('e_' + e.type), { body:clock(e.t), tag:'e' + e.id }) } catch {} }
$('ring').onclick = async () => { await api('ring', {}).then(() => $('actionMsg').textContent = t('ringSent'), x => $('actionMsg').textContent = x.message) };
$('ack').onclick = async () => { $('ack').disabled = true; await api('ack', {}).catch(() => {}); $('ack').disabled = false; tick() };

// ---------------------------------------------------------------- charts (plain SVG)
const NS = 'http://www.w3.org/2000/svg';
const svg = (tag, a, text) => { const e = document.createElementNS(NS, tag); for (const k in a) e.setAttribute(k, a[k]); if (text != null) e.textContent = text; return e };
function tip(ev, text) { const d = $('tip'); d.hidden = !text; if (!text) return; d.textContent = text; d.style.left = Math.min(ev.clientX + 14, innerWidth - d.offsetWidth - 8) + 'px'; d.style.top = ev.clientY - 40 + 'px' }
async function drawLine() {
  const box = $('line'), rows = await api('series&min=5').catch(() => null); if (!rows || !box.clientWidth) return;
  const W = box.clientWidth, H = box.clientHeight, x0 = 36, x1 = W - 8, y0 = 10, y1 = H - 24, now = S.now, max = 200, limit = S.settings.obstacle_cm;
  const X = s => x1 - (now - s) / 300 * (x1 - x0), Y = v => y1 - Math.min(v, max) / max * (y1 - y0);
  const g = svg('svg', { viewBox:`0 0 ${W} ${H}`, role:'img', 'aria-label':t('frontChart') });
  for (const v of [0, 50, 100, 150, 200]) g.append(svg('line', { x1:x0, x2:x1, y1:Y(v), y2:Y(v), stroke:css('--grid') }), svg('text', { x:x0 - 6, y:Y(v) + 4, 'text-anchor':'end' }, n(v) + (v === max ? '+' : '')));
  for (let m = 5; m >= 0; m -= W < 480 ? 2.5 : 1) g.append(svg('text', { x:X(now - m * 60), y:H - 6, 'text-anchor':m === 5 ? 'start' : m ? 'middle' : 'end' }, clock(now - m * 60).replace(/(:|ঃ)?[\d০-৯]{2}(?=\s|$)/, '')));
  let d = '', gap = true, last = 0;
  for (const r of rows) { if (r.cm == null || r.t - last > 15) gap = true; if (r.cm != null) { d += (gap ? 'M' : 'L') + X(r.t).toFixed(1) + ' ' + Y(r.cm).toFixed(1); gap = false } last = r.t }
  g.append(svg('path', { d:d || 'M0 0', fill:'none', stroke:css('--s1'), 'stroke-width':2, 'stroke-linejoin':'round', 'stroke-linecap':'round' }));
  g.append(svg('line', { x1:x0, x2:x1, y1:Y(limit), y2:Y(limit), stroke:css('--bad'), 'stroke-width':1.5 }), svg('text', { x:x1, y:Y(limit) - 5, 'text-anchor':'end' }, `${t('limit')} ${n(limit)} cm`));
  const cross = svg('line', { y1:y0, y2:y1, stroke:css('--dim'), visibility:'hidden' }); g.append(cross);
  g.onmousemove = e => { const px = e.clientX - box.getBoundingClientRect().left; let b = null; for (const r of rows) if (!b || Math.abs(X(r.t) - px) < Math.abs(X(b.t) - px)) b = r; if (!b) return;
    cross.setAttribute('x1', X(b.t)); cross.setAttribute('x2', X(b.t)); cross.setAttribute('visibility', 'visible'); tip(e, `${clock(b.t)}\n${b.cm == null ? t('clear') : n(b.cm) + ' cm'}`) };
  g.onmouseleave = () => { tip(); cross.setAttribute('visibility', 'hidden') };
  box.replaceChildren(g);
}
const KINDS = [['obstacle','--s1'], ['drop','--s2'], ['water','--s3'], ['fire','--s4']];
function drawBars(hours) {
  $('legend').replaceChildren(...KINDS.map(([k, c]) => { const s = el('span'), i = el('i'); i.style.background = css(c); s.append(i, t('e_' + k)); return s }));
  const box = $('bars'), W = box.clientWidth, H = box.clientHeight, x0 = 32, y0 = 14, y1 = H - 24, w = (W - x0 - 6) / 24;
  const top = Math.max(4, ...hours.map(h => KINDS.reduce((a, [k]) => a + h[k], 0))), step = Math.max(1, Math.ceil(top / 4)), max = step * 4, Y = v => y1 - v / max * (y1 - y0);
  const g = svg('svg', { viewBox:`0 0 ${W} ${H}`, role:'img', 'aria-label':t('perHour') });
  for (let v = 0; v <= max; v += step) g.append(svg('line', { x1:x0, x2:W - 6, y1:Y(v), y2:Y(v), stroke:css('--grid') }), svg('text', { x:x0 - 6, y:Y(v) + 4, 'text-anchor':'end' }, n(v)));
  hours.forEach((h, i) => {
    const x = x0 + i * w, bw = Math.min(24, w - 4); let sum = 0;
    if (i % 6 === 0) g.append(svg('text', { x:x + w / 2, y:H - 6, 'text-anchor':'middle' }, n(i) + ':' + (lang === 'bn' ? '০০' : '00')));
    for (const [k, c] of KINDS) if (h[k]) { const hh = Y(sum) - Y(sum + h[k]); sum += h[k]; g.append(svg('rect', { x:x + (w - bw) / 2, y:Y(sum) + 1, width:bw, height:Math.max(1, hh - 2), rx:2, fill:css(c) })) }
    const hit = svg('rect', { x, y:y0, width:w, height:y1 - y0, fill:'transparent' });
    hit.onmousemove = e => tip(e, `${n(i)}:00\n` + KINDS.map(([k]) => `${t('e_' + k)}: ${n(h[k])}`).join('\n')); hit.onmouseleave = () => tip(); g.append(hit);
  });
  box.replaceChildren(g);
}

// ---------------------------------------------------------------- history
const hist = {};
$('day').onchange = loadHistory;
async function loadHistory() {
  const day = $('day').value ||= new Date(S.now * 1000).toLocaleDateString('en-CA');
  $('csvT').href = 'api.php?a=csv&kind=telemetry&day=' + day; $('csvE').href = 'api.php?a=csv&kind=events&day=' + day;
  const h = await api('history&day=' + day).catch(() => null); if (!h) return;
  const count = k => h.hours.reduce((a, x) => a + x[k], 0);
  dl($('stats'), [[t('walked'), h.distance >= 1000 ? n(h.distance / 1000, 2) + ' km' : n(h.distance) + ' m'], [t('warningsN'), n(KINDS.reduce((a, [k]) => a + count(k), 0))], [t('sosN'), n(count('sos'))], [t('samples'), n(h.stats.n)], [t('avgDelay'), h.stats.rtt == null ? '–' : n(h.stats.rtt) + ' ms']]);
  drawBars(h.hours);
  $('evRows').replaceChildren(...(h.events.length ? h.events.map(e => {
    const r = el('tr'), p = el('td'); if (e.lat != null) { const a = el('a', '', `${e.lat.toFixed(5)}, ${e.lng.toFixed(5)}`); a.href = gmap(e.lat, e.lng); a.target = '_blank'; a.rel = 'noopener'; p.append(a) } else p.textContent = '–';
    r.append(el('td', '', clock(e.t)), el('td', critical(e) ? 'crit' : '', t('e_' + e.type)), p, el('td', '', note(e))); return r }) : [(() => { const r = el('tr'), c = el('td', 'hint', t('noDay')); c.colSpan = 4; r.append(c); return r })()]));
  if (!window.L) return;
  const pts = h.track.map(r => [r.lat, r.lng]);
  hist.map ??= newMap('map2', pts[0] || [23.7, 90.4], pts.length ? 16 : 6); hist.map.invalidateSize();
  hist.g?.remove(); hist.g = L.layerGroup().addTo(hist.map);
  if (pts.length) { L.polyline(pts, { color:css('--s1'), weight:4 }).addTo(hist.g); hist.map.fitBounds(L.latLngBounds(pts).pad(.15), { maxZoom:18, animate:false }) }
  for (const e of h.events) if (e.lat != null && (critical(e) || KINDS.some(([k]) => k === e.type))) L.circleMarker([e.lat, e.lng], { radius:critical(e) ? 9 : 5, color:'#fff', weight:2, fillOpacity:1, fillColor:critical(e) ? '#b3231f' : css(KINDS.find(([k]) => k === e.type)[1]) }).bindTooltip(`${t('e_' + e.type)} ${clock(e.t)}`).addTo(hist.g);
}

// ---------------------------------------------------------------- settings
const RANGE = { obstacle_cm:[10, 200], drop_mm:[50, 1000], water_delta:[100, 3500], volume:[0, 30] }, F = $('setForm'), zone = {};
function buildFields() {
  const old = Object.fromEntries([...$('fields').querySelectorAll('input')].map(i => [i.name, i.value]));
  $('fields').replaceChildren(...Object.entries(RANGE).map(([k, [a, b]]) => {
    const l = el('label', 'field'), i = el('input'); Object.assign(i, { name:k, type:'number', min:a, max:b, required:true, value:old[k] ?? '' });
    l.append(el('span', '', t(k)), i); if (t(k + '_h')) l.append(el('small', '', t(k + '_h'))); return l }));
}
function openSettings() {
  const s = S.settings, g = S.latest?.gps; $('saveMsg').textContent = '';
  for (const k in RANGE) F[k].value = s[k];
  F.zone_on.checked = !!s.zone_on; F.zone_r.value = s.zone_r;
  zone.at = s.zone_lat || s.zone_lng ? [s.zone_lat, s.zone_lng] : g?.lat != null ? [g.lat, g.lng] : null;
  if (!window.L) return;
  if (!zone.map) { zone.map = newMap('map3', zone.at || [23.7, 90.4], zone.at ? 15 : 6); zone.map.on('click', e => { zone.at = [e.latlng.lat, e.latlng.lng]; drawZone() }) }
  zone.map.invalidateSize(); drawZone(true);
}
function drawZone(fit) {
  zone.c?.remove(); zone.c = null; if (!zone.at) return;
  zone.c = L.circle(zone.at, { radius:+F.zone_r.value || 200, color:css('--good'), weight:2, fillOpacity:.12 }).addTo(zone.map); if (fit) zone.map.fitBounds(zone.c.getBounds().pad(.3), { animate:false });
}
F.zone_r.oninput = () => drawZone(true);
$('zoneHere').onclick = () => { const g = S.latest?.gps; if (g?.lat != null) { zone.at = [g.lat, g.lng]; drawZone(true) } else $('saveMsg').textContent = t('noPos') };
F.onsubmit = async e => {
  e.preventDefault(); const b = { zone_on:F.zone_on.checked && zone.at ? 1 : 0, zone_r:+F.zone_r.value };
  for (const k in RANGE) b[k] = +F[k].value;
  if (zone.at) [b.zone_lat, b.zone_lng] = zone.at;
  try { S.settings = await api('settings', b); $('saveMsg').textContent = t('saved') } catch (x) { $('saveMsg').textContent = x.message }
};

// ---------------------------------------------------------------- start
async function start() { $('login').hidden = true; $('app').hidden = false; S = null; events = []; lastEvent = 0; await tick(); show(view) }
translate();
api('state').then(start, x => { if (x.message !== 'login') { showLogin(); $('loginErr').textContent = x.message } });
