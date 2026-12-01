const $ = (id) => document.getElementById(id);
const fmtTime = (ts) => new Date(ts).toLocaleTimeString('th-TH', { hour: '2-digit', minute: '2-digit' });
const fmtDateTime = (ts) =>
  new Date(ts).toLocaleString('th-TH', { hour: '2-digit', minute: '2-digit', day: 'numeric', month: 'numeric', year: '2-digit' });
const val = (v, unit, digits = 1) => (v == null ? '–' : `${Number(v).toFixed(digits)}${unit}`);

const fmtDuration = (ms) => {
  const min = Math.floor(ms / 60000);
  if (min < 1) return 'ไม่ถึง 1 นาที';
  if (min < 60) return `${min} นาที`;
  return `${Math.floor(min / 60)} ชม. ${min % 60} นาที`;
};

async function api(path, body) {
  const r = await fetch(
    path,
    body ? { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) } : {}
  );
  if (!r.ok) throw new Error(`${path} → ${r.status}`);
  return r.json();
}

let toastTimer;
function toast(message) {
  const t = $('toast');
  t.textContent = message;
  t.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => (t.hidden = true), 4000);
}

/** POST a command with the control disabled meanwhile. Returns false (and shows a toast) on failure. */
async function command(control, path, body) {
  control.disabled = true;
  control.classList.add('busy');
  try {
    await api(path, body);
    return true;
  } catch (err) {
    console.error(err);
    toast('ส่งคำสั่งไม่สำเร็จ กรุณาลองใหม่');
    return false;
  } finally {
    control.disabled = false;
    control.classList.remove('busy');
  }
}

let state = null;
let sessionKey = null;

// ---------- alert sound ----------
// Browsers do not allow audio before the user interacts with the page, so the
// alarm sound is opt-in: "เปิดเสียง" creates/resumes the AudioContext and the
// choice is remembered. The tone is synthesised with Web Audio (no audio file).

const SOUND_PREF = 'garage-sound';
const BEEP_MIN_GAP_MS = 1200; // a burst of alerts must not turn into a machine gun

let audioCtx = null;
let soundOn = readSoundPref();
let lastBeepAt = 0;
let alertWasOn = false;

function readSoundPref() {
  try {
    return localStorage.getItem(SOUND_PREF) === 'on';
  } catch {
    return false;
  }
}

function saveSoundPref(on) {
  try {
    localStorage.setItem(SOUND_PREF, on ? 'on' : 'off');
  } catch {
    /* private mode: the sound still works for this page view */
  }
}

function audio() {
  if (!audioCtx) {
    const Ctx = window.AudioContext || window.webkitAudioContext;
    if (!Ctx) return null;
    audioCtx = new Ctx();
  }
  return audioCtx;
}

/** Resumes a suspended context (browsers start it suspended) and reports whether it can play. */
async function ensureRunning() {
  const ctx = audio();
  if (!ctx) return false;
  if (ctx.state === 'suspended') {
    try {
      await ctx.resume();
    } catch {
      /* still blocked: nothing to do until the next user gesture */
    }
  }
  return ctx.state === 'running';
}

/** "ตื้ด": one short square-wave tone with a click-free envelope. */
function beep() {
  const ctx = audioCtx;
  if (!ctx || ctx.state !== 'running') return;
  const t = ctx.currentTime;
  const osc = ctx.createOscillator();
  const gain = ctx.createGain();
  osc.type = 'square';
  osc.frequency.setValueAtTime(1046, t); // C6 — cuts through room noise
  gain.gain.setValueAtTime(0.0001, t);
  gain.gain.exponentialRampToValueAtTime(0.22, t + 0.012);
  gain.gain.exponentialRampToValueAtTime(0.0001, t + 0.22);
  osc.connect(gain);
  gain.connect(ctx.destination);
  osc.start(t);
  osc.stop(t + 0.24);
}

function alertBeep({ force = false } = {}) {
  if (!soundOn) return;
  const now = Date.now();
  if (!force && now - lastBeepAt < BEEP_MIN_GAP_MS) return;
  lastBeepAt = now;
  beep();
}

