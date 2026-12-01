// Smart Garage - Sensor node (ESP32-S3 N16R8)
// Same sensors, pins and servo tuning as the bench test in tests/all-sensors-pio, plus WiFi + MQTT.
// Build with PlatformIO (platformio.ini in this folder) or Arduino IDE: "ESP32S3 Dev Module",
// Flash 16MB, PSRAM "OPI PSRAM", USB CDC On Boot "Enabled" (serial on the native USB port).
//
// Sensors:   HC-SR04 ultrasonic, DHT11, SW-520D tilt/vibration switch, water level
// Actuators: 360 continuous servo garage door (timed moves, soft start/stop), ceiling light (LED/relay)
//            The light decides itself in auto mode from the lux the Pi sends (LUX_ON / LUX_OFF in config.h).
//
// Libraries: PubSubClient (Nick O'Leary), ArduinoJson v7 (Benoit Blanchon),
//            DHT sensor library + Adafruit Unified Sensor. The servo uses the core's LEDC, no library.
//
// MQTT  publish:   garage/sensor/env       {"temp","hum","water"}    every 5 s
//                  garage/sensor/tilt      {"tilt":0|1}               on change + every 5 s
//                  garage/sensor/distance  {"cm","zone"}              on change / 2 s
//                  garage/sensor/door      {"state":"open|closed"}    retained, on change
//                  garage/sensor/actuators {"light","mode","lux"}     on change
//                  garage/sensor/status    online | offline (LWT)     retained
//       subscribe: garage/cmd/door  open | close
//                  garage/cmd/light  on | off | auto   (dashboard light mode)
//                  garage/gateway/lux  {"lux":35.2}  BH1750 on the Pi, used in auto mode
//
// Door state: there is no position sensor, so the node tracks it itself. It assumes the door is
// CLOSED at power-up. "open" is reported as soon as an open move starts (the door is no longer
// shut), "closed" only once a close move has finished.
//
// Serial commands (115200, type + Enter):
//   door open | door close   same as the dashboard buttons (o / c for short)
//   light on | light off | light auto   ceiling light mode     lux N   fake a lux reading
//   d            the door is closed now (after you fix its position by hand)
//   x | 0        stop the servo          -100..100  run at that speed % (sign = direction)
//   f N / b N    open / close direction for N ms (to tune DOOR_OPEN_MS / DOOR_CLOSE_MS)
//   p N          servo stop pulse (us) if it creeps at stop
//   t N          vibration threshold (edges/s)     v  vibration debug     m  mute status     ?  help

#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <DHT.h>
#include "config.h"

// ===== Ceiling light (LED or relay). Can be moved to config.h. =====
#ifndef PIN_LIGHT
#define PIN_LIGHT 14            // LED: GPIO14 -> 220-330 ohm -> LED long leg, short leg -> GND
#endif
#ifndef LIGHT_ACTIVE_LOW
#define LIGHT_ACTIVE_LOW 0      // 1 = relay module that switches on when its input is LOW
#endif
#define LIGHT_NOT(pin) static_assert(PIN_LIGHT != (pin), "PIN_LIGHT is already used by " #pin ": pick a free GPIO")
LIGHT_NOT(PIN_VIB);
LIGHT_NOT(PIN_WATER);
LIGHT_NOT(PIN_TRIG);
LIGHT_NOT(PIN_ECHO);
LIGHT_NOT(PIN_DHT);
LIGHT_NOT(PIN_SERVO);
LIGHT_NOT(PIN_LED_GREEN);
LIGHT_NOT(PIN_LED_YELLOW);
LIGHT_NOT(PIN_LED_RED);

// Declared before any function: the .ino preprocessor puts prototypes right after the includes.
enum DoorState { DOOR_CLOSED, DOOR_OPEN, DOOR_MOVING_UP, DOOR_MOVING_DOWN };

WiFiClient net;
PubSubClient mqtt(net);
DHT dht(PIN_DHT, DHT_TYPE);

