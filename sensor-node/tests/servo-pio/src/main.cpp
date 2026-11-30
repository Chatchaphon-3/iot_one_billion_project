#include <Arduino.h>

// Continuous-rotation (360 deg) servo bench test - SG90-360 / FS90R style.
// No WiFi. Open Serial Monitor at 115200 baud.
//
// A 360 servo does NOT go to an angle. The pulse width sets SPEED + DIRECTION:
//   ~1500 us = stop,  < 1500 us = turn one way,  > 1500 us = turn the other way.
// (That's why the old angle test spun forever at "0 deg" = 500 us.)
//
// Wiring (same pin as sensor-node/config.h):
//   brown  (GND)    -> GND
//   red    (V+)     -> 5V   (NOT 3V3)
//   orange (signal) -> GPIO17
//
// Commands (type + Enter):
//   x | 0         stop
//   -100..100     run continuously at that speed % (sign = direction)  e.g. 50  -30
//   f N  / b N    forward / backward at 50 % for N ms, then stop       e.g. f 1000
//   o / c         door open / close: run DOOR_MOVE_MS forward / backward
//   p N           set the stop pulse (us) if it still creeps at "stop" e.g. p 1480
//   ?             status + help

const int PIN_SERVO = 17;
const int SERVO_BITS = 14;

int stopUs = 1500;              // calibrate with "p N" until "x" fully stops it
const int SPAN_US = 500;        // 100 % speed = stopUs +/- 500 us
const int DOOR_SPEED = 50;      // % used by o / c / f / b
const int DOOR_MOVE_MS = 1500;  // how long o / c run; tune for your door

int speedPct = 0;
unsigned long stopAt = 0;       // millis() when a timed run ends (0 = none)

void writeUs(int us) {
  ledcWrite(PIN_SERVO, (uint32_t)us * ((1 << SERVO_BITS) - 1) / 20000);  // 50 Hz = 20 ms
}

void setSpeed(int pct) {
  speedPct = constrain(pct, -100, 100);
  int us = stopUs + speedPct * SPAN_US / 100;
  writeUs(us);
  Serial.printf("speed %4d %%  (pulse %d us)%s\n", speedPct, us, speedPct == 0 ? "  STOP" : "");
}

void runFor(int pct, long ms) {
  if (ms <= 0) { Serial.println("Time must be > 0 ms"); return; }
  setSpeed(pct);
  stopAt = millis() + ms;
  Serial.printf("  ...for %ld ms\n", ms);
}

void printHelp() {
  Serial.println("Commands: x | -100..100 | f N | b N | o | c | p N | ?");
}

void handleSerial() {
  if (!Serial.available()) return;
  String in = Serial.readStringUntil('\n');
  in.trim();
  if (in.isEmpty()) return;

  char c = tolower(in[0]);
  long arg = in.substring(1).toInt();
  stopAt = 0;                                   // any new command cancels a timed run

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
  }
  else if (c == '?') {
    Serial.printf("speed %d %%, stop pulse %d us\n", speedPct, stopUs);
    printHelp();
  } else {
    Serial.printf("Unknown: \"%s\"\n", in.c_str());
    printHelp();
  }
}

void setup() {
  Serial.begin(115200);
  Serial.setTimeout(50);
  delay(1500);                    // give the USB serial port time to come up
  Serial.printf("\n=== 360 servo test: signal -> GPIO%d ===\n", PIN_SERVO);

  if (!ledcAttach(PIN_SERVO, 50, SERVO_BITS)) {
    Serial.println("[FAIL] ledcAttach failed - check PIN_SERVO");
    while (true) delay(1000);
  }
  setSpeed(0);                    // start STOPPED
  Serial.println("If it still creeps, tune with \"p 1480\" / \"p 1520\" until it stops.");
  printHelp();
}

void loop() {
  handleSerial();
  if (stopAt && (long)(millis() - stopAt) >= 0) {
    stopAt = 0;
    setSpeed(0);
  }
}