function setSound(on, { save = true, unlock = false } = {}) {
  soundOn = on;
  if (save) saveSoundPref(on);
  const btn = $('btn-sound');
  btn.classList.toggle('on', on);
  btn.textContent = on ? '🔇 ปิดเสียง' : '🔊 เปิดเสียง';
  btn.title = on ? 'ปิดเสียงแจ้งเตือน' : 'เล่นเสียง ตื้ด เมื่อมีแจ้งเตือน';
  $('sound-state').textContent = on ? 'เปิดอยู่' : 'ปิดอยู่';
  if (on && unlock) {
    ensureRunning().then((ok) => {
      if (ok && state?.alarm?.alert) alertBeep({ force: true }); // instant confirmation while an alert is up
    });
  }
}

$('btn-sound').onclick = () => setSound(!soundOn, { unlock: true });
setSound(soundOn, { save: false }); // restore the remembered state; the gesture below unlocks audio

// A remembered preference still needs one gesture before the browser lets audio start.
const unlockSound = () => {
  if (!soundOn) return;
  ensureRunning().then((ok) => {
    if (ok && state?.alarm?.alert) alertBeep({ force: true }); // the alert may have arrived while audio was blocked
  });
};
document.addEventListener('pointerdown', unlockSound, { once: true });
document.addEventListener('keydown', unlockSound, { once: true });

// ---------- live state ----------

function setPill(id, level, text) {
  const el = $(id);
  el.className = `pill ${level}`;
  el.querySelector('span').textContent = text;
}

function render(s) {
  state = s;
  // A new alert (red banner) gets a "ตื้ด". The event listener below covers the
  // message arriving first; alertBeep() throttles so the pair makes one sound.
  const alertOn = Boolean(s.alarm.alert);
  if (alertOn && !alertWasOn) alertBeep();
  alertWasOn = alertOn;

  const doorOpen = s.door === 'open';
  setPill('pill-door', doorOpen ? 'warning' : s.door === 'closed' ? 'good' : '', `สถานะโรงรถ: ${doorOpen ? 'เปิด' : s.door === 'closed' ? 'ปิด' : '–'}`);
  setPill('pill-temp', s.alerts.temp ? 'critical' : s.env.temp != null ? 'good' : '', `อุณหภูมิ: ${s.alerts.temp ? 'สูง' : s.env.temp != null ? 'ปกติ' : '–'}`);
  setPill('pill-tilt', s.alerts.tilt ? 'critical' : s.tilt.value != null ? 'good' : '', `การสั่น: ${s.alerts.tilt ? 'ตรวจพบ!' : s.tilt.value != null ? 'ปกติ' : '–'}`);
  setPill('pill-sensor', s.online.sensor ? 'good' : 'critical', `Sensor node: ${s.online.sensor ? 'ออนไลน์' : 'ออฟไลน์'}`);
  setPill('pill-vision', s.online.vision ? 'good' : 'critical', `กล้อง: ${s.online.vision ? `ออนไลน์${s.vision.fps ? ` · ${s.vision.fps} fps` : ''}` : 'ออฟไลน์'}`);

  $('alarm-banner').hidden = !s.alarm.alert;

  // camera overlays
  const plate = s.parking.plate || s.vision.plate;
  $('plate-tag').hidden = !plate;
  $('plate-tag').textContent = plate ? `ทะเบียน ${plate}` : '';
  $('tag-person').hidden = !s.vision.person;
  $('tag-car').hidden = !s.vision.car;

  // parking card
  $('park-status').textContent = s.parking.occupied ? 'มีรถจอด' : 'ว่าง';
  $('park-plate').textContent = s.parking.plate || '–';
  $('park-since').textContent = s.parking.since ? fmtDateTime(s.parking.since) : '–';

  // Parking history changes when a car parks or leaves.
  const key = `${s.parking.sessionId}|${s.parking.occupied}`;
  if (key !== sessionKey) {
    sessionKey = key;
    loadSessions();
  }

  // tiles
  $('v-temp').textContent = val(s.env.temp, '°C');
  $('v-hum').textContent = val(s.env.hum, '%');
  $('v-tilt').textContent = s.tilt.value == null ? '–' : s.tilt.value ? 'ตรวจพบ' : 'ปกติ';
  $('v-water').textContent = val(s.env.water, '', 0);
  $('v-lux').textContent = val(s.lux.value, ' lx', 0);
  // The ceiling light is on when the garage is lit: lux < 10 means it is off.
  const lightOn = s.lux.value == null ? null : s.lux.value >= 10;
  $('v-light').textContent = lightOn == null ? '–' : lightOn ? 'เปิด' : 'ปิด';
  $('v-light').classList.toggle('on', lightOn === true);
  $('v-light').classList.toggle('off', lightOn === false);
  $('v-door-angle').textContent =
    s.doorTilt.angle == null ? '–' : `${Math.round(s.doorTilt.angle)}° ${s.doorTilt.open ? 'เปิด' : 'ปิด'}`;
  $('v-dist').textContent = val(s.distance.cm, ' cm');
  $('v-temp').parentElement.classList.toggle('alert', s.alerts.temp);
  $('v-tilt').parentElement.classList.toggle('alert', s.alerts.tilt);
  $('v-water').parentElement.classList.toggle('alert', s.alerts.water);
  $('v-door-angle').parentElement.classList.toggle('alert', s.alerts.door);
  $('leds').className = `leds ${s.distance.zone || ''}`;

  // controls
  for (const b of $('light-mode').children) b.classList.toggle('active', b.dataset.mode === s.lightMode);
  $('armed').checked = s.alarm.armed;
  $('armed-label').textContent = s.alarm.armed ? 'เปิดอยู่' : 'ปิดอยู่';
  $('ai-enabled').checked = s.ai.enabled;
  $('ai-label').textContent = s.ai.enabled ? 'เปิดอยู่' : 'ปิดอยู่';
}

