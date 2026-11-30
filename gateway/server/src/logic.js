import fs from 'node:fs';
import path from 'node:path';
import { EventEmitter } from 'node:events';
import { config, TOPICS } from './config.js';
import { store } from './db.js';
import { visionFrame } from './vision.js';
import { analyzeAnomaly } from './gemini.js';
import { writeReading } from './tsdb.js';

const T = config.thresholds;
const PARK_SETTLE_MS = 3000; // distance must stay on one side of the threshold this long
const AI_COOLDOWN_MS = 60000; // per anomaly type

/** Emits 'state' (full live state) and 'event' (one event row) for the dashboard. */
export const bus = new EventEmitter();

export const state = {
  online: { sensor: false, vision: false },
  env: { temp: null, hum: null, water: null, ts: null },
  tilt: { value: null, ts: null }, // SW-520D: 0 = normal, 1 = tilt/vibration detected
  lux: null,
  distance: { cm: null, zone: null, ts: null },
  door: 'unknown', // servo position reported by the sensor node
  light: 'off',
  lightMode: store.getSetting('lightMode', 'auto'), // auto | on | off
  alarm: { armed: store.getSetting('armed', false), alert: false }, // alert = red banner until acknowledged
  vision: { person: false, car: false, plate: null, conf: null, ts: null },
  parking: { occupied: false, plate: null, since: null, snapshot: null, sessionId: null },
  alerts: { tilt: false, temp: false, water: false },
};

let publish = () => {};
export function setPublisher(fn) {
  publish = fn;
}

const emitState = () => bus.emit('state', state);

// ---------- helpers ----------

function snapshot() {
  const jpeg = visionFrame.jpeg(); // the still the vision service published last
  if (!jpeg) return null;
  const name = `${new Date().toISOString().replace(/[:.]/g, '-')}.jpg`;
  fs.writeFileSync(path.join(config.dataDir, 'snapshots', name), jpeg);
  return name;
}

function addEvent(type, severity, message, { withSnapshot = false } = {}) {
  const ev = store.addEvent({
    ts: Date.now(),
    type,
    severity,
    message,
    snapshot: withSnapshot ? snapshot() : null,
  });
  bus.emit('event', ev);
  return ev;
}

const lastAi = new Map();
/** Event + background Gemini analysis that is attached to the event when it returns. */
function addAnomaly(type, message, detail) {
  const ev = addEvent(type, 'critical', message, { withSnapshot: true });
  const now = Date.now();
  if (now - (lastAi.get(type) || 0) < AI_COOLDOWN_MS) return;
  lastAi.set(type, now);
  analyzeAnomaly({
    type,
    detail,
    sensors: { env: state.env, tilt: state.tilt, lux: state.lux, door: state.door, vision: state.vision },
    imagePath: ev.snapshot ? path.join(config.dataDir, 'snapshots', ev.snapshot) : null,
  }).then((text) => {
    if (text) bus.emit('event', store.setAiMessage(ev.id, text));
  });
}

// ---------- alarm (dashboard alert, no physical siren) ----------

export function setAlert(on) {
  state.alarm.alert = on;
  emitState();
}

export function setArmed(armed) {
  state.alarm.armed = armed;
  store.setSetting('armed', armed);
  if (!armed && state.alarm.alert) setAlert(false);
  addEvent('alarm', 'info', armed ? 'เปิดระบบกันขโมย' : 'ปิดระบบกันขโมย');
  emitState();
}

// Anti-theft (feature 3): the camera sees a person while the system is armed.
function intrusion(reason) {
  setAlert(true);
  addAnomaly('intrusion', `ขโมยเข้า! ${reason}`, `ระบบกันขโมยเปิดอยู่ และ${reason}`);
}

// ---------- door (feature 5) ----------

export function commandDoor(action) {
  publish(TOPICS.cmdDoor, action);
  addEvent('door_cmd', 'info', action === 'open' ? 'สั่งเปิดประตูจาก dashboard' : 'สั่งปิดประตูจาก dashboard');
}

export function onDoor({ state: door }) {
  if (door === state.door) return;
  const prev = state.door;
  state.door = door;
  emitState();
  if (prev === 'unknown') return; // first report after boot, not a real change

  if (door === 'open') addEvent('door_open', 'warning', 'ประตูโรงรถเปิด', { withSnapshot: true });
  else addEvent('door_close', 'info', 'ประตูโรงรถปิด');
}

// ---------- environment (feature 2) ----------

function checkThreshold(key, isBad, onMsg, offMsg, raiseAlert) {
  if (isBad && !state.alerts[key]) {
    state.alerts[key] = true;
    addAnomaly(key, onMsg, onMsg);
    if (raiseAlert) setAlert(true);
  } else if (!isBad && state.alerts[key]) {
    state.alerts[key] = false;
    addEvent(key, 'info', offMsg);
  }
}

// SW-520D tilt/vibration switch on the sensor node: 0 = normal, 1 = tilted/shaken.
// The firmware is not modified, so the value may arrive either on its own topic
// (garage/sensor/tilt) or as a `tilt` field inside the env payload; both are accepted.
function updateTilt(value) {
  if (value == null) return;
  const tilt = value ? 1 : 0;
  state.tilt = { value: tilt, ts: Date.now() };
  checkThreshold(
    'tilt',
    tilt === 1,
    'ตรวจพบการสั่น/การเอียง (SW-520D)',
    'สถานะการสั่น/การเอียงกลับมาปกติ',
    true
  );
}

