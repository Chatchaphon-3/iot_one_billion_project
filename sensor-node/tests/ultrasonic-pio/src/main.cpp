#include <Arduino.h>

// Ultrasonic (HC-SR04) bench test for the Smart Garage sensor node.
// No WiFi, no libraries. Open Serial Monitor at 115200 baud.
//
// The pins depend on the board you build for (see platformio.ini):
//
// Classic ESP32 DevKit V1, using only the D2/D4 side (3V3, GND, D15, D2, D4, RX2, TX2, D5, D18, D19, ...):
//   HC-SR04 TRIG -> D18
//   HC-SR04 ECHO -> D19 (see the power note below)
//   HC-SR04 GND  -> GND
//   HC-SR04 VCC  -> 3V3 on this side, or VIN (5 V) on the other side if you can reach it
//
// ESP32-S3 N16R8 (same pins as sensor-node/config.h):
//   HC-SR04 TRIG -> GPIO6, ECHO -> GPIO7
//
// Power note (both boards):
//   VCC on 5 V  -> ECHO -> 1k -> pin, and pin -> 2k -> GND (the divider drops the 5 V echo to ~3.3 V)
//   VCC on 3V3  -> ECHO -> 1k -> pin, no 2k (a divider would drop the 3.3 V echo too low to read)
//   A normal HC-SR04 often stays silent on 3V3; the HC-SR04P / RCWL-1601 works there.
//
// 360 servo signal (optional, see the servo commands below): S3 -> GPIO18, DevKit -> D23.
//
// Each line shows: raw readings, the median used by the real firmware, and the LED zone.

#if CONFIG_IDF_TARGET_ESP32S3
const int PIN_TRIG = 6;
const int PIN_ECHO = 7;
const char *BOARD = "ESP32-S3";
const int PIN_SERVO = 18;
#else
const int PIN_TRIG = 18;
const int PIN_ECHO = 19;
const char *BOARD = "ESP32 DevKit V1";
const int PIN_SERVO = 23;
#endif

// Same thresholds as config.h (toy-car scale)
const float YELLOW_CM = 15;
const float RED_CM = 6;

const float NO_ECHO = 999;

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

float readOnce() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  unsigned long us = pulseIn(PIN_ECHO, HIGH, 25000);  // ~4 m max, 0 = no echo
  return us == 0 ? NO_ECHO : us * 0.0343f / 2;
}

float median3(float a, float b, float c) {
  return max(min(a, b), min(max(a, b), c));
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  delay(500);
  Serial.println();
  Serial.printf("=== HC-SR04 test (%s): TRIG=GPIO%d, ECHO=GPIO%d ===\n", BOARD, PIN_TRIG, PIN_ECHO);
  Serial.println("Move your hand toward the sensor. Expect the cm value to drop smoothly.");
  servoBegin();
}

int noEchoCount = 0;

void loop() {
  servoTick();
  static unsigned long last = 0;
  if (millis() - last < 200) return;
  last = millis();

  float a = readOnce(); delay(5);
  float b = readOnce(); delay(5);
  float c = readOnce();
  float cm = median3(a, b, c);

  if (muted) return;

  const char *zone = cm <= RED_CM ? "RED   (stop!)" : cm <= YELLOW_CM ? "YELLOW (close)" : "GREEN";

  if (cm >= NO_ECHO) {
    noEchoCount++;
    Serial.printf("raw: --  --  --   -> no echo (%d in a row)\n", noEchoCount);
    if (noEchoCount == 10) {
      Serial.println("  ! No echo for 10 readings. Check: VCC powered (a normal HC-SR04 needs 5V), GND shared,");
      Serial.printf("    TRIG on GPIO%d, ECHO into GPIO%d (no 2k when VCC is 3V3), nothing within ~2 cm.\n",
                    PIN_TRIG, PIN_ECHO);
    }
  } else {
    noEchoCount = 0;
    Serial.printf("raw: %5.1f %5.1f %5.1f  -> %5.1f cm  %s\n", a, b, c, cm, zone);
  }
}
