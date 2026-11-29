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
// Each line shows: raw readings, the median used by the real firmware, and the LED zone.

#if CONFIG_IDF_TARGET_ESP32S3
const int PIN_TRIG = 6;
const int PIN_ECHO = 7;
const char *BOARD = "ESP32-S3";
#else
const int PIN_TRIG = 18;
const int PIN_ECHO = 19;
const char *BOARD = "ESP32 DevKit V1";
#endif

// Same thresholds as config.h (toy-car scale)
const float YELLOW_CM = 15;
const float RED_CM = 6;

const float NO_ECHO = 999;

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
}

int noEchoCount = 0;

void loop() {
  float a = readOnce(); delay(5);
  float b = readOnce(); delay(5);
  float c = readOnce();
  float cm = median3(a, b, c);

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
  delay(200);
}