export function onTilt({ tilt }) {
  updateTilt(tilt);
  emitState();
}

export function onEnv(env) {
  updateTilt(env.tilt); // harmless when the field is absent
  state.env = {
    temp: env.temp ?? null,
    hum: env.hum ?? null,
    water: env.water ?? null,
    ts: Date.now(),
  };
  writeReading({
    ts: state.env.ts,
    temp: state.env.temp,
    hum: state.env.hum,
    water: state.env.water,
    tilt: state.tilt.value,
    lux: state.lux,
  });
  if (env.temp != null)
    checkThreshold('temp', env.temp > T.tempHigh, `อุณหภูมิสูงผิดปกติ ${env.temp}°C`, 'อุณหภูมิกลับมาปกติ', false);
  if (env.water != null)
    checkThreshold('water', env.water > T.water, `ตรวจพบน้ำท่วมพื้นโรงรถ (ระดับ ${env.water})`, 'ระดับน้ำกลับมาปกติ', false);
  emitState();
}

export function onLux({ lux }) {
  state.lux = lux;
}

// ---------- ceiling light (feature 6) ----------

let lastMotionAt = 0;

function setLight(on) {
  const next = on ? 'on' : 'off';
  if (state.light === next) return;
  state.light = next;
  publish(TOPICS.cmdLight, next);
  emitState();
}

function motion() {
  lastMotionAt = Date.now();
  if (state.lightMode !== 'auto' || state.light === 'on') return;
  // Only check darkness before switching on: once the lamp is on it brightens the room itself.
  if (state.lux == null || state.lux < T.luxDark) {
    setLight(true);
    addEvent('light', 'info', 'เปิดไฟเพดานอัตโนมัติ (ตรวจพบคน/รถ)');
  }
}

export function setLightMode(mode) {
  state.lightMode = mode;
  store.setSetting('lightMode', mode);
  if (mode === 'on') setLight(true);
  if (mode === 'off') setLight(false);
  emitState();
}

setInterval(() => {
  if (state.lightMode === 'auto' && state.light === 'on' && Date.now() - lastMotionAt > T.lightTimeoutMs) {
    setLight(false);
  }
}, 1000);

// ---------- parking (features 1, 4) ----------

// Recent plate reads, voted on when the car settles.
const plateReads = [];

function bestPlate() {
  const since = Date.now() - 60000;
  const counts = new Map();
  for (const r of plateReads) if (r.ts >= since) counts.set(r.plate, (counts.get(r.plate) || 0) + r.conf);
  let best = null;
  for (const [plate, score] of counts) if (!best || score > best.score) best = { plate, score };
  return best?.plate ?? null;
}

let pending = { occupied: null, since: 0 };
let lastCm = null;

export function onDistance({ cm, zone }) {
  state.distance = { cm, zone, ts: Date.now() };
  if (lastCm != null && Math.abs(cm - lastCm) > 2 && cm < 200) motion(); // car moving
  lastCm = cm;

  const occupied = cm <= T.parkedCm;
  if (occupied === state.parking.occupied) {
    pending.occupied = null;
  } else if (pending.occupied !== occupied) {
    pending = { occupied, since: Date.now() };
  } else if (Date.now() - pending.since >= PARK_SETTLE_MS) {
    pending.occupied = null;
    occupied ? carParked() : carLeft();
  }
  emitState();
}

function carParked() {
  const plate = bestPlate();
  const ev = addEvent('parked', 'info', `จอดรถ${plate ? ` ทะเบียน ${plate}` : ''}`, { withSnapshot: true });
  const sessionId = store.openSession(plate, ev.ts, ev.snapshot);
  state.parking = { occupied: true, plate, since: ev.ts, snapshot: ev.snapshot, sessionId };
}

function carLeft() {
  const { sessionId, plate } = state.parking;
  if (sessionId) store.closeSession(sessionId, Date.now());
  state.parking = { occupied: false, plate: null, since: null, snapshot: null, sessionId: null };
  addEvent('left', 'info', `รถออกจากโรงรถ${plate ? ` (${plate})` : ''}`);
}

let prevVision = { person: false, car: false };

export function onVision(v) {
  state.vision = { ...v, ts: Date.now() };
  if (v.plate) plateReads.push({ plate: v.plate, conf: v.conf ?? 0.5, ts: Date.now() });
  while (plateReads.length > 50) plateReads.shift();

  if (v.person || v.car) motion();
  if (v.car && !prevVision.car && !state.parking.occupied) addEvent('car_in', 'info', 'รถกำลังเข้าโรงรถ');
  if (v.person && !prevVision.person && state.alarm.armed) intrusion('กล้องตรวจพบบุคคลในโรงรถ');

  // Plate often gets read only after the car has stopped: fill it in.
  if (state.parking.occupied && !state.parking.plate) {
    const plate = bestPlate();
    if (plate) {
      state.parking.plate = plate;
      store.setSessionPlate(state.parking.sessionId, plate);
    }
  }
  prevVision = v;
  emitState();
}

export function onStatus(who, online) {
  state.online[who] = online;
  emitState();
}

export function onActuators(a) {
  if (a.light) state.light = a.light;
  emitState();
}

// Restore an open parking session after a server restart.
const active = store.activeSession();
if (active) {
  state.parking = {
    occupied: true,
    plate: active.plate,
    since: active.entered_at,
    snapshot: active.snapshot,
    sessionId: active.id,
  };
}
