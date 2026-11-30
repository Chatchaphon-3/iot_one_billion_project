#include <Arduino.h>
#include <DHT.h>

// All-sensors bench test for the Smart Garage sensor node.
// No WiFi. Open Serial Monitor at 115200 baud.
//
// Wiring (same pins as sensor-node/config.h):
//   DHT11    VCC -> 3V3, GND -> GND, DATA -> GPIO15 (bare sensor: 10k DATA -> 3V3)
//   HC-SR04  VCC -> 5V,  GND -> GND, TRIG -> GPIO6,
//            ECHO -> 1k -> GPIO7, and GPIO7 -> 2k -> GND (5 V echo -> ~3.3 V)
//   Servo    brown -> GND, red -> 5V, orange (signal) -> GPIO17
//   SW-520D  module: VCC -> 3V3 (NOT 5V), GND -> GND, DO -> GPIO4
//            bare 2-leg switch: one leg -> GPIO4, other leg -> GND (internal pull-up used)
//   Water    + -> 3V3 (NOT 5V), - -> GND, S -> GPIO5
//   All GNDs joined. If the board resets when the servo runs, give the servo its
//   own 5 V supply and join the GNDs.
//
// Every second it prints one status line:  distance + zone | temp + humidity | vibration | water | servo
// SW-520D: a ball switch that opens/closes when shaken or tilted. Every edge on GPIO4 is counted;
//   "edges/s" >= the threshold counts as VIBRATION (held on screen for 3 s). Tap the table or
//   flick the sensor to test. "pin" shows the raw level (0/1), which flips when you tilt it.
// Water: dry is near 0; dip the strip in a glass of water and the reading climbs with depth.
// Servo commands (type + Enter, works any time):
//   x | 0         stop
//   -100..100     run continuously at that speed % (sign = direction)  e.g. 50  -30
//   f N  / b N    open / close direction for N ms (door speeds, soft start/stop)  e.g. f 1000
//                 use these to find DOOR_OPEN_MS / DOOR_CLOSE_MS, they ignore the door state
//   o / c         door open / close (ignored if the door is already open / closed)
//   d             tell it the door is closed now (after you fix its position by hand)
//   p N           set the servo stop pulse (us) if it creeps at stop   e.g. p 1480
//   m             mute / unmute the status lines (easier to type)
//   v             vibration debug on/off: prints every second the edge count, pin level, total
//   t N           set the vibration threshold (edges per second)       e.g. t 3
//   ?             help

// ---------- pins ----------
const int PIN_TRIG  = 6;
const int PIN_ECHO  = 7;
const int PIN_DHT   = 15;
const int PIN_SERVO = 17;
const int PIN_VIB   = 4;   // SW-520D
const int PIN_WATER = 5;
#define DHT_TYPE DHT11

// ---------- ultrasonic (same thresholds as config.h) ----------
const float YELLOW_CM = 15;
const float RED_CM    = 6;
const float NO_ECHO   = 999;

// ---------- SW-520D vibration ----------
int vibThreshold = 1;                   // edges per second that count as vibration
const unsigned long VIB_HOLD_MS = 100; // keep showing VIBRATION this long after the last hit
const unsigned long VIB_DEBOUNCE_US = 200;  // shorter = catches lighter, faster taps
volatile unsigned long vibEdges = 0;    // total edges since boot (ISR)
volatile unsigned long vibLastUs = 0;
unsigned long vibPrevTotal = 0;
unsigned long vibLastHit = 0;           // millis() of the last second over the threshold
bool vibDebug = false;

// ---------- water level ----------
const int WATER_THRESHOLD = 1500;       // the server uses WATER_THRESHOLD from .env (default 1500); keep them the same
const int WATER_WET       = 100;        // above this the strip is touching water

// ---------- 360 servo ----------
const int SERVO_BITS   = 14;
const int SPAN_US      = 500;   // 100 % speed = stopUs +/- 500 us
// Heavy door: gravity slows the opening (lifting) and speeds up the closing, so the two
// directions get their own speed and time. Tune with "f N" (open) and "b N" (close).
const int DOOR_DIR       = -1;   // +1 or -1: flips which way is "open" (was reversed)
const int OPEN_SPEED     = 70;   // % while lifting: needs more power against the weight
const int CLOSE_SPEED    = 70;   // % while lowering: gravity helps, keep it slow
const int DOOR_OPEN_MS   = 1480; // how long "o" runs; tune with "f N"
const int DOOR_CLOSE_MS  = 1400; // how long "c" runs; tune with "b N" (lower = closes less)
const int RAMP_MS        = 250;  // soft start / soft stop: less current spike, less coasting
const int HOLD_OPEN_PCT  = 0;    // if the open door sags down on its own, try 3..8 (pushes up gently)
int stopUs = 1500;              // calibrate with "p N" until "x" fully stops it
int speedPct = 0;
// timed move with soft start/stop
int moveTarget = 0;             // % at full speed, signed
unsigned long moveStart = 0, moveDur = 0;  // moveDur 0 = no timed move
int afterMovePct = 0;           // speed to leave on when the move ends (hold)
enum DoorState { DOOR_CLOSED, DOOR_OPEN, DOOR_MOVING_UP, DOOR_MOVING_DOWN };
DoorState doorState = DOOR_CLOSED;  // assumes the door is closed at power-up
const char *doorName[] = {"closed", "open", "opening", "closing"};