// ---------- events ----------

const MAX_EVENTS = 200;
const events = new Map();
const FILTERS = {
  all: () => true,
  door: (ev) => ev.type.startsWith('door_'), // door_open, door_close, door_cmd (feature 3 log)
  alert: (ev) => ev.severity === 'critical',
};
let eventFilter = 'all';

function addEvents(list) {
  for (const ev of list) events.set(ev.id, ev);
  if (events.size > MAX_EVENTS) {
    const oldest = [...events.values()].sort((a, b) => a.ts - b.ts).slice(0, events.size - MAX_EVENTS);
    for (const ev of oldest) events.delete(ev.id);
  }
  renderEvents();
}

function renderEvents() {
  const list = $('events');
  list.replaceChildren();
  const shown = [...events.values()]
    .filter(FILTERS[eventFilter])
    .sort((a, b) => b.ts - a.ts)
    .slice(0, 40);
  $('events-empty').hidden = shown.length > 0;
  for (const ev of shown) {
    const li = document.createElement('li');
    li.className = ev.severity;
    const dot = document.createElement('span');
    dot.className = 'dot';
    const msg = document.createElement('span');
    msg.textContent = ev.message;
    const time = document.createElement('span');
    time.className = 'time';
    time.textContent = fmtTime(ev.ts);
    li.append(dot, msg, time);
    if (ev.ai_message) {
      const ai = document.createElement('div');
      ai.className = 'ai';
      ai.textContent = `🤖 ${ev.ai_message}`;
      li.append(ai);
    }
    if (ev.snapshot) li.append(snapLink(ev.snapshot));
    list.append(li);
  }
}

for (const b of $('event-filter').children) {
  b.onclick = () => {
    eventFilter = b.dataset.filter;
    for (const o of $('event-filter').children) o.classList.toggle('active', o === b);
    renderEvents();
  };
}

// ---------- parking history ----------

function snapLink(file) {
  const a = document.createElement('a');
  a.className = 'snap';
  a.href = `/snapshots/${encodeURIComponent(file)}`;
  a.target = '_blank';
  a.textContent = '📷 ดูภาพ';
  return a;
}

