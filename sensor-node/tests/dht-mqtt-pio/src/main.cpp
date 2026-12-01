#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <DHT.h>
#include "secrets.h"

// DHT22 + MQTT bench test for the Smart Garage sensor node (ESP32-S3 N16R8).
// Reads temperature and humidity, publishes them, and listens for its own message
// coming back from the broker. Open Serial Monitor at 115200 baud.
//
// Wiring (same pin as sensor-node/config.h):
//   DHT22 VCC  -> 3V3       (never 5V: DATA would go above 3.3 V and can damage GPIO15)
//   DHT22 DATA -> GPIO15    (bare 4-pin sensor: also 10k from DATA to 3V3; 3-pin modules have it)
//   DHT22 GND  -> GND
//
// Watch from the Pi:  mosquitto_sub -h localhost -t 'garage/sensor/env' -v
//
// Same topic as the real firmware, so the readings also show on the dashboard and are saved in
// its history. smoke and water are left out. Use "garage/test/env" to keep test data out of it.

const char *TOPIC_ENV = "garage/sensor/env";
const char *CLIENT_ID = "garage-dht-test";   // not "garage-esp32": a shared id makes the two kick each other off

const int PIN_DHT = 15;
const int DHT_TYPE = DHT11;                  // DHT11 if yours is the blue sensor

const unsigned long READ_MS = 5000;          // same as the firmware; a DHT22 needs at least 2 s between reads
const unsigned long RETRY_MS = 3000;
const unsigned long ECHO_TIMEOUT_MS = 2000;

DHT dht(PIN_DHT, DHT_TYPE);
WiFiClient net;
PubSubClient mqtt(net);

String pending;                              // payload we are waiting to get back
unsigned long sentAt = 0, lastRead = 0, lastTry = 0, lastWifiLog = 0;
bool wifiUp = false;
int dhtFails = 0;
unsigned long dhtOk = 0, sent = 0, echoed = 0;

const char *mqttError(int rc) {
  switch (rc) {
    case -4: return "no reply from the broker";
    case -3: return "connection lost";
    case -2: return "cannot reach the broker: check MQTT_HOST, same network, mosquitto running, firewall";
    case 4:  return "bad username or password";
    case 5:  return "not authorized: broker needs a login (allow_anonymous is off)";
    default: return "see PubSubClient state codes";
  }
}

void onMqtt(char *topic, byte *payload, unsigned int len) {
  if (pending.length() == 0 || len != pending.length() || memcmp(payload, pending.c_str(), len) != 0) return;
  echoed++;
  Serial.printf("[mqtt] broker returned it in %lu ms  OK  (dht %lu, sent %lu, returned %lu)\n",
                millis() - sentAt, dhtOk, sent, echoed);
  pending = "";
}

void checkWifi() {
  bool up = WiFi.status() == WL_CONNECTED;
  if (up != wifiUp) {
    wifiUp = up;
    if (up) Serial.printf("[wifi] connected, ip %s, signal %d dBm\n",
                          WiFi.localIP().toString().c_str(), WiFi.RSSI());
    else Serial.println("[wifi] lost, reconnecting...");
  } else if (!up && millis() - lastWifiLog >= 5000) {
    lastWifiLog = millis();
    Serial.printf("[wifi] still connecting to \"%s\" (status %d): check the name, password, 2.4 GHz\n",
                  WIFI_SSID, WiFi.status());
  }
}

void checkMqtt() {
  if (!wifiUp || mqtt.connected()) return;
  if (lastTry != 0 && millis() - lastTry < RETRY_MS) return;
  pending = "";
  Serial.printf("[mqtt] connecting to %s:%d ... ", MQTT_HOST, MQTT_PORT);
  if (mqtt.connect(CLIENT_ID)) {
    Serial.println("ok");
    if (!mqtt.subscribe(TOPIC_ENV)) Serial.println("[mqtt] subscribe failed");
  } else {
    Serial.printf("failed rc=%d (%s)\n", mqtt.state(), mqttError(mqtt.state()));
  }
  lastTry = millis();
}

void readAndPublish() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (isnan(t) || isnan(h)) {
    dhtFails++;
    Serial.printf("[dht] read failed (%d in a row), nothing published\n", dhtFails);
    if (dhtFails == 3) {
      Serial.printf("  ! Check: VCC on 3V3, GND shared, DATA on GPIO%d, 10k pull-up on a bare sensor, DHT_TYPE.\n",
                    PIN_DHT);
    }
    return;
  }
  dhtFails = 0;
  dhtOk++;
  Serial.printf("[dht] temp=%.1f C  hum=%.1f %%\n", t, h);

  if (!mqtt.connected()) {
    Serial.println("[mqtt] not connected, reading not published");
    return;
  }
  JsonDocument doc;
  doc["temp"] = round(t * 10) / 10.0;
  doc["hum"] = round(h * 10) / 10.0;
  String payload;
  serializeJson(doc, payload);
  pending = payload;
  sentAt = millis();
  if (mqtt.publish(TOPIC_ENV, payload.c_str())) {
    sent++;
    Serial.printf("[mqtt] published %s  %s\n", TOPIC_ENV, payload.c_str());
  } else {
    pending = "";
    Serial.println("[mqtt] publish failed");
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.printf("=== DHT22 + MQTT test (ESP32-S3): DATA -> GPIO%d, topic %s ===\n", PIN_DHT, TOPIC_ENV);
  dht.begin();
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqtt);
  mqtt.setSocketTimeout(5);
  lastRead = millis();   // first read after READ_MS, when the sensor has settled
}

void loop() {
  checkWifi();
  checkMqtt();
  mqtt.loop();
  if (pending.length() > 0 && millis() - sentAt >= ECHO_TIMEOUT_MS) {
    Serial.println("[mqtt] the message did not come back within 2 s");
    pending = "";
  }
  if (millis() - lastRead >= READ_MS) {
    lastRead = millis();
    readAndPublish();
  }
  delay(5);
}
