#include <Arduino.h>
#include <DHT.h>

// DHT11 / DHT22 temperature + humidity bench test for the Smart Garage sensor node.
// No WiFi. Open Serial Monitor at 115200 baud.
//
// Wiring (same pin as sensor-node/config.h):
//   DHT VCC  -> 3V3   (NOT 5V: the data line would then go above 3.3 V)
//   DHT DATA -> GPIO15
//   DHT GND  -> GND
//   Bare 4-pin sensor: add a 10k resistor from DATA to 3V3, leave pin 3 empty.
//   3-pin module on a small PCB: the resistor is already on it.
//   360 servo signal -> GPIO17 (optional; see the servo commands below)

const int PIN_DHT = 15;
#define DHT_TYPE DHT11            // change to DHT22 for the white sensor

DHT dht(PIN_DHT, DHT_TYPE);
int ok = 0, fail = 0;

const int PIN_SERVO = 17;

// ================= 360 servo, driven by typed commands =================
// Servo brown -> GND, red -> 5V, orange (signal) -> PIN_SERVO. If the board resets when
// the servo starts, give the servo its own 5 V supply and join the GNDs.
// Type + Enter in the Serial Monitor (works any time):
//   x | 0         stop
//   -100..100     run continuously at that speed % (sign = direction)  e.g. 50  -30
//   f N  / b N    forward / backward at 50 % for N ms, then stop       e.g. f 1000
//   o / c         door open / close: run DOOR_MOVE_MS forward / backward
//   p N           set the stop pulse (us) if it creeps at stop          e.g. p 1480
//   m             mute / unmute the sensor lines (easier to type)
//   ?             help
const int SERVO_BITS   = 14;
const int SPAN_US      = 500;   // 100 % speed = stopUs +/- 500 us
const int DOOR_SPEED   = 50;    // % used by o / c / f / b
const int DOOR_MOVE_MS = 1500;  // how long o / c run; tune for your door
int stopUs = 1500;              // calibrate with "p N" until "x" fully stops it
int speedPct = 0;
unsigned long stopAt = 0;       // millis() when a timed run ends (0 = none)
bool servoOk = false;
bool muted = false;

void setSpeed(int pct) {
  speedPct = constrain(pct, -100, 100);
  int us = stopUs + speedPct * SPAN_US / 100;
  if (servoOk) ledcWrite(PIN_SERVO, (uint32_t)us * ((1 << SERVO_BITS) - 1) / 20000);  // 50 Hz = 20 ms
  Serial.printf("servo: speed %4d %%  (pulse %d us)%s\n", speedPct, us, speedPct == 0 ? "  STOP" : "");
}

void runFor(int pct, long ms) {
  if (ms <= 0) { Serial.println("Time must be > 0 ms"); return; }
  setSpeed(pct);
  stopAt = millis() + ms;
  Serial.printf("  ...for %ld ms\n", ms);
}

void printHelp() {
  Serial.println("Servo: x | -100..100 | f N | b N | o | c | p N   Other: m (mute) | ?");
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
    Serial.println(muted ? "Sensor lines muted (m to unmute)" : "Sensor lines on");
    return;
  }
  if (c == '?') {
    Serial.printf("servo GPIO%d: speed %d %%, stop pulse %d us\n", PIN_SERVO, speedPct, stopUs);
    printHelp();
    return;
  }

  stopAt = 0;                                   // any servo command cancels a timed run
  if (c == 'x')                     setSpeed(0);
  else if (isDigit(c) || c == '-' || c == '+') {
    long v = in.toInt();
    if (v < -100 || v > 100) Serial.println("Speed must be -100..100");
    else setSpeed(v);
  }
  else if (c == 'f')                runFor(DOOR_SPEED, arg);
  else if (c == 'b')                runFor(-DOOR_SPEED, arg);
  else if (c == 'o') { Serial.println("Door OPEN");  runFor(DOOR_SPEED, DOOR_MOVE_MS); }
  else if (c == 'c') { Serial.println("Door CLOSE"); runFor(-DOOR_SPEED, DOOR_MOVE_MS); }
  else if (c == 'p') {
    if (arg < 1000 || arg > 2000) Serial.println("Stop pulse must be 1000..2000 us");
    else { stopUs = arg; Serial.printf("Stop pulse = %d us\n", stopUs); setSpeed(speedPct); }
  } else {
    Serial.printf("Unknown: \"%s\"\n", in.c_str());
    printHelp();
  }
}

void servoBegin() {
  Serial.setTimeout(50);
  servoOk = ledcAttach(PIN_SERVO, 50, SERVO_BITS);
  if (!servoOk) Serial.printf("[FAIL] servo ledcAttach failed on GPIO%d\n", PIN_SERVO);
  setSpeed(0);                                  // start STOPPED
  printHelp();
}

void servoTick() {                              // call every loop; never block for long
  handleSerial();
  if (stopAt && (long)(millis() - stopAt) >= 0) {
    stopAt = 0;
    setSpeed(0);
  }
}

void setup() {
  Serial.begin(115200);
  delay(1500);                    // give the USB serial port time to come up
  dht.begin();
  Serial.printf("\n=== %s test: DATA -> GPIO%d ===\n", DHT_TYPE == DHT11 ? "DHT11" : "DHT22", PIN_DHT);
  Serial.println("Reading every 2 s. Breathe on the sensor: humidity should rise.");
  servoBegin();
}

void loop() {
  servoTick();
  static unsigned long last = 0;
  if (millis() - last < 2000) return;   // DHT11 needs >= 1 s between reads, DHT22 >= 2 s
  last = millis();

  float t = dht.readTemperature();
  float h = dht.readHumidity();

  if (isnan(t) || isnan(h)) {
    fail++;
    if (muted) return;
    Serial.printf("[FAIL] no reading (ok=%d fail=%d)\n", ok, fail);
    if (fail >= 3 && ok == 0) {
      Serial.println("       -> check: VCC on 3V3, GND, DATA on GPIO15, 10k pull-up (bare sensor),");
      Serial.println("          and that DHT_TYPE matches your sensor (blue = DHT11, white = DHT22).");
    }
    return;
  }

  ok++;
  if (muted) return;
  Serial.printf("[ OK ] temp=%.1f C  hum=%.1f %%  heat index=%.1f C  (ok=%d fail=%d)\n",
                t, h, dht.computeHeatIndex(t, h, false), ok, fail);
}