DHT dht(PIN_DHT, DHT_TYPE);
float tempC = NAN, humPct = NAN;
int dhtOk = 0, dhtFail = 0;
bool muted = false;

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
void IRAM_ATTR onVibEdge() {
  unsigned long now = micros();
  if (now - vibLastUs >= VIB_DEBOUNCE_US) {   // ignore contact chatter shorter than 1 ms
    vibEdges++;
    vibLastUs = now;
  }
}

int readVibration() {                // edges since the last call (call once per second)
  noInterrupts();
  unsigned long total = vibEdges;
  interrupts();
  int n = total - vibPrevTotal;
  vibPrevTotal = total;
  if (n >= vibThreshold) vibLastHit = millis();
  return n;
}

const char *vibStatus(int n) {
  if (n >= vibThreshold) return "SHAKE!";
  if (vibLastHit && millis() - vibLastHit < VIB_HOLD_MS) return "shake";
  if (n > 0) return "tick";
  return "still";
}

// ================= water level =================
int readWater() {                    // average 16 samples, same 0..4095 scale as the firmware
  long sum = 0;
  for (int i = 0; i < 16; i++) { sum += analogRead(PIN_WATER); delay(1); }
  return sum / 16;
}

const char *waterStatus(int raw) {
  if (raw >= 4090) return "CLIPPED (5V?)";
  if (raw > WATER_THRESHOLD) return "FLOOD!";
  if (raw > WATER_WET) return "wet";
  return "dry";
}

// ================= servo =================
void writeSpeed(int pct) {           // no printing: called every 20 ms while ramping
  speedPct = constrain(pct, -100, 100);
  int us = stopUs + speedPct * SPAN_US / 100;
  ledcWrite(PIN_SERVO, (uint32_t)us * ((1 << SERVO_BITS) - 1) / 20000);  // 50 Hz = 20 ms
}

void setSpeed(int pct) {
  writeSpeed(pct);
  Serial.printf("servo: speed %4d %%  (pulse %d us)%s\n", speedPct,
                stopUs + speedPct * SPAN_US / 100, speedPct == 0 ? "  STOP" : "");
}

void cancelMove() { moveDur = 0; }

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

