#pragma once
// ===== Edit these for your network =====
#define WIFI_SSID     "your-wifi"
#define WIFI_PASS     "your-password"
#define MQTT_HOST     "192.168.1.50"   // Raspberry Pi IP address (run `hostname -I` on the Pi)
#define MQTT_PORT     1883

// ===== Which optional parts are connected =====
#define USE_SERVO      1   // SG90 garage door
#define USE_LIGHT      1   // relay -> ceiling light
#define RELAY_ACTIVE_LOW 1 // most blue relay modules switch ON when IN is LOW

// ===== Pins (see docs/wiring.md) =====
// All on ONE side of the DevKit (the EN / VP / VN side) so the board can sit
// on a single breadboard with only that row of pins reachable.
#define PIN_TRIG    32
#define PIN_ECHO    33   // through 1k/2k voltage divider
#define PIN_DHT     25
#define PIN_MQ2     34   // ADC1, through 10k/20k divider
#define PIN_WATER   35   // ADC1
#define PIN_LEDS    13   // WS2812B DIN via 330 ohm
#define PIN_SERVO   14
#define PIN_RELAY   26

// ===== Parking LEDs: distance from car to wall (cm). Scale for a toy car. =====
#define YELLOW_CM   15   // closer than this -> yellow "getting close"
#define RED_CM      6    // closer than this -> red "STOP"

// ===== Servo angles =====
#define DOOR_CLOSED_ANGLE 0
#define DOOR_OPEN_ANGLE   90
