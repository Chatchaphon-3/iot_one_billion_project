// Time-series storage for sensor readings.
// InfluxDB 2.x when INFLUX_URL is set (plain HTTP API, no client library),
// otherwise the SQLite `readings` table. SQLite always gets a copy as a backup.
import { config } from './config.js';
import { store } from './db.js';

const { url, token, org, bucket } = config.influx;
const enabled = Boolean(url && token);
const MEASUREMENT = 'garage_env';
const FIELDS = ['temp', 'hum', 'tilt', 'water', 'lux'];

if (enabled) console.log(`[tsdb] InfluxDB ${url} bucket=${bucket}`);
else console.log('[tsdb] InfluxDB not configured, history comes from SQLite');

const headers = { Authorization: `Token ${token}` };

export async function writeReading(r) {
  store.addReading(r);
  if (!enabled) return;

  const fields = FIELDS.filter((k) => r[k] != null && Number.isFinite(r[k]))
    .map((k) => `${k}=${r[k]}`)
    .join(',');
  if (!fields) return;
  try {
    const res = await fetch(
      `${url}/api/v2/write?org=${encodeURIComponent(org)}&bucket=${encodeURIComponent(bucket)}&precision=ms`,
      { method: 'POST', headers: { ...headers, 'Content-Type': 'text/plain' }, body: `${MEASUREMENT},node=esp32 ${fields} ${r.ts}` }
    );
    if (!res.ok) console.error('[tsdb] write', res.status, await res.text());
  } catch (err) {
    console.error('[tsdb] write', err.message);
  }
}

/** Readings since `sinceTs`, averaged into ~`points` buckets: [{ts, temp, hum, tilt, water, lux}] */
export async function readingsSince(sinceTs, points = 120) {
  if (!enabled) return store.readingsSince(sinceTs, points);

  const everySec = Math.max(1, Math.floor((Date.now() - sinceTs) / points / 1000));
  const flux = `
    from(bucket: "${bucket}")
      |> range(start: ${new Date(sinceTs).toISOString()})
      |> filter(fn: (r) => r._measurement == "${MEASUREMENT}")
      |> aggregateWindow(every: ${everySec}s, fn: mean, createEmpty: false)
      |> pivot(rowKey: ["_time"], columnKey: ["_field"], valueColumn: "_value")
      |> keep(columns: ["_time", ${FIELDS.map((f) => `"${f}"`).join(', ')}])
      |> sort(columns: ["_time"])`;
  try {
    const res = await fetch(`${url}/api/v2/query?org=${encodeURIComponent(org)}`, {
      method: 'POST',
      headers: { ...headers, 'Content-Type': 'application/vnd.flux', Accept: 'application/csv' },
      body: flux,
    });
    if (!res.ok) throw new Error(`${res.status} ${await res.text()}`);
    return parseCsv(await res.text());
  } catch (err) {
    console.error('[tsdb] query, falling back to SQLite:', err.message);
    return store.readingsSince(sinceTs, points);
  }
}

// Influx CSV: one header row per table, blank lines between tables.
function parseCsv(text) {
  const rows = [];
  let cols = null;
  for (const line of text.split(/\r?\n/)) {
    if (!line.trim()) { cols = null; continue; }
    const cells = line.split(',');
    if (!cols) { cols = cells; continue; }
    const row = {};
    cols.forEach((c, i) => {
      if (c === '_time') row.ts = Date.parse(cells[i]);
      else if (FIELDS.includes(c)) {
        const n = cells[i] === '' ? null : Number(cells[i]);
        // tilt is a 0/1 switch: a bucket counts as "tilted" when the mean is ≥ 0.5,
        // so the chart and /api/readings stay 0/1 like the SQLite path.
        row[c] = n == null ? null : c === 'tilt' ? (n >= 0.5 ? 1 : 0) : Math.round(n * 10) / 10;
      }
    });
    rows.push(row);
  }
  return rows.sort((a, b) => a.ts - b.ts);
}
