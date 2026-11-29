// Smart Garage - Sensor node (ESP32-S3 N16R8)
// Arduino IDE board: "ESP32S3 Dev Module", Flash Size 16MB, PSRAM "OPI PSRAM" (or Disabled).
// If Serial Monitor stays empty while plugged into the native "USB" port,
// set Tools -> "USB CDC On Boot" -> Enabled, or use the "COM"/UART port.
//
// Sensors:   HC-SR04 ultrasonic, DHT22, MQ-2, water level
// Actuators: WS2812B x3 parking LEDs, SG90 servo door, relay ceiling light
//
// Libraries (Arduino Library Manager):
//   PubSubClient (Nick O'Leary), ArduinoJson (Benoit Blanchon, v7),
//   DHT sensor library + Adafruit Unified Sensor, Adafruit NeoPixel, ESP32Servo (Kevin Harrington)
//
// MQTT  publish:   garage/sensor/env       {"temp","hum","smoke","water"}   every 5 s
//                  garage/sensor/distance  {"cm","zone"}                    on change / 2 s
//                  garage/sensor/door      {"state":"open|closed"}          retained, servo position
//                  garage/sensor/actuators {"door","light"}                 retained, on change
//                  garage/sensor/status    online | offline (LWT)           retained
//       subscribe: garage/cmd/door  open|close
//                  garage/cmd/light on|off
// Serial (115200): same commands typed as "door open", "door close", "light on", "light off"

#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <DHT.h>
#include <Adafruit_NeoPixel.h>
#include <ESP32Servo.h>
#include "config.h"

WiFiClient net;
PubSubClient mqtt(net);
DHT dht(PIN_DHT, DHT22);
Adafruit_NeoPixel leds(3, PIN_LEDS, NEO_GRB + NEO_KHZ800);
Servo doorServo;

// ---------- state ----------
float distanceCm = 999;
const char *zone = "green";
float temp = NAN, hum = NAN;
int smoke = 0, water = 0;
bool doorOpenCmd = false;   // servo position
bool lightOn = false;

unsigned long lastEnv = 0, lastDist = 0, lastDistPub = 0, lastLog = 0, lastReconnect = 0;
float lastPubCm = -100;
const char *lastPubZone = "";

// ---------- helpers ----------
void publishJson(const char *topic, JsonDocument &doc, bool retain = false) {
  char buf[200];
  size_t n = serializeJson(doc, buf);
  mqtt.publish(topic, (const uint8_t *)buf, n, retain);
}

void publishActuators() {
  JsonDocument doc;
  doc["door"] = doorOpenCmd ? "open" : "closed";
  doc["light"] = lightOn ? "on" : "off";
  publishJson("garage/sensor/actuators", doc, true);
}

// No door sensor: the door state is the position the servo was told to go to.
void publishDoor() {
  JsonDocument doc;
  doc["state"] = doorOpenCmd ? "open" : "closed";
  publishJson("garage/sensor/door", doc, true);
}

// ---------- actuators ----------
void setDoor(bool open) {
  doorOpenCmd = open;
#if USE_SERVO
  doorServo.write(open ? DOOR_OPEN_ANGLE : DOOR_CLOSED_ANGLE);
#endif
  publishDoor();
  publishActuators();
}

void setLight(bool on) {
  lightOn = on;
#if USE_LIGHT
  digitalWrite(PIN_RELAY, (on ^ RELAY_ACTIVE_LOW) ? HIGH : LOW);
#endif
  publishActuators();
}

// Parking aid (feature 4): runs locally so it reacts instantly, even offline.
void updateLeds() {
  leds.clear();
  if (strcmp(zone, "green") == 0) leds.setPixelColor(0, leds.Color(0, 255, 0));
  else if (strcmp(zone, "yellow") == 0) leds.setPixelColor(1, leds.Color(255, 160, 0));
  else if ((millis() / 250) % 2) leds.setPixelColor(2, leds.Color(255, 0, 0));  // blinking red = STOP
  leds.show();
}

// ---------- sensors ----------
float readUltrasonicOnce() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  unsigned long us = pulseIn(PIN_ECHO, HIGH, 25000);  // ~4 m max
  return us == 0 ? 999 : us * 0.0343f / 2;
}

