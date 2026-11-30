#include <Arduino.h>

// MQ-2 smoke / gas bench test for the Smart Garage sensor node.
// No WiFi, no libraries. Open Serial Monitor at 115200 baud.
//
// Board: ESP32-S3 N16R8. Serial output goes to the native "USB" port (USB CDC on boot).
// Pin (same as sensor-node/config.h): AO -> GPIO4 (ADC1_CH3; ADC1 still works when WiFi is on).
//
// Wiring (MQ-2 module with 4 pins: VCC, GND, DO, AO):
//   MQ-2 VCC -> 5V          (the heater needs 5 V; its red power LED must be on)
//   MQ-2 GND -> GND
//   MQ-2 AO  -> 10k -> GPIO, and GPIO -> 20k -> GND   (two 10k in series also work for the 20k)
//               (AO can reach 5 V; the divider keeps the pin at or below 3.3 V)
//   MQ-2 DO  -> not connected
//   360 servo signal -> GPIO17 (optional; see the servo commands below)
//
//   VCC on 3V3 instead: the LED lights but the heater is too weak to sense gas properly.
//   Use it only to check the wiring; AO then needs no divider (set DIVIDER_FITTED to false).
//
// The heater needs 1-2 minutes to warm up before readings settle.

#if !CONFIG_IDF_TARGET_ESP32S3
#error "This test is for the ESP32-S3 N16R8. Build the esp32s3 env."
#endif

const int PIN_MQ2 = 8;

const bool DIVIDER_FITTED = true;      // 10k/20k divider on AO -> pin sees 2/3 of AO
const int SMOKE_THRESHOLD = 1000;      // the server uses SMOKE_THRESHOLD from .env (default 1800); keep them the same
const int RISE_ALERT = 200;            // this much above the clean-air baseline counts as "gas nearby"
const unsigned long WARMUP_MS = 120000;

int baseline = -1;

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

int readAveraged() {
  long sum = 0;
  for (int i = 0; i < 16; i++) {       // average 16 samples to smooth ADC noise
    sum += analogRead(PIN_MQ2);
    delay(2);
  }
  return sum / 16;
}

void setup() {
  Serial.begin(115200);
  delay(1500);                         // give the native USB serial port time to come up
  analogReadResolution(12);            // 0..4095, same as the firmware
  analogSetPinAttenuation(PIN_MQ2, ADC_11db);  // S3 full range is ~0..3.1 V; the divider keeps AO under that
  Serial.println();
  Serial.printf("=== MQ-2 test (ESP32-S3 N16R8): AO -> GPIO%d ===\n", PIN_MQ2);
  Serial.println("Warming up the heater for 2 minutes. Readings are shown but not trusted yet.");
  servoBegin();
}

void loop() {
  servoTick();
  static unsigned long last = 0;
  if (millis() - last < 1000) return;
  last = millis();

  int raw = readAveraged();
  int pinMv = analogReadMilliVolts(PIN_MQ2);
  float aoVolts = pinMv * (DIVIDER_FITTED ? 1.5f : 1.0f) / 1000.0f;
  unsigned long up = millis();
  bool warm = up >= WARMUP_MS;

  if (warm && baseline < 0) {
    baseline = raw;
    Serial.printf("--- Warm. Baseline = %d. Now hold an UNLIT lighter near the sensor and press the gas for 1 s. ---\n",
                  baseline);
  }

  if (muted) return;

  const char *status;
  if (raw >= 4090) status = "CLIPPED at 4095: divider missing/wrong, or DO wired instead of AO";
  else if (raw <= 5) status = "ZERO: AO not reaching the pin, or the MQ-2 has no power (is its LED on?)";
  else if (!warm) status = "warming up...";
  else if (raw > SMOKE_THRESHOLD) status = "SMOKE / GAS DETECTED (over threshold)";
  else if (raw > baseline + RISE_ALERT) status = "rising: gas nearby";
  else status = "clean air";

  if (warm) {
    Serial.printf("smoke=%4d  (pin %4d mV, AO %.2f V)  baseline %4d  %+5d  %s\n",
                  raw, pinMv, aoVolts, baseline, raw - baseline, status);
  } else {
    Serial.printf("smoke=%4d  (pin %4d mV, AO %.2f V)  warm-up %3lus left  %s\n",
                  raw, pinMv, aoVolts, (WARMUP_MS - up) / 1000, status);
  }
}