// ---------- state ----------
const float NO_ECHO = 999;
float distanceCm = NO_ECHO;
const char *zone = "green";
float tempC = NAN, humPct = NAN;
int dhtOk = 0, dhtFail = 0;
int water = 0;
int vibRate = 0;          // edges in the last second
int tilt = 0;             // 0 = still, 1 = shaken/tilted (held VIB_HOLD_MS)
int vibThreshold = VIB_THRESHOLD;
bool vibDebug = false, muted = false;
bool lightOn = false;     // ceiling light
enum LightMode { LIGHT_AUTO, LIGHT_ON, LIGHT_OFF };
LightMode lightMode = LIGHT_AUTO;   // the server re-sends the dashboard mode after each connect
float lux = NAN;          // last reading from the Pi (NAN = none yet)

unsigned long lastDist = 0, lastDistPub = 0, lastDht = 0, lastEnv = 0, lastVib = 0, lastLog = 0, lastReconnect = 0;
float lastPubCm = -100;
const char *lastPubZone = "";
int lastPubTilt = -1;

// ================= MQTT helpers =================
void publishJson(const char *topic, JsonDocument &doc, bool retain = false) {
  if (!mqtt.connected()) return;
  char buf[200];
  size_t n = serializeJson(doc, buf);
  mqtt.publish(topic, (const uint8_t *)buf, n, retain);
}

void publishTilt() {
  JsonDocument doc;
  doc["tilt"] = tilt;
  publishJson("garage/sensor/tilt", doc);
  lastPubTilt = tilt;
}

void publishEnv() {
  JsonDocument doc;
  if (!isnan(tempC)) doc["temp"] = round(tempC * 10) / 10.0;
  if (!isnan(humPct)) doc["hum"] = round(humPct * 10) / 10.0;
  doc["water"] = water;
  publishJson("garage/sensor/env", doc);
}

// ================= ceiling light =================
void writeLight(bool on) {
  lightOn = on;
  digitalWrite(PIN_LIGHT, on != (bool)LIGHT_ACTIVE_LOW ? HIGH : LOW);
}

const char *lightModeName[] = {"auto", "on", "off"};

void publishLight() {
  JsonDocument doc;
  doc["light"] = lightOn ? "on" : "off";
  doc["mode"] = lightModeName[lightMode];
  if (!isnan(lux)) doc["lux"] = lux;
  publishJson("garage/sensor/actuators", doc);
}

void setLight(bool on, const char *why) {
  if (on == lightOn) return;
  writeLight(on);
  Serial.printf("light: %s (%s)\n", on ? "ON" : "OFF", why);
  publishLight();
}

void autoLight() {                   // auto mode: follow the lux, with a gap so it does not flicker
  if (lightMode != LIGHT_AUTO || isnan(lux)) return;
  if (!lightOn && lux < LUX_ON)  setLight(true,  "dark");
  if (lightOn  && lux > LUX_OFF) setLight(false, "bright");
}

void setLightMode(LightMode m) {
  lightMode = m;
  Serial.printf("light mode: %s\n", lightModeName[m]);
  if (m == LIGHT_ON)  setLight(true,  "mode on");
  if (m == LIGHT_OFF) setLight(false, "mode off");
  autoLight();
  publishLight();
}

void onLux(float v) {
  lux = v;
  autoLight();
}

// ================= ultrasonic =================
float readOnce() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  unsigned long us = pulseIn(PIN_ECHO, HIGH, 25000);  // ~4 m max, 0 = no echo
  return us == 0 ? NO_ECHO : us * 0.0343f / 2;
}

float readDistance() {               // median of 3 kills single bad echoes
  float a = readOnce(); delay(5);
  float b = readOnce(); delay(5);
  float c = readOnce();
  return max(min(a, b), min(max(a, b), c));
}

// ================= parking LEDs =================
void setLeds(bool g, bool y, bool r) {
  digitalWrite(PIN_LED_GREEN,  g ? HIGH : LOW);
  digitalWrite(PIN_LED_YELLOW, y ? HIGH : LOW);
  digitalWrite(PIN_LED_RED,    r ? HIGH : LOW);
}

