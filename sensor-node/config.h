#pragma once
// ===== Network (WiFi name/password live in secrets.h) =====
#if __has_include("secrets.h")
#include "secrets.h"     // WIFI_SSID / WIFI_PASS (not in git)
#else
#error "Copy secrets.example.h to secrets.h and put your WiFi name and password in it"
#endif
#define MQTT_HOST     "192.168.1.44"   // Raspberry Pi IP address (run `hostname -I` on the Pi)
#define MQTT_PORT     1883

#define USE_NETWORK   1   // 0 = sensors only (no WiFi/MQTT), 1 = connect to WiFi + MQTT

// ===== Pins (bench-tested in tests/all-sensors-pio) =====
// Board: ESP32-S3 N16R8 (ESP32-S3-DevKitC-1 layout), all on the 3V3 / RST / 5V side.
// Do not use: GPIO26-37 (flash + octal PSRAM), GPIO0/3/45/46 (boot strapping),
// GPIO19/20 (native USB), GPIO43/44 (serial/USB-UART).
//   DHT11    VCC -> 3V3, DATA -> GPIO15 (bare sensor: 10k DATA -> 3V3)
//   HC-SR04  VCC -> 5V, TRIG -> GPIO6, ECHO -> 1k -> GPIO7, GPIO7 -> 2k -> GND
//   Servo    (360 continuous) brown -> GND, red -> 5V, orange -> GPIO18
//   SW-520D  module: VCC -> 3V3 (NOT 5V), DO -> GPIO4 | bare switch: GPIO4 + GND (internal pull-up)
//   Water    + -> 3V3 (NOT 5V), S -> GPIO5
//   All GNDs joined.
#define PIN_VIB     4    // SW-520D tilt/vibration switch, digital, interrupt on every edge
#define PIN_WATER   5    // ADC1_CH4 (ADC1 keeps working with WiFi on)
#define PIN_TRIG    6
#define PIN_ECHO    7    // through the 1k/2k divider
#define PIN_DHT     15
#define DHT_TYPE    DHT11
#define PIN_SERVO   18
//   LEDs     GPIO -> 220R -> LED long leg (+), short leg (-) -> GND
#define PIN_LED_GREEN   21
#define PIN_LED_YELLOW  47
#define PIN_LED_RED     48

//   Light    (ceiling) GPIO14 -> 220R -> LED long leg (+), short leg (-) -> GND, switched by MQTT garage/cmd/light on|off
#define PIN_LIGHT        16
#define LIGHT_ACTIVE_LOW 0   // 1 = relay module that switches on when its input is LOW

// ===== Auto ceiling light (lux from the BH1750 on the Pi, MQTT garage/gateway/lux) =====
// In auto mode: ON when darker than LUX_ON, OFF when brighter than LUX_OFF (the gap stops flicker).
#define LUX_ON      10
#define LUX_OFF     150

// ===== Parking zones: distance from car to wall (cm). =====
//   >= YELLOW_CM or no echo: green | RED_CM..YELLOW_CM: yellow | under RED_CM: red
#define YELLOW_CM   15
#define RED_CM      6

// ===== SW-520D vibration =====
#define VIB_THRESHOLD    1      // edges in one second that count as vibration (tilt = 1)
#define VIB_DEBOUNCE_US  200    // ignore contact chatter shorter than this
#define VIB_HOLD_MS      3000   // keep tilt = 1 this long after the last shake (stops alert spam)

// ===== 360 servo garage door (timed moves, no position feedback) =====
// Heavy door: opening lifts against gravity, closing is helped by it, so each direction
// has its own speed and time. Tune with the serial commands "f N" (open) and "b N" (close).
#define SERVO_STOP_US   1500   // pulse where the servo stands still; adjust with "p N" if it creeps
#define SERVO_SPAN_US   500    // 100 % speed = stop +/- this
#define DOOR_DIR        -1     // +1 or -1: flips which way is "open"
#define OPEN_SPEED      70     // % while lifting
#define CLOSE_SPEED     70     // % while lowering
#define DOOR_OPEN_MS    1480   // how long "open" runs
#define DOOR_CLOSE_MS   1400   // how long "close" runs (lower = closes less)
#define RAMP_MS         250    // soft start / soft stop
#define HOLD_OPEN_PCT   0      // if the open door sags on its own, try 3..8 (pushes up gently)
