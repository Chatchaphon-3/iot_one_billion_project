import path from 'node:path';
import net from 'node:net';
import { fileURLToPath } from 'node:url';
import express from 'express';
import mqtt from 'mqtt';
import { config, TOPICS } from './config.js';
import { store } from './db.js';
import * as logic from './logic.js';
import { visionFrame, startFramePoller } from './vision.js';
import { readingsSince } from './tsdb.js';

const here = path.dirname(fileURLToPath(import.meta.url));

// ---------- MQTT ----------

if (config.mqttEmbedded) {
  const { Aedes } = await import('aedes');
  const broker = await Aedes.createBroker();
  net.createServer(broker.handle).listen(config.mqttEmbeddedPort, () =>
    console.log(`[mqtt] embedded broker on :${config.mqttEmbeddedPort}`)
  );
}

const client = mqtt.connect(config.mqttUrl, { clientId: `garage-server-${process.pid}`, reconnectPeriod: 2000 });

client.on('connect', () => {
  console.log('[mqtt] connected', config.mqttUrl);
  client.subscribe(['garage/sensor/#', 'garage/gateway/#']);
});
client.on('error', (err) => console.error('[mqtt]', err.message));

logic.setPublisher((topic, payload) => client.publish(topic, payload));

const handlers = {
  [TOPICS.env]: logic.onEnv,
  [TOPICS.tilt]: logic.onTilt,
  [TOPICS.distance]: logic.onDistance,
  [TOPICS.door]: logic.onDoor,
  [TOPICS.actuators]: logic.onActuators,
  [TOPICS.doorAngle]: logic.onDoorAngle,
  [TOPICS.lux]: logic.onLux,
  [TOPICS.vision]: logic.onVision,
};

client.on('message', (topic, buf) => {
  const text = buf.toString();
  if (topic === TOPICS.sensorStatus || topic === TOPICS.visionStatus) {
    const who = topic === TOPICS.sensorStatus ? 'sensor' : 'vision';
    logic.onStatus(who, text === 'online');
    // Sensor node rebooted: re-send the light mode it has forgotten (on | off | auto).
    if (who === 'sensor' && text === 'online') client.publish(TOPICS.cmdLight, logic.state.lightMode);
    return;
  }
  const handler = handlers[topic];
  if (!handler) return;
  try {
    handler(JSON.parse(text));
  } catch (err) {
    console.error(`[mqtt] bad message on ${topic}:`, text, err.message);
  }
});

// ---------- camera stills (pulled from the vision service, kept in memory) ----------

startFramePoller();

// ---------- HTTP ----------

const app = express();
app.use(express.json());

if (config.auth.user) {
  app.use((req, res, next) => {
    const [user, pass] = Buffer.from((req.headers.authorization || '').split(' ')[1] || '', 'base64')
      .toString()
      .split(':');
    if (user === config.auth.user && pass === config.auth.pass) return next();
    res.set('WWW-Authenticate', 'Basic realm="Smart Garage"').status(401).send('Authentication required');
  });
}

app.use(express.static(path.join(here, '..', 'public')));
app.use('/snapshots', express.static(path.join(config.dataDir, 'snapshots')));
// The last still the vision service handed us. The dashboard normally plays the
// MJPEG stream instead; this is the fallback and a way to grab a single frame.
app.get('/camera/latest.jpg', (req, res) => {
  const jpeg = visionFrame.jpeg();
  if (!jpeg) return res.status(404).end();
  res.set({ 'Cache-Control': 'no-store', 'Content-Type': 'image/jpeg' }).send(jpeg);
});

// Where the browser should open the live stream (see public/app.js).
app.get('/api/config', (req, res) => {
  res.json({ visionPort: config.vision.port, visionStreamUrl: config.vision.publicUrl });
});

app.get('/api/state', (req, res) => res.json(logic.state));
app.get('/api/events', (req, res) => res.json(store.recentEvents(Number(req.query.limit) || 30)));
app.get('/api/sessions', (req, res) => res.json(store.recentSessions(Number(req.query.limit) || 20)));
app.get('/api/readings', async (req, res) => {
  const minutes = Math.min(Number(req.query.minutes) || 60, 7 * 24 * 60);
  res.json(await readingsSince(Date.now() - minutes * 60000));
});

app.post('/api/door', (req, res) => {
  const { action } = req.body || {};
  if (!['open', 'close'].includes(action)) return res.status(400).json({ error: 'action must be open|close' });
  logic.commandDoor(action);
  res.json({ ok: true });
});

app.post('/api/light', (req, res) => {
  const { mode } = req.body || {};
  if (!['auto', 'on', 'off'].includes(mode)) return res.status(400).json({ error: 'mode must be auto|on|off' });
  logic.setLightMode(mode);
  res.json({ ok: true });
});

app.post('/api/alarm/arm', (req, res) => {
  logic.setArmed(Boolean(req.body?.armed));
  res.json({ ok: true });
});

app.post('/api/alarm/ack', (req, res) => {
  logic.setAlert(false);
  res.json({ ok: true });
});

app.post('/api/ai', (req, res) => {
  logic.setAiEnabled(Boolean(req.body?.enabled));
  res.json({ ok: true });
});

// Server-Sent Events: live state + new/updated events
const clients = new Set();
app.get('/api/stream', (req, res) => {
  res.set({ 'Content-Type': 'text/event-stream', 'Cache-Control': 'no-cache', Connection: 'keep-alive' });
  res.flushHeaders();
  res.write(`event: state\ndata: ${JSON.stringify(logic.state)}\n\n`);
  clients.add(res);
  req.on('close', () => clients.delete(res));
});

const send = (type, data) => {
  const msg = `event: ${type}\ndata: ${JSON.stringify(data)}\n\n`;
  for (const res of clients) res.write(msg);
};

// State changes come in bursts (several sensors per second): coalesce them.
let stateTimer = null;
logic.bus.on('state', () => {
  stateTimer ??= setTimeout(() => {
    stateTimer = null;
    send('state', logic.state);
  }, 200);
});
logic.bus.on('event', (ev) => send('event', ev));
setInterval(() => send('ping', Date.now()), 25000);

app.listen(config.port, (err) => {
  // Without this, a second copy keeps running on MQTT (double events, stale config) with no dashboard.
  if (err) {
    console.error(`[http] cannot listen on :${config.port}: ${err.message} (is another server already running?)`);
    process.exit(1);
  }
  console.log(`[http] dashboard on http://localhost:${config.port}`);
});