void updateZone() {                  // after each distance read: pick the zone and set the LEDs
  if (distanceCm >= YELLOW_CM)  zone = "green";   // NO_ECHO (999) lands here too
  else if (distanceCm >= RED_CM) zone = "yellow";
  else                          zone = "red";
  setLeds(!strcmp(zone, "green"), !strcmp(zone, "yellow"), !strcmp(zone, "red"));
}

// ================= DHT11 =================
void readDht() {                     // DHT11 needs >= 1 s between reads
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (isnan(t) || isnan(h)) {
    dhtFail++;
    if (dhtFail == 3 && dhtOk == 0)
      Serial.println("  ! DHT: no reading. Check VCC on 3V3, DATA on GPIO15, 10k pull-up (bare sensor).");
    return;                          // keep the last good values
  }
  dhtOk++;
  tempC = t;
  humPct = h;
}

// ================= SW-520D =================
volatile unsigned long vibEdges = 0;  // total edges since boot (ISR)
volatile unsigned long vibLastUs = 0;
unsigned long vibPrevTotal = 0;
unsigned long vibLastHit = 0;         // millis() of the last second over the threshold

void IRAM_ATTR onVibEdge() {
  unsigned long now = micros();
  if (now - vibLastUs >= VIB_DEBOUNCE_US) {
    vibEdges++;
    vibLastUs = now;
  }
}

void readVibration() {               // call once per second
  noInterrupts();
  unsigned long total = vibEdges;
  interrupts();
  vibRate = total - vibPrevTotal;
  vibPrevTotal = total;
  if (vibRate >= vibThreshold) vibLastHit = millis();
  tilt = (vibLastHit && millis() - vibLastHit < VIB_HOLD_MS) ? 1 : 0;
}

// ================= water level =================
int readWater() {                    // average 16 samples, 0..4095
  long sum = 0;
  for (int i = 0; i < 16; i++) { sum += analogRead(PIN_WATER); delay(1); }
  return sum / 16;
}

// ================= 360 servo door =================
const int SERVO_BITS = 14;
#if ESP_ARDUINO_VERSION_MAJOR < 3    // older core (PlatformIO espressif32 6.x): PWM uses channels, not pins
bool ledcAttach(uint8_t pin, uint32_t freq, uint8_t bits) {
  bool ok = ledcSetup(0, freq, bits) > 0;
  ledcAttachPin(pin, 0);
  return ok;
}
#define ledcWrite(pin, duty) ledcWrite(0, duty)
#endif
int stopUs = SERVO_STOP_US;
int speedPct = 0;
int moveTarget = 0;                  // % at full speed, signed (servo terms)
unsigned long moveStart = 0, moveDur = 0;  // moveDur 0 = no timed move
int afterMovePct = 0;                // speed to leave on when the move ends (hold)
DoorState doorState = DOOR_CLOSED;   // assumes the door is closed at power-up
const char *doorName[] = {"closed", "open", "opening", "closing"};

// What the server sees: only a finished close counts as "closed".
const char *doorReported() { return doorState == DOOR_CLOSED ? "closed" : "open"; }

void publishDoor() {
  JsonDocument doc;
  doc["state"] = doorReported();
  publishJson("garage/sensor/door", doc, true);
}

void setDoorState(DoorState s) {
  bool changed = strcmp(doorReported(), s == DOOR_CLOSED ? "closed" : "open") != 0;
  doorState = s;
  if (changed) publishDoor();
}

void writeSpeed(int pct) {           // no printing: called every 20 ms while ramping
  speedPct = constrain(pct, -100, 100);
  int us = stopUs + speedPct * SERVO_SPAN_US / 100;
  ledcWrite(PIN_SERVO, (uint32_t)us * ((1 << SERVO_BITS) - 1) / 20000);  // 50 Hz = 20 ms
}

