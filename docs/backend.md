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

- `s`: the SW-520D reports tilt/vibration (`tilt` 1 for 3 s), which raises a tilt alert and the red banner.
- `p`: a person is seen. If anti-theft is armed, this raises an intrusion alert.

The simulator does not produce video, so the camera card shows "ไม่มีภาพจากกล้อง". Start the vision service to get a picture — `python vision.py --camera 0 --model none` needs no torch and is enough to test the video path.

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

- Every `garage/sensor/env` message (every 5 s) is written as one point: measurement `garage_env`, tag `node=esp32`, fields `temp`, `hum`, `tilt`, `water`, `lux`. Null fields are skipped. `tilt` is the last value received on `garage/sensor/tilt` (0 = normal, 1 = tilt/vibration) and `lux` is the last value from the BH1750 on `garage/gateway/lux`.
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
| `src/vision.js` | Polls `VISION_URL/snapshot.jpg` once a second into memory; `logic.js snapshot()` copies that buffer into `snapshots/`. |
| `src/config.js` | `.env` values, thresholds, MQTT topic names. |
| `../data/` | Server-owned: `snapshots/` (photos saved on events), `garage.db`. The vision service writes nothing here any more. Not in git. |

## Conventions

- All timestamps are **milliseconds since epoch** (`Date.now()`), in local time on display.
- Every sensor value can be `null` until its first reading arrives. Render `–` in that case.
- All user-facing text is Thai. Event `message` strings already come in Thai from the server.
- The SW-520D value is accepted either on `garage/sensor/tilt` (`{"tilt":0|1}`) or as a `tilt` field inside `garage/sensor/env`; the topic is the documented contract.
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
| `GET /api/config` | `{ visionPort, visionStreamUrl }` — where the browser should open the live MJPEG stream. |
| `GET /camera/latest.jpg` | The last still the server pulled from the vision service. `404` until the first frame arrives. Used as the dashboard's fallback view; add `?t=<Date.now()>` to avoid caching. |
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
| `/api/ai` | `{ "enabled": true \| false }` | Turns the Gemini anomaly analysis on or off. Saved across restarts; when off, alerts still fire but no request goes to Gemini. |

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
  env:      { temp: 29.4, hum: 61.2, water: 0, ts: 1764400000000 },
  tilt:     { value: 0, ts: 1764400000000 },            // SW-520D: 0 = normal, 1 = tilt/vibration
  lux:      { value: 12.4, ts: 1764400000000 },         // BH1750 on the Pi: illuminance (lx)
  doorTilt: { angle: 1.8, gyro: 0.6, open: false, ts: 1764400000000 }, // MPU-6050 on the door: deg from vertical, deg/s
  distance: { cm: 5.0, zone: 'red', ts: 1764400000000 },// zone: 'green' | 'yellow' | 'red' (same as the LEDs)
  door:     'closed',                                   // 'open' | 'closed' | 'unknown' (before the ESP32 reports)
  light:    'off',                                      // actual ceiling light: 'on' | 'off'
  lightMode:'auto',                                     // 'auto' | 'on' | 'off'
  alarm:    { armed: false, alert: false },             // alert = show the red banner
  ai:       { enabled: true, configured: true },        // Gemini analysis on/off; configured = GEMINI_API_KEY set
  vision:   { person: false, car: true, fps: 4.1, ts: 1764400000000 },
  parking:  { occupied: true, plate: null, since: 1764399000000, snapshot: '2026-11-29T....jpg', sessionId: 7 },
  alerts:   { tilt: false, temp: false, water: false, door: false }  // true while active; door = forced open while servo says closed
}
```

- `tilt` is digital: `0` (normal) or `1` (tilt/vibration detected), or `null` before the first message. `lux` is illuminance in lux, or `null` before the first BH1750 message. `water` is a raw ADC value (0–4095), not a percentage.
- Plate reading was removed from `vision.py`, so `parking.plate` (and `session.plate`) is always `null`. The server still has the plate fields in case it comes back; the dashboard doesn't show them.
- `parking.occupied` switches only after the distance stays under `PARKED_CM` (or over it) for 3 s.
- The thresholds themselves (`TEMP_HIGH_C`, `WATER_THRESHOLD`, ...) are not sent to the browser. Use `alerts.*` to decide what is "bad". `tilt` has no threshold: any `1` raises it.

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
| `ai` | info | Gemini analysis turned on or off | |
| `intrusion` | critical | Person seen while armed | ✓ + AI |
| `tilt` | critical | SW-520D reads 1 (tilt/vibration) | ✓ + AI |
| `tilt` | info | SW-520D back to 0 (normal) | |
| `temp`, `water` | critical | Value went over the threshold | ✓ + AI |
| `temp`, `water` | info | Value back to normal | |

The feature-3 door log is the "ประตู" tab on the activity card: it filters the loaded events on `door_open`, `door_close` and `door_cmd` in the browser. The page loads the latest 200 events; the API has no type filter.

### Session

```js
{ id: 7, plate: null, entered_at: 1764399000000, left_at: null, snapshot: '2026-11-29T....jpg' }
```

`left_at: null` means the car is still parked. `plate` is always `null` now (see above).

### Reading

```js
{ ts: 1764400000000, temp: 29.4, hum: 61.2, tilt: 0, water: 0, lux: 12.4 }
```

Each row is an average over one time bucket (range ÷ 120); `tilt` comes out 0/1 because it is a switch. Gaps in time mean no data was received.

Small differences depending on the source:

| | SQLite | InfluxDB |
|---|---|---|
| Rounding | `tilt` 0/1, `water` whole numbers, others 1 decimal | all fields 1 decimal; `tilt` is rounded back to 0/1 (mean ≥ 0.5 → 1) |
| Missing field | `null` | `null`, or the key is absent |

So check with `v == null` (catches both) and format numbers yourself with `toFixed`.

## Changing the backend

If the frontend needs something the API doesn't give (a type filter on events, thresholds, door log paging...), add the route in `src/index.js` next to the others and the query in `src/db.js`. Keep the MQTT topic names in sync with `src/config.js` `TOPICS`, the firmware and `vision.py`.


## Vision service contract

The camera belongs to `gateway/vision/vision.py` (FastAPI, port 8000), not to this server:

| Endpoint | Used by |
|---|---|
| `GET /stream` | The browser, directly (`<img src="http://<pi>:8000/stream">`). MJPEG, `multipart/x-mixed-replace`. |
| `GET /snapshot.jpg` | `src/vision.js`, once a second; the buffer becomes the photo attached to events. |
| `GET /health` | Humans: `{"person":false,"car":false,"fps":6.5,"camera":true,"uptime_s":42}` |

Config on the server side:

```sh
VISION_URL=http://127.0.0.1:8000   # how the server reaches vision (same Pi)
VISION_PORT=8000                   # what the browser assumes: http://<dashboard-host>:8000/stream
VISION_PUBLIC_URL=                 # set this when the browser must use another host/port
VISION_FRAME_MS=1000               # how often the server grabs a still
```

The video never goes through Express. If port 8000 is unreachable the dashboard logs no error and silently falls back to `GET /camera/latest.jpg` once a second, which serves the last still in memory — so a wrong `VISION_PORT` looks like a frozen picture, not a blank card.
