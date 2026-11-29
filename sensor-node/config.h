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
// Board: ESP32-S3 N16R8 (ESP32-S3-DevKitC-1 layout).
// All on ONE side of the board (the 3V3 / RST / 5V side) so it can sit on a
// single breadboard with only that row of pins reachable.
// Do not use: GPIO26-37 (flash + octal PSRAM), GPIO0/3/45/46 (boot strapping),
// GPIO19/20 (native USB), GPIO43/44 (serial/USB-UART).
#define PIN_MQ2     4    // ADC1_CH3, through 10k/20k divider
#define PIN_WATER   5    // ADC1_CH4
#define PIN_TRIG    6
#define PIN_ECHO    7    // through 1k/2k voltage divider (or a single series resistor)
#define PIN_DHT     15
#define PIN_LEDS    16   // WS2812B DIN via 330 ohm
#define PIN_SERVO   17
#define PIN_RELAY   18

// ===== Parking LEDs: distance from car to wall (cm). Scale for a toy car. =====
#define YELLOW_CM   15   // closer than this -> yellow "getting close"
#define RED_CM      6    // closer than this -> red "STOP"

// ===== Servo angles =====
#define DOOR_CLOSED_ANGLE 0
#define DOOR_OPEN_ANGLE   90