float readDistance() {
  // median of 3 rejects the odd spurious echo
  float a = readUltrasonicOnce(); delay(5);
  float b = readUltrasonicOnce(); delay(5);
  float c = readUltrasonicOnce();
  return max(min(a, b), min(max(a, b), c));
}

// ---------- commands (MQTT or Serial) ----------
void handleCommand(const String &what, const String &arg) {
  if (what == "door") setDoor(arg == "open");
  else if (what == "light") setLight(arg == "on");
  else return;
  Serial.printf("[cmd] %s %s\n", what.c_str(), arg.c_str());
}

void onMqtt(char *topic, byte *payload, unsigned int len) {
  String t(topic), msg;
  for (unsigned int i = 0; i < len; i++) msg += (char)payload[i];
  msg.trim();
  if (t.startsWith("garage/cmd/")) handleCommand(t.substring(11), msg);
}

void readSerial() {
  static String line;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      line.trim();
      int sp = line.indexOf(' ');
      if (sp > 0) handleCommand(line.substring(0, sp), line.substring(sp + 1));
      line = "";
    } else {
      line += c;
    }
  }
}

// ---------- network ----------
void ensureConnected() {
  if (WiFi.status() != WL_CONNECTED) return;  // WiFi auto-reconnects in the background
  if (mqtt.connected() || millis() - lastReconnect < 3000) return;
  lastReconnect = millis();
  Serial.printf("[mqtt] connecting to %s:%d ... ", MQTT_HOST, MQTT_PORT);
  if (mqtt.connect("garage-esp32", "garage/sensor/status", 1, true, "offline")) {
    Serial.println("ok");
    mqtt.publish("garage/sensor/status", "online", true);
    mqtt.subscribe("garage/cmd/#");
    publishDoor();
    publishActuators();
  } else {
    Serial.printf("failed rc=%d\n", mqtt.state());
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
#if USE_LIGHT
  pinMode(PIN_RELAY, OUTPUT);
#endif
  dht.begin();  // ADC default attenuation already covers 0-3.3 V
  leds.begin();
  leds.setBrightness(80);
#if USE_SERVO
  doorServo.setPeriodHertz(50);
  doorServo.attach(PIN_SERVO, 500, 2400);
#endif
  setDoor(false);
  setLight(false);

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("[wifi] connecting to %s\n", WIFI_SSID);

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqtt);
}

void loop() {
  ensureConnected();
  mqtt.loop();
  readSerial();
  unsigned long now = millis();

  if (now - lastDist >= 150) {
    lastDist = now;
    distanceCm = readDistance();
    zone = distanceCm <= RED_CM ? "red" : distanceCm <= YELLOW_CM ? "yellow" : "green";
    bool changed = fabs(distanceCm - lastPubCm) >= 1.0 || strcmp(zone, lastPubZone) != 0;
    if (mqtt.connected() && (changed || now - lastDistPub >= 2000)) {
      JsonDocument doc;
      doc["cm"] = round(distanceCm * 10) / 10.0;
      doc["zone"] = zone;
      publishJson("garage/sensor/distance", doc);
      lastPubCm = distanceCm;
      lastPubZone = zone;
      lastDistPub = now;
    }
  }

  if (now - lastEnv >= 5000 || lastEnv == 0) {
    lastEnv = now;
    float t = dht.readTemperature(), h = dht.readHumidity();
    if (!isnan(t)) temp = t;
    if (!isnan(h)) hum = h;
    smoke = analogRead(PIN_MQ2);
    water = analogRead(PIN_WATER);

    if (mqtt.connected()) {
      JsonDocument doc;
      if (!isnan(temp)) doc["temp"] = round(temp * 10) / 10.0;
      if (!isnan(hum)) doc["hum"] = round(hum * 10) / 10.0;
      doc["smoke"] = smoke;
      doc["water"] = water;
      publishJson("garage/sensor/env", doc);
    }
  }

  updateLeds();

  if (now - lastLog >= 2000) {
    lastLog = now;
    Serial.printf("[sensor] dist=%.1fcm zone=%s temp=%.1f hum=%.1f smoke=%d water=%d door=%s | wifi=%s mqtt=%s\n",
                  distanceCm, zone, temp, hum, smoke, water, doorOpenCmd ? "open" : "closed",
                  WiFi.status() == WL_CONNECTED ? "ok" : "--", mqtt.connected() ? "ok" : "--");
  }
}
