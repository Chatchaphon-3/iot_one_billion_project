# Backend reference (for frontend work)

What the Express server in `gateway/server/` gives the dashboard: how to run it, every endpoint, and the shape of every object.
Project background is in [../context.md](../context.md). Hardware is in [wiring.md](wiring.md).

## Run it without hardware

```sh
cd gateway/server
npm install
cp .env.example .env          # then set MQTT_EMBEDDED=true (no Mosquitto needed)
npm start                     # dashboard on http://localhost:3000
npm run simulate              # in a second terminal: fake ESP32 + camera
```

`npm run dev` restarts the server when a file in `src/` changes. The frontend files in `public/` are served as they are, so edits there only need a browser refresh.

The simulator loops every ~60 s: the garage is empty, a car drives in, parks, then reverses out. It sends environment readings every 5 s, follows door and light commands, and keeps the garage dark (12 lx) unless the light is on (320 lx). Keys typed in its terminal:

- `s`: smoke spike, which raises a smoke alert and the red banner.
- `p`: a person is seen. If anti-theft is armed, this raises an intrusion alert.

The simulator does not write a camera image, so the camera view stays empty. Drop any JPEG at `gateway/data/latest.jpg` to see one.

## InfluxDB (sensor history)

We use InfluxDB 2.x for sensor history (rubric item 12 asks for a time-series DB). Events, parking sessions and settings stay in SQLite.

**Start it locally with Docker.** This creates the org, bucket and token in one go:

```sh
docker run -d --name garage-influx -p 8086:8086 \
  -v garage-influx:/var/lib/influxdb2 \
  -e DOCKER_INFLUXDB_INIT_MODE=setup \
  -e DOCKER_INFLUXDB_INIT_USERNAME=admin \
  -e DOCKER_INFLUXDB_INIT_PASSWORD=garage-admin-pass \
  -e DOCKER_INFLUXDB_INIT_ORG=garage \
  -e DOCKER_INFLUXDB_INIT_BUCKET=garage \
  -e DOCKER_INFLUXDB_INIT_ADMIN_TOKEN=garage-dev-token \
  influxdb:2.7
```

Then in `gateway/server/.env`:

```sh
INFLUX_URL=http://localhost:8086
INFLUX_TOKEN=garage-dev-token
INFLUX_ORG=garage
INFLUX_BUCKET=garage
```

Restart the server. It should log `[tsdb] InfluxDB http://localhost:8086 bucket=garage`. If it logs `InfluxDB not configured`, the URL or token is empty.
To look at the raw data, open http://localhost:8086 (admin / garage-admin-pass) → Data Explorer → bucket `garage`, measurement `garage_env`.
Stop it with `docker stop garage-influx`, start it again with `docker start garage-influx`. The data is kept in the `garage-influx` volume.

These credentials are for local development only. On the Pi, use a real password and token, and keep them in `.env` (never committed).

**How the server uses it** (`src/tsdb.js`):

