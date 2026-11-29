#include <Arduino.h>

// MQ-2 smoke / gas bench test for the Smart Garage sensor node.
// No WiFi, no libraries. Open Serial Monitor at 115200 baud.
//
// The pin depends on the board you build for:
//   ESP32-S3 N16R8 (same pin as sensor-node/config.h):  AO -> GPIO4  (ADC1_CH3)
//   Classic ESP32 DevKit V1:                            AO -> GPIO34 (ADC1_CH6, the "D34" pin)
//
// Wiring (MQ-2 module with 4 pins: VCC, GND, DO, AO):
//   MQ-2 VCC -> 5V          (the heater needs 5 V; its red power LED must be on)
//   MQ-2 GND -> GND
//   MQ-2 AO  -> 10k -> GPIO, and GPIO -> 20k -> GND   (two 10k in series also work for the 20k)
//               (AO can reach 5 V; the divider keeps the pin at or below 3.3 V)
//   MQ-2 DO  -> not connected
//
//   VCC on 3V3 instead: the LED lights but the heater is too weak to sense gas properly.
//   Use it only to check the wiring; AO then needs no divider (set DIVIDER_FITTED to false).
//
// The heater needs 1-2 minutes to warm up before readings settle.

#if CONFIG_IDF_TARGET_ESP32S3
const int PIN_MQ2 = 4;
const char *BOARD = "ESP32-S3";
#else
const int PIN_MQ2 = 34;
const char *BOARD = "ESP32 DevKit V1";
#endif

const bool DIVIDER_FITTED = true;      // 10k/20k divider on AO -> pin sees 2/3 of AO
const int SMOKE_THRESHOLD = 1000;      // the server uses SMOKE_THRESHOLD from .env (default 1800); keep them the same
const int RISE_ALERT = 200;            // this much above the clean-air baseline counts as "gas nearby"
const unsigned long WARMUP_MS = 120000;

int baseline = -1;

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
  analogReadResolution(12);            // 0..4095, same as the firmware
  delay(500);
  Serial.println();
  Serial.printf("=== MQ-2 test (%s): AO -> GPIO%d ===\n", BOARD, PIN_MQ2);
  Serial.println("Warming up the heater for 2 minutes. Readings are shown but not trusted yet.");
}

void loop() {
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
  delay(1000);
}
