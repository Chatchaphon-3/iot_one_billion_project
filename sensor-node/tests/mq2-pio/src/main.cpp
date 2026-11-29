#include <Arduino.h>

// Ultrasonic (HC-SR04) bench test for the Smart Garage sensor node.
// No WiFi, no libraries. Open Serial Monitor at 115200 baud.
//
// Board: ESP32-S3 (Tools -> Board -> "ESP32S3 Dev Module").
// Same pins as sensor-node/config.h (ESP32-S3 N16R8 pin map).
//
// Wiring:
//   HC-SR04 VCC  -> 5V (VIN)
//   HC-SR04 GND  -> GND
//   HC-SR04 TRIG -> GPIO6
//   HC-SR04 ECHO -> 1k -> GPIO7, and GPIO7 -> 2k -> GND
//                   (the divider drops the 5 V echo to ~3.3 V; never connect ECHO straight to the ESP32)
//                   Only one resistor? Put 1k-10k in series: ECHO -> resistor -> GPIO7.
//                   HC-SR04P (3.3 V version): VCC on 3V3, ECHO straight to GPIO7, no resistor.
//
// Each line shows: raw readings, the median used by the real firmware, and the LED zone.

const int PIN_TRIG = 15;
const int PIN_ECHO = 16;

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
  Serial.println("=== HC-SR04 test (ESP32-S3): TRIG=GPIO6, ECHO=GPIO7 ===");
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
      Serial.println("  ! No echo for 10 readings. Check: VCC on 5V (not 3V3), GND shared,");
      Serial.println("    TRIG on GPIO6, ECHO divider into GPIO7, nothing within ~2 cm of the sensor.");
    }
  } else {
    noEchoCount = 0;
    Serial.printf("raw: %5.1f %5.1f %5.1f  -> %5.1f cm  %s\n", a, b, c, cm, zone);
  }
  delay(200);
}