void setSpeed(int pct) {
  writeSpeed(pct);
  Serial.printf("servo: speed %4d %%  (pulse %d us)%s\n", speedPct,
                stopUs + speedPct * SERVO_SPAN_US / 100, speedPct == 0 ? "  STOP" : "");
}

// pct is in DOOR terms: + = open, - = close
void startMove(int pct, long ms, int holdPct) {
  if (ms <= 0) { Serial.println("Time must be > 0 ms"); return; }
  moveTarget = pct * DOOR_DIR;
  moveStart = millis();
  moveDur = ms;
  afterMovePct = holdPct * DOOR_DIR;
  Serial.printf("servo: %s at %d %% for %ld ms (ramp %d ms)\n",
                pct > 0 ? "OPEN dir" : "CLOSE dir", abs(pct), ms, RAMP_MS);
}

void updateMove() {                  // ramps speed up, holds, ramps down
  if (!moveDur) return;
  static unsigned long lastStep = 0;
  unsigned long e = millis() - moveStart;
  if (e >= moveDur) {
    moveDur = 0;
    setSpeed(afterMovePct);
    if (doorState == DOOR_MOVING_UP)   setDoorState(DOOR_OPEN);
    if (doorState == DOOR_MOVING_DOWN) setDoorState(DOOR_CLOSED);
    Serial.printf("door: %s\n", doorName[doorState]);
    return;
  }
  if (millis() - lastStep < 20) return;
  lastStep = millis();
  long ramp = min((long)RAMP_MS, (long)moveDur / 2);
  long f = min(min((long)e, (long)(moveDur - e)), ramp);   // 0..ramp
  int pct = ramp > 0 ? moveTarget * f / ramp : moveTarget;
  if (pct == 0) pct = moveTarget > 0 ? 1 : -1;
  writeSpeed(pct);
}

// Open / close from the dashboard (MQTT) or the serial monitor.
void doorCommand(bool open) {
  DoorState done = open ? DOOR_OPEN : DOOR_CLOSED;
  DoorState going = open ? DOOR_MOVING_UP : DOOR_MOVING_DOWN;
  if (doorState == done || doorState == going) {
    Serial.printf("door: already %s\n", doorName[doorState]);
    publishDoor();                   // re-sync the server in case it missed the last report
    return;
  }
  long ms = open ? DOOR_OPEN_MS : DOOR_CLOSE_MS;
  // Reversing halfway through a move: only travel back the part that was covered.
  if (doorState == DOOR_MOVING_UP || doorState == DOOR_MOVING_DOWN) {
    float covered = moveDur ? (float)(millis() - moveStart) / moveDur : 1;
    ms = max(1L, (long)(ms * min(covered, 1.0f)));
  }
  Serial.printf("Door %s\n", open ? "OPEN" : "CLOSE");
  setDoorState(going);
  if (open) startMove(OPEN_SPEED, ms, HOLD_OPEN_PCT);
  else      startMove(-CLOSE_SPEED, ms, 0);
}

// ================= commands =================
void printHelp() {
  Serial.println("Door: door open | door close | o | c | d   Servo: x | -100..100 | f N | b N | p N   "
                 "Light: light on | light off | light auto | lux N   Vibration: v | t N   Other: m (mute) | ?");
}

void onMqtt(char *topic, byte *payload, unsigned int len) {
  String msg;
  for (unsigned int i = 0; i < len; i++) msg += (char)payload[i];
  msg.trim();
  Serial.printf("[mqtt] %s %s\n", topic, msg.c_str());
  if (strcmp(topic, "garage/cmd/door") == 0) {
    if (msg == "open") doorCommand(true);
    else if (msg == "close") doorCommand(false);
  } else if (strcmp(topic, "garage/cmd/light") == 0) {
    if (msg == "on") setLightMode(LIGHT_ON);
    else if (msg == "off") setLightMode(LIGHT_OFF);
    else if (msg == "auto") setLightMode(LIGHT_AUTO);
  } else if (strcmp(topic, "garage/gateway/lux") == 0) {
    JsonDocument doc;
    if (!deserializeJson(doc, msg) && doc["lux"].is<float>()) onLux(doc["lux"].as<float>());
  }
}