async function loadSessions() {
  let rows;
  try {
    rows = await api('/api/sessions?limit=20');
  } catch (err) {
    console.error(err);
    return;
  }
  const body = $('sessions-table').tBodies[0];
  body.replaceChildren();
  for (const s of rows) {
    const tr = body.insertRow();
    tr.insertCell().textContent = fmtDateTime(s.entered_at);
    const left = tr.insertCell();
    left.textContent = s.left_at ? fmtDateTime(s.left_at) : 'ยังจอดอยู่';
    left.classList.toggle('now', !s.left_at);
    tr.insertCell().textContent = fmtDuration((s.left_at ?? Date.now()) - s.entered_at);
    const snap = tr.insertCell();
    if (s.snapshot) snap.append(snapLink(s.snapshot));
    else snap.textContent = '–';
  }
  $('sessions-table').hidden = rows.length === 0;
  $('sessions-empty').hidden = rows.length > 0;
}

// ---------- camera ----------
// The vision service (FastAPI) streams annotated MJPEG straight to the browser,
// so the Express server is not in the live-view path. If the stream cannot be
// opened we fall back to polling the still frame the server keeps in memory.

const STILL_FALLBACK_MS = 1000;
let stillTimer = null;

function showCamera(on) {
  $('camera-img').hidden = !on;
  $('camera-empty').hidden = on;
}

function pollStill() {
  const img = new Image();
  img.onload = () => {
    $('camera-img').src = img.src;
    showCamera(true);
  };
  img.onerror = () => showCamera(false);
  img.src = `/camera/latest.jpg?t=${Date.now()}`;
}

async function startCamera() {
  const cfg = await api('/api/config').catch(() => ({}));
  const port = cfg.visionPort || 8000;
  // Same host as the dashboard by default; override with VISION_PUBLIC_URL.
  const url = cfg.visionStreamUrl || `http://${location.hostname}:${port}/stream`;
  const img = $('camera-img');
  img.onload = () => showCamera(true);
  img.onerror = () => {
    if (stillTimer) return; // already falling back
    showCamera(false);
    pollStill();
    stillTimer = setInterval(pollStill, STILL_FALLBACK_MS);
  };
  img.src = url;
}

// ---------- controls ----------

$('btn-open').onclick = (e) => command(e.currentTarget, '/api/door', { action: 'open' });
$('btn-close').onclick = (e) => command(e.currentTarget, '/api/door', { action: 'close' });
$('btn-ack').onclick = (e) => command(e.currentTarget, '/api/alarm/ack', {});
$('armed').onchange = async (e) => {
  const box = e.currentTarget;
  if (!(await command(box, '/api/alarm/arm', { armed: box.checked }))) box.checked = !box.checked;
};
$('ai-enabled').onchange = async (e) => {
  const box = e.currentTarget;
  if (!(await command(box, '/api/ai', { enabled: box.checked }))) box.checked = !box.checked;
};
for (const b of $('light-mode').children) b.onclick = () => command(b, '/api/light', { mode: b.dataset.mode });

// ---------- history charts (small multiples, shared crosshair) ----------

const SERIES = [
  { key: 'temp', label: 'อุณหภูมิ', unit: '°C', color: '--series-temp', digits: 1 },
  { key: 'hum', label: 'ความชื้น', unit: '%', color: '--series-hum', digits: 1 },
  { key: 'tilt', label: 'การสั่น/การเอียง', unit: '', color: '--series-tilt', digits: 0 },
  { key: 'lux', label: 'ความสว่าง', unit: ' lx', color: '--series-lux', digits: 0 },
];
const SVG = 'http://www.w3.org/2000/svg';
const M = { l: 40, r: 44, t: 10, b: 22 };
let rangeMin = 60;
let readings = [];
const charts = []; // { key, svg, x, y, hair, dot }

function el(name, attrs, parent) {
  const e = document.createElementNS(SVG, name);
  for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v);
  parent?.append(e);
  return e;
}

function niceTicks(min, max, n = 3) {
  const step0 = (max - min) / n || 1;
  const mag = 10 ** Math.floor(Math.log10(step0));
  const step = [1, 2, 5, 10].map((m) => m * mag).find((s) => s >= step0);
  const lo = Math.floor(min / step) * step;
  const ticks = [];
  for (let v = lo; v <= max + step / 2; v += step) ticks.push(+v.toFixed(6));
  return ticks;
}