void updateMove() {                  // call from loop(): ramps speed up, holds, ramps down
  if (!moveDur) return;
  static unsigned long lastStep = 0;
  unsigned long e = millis() - moveStart;
  if (e >= moveDur) {
    moveDur = 0;
    setSpeed(afterMovePct);
    if (doorState == DOOR_MOVING_UP)   doorState = DOOR_OPEN;
    if (doorState == DOOR_MOVING_DOWN) doorState = DOOR_CLOSED;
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

void printHelp() {
  Serial.println("Servo: x | -100..100 | f N | b N | o | c | d | p N   "
                 "Vibration: v (debug) | t N (edges/s)   Other: m (mute) | ?");
}

void handleSerial() {
  if (!Serial.available()) return;
  String in = Serial.readStringUntil('\n');
  in.trim();
  if (in.isEmpty()) return;

  char c = tolower(in[0]);
  long arg = in.substring(1).toInt();

  if (c == 'm') {
    muted = !muted;
    Serial.println(muted ? "Status lines muted (m to unmute)" : "Status lines on");
    return;
  }
  if (c == '?') { printHelp(); return; }
  if (c == 'v') {
    vibDebug = !vibDebug;
    Serial.println(vibDebug ? "Vibration debug ON (v to go back to the normal status line)" : "Vibration debug OFF");
    return;
  }
  if (c == 't') {
    if (arg < 1 || arg > 1000) Serial.println("Threshold must be 1..1000 edges/s");
    else { vibThreshold = arg; Serial.printf("Vibration threshold = %d edges/s\n", vibThreshold); }
    return;
  }

  if (c == 'd') { cancelMove(); setSpeed(0); doorState = DOOR_CLOSED; Serial.println("door: marked closed"); return; }
  if (c == 'o') {
    if (doorState == DOOR_OPEN || doorState == DOOR_MOVING_UP) { Serial.println("door: already open (f N to nudge)"); return; }
    Serial.println("Door OPEN");
    doorState = DOOR_MOVING_UP;
    startMove(OPEN_SPEED, DOOR_OPEN_MS, HOLD_OPEN_PCT);
    return;
  }
  if (c == 'c') {
    if (doorState == DOOR_CLOSED || doorState == DOOR_MOVING_DOWN) { Serial.println("door: already closed (b N to nudge)"); return; }
    Serial.println("Door CLOSE");
    doorState = DOOR_MOVING_DOWN;
    startMove(-CLOSE_SPEED, DOOR_CLOSE_MS, 0);
    return;
  }

  cancelMove();                                 // any other servo command cancels a timed move
  if (doorState == DOOR_MOVING_UP || doorState == DOOR_MOVING_DOWN) doorState = DOOR_OPEN;  // stopped midway
  if (c == 'x')                     setSpeed(0);
  else if (isDigit(c) || c == '-' || c == '+') {
    long v = in.toInt();
    if (v < -100 || v > 100) Serial.println("Speed must be -100..100");
    else setSpeed(v);
  }
  else if (c == 'f')                startMove(OPEN_SPEED, arg, 0);
  else if (c == 'b')                startMove(-CLOSE_SPEED, arg, 0);
  else if (c == 'p') {
    if (arg < 1000 || arg > 2000) Serial.println("Stop pulse must be 1000..2000 us");
    else { stopUs = arg; Serial.printf("Stop pulse = %d us\n", stopUs); setSpeed(speedPct); }
  } else {
    Serial.printf("Unknown: \"%s\"\n", in.c_str());
    printHelp();
  }
}

// ================= main =================
void setup() {
  Serial.begin(115200);
  Serial.setTimeout(50);
  delay(1500);                    // give the USB serial port time to come up
  Serial.println("\n=== All-sensors test ===");
  Serial.printf("HC-SR04 TRIG=GPIO%d ECHO=GPIO%d | DHT11 GPIO%d | SW-520D GPIO%d | water GPIO%d | 360 servo GPIO%d\n",
                PIN_TRIG, PIN_ECHO, PIN_DHT, PIN_VIB, PIN_WATER, PIN_SERVO);

  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  dht.begin();
  analogReadResolution(12);                     // 0..4095, same as the firmware
  analogSetPinAttenuation(PIN_WATER, ADC_11db); // water sensor runs on 3V3, so S stays under that
  pinMode(PIN_VIB, INPUT_PULLUP);               // bare switch needs it; harmless with a module
  attachInterrupt(digitalPinToInterrupt(PIN_VIB), onVibEdge, CHANGE);

  if (!ledcAttach(PIN_SERVO, 50, SERVO_BITS)) {
    Serial.println("[FAIL] servo ledcAttach failed - check PIN_SERVO");
  } else {
    setSpeed(0);                  // start STOPPED
  }
  printHelp();
}

void loop() {
  handleSerial();

  // timed door move: ramp up, run, ramp down, stop
  updateMove();

  // DHT every 2 s
  static unsigned long lastDht = 0;
  if (millis() - lastDht >= 2000) {
    lastDht = millis();
    readDht();
  }

  // status line every 1 s
  static unsigned long lastPrint = 0;
  if (millis() - lastPrint >= 1000) {
    lastPrint = millis();
    float cm = readDistance();
    int vib = readVibration();
    const char *vst = vibStatus(vib);
    int water = readWater();
    if (muted) return;
    if (vibDebug) {
      Serial.printf("VIB %3d edges/s  pin %d  total %lu  thr %d  %s\n",
                    vib, digitalRead(PIN_VIB), vibPrevTotal, vibThreshold, vst);
      return;
    }

    char dist[32];
    if (cm >= NO_ECHO) snprintf(dist, sizeof dist, "  -- cm  NO ECHO");
    else snprintf(dist, sizeof dist, "%5.1f cm  %-6s", cm,
                  cm <= RED_CM ? "RED" : cm <= YELLOW_CM ? "YELLOW" : "GREEN");

    char th[40];
    if (isnan(tempC)) snprintf(th, sizeof th, "temp --  hum --");
    else snprintf(th, sizeof th, "%4.1f C  %4.1f %%", tempC, humPct);

    Serial.printf("dist %s | %s | vib %3d %-6s | water %4d %-6s | servo %4d %%\n",
                  dist, th, vib, vst, water, waterStatus(water), speedPct);
  }
}