void handleLine(String in) {
  in.trim();
  if (in.isEmpty()) return;
  in.toLowerCase();
  if (in == "door open")  { doorCommand(true);  return; }
  if (in == "door close") { doorCommand(false); return; }
  if (in == "light on")   { setLightMode(LIGHT_ON);   return; }
  if (in == "light off")  { setLightMode(LIGHT_OFF);  return; }
  if (in == "light auto") { setLightMode(LIGHT_AUTO); return; }
  if (in.startsWith("lux ")) { onLux(in.substring(4).toFloat()); Serial.printf("lux = %.1f\n", lux); return; }

  char c = in[0];
  long arg = in.substring(1).toInt();

  if (c == 'm') { muted = !muted; Serial.println(muted ? "Status lines muted (m to unmute)" : "Status lines on"); return; }
  if (c == '?') { printHelp(); return; }
  if (c == 'v') { vibDebug = !vibDebug; Serial.println(vibDebug ? "Vibration debug ON" : "Vibration debug OFF"); return; }
  if (c == 't') {
    if (arg < 1 || arg > 1000) Serial.println("Threshold must be 1..1000 edges/s");
    else { vibThreshold = arg; Serial.printf("Vibration threshold = %d edges/s\n", vibThreshold); }
    return;
  }
  if (c == 'o') { doorCommand(true);  return; }
  if (c == 'c') { doorCommand(false); return; }
  if (c == 'd') { moveDur = 0; setSpeed(0); setDoorState(DOOR_CLOSED); Serial.println("door: marked closed"); return; }

  moveDur = 0;                                  // any other servo command cancels a timed move
  if (doorState == DOOR_MOVING_UP || doorState == DOOR_MOVING_DOWN) setDoorState(DOOR_OPEN);  // stopped midway
  if (c == 'x') setSpeed(0);
  else if (isDigit(c) || c == '-' || c == '+') {
    long v = in.toInt();
    if (v < -100 || v > 100) Serial.println("Speed must be -100..100");
    else setSpeed(v);
  }
  else if (c == 'f') startMove(OPEN_SPEED, arg, 0);
  else if (c == 'b') startMove(-CLOSE_SPEED, arg, 0);
  else if (c == 'p') {
    if (arg < 1000 || arg > 2000) Serial.println("Stop pulse must be 1000..2000 us");
    else { stopUs = arg; Serial.printf("Stop pulse = %d us\n", stopUs); setSpeed(speedPct); }
  } else {
    Serial.printf("Unknown: \"%s\"\n", in.c_str());
    printHelp();
  }
}

void readSerial() {                  // non-blocking line reader
  static String line;
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch == '\n' || ch == '\r') { handleLine(line); line = ""; }
    else line += ch;
  }
}

// ================= network =================
void ensureConnected() {
  if (WiFi.status() != WL_CONNECTED) return;  // WiFi auto-reconnects in the background
  if (mqtt.connected() || millis() - lastReconnect < 3000) return;
  lastReconnect = millis();
  Serial.printf("[mqtt] connecting to %s:%d ... ", MQTT_HOST, MQTT_PORT);
  if (mqtt.connect("garage-esp32", "garage/sensor/status", 1, true, "offline")) {
    Serial.println("ok");
    mqtt.subscribe("garage/cmd/light");   // before "online": the server answers that with the light mode
    mqtt.subscribe("garage/gateway/lux");
    publishLight();
    mqtt.publish("garage/sensor/status", "online", true);
    mqtt.subscribe("garage/cmd/door");
    publishDoor();
    publishTilt();
    publishEnv();
  } else {
    Serial.printf("failed rc=%d\n", mqtt.state());
  }
}