function drawCharts() {
  charts.length = 0;
  const color = (v) => getComputedStyle(document.documentElement).getPropertyValue(v).trim();
  const t0 = Date.now() - rangeMin * 60000;
  const t1 = Date.now();

  for (const s of SERIES) {
    const plot = document.querySelector(`.chart[data-key="${s.key}"] .plot`);
    plot.replaceChildren();
    const W = plot.clientWidth;
    const H = plot.clientHeight;
    const svg = el('svg', { viewBox: `0 0 ${W} ${H}`, role: 'img', 'aria-label': `${s.label} ย้อนหลัง ${rangeMin} นาที` }, plot);
    const pts = readings.filter((r) => r[s.key] != null);

    if (!pts.length) {
      el('text', { x: W / 2, y: H / 2, 'text-anchor': 'middle', class: 'empty' }, svg).textContent = 'ยังไม่มีข้อมูล';
      continue;
    }

    const vals = pts.map((r) => r[s.key]);
    let lo = Math.min(...vals);
    let hi = Math.max(...vals);
    if (s.key === 'tilt') { lo = 0; hi = 1; } // digital switch: keep a fixed 0/1 axis
    else if (hi - lo < 1e-9) { lo -= 1; hi += 1; }
    const ticks = niceTicks(lo, hi);
    lo = Math.min(lo, ticks[0]);
    hi = Math.max(hi, ticks[ticks.length - 1]);

    const x = (ts) => M.l + ((ts - t0) / (t1 - t0)) * (W - M.l - M.r);
    const y = (v) => H - M.b - ((v - lo) / (hi - lo)) * (H - M.t - M.b);

    for (const t of ticks) {
      el('line', { x1: M.l, x2: W - M.r, y1: y(t), y2: y(t), class: 'grid' }, svg);
      el('text', { x: M.l - 6, y: y(t) + 4, 'text-anchor': 'end', class: 'axis' }, svg).textContent = t;
    }
    for (const [ts, anchor] of [[t0, 'start'], [(t0 + t1) / 2, 'middle'], [t1, 'end']]) {
      el('text', { x: x(ts), y: H - 4, 'text-anchor': anchor, class: 'axis' }, svg).textContent = fmtTime(ts);
    }

    // Break the line where readings are missing for more than 3 buckets.
    const gap = ((t1 - t0) / 120) * 3;
    let d = '';
    pts.forEach((r, i) => {
      const move = i === 0 || r.ts - pts[i - 1].ts > gap;
      d += `${move ? 'M' : 'L'}${x(r.ts).toFixed(1)},${y(r[s.key]).toFixed(1)}`;
    });
    const stroke = color(s.color);
    el('path', { d, class: 'line', stroke }, svg);

    // Direct label on the latest value only.
    const last = pts[pts.length - 1];
    el('circle', { cx: x(last.ts), cy: y(last[s.key]), r: 4, fill: stroke, stroke: color('--surface'), 'stroke-width': 2 }, svg);
    el('text', { x: x(last.ts) + 8, y: y(last[s.key]) + 4, class: 'end-label' }, svg).textContent =
      last[s.key].toFixed(s.digits);

    const hair = el('line', { y1: M.t, y2: H - M.b, class: 'hair', visibility: 'hidden' }, svg);
    const dot = el('circle', { r: 4, fill: stroke, stroke: color('--surface'), 'stroke-width': 2, visibility: 'hidden' }, svg);
    const hit = el('rect', { x: M.l, y: 0, width: Math.max(0, W - M.l - M.r), height: H, fill: 'transparent' }, svg);
    hit.addEventListener('pointermove', (e) => hover(e, x, t0, t1, W));
    hit.addEventListener('pointerleave', unhover);
    charts.push({ s, x, y, hair, dot });
  }
}

