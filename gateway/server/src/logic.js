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
const DOOR_HYST_DEG = 10; // MPU-6050: once open, the door must come back below (DOOR_OPEN_DEG - this) to count as closed

/** Emits 'state' (full live state) and 'event' (one event row) for the dashboard. */
export const bus = new EventEmitter();

export const state = {
  online: { sensor: false, vision: false },
  env: { temp: null, hum: null, water: null, ts: null },
  tilt: { value: null, ts: null }, // SW-520D: 0 = normal, 1 = tilt/vibration detected
  lux: { value: null, ts: null }, // BH1750: illuminance in lux
  doorTilt: { angle: null, gyro: null, open: null, ts: null }, // MPU-6050 on the door leaf
  distance: { cm: null, zone: null, ts: null },
  door: 'unknown', // servo position reported by the sensor node
  light: 'off',
  lightMode: store.getSetting('lightMode', 'auto'), // auto | on | off
  alarm: { armed: store.getSetting('armed', false), alert: false }, // alert = red banner until acknowledged
  ai: { enabled: store.getSetting('aiEnabled', true), configured: Boolean(config.gemini.apiKey) }, // Gemini analysis
  vision: { person: false, car: false, plate: null, conf: null, ts: null },
  parking: { occupied: false, plate: null, since: null, snapshot: null, sessionId: null },
  alerts: { tilt: false, temp: false, water: false, door: false }, // door = forced open while the servo says closed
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
  if (!state.ai.enabled) return; // AI analysis turned off from the dashboard: keep the alert only
  const now = Date.now();
  if (now - (lastAi.get(type) || 0) < AI_COOLDOWN_MS) return;
  lastAi.set(type, now);
  analyzeAnomaly({
    type,
    detail,
    sensors: { env: state.env, tilt: state.tilt, lux: state.lux, door: state.door, doorTilt: state.doorTilt, vision: state.vision },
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

// Gemini analysis can be turned off (e.g. to stop API requests); alerts still fire.
export function setAiEnabled(enabled) {
  state.ai.enabled = enabled;
  store.setSetting('aiEnabled', enabled);
  addEvent('ai', 'info', enabled ? 'เปิดการวิเคราะห์ด้วย AI (Gemini)' : 'ปิดการวิเคราะห์ด้วย AI (Gemini)');
  emitState();
}

// Anti-theft (feature 3): the camera sees a person while the system is armed.
function intrusion(reason) {
  setAlert(true);
  addAnomaly('intrusion', `ขโมยเข้า! ${reason}`, `ระบบกันขโมยเปิดอยู่ และ${reason}`);
}

// ---------- door (feature 5) ----------

let doorChangedAt = 0; // last door command or reported change: the door is still moving for a moment

export function commandDoor(action) {
  doorChangedAt = Date.now();
  publish(TOPICS.cmdDoor, action);
  addEvent('door_cmd', 'info', action === 'open' ? 'สั่งเปิดประตูจาก dashboard' : 'สั่งปิดประตูจาก dashboard');
}

export function onDoor({ state: door }) {
  if (door === state.door) return;
  const prev = state.door;
  state.door = door;
  doorChangedAt = Date.now();
  emitState();
  if (prev === 'unknown') return; // first report after boot, not a real change

  if (door === 'open') addEvent('door_open', 'warning', 'ประตูโรงรถเปิด', { withSnapshot: true });
  else addEvent('door_close', 'info', 'ประตูโรงรถปิด');
}

// MPU-6050 on the door leaf (vision.py): angle from vertical, 0 = closed, ~90 = fully open.
export function onDoorAngle({ angle, gyro }) {
  if (angle == null) return;
  const wasOpen = state.doorTilt.open;
  const open = wasOpen ? angle > T.doorOpenDeg - DOOR_HYST_DEG : angle >= T.doorOpenDeg;
  state.doorTilt = { angle, gyro: gyro ?? null, open, ts: Date.now() };
  checkForcedDoor();
  emitState();
}

// Break-in: the servo was told "closed" but the door leaf is physically tilted open,
// so somebody pushed or pried it open. Raised whether or not ระบบกันขโมย is armed.
function checkForcedDoor() {
  const forced = state.door === 'closed' && state.doorTilt.open;
  if (!forced) {
    if (state.alerts.door) {
      state.alerts.door = false;
      addEvent('door_forced', 'info', 'ประตูกลับมาอยู่ในตำแหน่งปิด');
    }
    return;
  }
  if (state.alerts.door || Date.now() - doorChangedAt < T.doorGraceMs) return;
  state.alerts.door = true;
  const { angle, gyro } = state.doorTilt;
  setAlert(true);
  addAnomaly(
    'door_forced',
    `ขโมยเข้า! ประตูถูกเปิดทั้งที่ระบบสั่งปิดไว้ (เอียง ${angle}°)`,
    `ระบบสั่งปิดประตูโรงรถไว้ (servo อยู่ตำแหน่งปิด) แต่เซนเซอร์ MPU-6050 ที่ติดบนบานประตูวัดได้ว่าประตูเอียงเปิด ${angle}° ` +
      `(อัตราหมุน ${gyro ?? '-'}°/s) แปลว่ามีคนดัน/งัดประตูเปิดเอง ไม่ได้เปิดจากระบบ`
  );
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

// BH1750 illuminance from the vision service (I2C on the Pi). Displayed live and
// stored with the next `garage/sensor/env` reading, like the SW-520D tilt value.
export function onLux({ lux }) {
  const value = Number(lux);
  if (lux == null || !Number.isFinite(value)) return;
  state.lux = { value, ts: Date.now() };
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
    lux: state.lux.value,
  });
  if (env.temp != null)
    checkThreshold('temp', env.temp > T.tempHigh, `อุณหภูมิสูงผิดปกติ ${env.temp}°C`, 'อุณหภูมิกลับมาปกติ', false);
  if (env.water != null)
    checkThreshold('water', env.water > T.water, `ตรวจพบน้ำท่วมพื้นโรงรถ (ระดับ ${env.water})`, 'ระดับน้ำกลับมาปกติ', false);
  emitState();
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
  // The BH1750 only reports brightness on the dashboard; any motion turns the light on.
  setLight(true);
  addEvent('light', 'info', 'เปิดไฟเพดานอัตโนมัติ (ตรวจพบคน/รถ)');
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
