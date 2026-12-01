import 'dotenv/config';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const num = (name, def) => (process.env[name] ? Number(process.env[name]) : def);
const bool = (name, def) => (process.env[name] ? process.env[name] === 'true' : def);

export const config = {
  port: num('PORT', 3000),
  auth: { user: process.env.DASHBOARD_USER || '', pass: process.env.DASHBOARD_PASS || '' },

  mqttUrl: process.env.MQTT_URL || 'mqtt://localhost:1883',
  mqttEmbedded: bool('MQTT_EMBEDDED', false),
  mqttEmbeddedPort: num('MQTT_EMBEDDED_PORT', 1883),

  dataDir: path.resolve(here, '..', process.env.DATA_DIR || '../data'),

  // Vision service (Python/FastAPI). `url` is how the server reaches it (same Pi);
  // `publicUrl` is how the browser reaches it, when that differs from
  // http://<dashboard-host>:<port>.
  vision: {
    url: (process.env.VISION_URL || 'http://127.0.0.1:8000').replace(/\/$/, ''),
    publicUrl: (process.env.VISION_PUBLIC_URL || '').replace(/\/$/, ''),
    port: num('VISION_PORT', 8000),
    frameMs: num('VISION_FRAME_MS', 1000),
  },

  gemini: {
    apiKey: process.env.GEMINI_API_KEY || '',
    model: process.env.GEMINI_MODEL || 'gemini-3.8-flash',
  },

  // Optional time-series DB for sensor readings (InfluxDB 2.x)
  influx: {
    url: process.env.INFLUX_URL || '',
    token: process.env.INFLUX_TOKEN || '',
    org: process.env.INFLUX_ORG || 'garage',
    bucket: process.env.INFLUX_BUCKET || 'garage',
  },

  thresholds: {
    tempHigh: num('TEMP_HIGH_C', 45),
    water: num('WATER_THRESHOLD', 1500),
    // MPU-6050 on the door: angle from vertical at which the door counts as open
    doorOpenDeg: num('DOOR_OPEN_DEG', 30),
    // After a door command / reported change, ignore servo-vs-MPU mismatch this long (door still moving)
    doorGraceMs: num('DOOR_GRACE_S', 5) * 1000,
    parkedCm: num('PARKED_CM', 20),
  },
};

export const TOPICS = {
  // sensor node (ESP32) -> gateway
  env: 'garage/sensor/env',
  tilt: 'garage/sensor/tilt', // SW-520D tilt/vibration switch: {tilt: 0|1}
  distance: 'garage/sensor/distance',
  door: 'garage/sensor/door',
  sensorStatus: 'garage/sensor/status',
  actuators: 'garage/sensor/actuators',
  // vision service (Pi) -> server
  lux: 'garage/gateway/lux', // BH1750 light sensor: {lux}. The ESP32 uses it for the auto light; the server only shows it
  doorAngle: 'garage/gateway/door_angle', // MPU-6050 on the door leaf: {angle, gyro}
  vision: 'garage/gateway/vision',
  visionStatus: 'garage/gateway/status',
  // server -> sensor node
  cmdDoor: 'garage/cmd/door',
  cmdLight: 'garage/cmd/light',
};