- Every `garage/sensor/env` message (every 5 s) is written as one point: measurement `garage_env`, tag `node=esp32`, fields `temp`, `hum`, `smoke`, `water`, `lux`. Null fields are skipped.
- `GET /api/readings` runs a Flux query that averages into about 120 windows and pivots fields into columns, so the browser gets the same [Reading](#reading) rows either way.
- SQLite still gets a copy of every reading. If an InfluxDB query fails, the server logs `[tsdb] query, falling back to SQLite` and answers from SQLite. The chart keeps working, so check the server log if you need to know which one answered.
- Readings only start from when InfluxDB was connected. Older data stays only in SQLite.

## Files

| Path | What it is |
|---|---|
| `public/index.html`, `app.js`, `style.css` | The dashboard. Plain HTML/CSS/JS, no build step, served by Express at `/`. |
| `src/index.js` | MQTT client, HTTP routes, SSE stream. |
| `src/logic.js` | The live `state` object and all automation rules. |
| `src/db.js` | SQLite: events, parking sessions, settings, reading backup. |
| `src/tsdb.js` | Sensor history: InfluxDB when `INFLUX_URL` and `INFLUX_TOKEN` are set, otherwise SQLite. |
| `src/gemini.js` | Thai analysis of alerts, attached to the event later. |
| `src/config.js` | `.env` values, thresholds, MQTT topic names. |
| `../data/` | `latest.jpg` from the camera, `snapshots/`, `garage.db`. Not in git. |

## Conventions

- All timestamps are **milliseconds since epoch** (`Date.now()`), in local time on display.
- Every sensor value can be `null` until its first reading arrives. Render `–` in that case.
- All user-facing text is Thai. Event `message` strings already come in Thai from the server.
- If `DASHBOARD_USER` is set in `.env`, every route (including the page) needs HTTP Basic auth. The browser handles that by itself.

## Endpoints

### Read

| Method + path | Returns |
|---|---|
| `GET /api/state` | The live state object (below). |
| `GET /api/stream` | Server-Sent Events, see [Live updates](#live-updates-sse). |
| `GET /api/events?limit=30` | Latest events, newest first. Array of [Event](#event). |
| `GET /api/sessions?limit=20` | Parking history, newest first. Array of [Session](#session). Shown in the "ประวัติการจอดรถ" card. |
| `GET /api/readings?minutes=60` | Sensor history, oldest first, about 120 averaged points. Array of [Reading](#reading). Max 7 days. |
| `GET /camera/latest.jpg` | The latest camera frame, refreshed by the vision service. `404` when there is none. Add `?t=<Date.now()>` to avoid caching. |
| `GET /snapshots/<file>` | A saved photo. `<file>` comes from `event.snapshot` or `session.snapshot`. |

### Commands

All are `POST` with a JSON body and return `{ "ok": true }`, or `400 { "error": "..." }` on a bad value.
They don't return the new state: the change arrives through the SSE stream, usually within a second.

| Path | Body | Effect |
|---|---|---|
| `/api/door` | `{ "action": "open" \| "close" }` | Moves the door servo. Logs a `door_cmd` event, then `door_open` / `door_close` when the ESP32 confirms. |
| `/api/light` | `{ "mode": "auto" \| "on" \| "off" }` | Ceiling light mode. Saved across restarts. |
| `/api/alarm/arm` | `{ "armed": true \| false }` | Turns anti-theft on or off. Saved across restarts. Disarming also clears the banner. |
| `/api/alarm/ack` | `{}` | Clears the red banner ("รับทราบ"). Doesn't disarm. |

## Live updates (SSE)

```js
const es = new EventSource('/api/stream');
es.addEventListener('state', (e) => render(JSON.parse(e.data)));   // full State object
es.addEventListener('event', (e) => upsert(JSON.parse(e.data)));   // one Event
```

- `state`: sent once on connect, then on every change, at most every 200 ms. Always the **whole** object, so just re-render.
- `event`: a new event, **or an existing one sent again** with `ai_message` filled in once Gemini answers. Store events by `id` and replace, don't just append.
- `ping`: every 25 s to keep the connection open. Ignore it.

`EventSource` reconnects by itself after a drop, and the first `state` message after reconnecting brings the page back up to date.

## Data shapes

### State

```js
{
  online:   { sensor: true, vision: true },            // ESP32 and camera service connected
  env:      { temp: 29.4, hum: 61.2, smoke: 420, water: 0, ts: 1764400000000 },
  lux:      12,                                         // BH1750, lux
  distance: { cm: 5.0, zone: 'red', ts: 1764400000000 },// zone: 'green' | 'yellow' | 'red' (same as the LEDs)
  door:     'closed',                                   // 'open' | 'closed' | 'unknown' (before the ESP32 reports)
  light:    'off',                                      // actual ceiling light: 'on' | 'off'
  lightMode:'auto',                                     // 'auto' | 'on' | 'off'
  alarm:    { armed: false, alert: false },             // alert = show the red banner
  vision:   { person: false, car: true, plate: 'กข1234', conf: 0.82, fps: 4.1, ts: 1764400000000 },
  parking:  { occupied: true, plate: 'กข1234', since: 1764399000000, snapshot: '2026-11-29T....jpg', sessionId: 7 },
  alerts:   { smoke: false, temp: false, water: false } // true while over the threshold
}
```

- `smoke` and `water` are raw ADC values (0–4095), not percentages.
- `vision.plate` is the plate in the current frame. `parking.plate` is the voted plate of the parked car and can be filled in a few seconds after parking. Prefer `parking.plate`.
- `parking.occupied` switches only after the distance stays under `PARKED_CM` (or over it) for 3 s.
- The thresholds themselves (`TEMP_HIGH_C`, `SMOKE_THRESHOLD`, ...) are not sent to the browser. Use `alerts.*` to decide what is "bad".

### Event

```js
{ id: 42, ts: 1764400000000, type: 'intrusion', severity: 'critical',
  message: 'ขโมยเข้า! กล้องตรวจพบบุคคลในโรงรถ',
  ai_message: null,              // filled in later by Gemini, may stay null
  snapshot: '2026-11-29T....jpg' // or null
}
```

| `type` | Severity | When | Photo |
|---|---|---|---|
| `door_cmd` | info | Door button pressed on the dashboard | |
| `door_open` | warning | ESP32 reports the door opened | ✓ |
| `door_close` | info | ESP32 reports the door closed | |
| `car_in` | info | Camera sees a car coming in | |
| `parked` | info | A car has parked (opens a session) | ✓ |
| `left` | info | The car left (closes the session) | |
| `light` | info | Ceiling light switched on automatically | |
| `alarm` | info | Anti-theft armed or disarmed | |
| `intrusion` | critical | Person seen while armed | ✓ + AI |
| `smoke`, `temp`, `water` | critical | Value went over the threshold | ✓ + AI |
| `smoke`, `temp`, `water` | info | Value back to normal | |

The feature-3 door log is the "ประตู" tab on the activity card: it filters the loaded events on `door_open`, `door_close` and `door_cmd` in the browser. The page loads the latest 200 events; the API has no type filter.

### Session

```js
{ id: 7, plate: 'กข1234', entered_at: 1764399000000, left_at: null, snapshot: '2026-11-29T....jpg' }
```

`left_at: null` means the car is still parked. `plate` can be `null` if no plate was read.

### Reading

```js
{ ts: 1764400000000, temp: 29.4, hum: 61.2, smoke: 420, water: 0, lux: 12 }
```

Each row is an average over one time bucket (range ÷ 120). Gaps in time mean no data was received.

Small differences depending on the source:

| | SQLite | InfluxDB |
|---|---|---|
| Rounding | `smoke`, `water` whole numbers, others 1 decimal | all fields 1 decimal (e.g. `smoke: 420.3`) |
| Missing field | `null` | `null`, or the key is absent |

So check with `v == null` (catches both) and format numbers yourself with `toFixed`.

## Changing the backend

If the frontend needs something the API doesn't give (a type filter on events, thresholds, door log paging...), add the route in `src/index.js` next to the others and the query in `src/db.js`. Keep the MQTT topic names in sync with `src/config.js` `TOPICS`, the firmware and `vision.py`.
