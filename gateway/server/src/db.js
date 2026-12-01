import fs from 'node:fs';
import path from 'node:path';
import Database from 'better-sqlite3';
import { config } from './config.js';

fs.mkdirSync(path.join(config.dataDir, 'snapshots'), { recursive: true });

const db = new Database(path.join(config.dataDir, 'garage.db'));
db.pragma('journal_mode = WAL');

db.exec(`
  CREATE TABLE IF NOT EXISTS readings (
    id INTEGER PRIMARY KEY,
    ts INTEGER NOT NULL,
    temp REAL, hum REAL, water INTEGER, tilt INTEGER, lux REAL
  );
  CREATE INDEX IF NOT EXISTS idx_readings_ts ON readings(ts);

  CREATE TABLE IF NOT EXISTS events (
    id INTEGER PRIMARY KEY,
    ts INTEGER NOT NULL,
    type TEXT NOT NULL,          -- parked, left, door_open, door_close, intrusion, door_forced, tilt, ...
    severity TEXT NOT NULL,      -- info | warning | critical
    message TEXT NOT NULL,
    ai_message TEXT,
    snapshot TEXT
  );
  CREATE INDEX IF NOT EXISTS idx_events_ts ON events(ts);

  CREATE TABLE IF NOT EXISTS parking_sessions (
    id INTEGER PRIMARY KEY,
    plate TEXT,
    entered_at INTEGER NOT NULL,
    left_at INTEGER,
    snapshot TEXT
  );

  CREATE TABLE IF NOT EXISTS settings (key TEXT PRIMARY KEY, value TEXT);
`);

// Older garage.db files may miss a column: add the ones added since they were created.
// Removed columns (`smoke` from the MQ-2) are left in place; nothing reads them any more.
const readingCols = db.prepare('PRAGMA table_info(readings)').all().map((c) => c.name);
if (!readingCols.includes('tilt')) db.exec('ALTER TABLE readings ADD COLUMN tilt INTEGER');
if (!readingCols.includes('lux')) db.exec('ALTER TABLE readings ADD COLUMN lux REAL');

const stmts = {
  insertReading: db.prepare(
    'INSERT INTO readings (ts, temp, hum, water, tilt, lux) VALUES (@ts, @temp, @hum, @water, @tilt, @lux)'
  ),
  insertEvent: db.prepare(
    'INSERT INTO events (ts, type, severity, message, snapshot) VALUES (@ts, @type, @severity, @message, @snapshot)'
  ),
  setAiMessage: db.prepare('UPDATE events SET ai_message = ? WHERE id = ?'),
  getEvent: db.prepare('SELECT * FROM events WHERE id = ?'),
  recentEvents: db.prepare('SELECT * FROM events ORDER BY ts DESC LIMIT ?'),
  openSession: db.prepare(
    'INSERT INTO parking_sessions (plate, entered_at, snapshot) VALUES (?, ?, ?)'
  ),
  closeSession: db.prepare('UPDATE parking_sessions SET left_at = ? WHERE id = ?'),
  setSessionPlate: db.prepare('UPDATE parking_sessions SET plate = ? WHERE id = ?'),
  activeSession: db.prepare(
    'SELECT * FROM parking_sessions WHERE left_at IS NULL ORDER BY entered_at DESC LIMIT 1'
  ),
  recentSessions: db.prepare('SELECT * FROM parking_sessions ORDER BY entered_at DESC LIMIT ?'),
  getSetting: db.prepare('SELECT value FROM settings WHERE key = ?'),
  setSetting: db.prepare(
    'INSERT INTO settings (key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value'
  ),
};

export const store = {
  addReading: (r) => stmts.insertReading.run(r),

  addEvent(e) {
    const row = { snapshot: null, ...e };
    const { lastInsertRowid } = stmts.insertEvent.run(row);
    return stmts.getEvent.get(lastInsertRowid);
  },
  setAiMessage(id, text) {
    stmts.setAiMessage.run(text, id);
    return stmts.getEvent.get(id);
  },
  recentEvents: (limit = 30) => stmts.recentEvents.all(limit),

  openSession: (plate, ts, snapshot) => stmts.openSession.run(plate, ts, snapshot).lastInsertRowid,
  closeSession: (id, ts) => stmts.closeSession.run(ts, id),
  setSessionPlate: (id, plate) => stmts.setSessionPlate.run(plate, id),
  activeSession: () => stmts.activeSession.get(),
  recentSessions: (limit = 20) => stmts.recentSessions.all(limit),

  getSetting(key, def) {
    const row = stmts.getSetting.get(key);
    return row ? JSON.parse(row.value) : def;
  },
  setSetting: (key, value) => stmts.setSetting.run(key, JSON.stringify(value)),

  // Averaged into ~`points` buckets so the chart stays light.
  readingsSince(sinceTs, points = 120) {
    const bucket = Math.max(1000, Math.floor((Date.now() - sinceTs) / points));
    return db
      .prepare(
        `SELECT (ts / @bucket) * @bucket AS ts,
                ROUND(AVG(temp), 1) AS temp, ROUND(AVG(hum), 1) AS hum,
                ROUND(AVG(tilt)) AS tilt, ROUND(AVG(water)) AS water, ROUND(AVG(lux), 1) AS lux
         FROM readings WHERE ts >= @sinceTs
         GROUP BY ts / @bucket ORDER BY ts`
      )
      .all({ bucket, sinceTs });
  },
};
