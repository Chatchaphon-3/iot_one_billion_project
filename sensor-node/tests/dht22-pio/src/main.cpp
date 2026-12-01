#include <Arduino.h>
#include <DHT.h>

// DHT11 temperature + humidity bench test for the Smart Garage sensor node (ESP32-S3 N16R8).
// No WiFi. Open Serial Monitor at 115200 baud.
//
// Wiring (same pin as sensor-node/config.h):
//   DHT11 VCC  -> 3V3       (never 5V: DATA would go above 3.3 V and can damage GPIO15)
//   DHT11 DATA -> GPIO15    (bare 4-pin sensor: also 10k from DATA to 3V3; 3-pin modules have it)
//   DHT11 GND  -> GND

const int PIN_DHT = 15;
const int DHT_TYPE = DHT11;   // DHT22 if yours is the white sensor

DHT dht(PIN_DHT, DHT_TYPE);
int fails = 0;

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.printf("=== DHT11 test (ESP32-S3): DATA -> GPIO%d ===\n", PIN_DHT);
  Serial.println("Breathe gently on the sensor. Expect hum to rise within a few seconds.");
  dht.begin();
}

void loop() {
  delay(2500);                // a DHT11 needs at least 1 s between reads (the library enforces 2 s)
  float t = dht.readTemperature();
  float h = dht.readHumidity();

  if (isnan(t) || isnan(h)) {
    fails++;
    Serial.printf("read failed (%d in a row)\n", fails);
    if (fails == 3) {
      Serial.printf("  ! Check: VCC on 3V3, GND shared, DATA on GPIO%d, 10k pull-up on a bare sensor, DHT_TYPE.\n",
                    PIN_DHT);
    }
    return;
  }
  fails = 0;
  Serial.printf("temp=%.1f C  hum=%.1f %%  OK\n", t, h);
}
