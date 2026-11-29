# Smart Garage · Wiring guide · คู่มือการต่อสาย

This guide builds the hardware one part at a time. You test each part before moving on to the next one. The pin map is the same as in [architecture.md](architecture.md) (see the wiring table there). Do not change a pin here without also changing the firmware.

> **Pin numbers.** On the ESP32, "GPIO13" means the pin labelled **13** / **D13** / **IO13** on the DevKit. On the Raspberry Pi, **pin 1–40 is the physical header position** and **GPIOx is the BCM number**. For example, SDA is GPIO2 and sits at physical pin 3.

---

## 1. Parts and tools checklist

**Boards and power**

- [ ] ESP32 DevKit + a USB **data** cable (some cables only carry charge)
- [ ] Raspberry Pi 5 + official 27 W USB-C power supply + microSD with Raspberry Pi OS
- [ ] External 5 V supply, ≥ 2 A (recommended for the SG90 servo)
- [ ] 2 × full-size breadboards (830 points) and jumper wires (M-M and M-F)

**Sensors and actuators**

- [ ] HC-SR04 ultrasonic
- [ ] DHT22 (bare 4-pin, or a 3-pin module)
- [ ] MQ-2 gas/smoke module
- [ ] Water level sensor (analog, `+ / − / S`)
- [ ] WS2812B RGB LEDs × 3 (or a 3-LED strip piece)
- [ ] *Optional:* SG90 micro servo
- [ ] *Optional:* 5 V relay module + 5 V LED strip/lamp (the model's "ceiling light")
- [ ] BH1750 light sensor module
- [ ] USB webcam **or** Pi Camera + the Pi 5 22-pin camera cable

**Passive parts**

| Part | Qty | Used for |
|---|---|---|
| 330 Ω resistor | 1 | WS2812B data line |
| 1 kΩ resistor | 1 | HC-SR04 ECHO divider (top) |
| 2 kΩ resistor | 1 | HC-SR04 ECHO divider (bottom). Two 1 kΩ in series also work. |
| 10 kΩ resistor | 2 (+2) | DHT22 pull-up, MQ-2 divider (top). Add 2 more if you build the 20 kΩ from two 10 kΩ. |
| 20 kΩ resistor | 1 | MQ-2 divider (bottom). Two 10 kΩ in series also work. |
| 470–1000 µF electrolytic capacitor, ≥ 10 V | 1–2 | Across 5 V/GND at the LEDs. A second one is optional at the servo. |

**Tools:** multimeter, small screwdriver, wire stripper, a glass of water (for the water sensor), and a PC with Arduino IDE / PlatformIO and a serial monitor.

---

## 2. Safety notes · ความปลอดภัย

- **Unplug the USB/power before you change any wire.** Check the wiring before you plug it back in.
- **ESP32 and Pi GPIOs are 3.3 V only.** Never put 5 V on a GPIO. This is why the HC-SR04 ECHO and the MQ-2 AO go through voltage dividers.
- **Do NOT wire 220 V mains. ห้ามต่อไฟบ้าน 220V เด็ดขาด.** The relay in this project switches a **5 V LED strip/lamp** only. Mains wiring can kill you and is not part of this project.
- **All grounds must be connected together**: ESP32 GND, breadboard GND rails, and the GND of any external 5 V supply. Without a common ground, signals float and parts behave randomly.
- **Electrolytic capacitors have polarity.** The stripe (−) goes to GND. A reversed capacitor can pop.
- **The MQ-2 heater gets hot.** Don't touch the mesh while it runs, and keep it away from paper or plastic.
- **Don't power the servo from the 3V3 rail**, and preferably not from the ESP32 at all (see step 7).
- **Shut down the Raspberry Pi** (`sudo shutdown -h now`) and unplug it before you connect anything to its header or camera connector.

---

## 3. ESP32 pins: the EN / VP / VN side

The ESP32 sits on one breadboard, so only **one row of pins** can be reached. Every signal uses the **EN / VP / VN side** of the DevKit. The sketches show that side with the USB connector at the bottom. `->` is an ESP32 output, `<-` is an ESP32 input, and `<->` is both.

**38-pin ESP32 DevKitC**

```
 3V3        ==  3V3 rail
 EN             (reset, leave free)
 VP  (36)       not used (input only)
 VN  (39)       not used (input only)
 34        <-  MQ-2 AO       (via 10k/20k divider)
 35        <-  water level S
 32        ->  HC-SR04 TRIG
 33        <-  HC-SR04 ECHO  (via 1k/2k divider)
 25        <-> DHT22 DATA    (10k pull-up to 3V3)
 26        ->  relay IN               [optional]
 27             spare
 14        ->  SG90 signal            [optional]
 12             AVOID (strapping pin)
 GND        ==  GND rail
 13        ->  WS2812B DIN   (via 330 ohm)
 SD2            flash, never use
 SD3            flash, never use
 CMD            flash, never use
 5V         ==  5V rail
    [ USB ]
```

**30-pin DOIT ESP32 DevKit V1**

```
 EN             (reset, leave free)
 VP             not used (input only)
 VN             not used (input only)
 D34       <-  MQ-2 AO       (via 10k/20k divider)
 D35       <-  water level S
 D32       ->  HC-SR04 TRIG
 D33       <-  HC-SR04 ECHO  (via 1k/2k divider)
 D25       <-> DHT22 DATA    (10k pull-up to 3V3)
 D26       ->  relay IN               [optional]
 D27            spare
 D14       ->  SG90 signal            [optional]
 D12            AVOID (strapping pin)
 D13       ->  WS2812B DIN   (via 330 ohm)
 GND        ==  GND rail
 VIN        ==  5V rail (5 V from USB)
    [ USB ]     3V3 is on the OTHER side, see Step 1
```

**Pins to avoid, and why the chosen ones are fine**

| Pins | Problem | In this project |
|---|---|---|
| ADC2: GPIO0, 2, 4, 12–15, 25–27 | `analogRead()` does not work while WiFi is on | Both analog sensors use **ADC1** (GPIO34, GPIO35). GPIO25 (DHT22), GPIO13, GPIO14 and GPIO26 are ADC2 pins but are used only as **digital** pins, which is fine. GPIO27 is spare. |
| ADC1: GPIO32, 33 | none (ADC1 works with WiFi on) | Used as **digital** pins here (HC-SR04 TRIG and ECHO) |
| Strapping pins GPIO0, 2, 12, 15 | Their level at reset changes boot mode or flash voltage. A pulled pin can stop the board from booting or flashing. | Not used. **GPIO12 is on this side of the board, so leave it empty.** If it is pulled high at boot, it sets the flash voltage wrong and the board won't boot. |
| GPIO6–11 (SD2, SD3, CMD, …) | Connected to the on-board flash | Never use them |
| GPIO34–39 (34, 35, VP = 36, VN = 39) | Input only, no internal pull-ups | 34 and 35 are used for analog inputs. VP (36) and VN (39) are not used. |

---

## 4. Build steps

### Step 0 · Flash the firmware and open the serial monitor

Flash the sensor-node firmware with nothing connected, then open the serial monitor at **115200 baud**. Every 2 s you should see a line like this:

```
[sensor] dist=34.2cm zone=green temp=28.4 hum=61.0 smoke=412 water=95 door=closed | wifi=ok mqtt=ok
```

The values are meaningless until each part is wired. Each "Test it" below tells you which field to watch. `door=` is the servo's commanded position. There is no door sensor in this build. You can also type these commands into the serial monitor to test the actuators: `door open`, `door close`, `light on`, `light off`.

---

### Step 1 · Power rails · รางไฟ

ESP32 DevKit powered by **USB**. Set up the breadboard like this:

| From | To |
|---|---|
| ESP32 **3V3** | Rail A (+) → **3V3 rail** |
| ESP32 **5V** (38-pin) / **VIN** (30-pin) | Rail B (+) → **5V rail** (a separate rail, never joined to 3V3) |
| ESP32 **GND** | Both (−) rails → **GND** |
| External 5 V supply GND (when used) | **GND rail** (common ground) |

**Which board do you have?**

- **38-pin DevKitC:** 3V3, GND and 5V are all on the EN / VP / VN side, so everything works from that one side.
- **30-pin DOIT DevKit V1:** this side only has **VIN** (5 V from USB) and **GND**. **3V3 is on the other side.** Fixes, in order of preference:
  1. Put the ESP32 across **two breadboards pushed side by side**, or across the centre gap of a **wide breadboard**, so both rows of pins can be reached.
  2. Run **one female-to-male jumper** from the 3V3 header pin to the 3V3 rail *before* pressing the board into the breadboard, or solder one wire to the 3V3 pin.
  3. Feed the 3V3 rail from a small **AMS1117-3.3 regulator** powered from VIN (VIN → regulator IN, regulator GND → GND rail, regulator OUT → 3V3 rail).

> **Do NOT power the DHT22 or the water level sensor from 5 V** to work around a missing 3V3. Their signal would then go above 3.3 V and can damage GPIO25 / GPIO35. Only the HC-SR04, MQ-2, WS2812B, servo and relay go on the 5V rail. The HC-SR04 and MQ-2 signals go through dividers.

**Extra parts:** none on the 38-pin board. On the 30-pin board, you need a second breadboard, one F-M jumper, or an AMS1117-3.3 module.

**Test it:** with USB plugged in, measure with the multimeter. The 3V3 rail should read about 3.3 V and the 5V rail about 4.7–5.0 V (relative to GND). Check that the 3V3 rail and the 5V rail are **not** shorted together.

---

### Step 2 · HC-SR04 ultrasonic (distance car → wall)

| HC-SR04 pin | Connect to |
|---|---|
| VCC | **5V rail** |
| TRIG | **GPIO32** |
| ECHO | **1 kΩ** → node X → **GPIO33**. Node X → **2 kΩ** → GND |
| GND | **GND rail** |

The divider brings 5 V × 2k / (1k + 2k) down to about **3.3 V** at GPIO33.

**Extra parts:** 1 kΩ + 2 kΩ (or 1 kΩ + 2 × 1 kΩ in series).

**Test it:** watch `dist=`. Move your hand toward the sensor from about 1 m away. `dist` should go down smoothly, and `zone` should change from `green` to `yellow` to `red`.

---

### Step 3 · WS2812B RGB LEDs × 3 (parking aid)

| WS2812B pin | Connect to |
|---|---|
| 5V / VDD | **5V rail** |
| GND / VSS | **GND rail** |
| DIN (LED 0) | **330 Ω** → **GPIO13** (put the resistor close to the first LED) |
| DOUT (LED 0) → DIN (LED 1), DOUT (LED 1) → DIN (LED 2) | chain them (follow the arrow printed on the strip) |
| Capacitor 470–1000 µF | across **5V and GND, close to the LEDs** (stripe/− to GND) |

Chain order: **LED 0 = green, LED 1 = yellow, LED 2 = red.**

**Extra parts:** 330 Ω resistor, 470–1000 µF capacitor.

**Test it:** with the HC-SR04 from step 2 connected, move your hand closer. Green should light when far (`zone=green`), yellow when getting close (`zone=yellow`), and red for STOP (`zone=red`).

---

### Step 4 · DHT22 (temperature + humidity)

| DHT22 pin | Bare 4-pin sensor (grille facing you, left → right) | 3-pin module |
|---|---|---|
| VCC | pin 1 → **3V3 rail** (never 5 V) | `+` → **3V3 rail** (never 5 V) |
| DATA | pin 2 → **GPIO25**, plus **10 kΩ from DATA to 3V3** | `out` → **GPIO25** (no extra resistor) |
| NC | pin 3 → leave unconnected | n/a |
| GND | pin 4 → **GND rail** | `−` → **GND rail** |

**Extra parts:** a 10 kΩ pull-up, only for the bare 4-pin sensor. 3-pin modules already have one, so skip it there.

**Test it:** `temp` and `hum` show real numbers (not `nan`). Breathe gently on the sensor. `hum` should rise within a few seconds and fall back slowly.

---

### Step 5 · MQ-2 smoke / gas (analog)

| MQ-2 module pin | Connect to |
|---|---|
| VCC | **5V rail** (powers the heater) |
| GND | **GND rail** |
| AO | **10 kΩ** → node Y → **GPIO34**. Node Y → **20 kΩ** → GND |
| DO | **not used**, leave unconnected |

The divider brings 5 V × 20k / (10k + 20k) down to about **3.3 V** max at GPIO34 (ADC1).

**Extra parts:** 10 kΩ + 20 kΩ (or 10 kΩ + 2 × 10 kΩ in series).

**Warm-up:** the heater needs **1–2 minutes** before readings settle. For calibration, ideally run it for **24 hours** first (burn-in).

**Test it:** after warm-up, `smoke` holds a steady baseline (it will not be 0 or 4095). Hold an *unlit* lighter near the sensor and press the gas button for a second. `smoke` should jump up and then fall back.

---

### Step 6 · Water level sensor (analog)

| Sensor pin | Connect to |
|---|---|
| `+` | **3V3 rail** (never 5 V) |
| `S` | **GPIO35** (ADC1) |
| `−` | **GND rail** |

**Extra parts:** none. It runs on 3.3 V, so the output never goes above 3.3 V.

**Test it:** `water` is low when dry. Dip the sensor tracks into a glass of water (keep the electronics dry). `water` should rise the deeper you dip it.

---

### Step 7 · SG90 micro servo (optional, garage door)

| Servo wire | Connect to |
|---|---|
| Brown | **GND** (common with the ESP32 GND) |
| Red | **5 V**: preferably an **external 5 V supply**. You can use the 5V rail for a quick test only. |
| Orange | **GPIO14** (signal) |

**Extra parts:** an external 5 V ≥ 2 A supply (recommended). Its GND **must** connect to the GND rail. An optional 470 µF capacitor across the servo 5 V/GND helps.

**Test it:** type `door open` and the horn turns to the open position, and the log line shows `door=open`. Type `door close` and it goes back (`door=closed`). This reported position is what the server receives on `garage/sensor/door`, because there is no separate door sensor. The ESP32 must not reset while the servo moves. If it does, see the troubleshooting section below.

---

### Step 8 · Relay module → ceiling light (optional)

> **5 V model only. Never connect 220 V mains to the relay. ห้ามต่อไฟบ้าน 220V.**

Control side:

| Relay module pin | Connect to |
|---|---|
| VCC | **5V rail** |
| GND | **GND rail** |
| IN | **GPIO26** |

Load side (switches a 5 V LED strip/lamp):

| From | To |
|---|---|
| 5 V supply `+` | relay **COM** |
| relay **NO** | LED strip/lamp `+` |
| LED strip/lamp `−` | 5 V supply GND |

Many relay modules are **active-LOW**: the relay switches on when IN is LOW. The firmware has a `RELAY_ACTIVE_LOW` setting. If the light does the opposite of the command, flip that setting.

**Extra parts:** a 5 V LED strip or lamp for the model.

**Test it:** type `light on`. The relay clicks, its LED lights and the lamp turns on. Type `light off` and the lamp turns off.

---

### Step 9 · Raspberry Pi 5: BH1750 light sensor (I2C)

Shut down and unplug the Pi first.

| BH1750 pin | Pi 5 header |
|---|---|
| VCC | **pin 1** (3V3) |
| GND | **pin 6** (GND) |
| SDA | **pin 3** (GPIO2 / SDA) |
| SCL | **pin 5** (GPIO3 / SCL) |
| ADDR | unconnected **or** GND → address **0x23** |

**Extra parts:** none. The module and the Pi already have pull-ups.

Enable I2C, then reboot:

```bash
sudo raspi-config        # Interface Options → I2C → Enable
sudo reboot
```

**Test it:**

```bash
sudo apt install -y i2c-tools
i2cdetect -y 1
```

The grid should show **23**. If it shows **5c**, ADDR is pulled high, so tie it to GND. Once `vision.py` is running, cover the sensor and the published `lux` value should drop.

---

### Step 10 · Raspberry Pi 5: camera

Use **one** of these.

| Camera | Connect to | Test |
|---|---|---|
| USB webcam | any USB port on the Pi | `ls /dev/video*` lists a device |
| Pi Camera (CSI) | a CAM connector on the Pi 5 using the **22-pin Pi 5 camera cable**. The Pi 5 has the small 22-pin connector, so the old 15-pin cable from the Pi 4 does not fit. Connect it with the Pi powered off. | `rpicam-hello --list-cameras` lists the camera |

**Test it:** run the command in the table, then start `vision.py` and check that `data/latest.jpg` updates.

---

## 5. Troubleshooting · แก้ปัญหา

| Symptom | Likely cause | Fix |
|---|---|---|
| DHT22 reads `nan` | No pull-up on DATA (bare 4-pin sensor), wrong pin order, loose wire, wrong GPIO, or read faster than every 2 s | Add 10 kΩ DATA → 3V3, check the pinout (pin 1 VCC, 2 DATA, 4 GND), make sure DATA is on GPIO25, and reseat the wires |
| Ultrasonic always `0` or `999` | No 5 V on VCC, TRIG/ECHO swapped, divider wired wrong (ECHO never reaches GPIO33), missing GND, or nothing within range | Check VCC = 5 V, TRIG = GPIO32, ECHO → 1 kΩ → GPIO33 with 2 kΩ to GND, and check the common GND. Aim at a flat surface 5–200 cm away. |
| MQ-2 always `4095` | Divider missing or wrong, so AO above 3.3 V saturates the ADC. DO is wired instead of AO, or the divider's GND end is not connected. | Wire AO → 10 kΩ → GPIO34 with 20 kΩ to GND and measure ≤ 3.3 V at GPIO34. Use AO, not DO. Let it warm up 1–2 min. |
| WS2812B flicker or wrong colours | Missing common GND, no 330 Ω or capacitor, long data wire at 3.3 V logic, DIN/DOUT reversed, or the colour order setting doesn't match the LEDs (WS2812B is usually GRB) | Keep a common GND, add 330 Ω and 470–1000 µF, keep the data wire short (or use a 74AHCT125 level shifter), follow the strip arrow, and check the colour-order setting in the firmware |
| Servo jitter, or the ESP32 resets / prints "Brownout detector was triggered" | The servo current spike pulls the ESP32 5 V down, or there is no common ground | Power the servo from an external 5 V ≥ 2 A supply, connect its GND to the GND rail, and add 470 µF across the servo power |
| `i2cdetect` shows nothing | I2C not enabled or no reboot after enabling it, SDA/SCL swapped, BCM numbers mixed up with physical pins, no 3V3/GND, or a loose jumper | Enable I2C in `raspi-config` and reboot (check that `ls /dev/i2c-1` exists). SDA = pin 3, SCL = pin 5, VCC = pin 1, GND = pin 6. Use bus 1 (`-y 1`). |