function hover(e, x, t0, t1, W) {
  const box = e.currentTarget.getBoundingClientRect();
  const ts = t0 + ((e.clientX - box.left) / box.width) * (t1 - t0);
  let best = null;
  for (const r of readings) if (!best || Math.abs(r.ts - ts) < Math.abs(best.ts - ts)) best = r;
  if (!best) return;

  for (const c of charts) {
    const v = best[c.s.key];
    const cx = c.x(best.ts);
    c.hair.setAttribute('x1', cx);
    c.hair.setAttribute('x2', cx);
    c.hair.setAttribute('visibility', 'visible');
    c.dot.setAttribute('visibility', v == null ? 'hidden' : 'visible');
    if (v != null) { c.dot.setAttribute('cx', cx); c.dot.setAttribute('cy', c.y(v)); }
  }

  const tip = $('tooltip');
  tip.replaceChildren();
  const t = document.createElement('div');
  t.className = 't';
  t.textContent = fmtDateTime(best.ts);
  tip.append(t);
  const color = (v) => getComputedStyle(document.documentElement).getPropertyValue(v).trim();
  for (const s of SERIES) {
    const row = document.createElement('div');
    row.className = 'row';
    const key = document.createElement('span');
    key.className = 'key';
    key.style.background = color(s.color);
    const b = document.createElement('b');
    b.textContent = best[s.key] == null ? '–' : `${best[s.key].toFixed(s.digits)}${s.unit}`;
    const name = document.createElement('span');
    name.textContent = s.label;
    row.append(key, b, name);
    tip.append(row);
  }
  const card = document.querySelector('.charts-card').getBoundingClientRect();
  tip.hidden = false;
  const left = Math.min(e.clientX - card.left + 14, card.width - tip.offsetWidth - 8);
  tip.style.left = `${left}px`;
  tip.style.top = `${box.top - card.top + 10}px`;
}

function unhover() {
  $('tooltip').hidden = true;
  for (const c of charts) {
    c.hair.setAttribute('visibility', 'hidden');
    c.dot.setAttribute('visibility', 'hidden');
  }
}

function renderTable() {
  const table = $('readings-table');
  table.replaceChildren();
  const head = table.insertRow();
  for (const h of ['เวลา', 'อุณหภูมิ (°C)', 'ความชื้น (%)', 'การสั่น (SW-520D)', 'ระดับน้ำ', 'ความสว่าง (lx)']) {
    const th = document.createElement('th');
    th.textContent = h;
    head.append(th);
  }
  for (const r of [...readings].reverse()) {
    const row = table.insertRow();
    const tilt = r.tilt == null ? '–' : r.tilt ? 'ตรวจพบ' : 'ปกติ';
    for (const v of [fmtDateTime(r.ts), r.temp, r.hum, tilt, r.water, r.lux]) row.insertCell().textContent = v ?? '–';
  }
}

async function loadReadings() {
  $('charts').classList.add('loading');
  try {
    readings = await api(`/api/readings?minutes=${rangeMin}`);
  } catch (err) {
    console.error(err);
    return; // keep the last charts; the connection banner explains why
  } finally {
    $('charts').classList.remove('loading');
  }
  drawCharts();
  renderTable();
}

for (const b of $('range').children) {
  b.onclick = () => {
    rangeMin = Number(b.dataset.min);
    for (const o of $('range').children) o.classList.toggle('active', o === b);
    loadReadings();
  };
}
$('range').children[0].classList.add('active');

let resizeTimer;
window.addEventListener('resize', () => {
  clearTimeout(resizeTimer);
  resizeTimer = setTimeout(drawCharts, 150);
});
matchMedia('(prefers-color-scheme: dark)').addEventListener('change', drawCharts);

// ---------- boot ----------

const loadEvents = async () => addEvents(await api(`/api/events?limit=${MAX_EVENTS}`));

(async () => {
  render(await api('/api/state')); // also loads the parking history
  await loadEvents();
  loadReadings();

  const es = new EventSource('/api/stream');
  es.addEventListener('state', (e) => render(JSON.parse(e.data)));
  es.addEventListener('event', (e) => {
    const ev = JSON.parse(e.data);
    addEvents([ev]);
    if (ev.severity === 'critical') alertBeep();
  });

  // The browser reconnects by itself. Events sent while we were away are not replayed: fetch them.
  let lost = false;
  es.onerror = () => {
    lost = true;
    $('conn-banner').hidden = false;
  };
  es.onopen = () => {
    if (!lost) return;
    lost = false;
    $('conn-banner').hidden = true;
    loadEvents().catch(console.error);
    loadReadings();
    loadSessions();
  };

  startCamera();
  setInterval(loadReadings, 30000);
  setInterval(loadSessions, 60000); // keeps "ระยะเวลา" of the parked car current
})();
