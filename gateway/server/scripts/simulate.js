// Fake sensor node + vision service for testing the server/dashboard without hardware.
//   node scripts/simulate.js [mqtt://host:1883]
// Scenario loops every ~60 s: car drives in -> parks -> leaves. Door follows dashboard commands.
// Type in the terminal:  s = tilt/vibration detected (SW-520D),  p = person seen (intrusion if anti-theft is on),
//                        f = door forced open for 10 s (MPU-6050 tilts while the servo stays closed)
import readline from 'node:readline';
import mqtt from 'mqtt';

const url = process.argv[2] || process.env.MQTT_URL || 'mqtt://localhost:1883';
const sensor = mqtt.connect(url, {
  clientId: 'sim-esp32',
  will: { topic: 'garage/sensor/status', payload: 'offline', retain: true },
});
const vision = mqtt.connect(url, {
  clientId: 'sim-vision',
  will: { topic: 'garage/gateway/status', payload: 'offline', retain: true },
});

const pub = (c, topic, obj, retain = false) =>
  c.publish(topic, typeof obj === 'string' ? obj : JSON.stringify(obj), { retain });

let temp = 29;
let hum = 62;
let tilt = 0;
let lux = 12; // BH1750: the garage is dark unless the ceiling light is on
let door = 'closed';
let light = 'off';
let person = false;
let forced = false; // door pushed open by hand, servo still closed

sensor.on('connect', () => {
  console.log('[sim] sensor node connected to', url);
  pub(sensor, 'garage/sensor/status', 'online', true);
  pub(sensor, 'garage/sensor/door', { state: door }, true);
  sensor.subscribe('garage/cmd/#');
});
vision.on('connect', () => pub(vision, 'garage/gateway/status', 'online', true));

sensor.on('message', (topic, buf) => {
  const cmd = buf.toString();
  console.log('[sim] command', topic, cmd);
  if (topic === 'garage/cmd/door') {
    // Like the firmware: door state = servo position, reported right away.
    door = cmd === 'open' ? 'open' : 'closed';
    pub(sensor, 'garage/sensor/door', { state: door }, true);
  }
  if (topic === 'garage/cmd/light') {
    if (cmd !== 'auto') light = cmd; // auto: the real node follows lux; the sim just keeps the light as is
    pub(sensor, 'garage/sensor/actuators', { light, door }, true);
  }
});

// environment every 5 s
setInterval(() => {
  temp += (Math.random() - 0.5) * 0.4;
  hum += (Math.random() - 0.5) * 1;
  pub(sensor, 'garage/sensor/env', {
    temp: +temp.toFixed(1),
    hum: +hum.toFixed(1),
    water: Math.round(80 + Math.random() * 20),
  });
  // SW-520D tilt/vibration switch, 0 = normal, 1 = tilted/shaken
  pub(sensor, 'garage/sensor/tilt', { tilt });
}, 5000);

// BH1750 light sensor on the Pi: ~12 lx with the ceiling light off, ~320 lx with it on
setInterval(() => {
  const target = light === 'on' ? 320 : 12;
  lux += (target - lux) * 0.4 + (Math.random() - 0.5) * 4;
  pub(vision, 'garage/gateway/lux', { lux: +Math.max(0, lux).toFixed(1) });
}, 2000);

// distance / vision scenario, 500 ms ticks
const zone = (cm) => (cm > 15 ? 'green' : cm > 6 ? 'yellow' : 'red');
let t = 0;
setInterval(() => {
  t = (t + 0.5) % 60;
  let cm;
  let car = false;
  if (t < 10) cm = 120; // empty
  else if (t < 20) { cm = 120 - (t - 10) * 11.5; car = true; } // driving in
  else if (t < 45) { cm = 5; car = t < 25; } // parked (car visible briefly while settling)
  else if (t < 50) { cm = 5 + (t - 45) * 23; car = true; } // reversing out
  else cm = 120;
  pub(sensor, 'garage/sensor/distance', { cm: +cm.toFixed(1), zone: zone(cm) });

  // MPU-6050 on the door leaf: ~0 deg closed, ~85 deg open
  const angle = door === 'open' || forced ? 85 : 1.5;
  pub(vision, 'garage/gateway/door_angle', { angle: +(angle + Math.random()).toFixed(1), gyro: forced ? 40 : 0.5 });
  pub(vision, 'garage/gateway/vision', { person, car, fps: 6.5 });
}, 500);

readline.createInterface({ input: process.stdin }).on('line', (line) => {
  const k = line.trim();
  if (k === 's') {
    tilt = 1;
    pub(sensor, 'garage/sensor/tilt', { tilt });
    console.log('[sim] tilt/vibration detected (SW-520D)');
    setTimeout(() => {
      tilt = 0;
      pub(sensor, 'garage/sensor/tilt', { tilt });
    }, 3000);
  }
  if (k === 'p') { person = !person; console.log('[sim] person', person); }
  if (k === 'f') {
    forced = true;
    console.log('[sim] door forced open (MPU-6050 tilted, servo closed)');
    setTimeout(() => { forced = false; }, 10000);
  }
});
console.log('[sim] keys: s=tilt/vibration, p=toggle person, f=force the door open');