// ================= main =================
void setup() {
  pinMode(PIN_LIGHT, OUTPUT);
  writeLight(false);                 // light off at boot
  Serial.begin(115200);
  delay(1500);                       // give the USB serial port time to come up
  Serial.println("\n=== Smart Garage sensor node ===");
  Serial.printf("HC-SR04 TRIG=GPIO%d ECHO=GPIO%d | DHT11 GPIO%d | SW-520D GPIO%d | water GPIO%d | servo GPIO%d\n",
                PIN_TRIG, PIN_ECHO, PIN_DHT, PIN_VIB, PIN_WATER, PIN_SERVO);

  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_LED_GREEN, OUTPUT);
  pinMode(PIN_LED_YELLOW, OUTPUT);
  pinMode(PIN_LED_RED, OUTPUT);
  setLeds(1, 0, 0); delay(300);      // wiring check: each LED lights in turn at boot
  setLeds(0, 1, 0); delay(300);
  setLeds(0, 0, 1); delay(300);
  setLeds(0, 0, 0);
  dht.begin();
  analogReadResolution(12);                     // 0..4095, same scale as WATER_THRESHOLD on the server
  analogSetPinAttenuation(PIN_WATER, ADC_11db); // water sensor runs on 3V3
  pinMode(PIN_VIB, INPUT_PULLUP);               // bare switch needs it; harmless with a module
  attachInterrupt(digitalPinToInterrupt(PIN_VIB), onVibEdge, CHANGE);

  if (!ledcAttach(PIN_SERVO, 50, SERVO_BITS)) Serial.println("[FAIL] servo ledcAttach failed - check PIN_SERVO");
  else setSpeed(0);                             // start STOPPED

#if USE_NETWORK
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("[wifi] connecting to %s\n", WIFI_SSID);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqtt);
#else
  WiFi.mode(WIFI_OFF);
  Serial.println("[wifi] USE_NETWORK=0: sensors only, no WiFi/MQTT");
#endif
  printHelp();
}

void loop() {
#if USE_NETWORK
  ensureConnected();
  mqtt.loop();
#endif
  readSerial();
  updateMove();                      // timed door move: ramp up, run, ramp down, stop
  unsigned long now = millis();

  // distance: read often, publish on change or every 2 s
  if (now - lastDist >= 150) {
    lastDist = now;
    distanceCm = readDistance();
    updateZone();
    bool changed = fabs(distanceCm - lastPubCm) >= 1.0 || strcmp(zone, lastPubZone) != 0;
    if (mqtt.connected() && (changed || now - lastDistPub >= 2000)) {
      JsonDocument doc;
      doc["cm"] = round(distanceCm * 10) / 10.0;
      doc["zone"] = zone;
      publishJson("garage/sensor/distance", doc);
      lastPubCm = distanceCm;
      lastPubZone = zone;
      lastDistPub = now;
    }
  }

  // vibration: count edges per second, publish tilt the moment it changes
  if (now - lastVib >= 1000) {
    lastVib = now;
    readVibration();
    if (tilt != lastPubTilt) publishTilt();
  }

  if (now - lastDht >= 2000) {       // DHT11 every 2 s
    lastDht = now;
    readDht();
  }

  if (now - lastEnv >= 5000) {       // env + tilt heartbeat every 5 s
    lastEnv = now;
    water = readWater();
    publishEnv();
    publishTilt();
  }

  if (now - lastLog >= 2000 && !muted) {
    lastLog = now;
    if (vibDebug) {
      Serial.printf("VIB %3d edges/s  pin %d  total %lu  thr %d  tilt %d\n",
                    vibRate, digitalRead(PIN_VIB), vibPrevTotal, vibThreshold, tilt);
    } else {
      Serial.printf("[sensor] dist=%.1fcm %s temp=%.1f hum=%.1f water=%d tilt=%d door=%s servo=%d%% light=%s(%s) lux=%.1f | wifi=%s mqtt=%s\n",
                    distanceCm, zone, tempC, humPct, water, tilt, doorName[doorState], speedPct,
                    lightOn ? "on" : "off", lightModeName[lightMode], lux,
                    WiFi.status() == WL_CONNECTED ? "ok" : "--", mqtt.connected() ? "ok" : "--");
    }
  }
}
