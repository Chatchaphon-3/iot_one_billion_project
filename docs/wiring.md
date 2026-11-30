# Smart Garage · Wiring guide · คู่มือการต่อสาย

This guide builds the hardware one part at a time. You test each part before moving on to the next one. The pin map is the same as in [architecture.md](architecture.md) (see the wiring table there) and in `sensor-node/config.h`. Do not change a pin here without also changing the firmware.

> **Pin numbers.** The sensor node is an **ESP32-S3 N16R8** on an **ESP32-S3-DevKitC-1** layout (2 × 22 pins). "GPIO16" means the pin labelled **16** on the board's silkscreen. On the Raspberry Pi, **pin 1–40 is the physical header position** and **GPIOx is the BCM number**. For example, SDA is GPIO2 and sits at physical pin 3.

---

## 1. Parts and tools checklist

**Boards and power**

- [ ] ESP32-S3 N16R8 DevKitC-1 (2 × 22 pins) + a USB-C **data** cable (some cables only carry charge)
- [ ] Raspberry Pi 5 + official 27 W USB-C power supply + microSD with Raspberry Pi OS
- [ ] External 5 V supply, ≥ 2 A (recommended for the SG90 servo)
- [ ] 2 × full-size breadboards (830 points) and jumper wires (M-M and M-F)

**Sensors and actuators**

- [ ] HC-SR04 ultrasonic (or the 3.3 V **HC-SR04P** variant)
- [ ] DHT22 (bare 4-pin, or a 3-pin module)
- [ ] SW-520D tilt/vibration switch (module or bare switch)
- [ ] Water level sensor (analog, `+ / − / S`)
- [ ] WS2812B RGB LEDs × 3 (or a 3-LED strip piece)
- [ ] *Optional:* SG90 micro servo
- [ ] *Optional:* 5 V relay module + 5 V LED strip/lamp (the model's "ceiling light")
- [ ] MPU-6050 accelerometer/gyro module (GY-521)
- [ ] USB webcam **or** Pi Camera + the Pi 5 22-pin camera cable

**Passive parts**

| Part | Qty | Used for |
|---|---|---|
| 330 Ω resistor | 1 | WS2812B data line |
| 1 kΩ resistor | 1 | HC-SR04 ECHO divider (top) |
| 2 kΩ resistor | 1 | HC-SR04 ECHO divider (bottom). Two 1 kΩ in series also work. |
| 10 kΩ resistor | 1 | DHT22 pull-up (bare 4-pin sensor only). The SW-520D module needs no resistor. |
| 470–1000 µF electrolytic capacitor, ≥ 10 V | 1–2 | Across 5 V/GND at the LEDs. A second one is optional at the servo. |

> **Short on resistors?** Some resistors can be skipped:
> - **330 Ω (WS2812B):** you can skip it if the data wire is short.
> - **10 kΩ DHT22 pull-up:** you can skip it on a 3-pin module, which already has one.
> - **HC-SR04 ECHO:** if you have **only one resistor**, put it **in series on ECHO** (any value from 1 kΩ to 10 kΩ, ECHO → resistor → GPIO7). This is a minimum fallback. It only limits the current into the pin's protection diode, so the 1k/2k divider is still better.
> - **HC-SR04P / 3.3 V variant:** powered from 3V3, it needs **no resistor at all** on ECHO.
> - **SW-520D:** no resistor is needed for the module: power it from **3V3** and wire DO straight to GPIO4. A bare 2-leg switch needs one 10 kΩ pull-up from GPIO4 to 3V3 (or the firmware's internal pull-up once it reads the pin digitally).

**Tools:** multimeter, small screwdriver, wire stripper, a glass of water (for the water sensor), and a PC with Arduino IDE / PlatformIO and a serial monitor.

---

## 2. Safety notes · ความปลอดภัย

- **Unplug the USB/power before you change any wire.** Check the wiring before you plug it back in.
- **ESP32-S3 and Pi GPIOs are 3.3 V only.** The S3 is **not 5 V tolerant**, so never put 5 V on a GPIO. This is why the HC-SR04 ECHO goes through a divider, and why the SW-520D module must be powered from 3V3 (its DO then never exceeds 3.3 V).
- **Do NOT wire 220 V mains. ห้ามต่อไฟบ้าน 220V เด็ดขาด.** The relay in this project switches a **5 V LED strip/lamp** only. Mains wiring can kill you and is not part of this project.
- **All grounds must be connected together**: ESP32-S3 GND, breadboard GND rails, and the GND of any external 5 V supply. Without a common ground, signals float and parts behave randomly.
- **Electrolytic capacitors have polarity.** The stripe (−) goes to GND. A reversed capacitor can pop.
- **The SW-520D is a mechanical switch:** no heater and no warm-up, but don't drop it or bend the leads.
- **Don't power the servo from the 3V3 rail**, and preferably not from the ESP32-S3 at all (see step 7).
- **Shut down the Raspberry Pi** (`sudo shutdown -h now`) and unplug it before you connect anything to its header or camera connector.

---

## 3. ESP32-S3 pins: the left header (J1)

The board sits on one breadboard, so only **one row of pins** can be reached. Every signal **and** all the power pins (3V3, 5V, GND) are on the **left header J1**, the 3V3 / RST / 5V side. The sketch shows J1 with the USB connectors at the bottom. `->` is an ESP32-S3 output, `<-` is an input, and `<->` is both.

**Left header J1 (used)**

```
 3V3        ==  3V3 rail
 3V3            (second 3V3 pin)
 RST            (reset, leave free)
 4         <-  SW-520D DO                            digital
 5         <-  water level S                         ADC1_CH4
 6         ->  HC-SR04 TRIG
 7         <-  HC-SR04 ECHO  (via 1k/2k divider)
 15        <-> DHT22 DATA    (10k pull-up to 3V3)
 16        ->  WS2812B DIN   (via 330 ohm)
 17        ->  SG90 signal            [optional]
 18        ->  relay IN               [optional]
 8              spare (ADC1)
 3              AVOID (strapping pin)
 46             AVOID (strapping pin)
 9              spare (ADC1)
 10             spare (ADC1)
 11             spare
 12             spare
 13             spare
 14             spare
 5V         ==  5V rail (5 V from USB)
 GND        ==  GND rail
   [ COM ]  [ USB ]      <- two USB-C ports
```

**Right header J3 (not used):** GND, TX (43), RX (44), 1, 2, 42, 41, 40, 39, 38, 37, 36, 35, 0, 45, 48, 47, 21, 20, 19, GND, GND.

**Pins to avoid, and why the chosen ones are fine**

| Pins | Problem | In this project |
|---|---|---|
| ADC2: GPIO11–20 | `analogRead()` does not work while WiFi is on | The analog sensor (water level) uses **ADC1** (GPIO5). GPIO4 is a digital input (SW-520D). GPIO15–18 are ADC2 pins but are used only as **digital** pins, which is fine. |
| ADC1: GPIO1–10 | none (ADC1 works with WiFi on) | GPIO5 is an analog input. GPIO4 is a digital input (SW-520D). GPIO6/7 are used as digital pins (HC-SR04). GPIO8, 9 and 10 are spare ADC1 pins for future analog sensors. |
| Strapping pins GPIO0, 3, 45, 46 | Their level at reset selects the boot mode. A pulled pin can stop the board from booting or flashing. | Not used. **GPIO3 and GPIO46 are on the left header, so leave them empty.** |
| GPIO26–32 | Connected to the SPI flash | Not broken out. Never use them. |
| GPIO33–37 | Used by the **octal PSRAM** on the N16R8 (R8 = 8 MB octal PSRAM) | Not used. 35/36/37 are on the right header, so leave them free. |
| GPIO19 / GPIO20 | Native USB D− / D+ (the "USB" port) | Not used |
| GPIO43 / GPIO44 | UART0 TX / RX (the "COM" port and the serial monitor) | Not used |
| GPIO48 (board v1.0) / GPIO38 (v1.1) | On-board RGB LED | Not used by the firmware. Don't wire anything to it. |
| All GPIOs | **Not 5 V tolerant** | HC-SR04 ECHO goes through a divider. DHT22, the water sensor and the SW-520D run on 3V3. |

---

## 4. Build steps

### Step 0 · Flash the firmware and open the serial monitor

The DevKitC-1 has **two USB-C ports**:

- **COM**: a USB-UART bridge on UART0 (GPIO43/44)
- **USB**: the S3's native USB (GPIO19/20)

Either one can flash the board.

Arduino IDE settings (**Tools** menu):

| Setting | Value |
|---|---|
| Board | **ESP32S3 Dev Module** |
| Flash Size | **16MB (128Mb)** |
| PSRAM | **OPI PSRAM** (or Disabled) |
| USB CDC On Boot | **Enabled** if you use the native **USB** port for the serial monitor. **Disabled** if you use the **COM** port. |

If the native USB port doesn't show up for uploading, hold **BOOT**, press **RST**, then release **BOOT**. Press **RST** again after the upload.

Flash the sensor-node firmware with nothing connected, then open the serial monitor at **115200 baud**. Every 2 s you should see a line like this:

```
[sensor] dist=34.2cm zone=green temp=28.4 hum=61.0 water=95 door=closed | wifi=ok mqtt=ok
```

The values are meaningless until each part is wired. Each "Test it" below tells you which field to watch. `door=` is the servo's commanded position. There is no door sensor in this build. You can also type these commands into the serial monitor to test the actuators: `door open`, `door close`, `light on`, `light off`.

---

### Step 1 · Power rails · รางไฟ

ESP32-S3 powered by **USB** (either port). Set up the breadboard like this:

| From (left header J1) | To |
|---|---|
| **3V3** (top pin) | Rail A (+) → **3V3 rail** |
| **5V** (second from the bottom) | Rail B (+) → **5V rail** (a separate rail, never joined to 3V3) |
| **GND** (bottom pin) | Both (−) rails → **GND** |
| External 5 V supply GND (when used) | **GND rail** (common ground) |

3V3, 5V and GND are all on the left header, so the whole build works from that one row of pins.

> **Do NOT power the DHT22, the water level sensor or the SW-520D module from 5 V.** Their signal would then go above 3.3 V and can damage GPIO15 / GPIO5 / GPIO4. Only the HC-SR04, WS2812B, servo and relay go on the 5V rail, and the HC-SR04 ECHO goes through a divider.

**Extra parts:** none.

**Test it:** with USB plugged in, measure with the multimeter. The 3V3 rail should read about 3.3 V and the 5V rail about 4.7–5.0 V (relative to GND). Check that the 3V3 rail and the 5V rail are **not** shorted together.

---

### Step 2 · HC-SR04 ultrasonic (distance car → wall)

| HC-SR04 pin | Connect to |
|---|---|
| VCC | **5V rail** |
| TRIG | **GPIO6** |
| ECHO | **1 kΩ** → node X → **GPIO7**. Node X → **2 kΩ** → GND |
| GND | **GND rail** |

The divider brings 5 V × 2k / (1k + 2k) down to about **3.3 V** at GPIO7.

- **Minimum fallback:** a single 1 kΩ–10 kΩ resistor in series (ECHO → resistor → GPIO7).
- **HC-SR04P (3.3 V variant):** connect VCC to the **3V3 rail** and ECHO directly to GPIO7, with no resistor.

**Extra parts:** 1 kΩ + 2 kΩ (or 1 kΩ + 2 × 1 kΩ in series).

**Test it:** watch `dist=`. Move your hand toward the sensor from about 1 m away. `dist` should go down smoothly, and `zone` should change from `green` to `yellow` to `red`.

---

### Step 3 · WS2812B RGB LEDs × 3 (parking aid)

| WS2812B pin | Connect to |
|---|---|
| 5V / VDD | **5V rail** |
| GND / VSS | **GND rail** |
| DIN (LED 0) | **330 Ω** → **GPIO16** (put the resistor close to the first LED. It is optional with a short wire.) |
| DOUT (LED 0) → DIN (LED 1), DOUT (LED 1) → DIN (LED 2) | chain them (follow the arrow printed on the strip) |
| Capacitor 470–1000 µF | across **5V and GND, close to the LEDs** (stripe/− to GND) |

Chain order: **LED 0 = green, LED 1 = yellow, LED 2 = red.**

**Extra parts:** 330 Ω resistor (optional with a short wire), 470–1000 µF capacitor.

**Test it:** with the HC-SR04 from step 2 connected, move your hand closer. Green should light when far (`zone=green`), yellow when getting close (`zone=yellow`), and red for STOP (`zone=red`).

---

### Step 4 · DHT22 (temperature + humidity)

| DHT22 pin | Bare 4-pin sensor (grille facing you, left → right) | 3-pin module |
|---|---|---|
| VCC | pin 1 → **3V3 rail** (never 5 V) | `+` → **3V3 rail** (never 5 V) |
| DATA | pin 2 → **GPIO15**, plus **10 kΩ from DATA to 3V3** | `out` → **GPIO15** (no extra resistor) |
| NC | pin 3 → leave unconnected | n/a |
| GND | pin 4 → **GND rail** | `−` → **GND rail** |

**Extra parts:** a 10 kΩ pull-up, only for the bare 4-pin sensor. 3-pin modules already have one, so skip it there.

**Test it:** `temp` and `hum` show real numbers (not `nan`). Breathe gently on the sensor. `hum` should rise within a few seconds and fall back slowly.

---

### Step 5 · SW-520D tilt/vibration switch (digital)

The SW-520D is a ball-type tilt switch: a small metal ball bridges two contacts when the sensor is tilted or shaken. The module version adds a comparator and a sensitivity trimmer; the bare switch is a plain dry contact.

| SW-520D module pin | Connect to |
|---|---|
| VCC | **3V3 rail** (not 5 V, so DO stays at 3.3 V) |
| GND | **GND rail** |
| DO | **GPIO4** (digital input, no divider) |
| AO | **not used**, leave unconnected (module versions) |

**Bare 2-pin switch:** one leg → **GPIO4**, the other → **GND**, plus **10 kΩ from GPIO4 to 3V3** (pull-up). Watch out for contact bounce if the firmware counts pulses.

**Extra parts:** none for the module. A bare switch uses the 10 kΩ pull-up.

**Test it:** once the sensor-node sketch publishes `garage/sensor/tilt`, `tilt` reads `0` while the board sits level and `1` when you tilt or shake the switch. The module's onboard LED should change too; turn its trimmer if it is too sensitive or not sensitive enough.

> **Sensor-node note.** The sketch in `sensor-node/` was intentionally not changed with the MQ-2 → SW-520D swap. It still does an `analogRead()` on GPIO4 and publishes `garage/sensor/env` with a `smoke` field. The gateway no longer reads that field: it expects `{"tilt":0|1}` on `garage/sensor/tilt`. The firmware must publish that topic before the dashboard tile shows a value.

---

### Step 6 · Water level sensor (analog)

| Sensor pin | Connect to |
|---|---|
| `+` | **3V3 rail** (never 5 V) |
| `S` | **GPIO5** (ADC1_CH4) |
| `−` | **GND rail** |

**Extra parts:** none. It runs on 3.3 V, so the output never goes above 3.3 V.

**Test it:** `water` is low when dry. Dip the sensor tracks into a glass of water (keep the electronics dry). `water` should rise the deeper you dip it.

---

### Step 7 · SG90 micro servo (optional, garage door)

| Servo wire | Connect to |
|---|---|
| Brown | **GND** (common with the ESP32-S3 GND) |
| Red | **5 V**: preferably an **external 5 V supply**. You can use the 5V rail for a quick test only. |
| Orange | **GPIO17** (signal) |

**Extra parts:** an external 5 V ≥ 2 A supply (recommended). Its GND **must** connect to the GND rail. An optional 470 µF capacitor across the servo 5 V/GND helps.

**Test it:** type `door open` and the horn turns to the open position, and the log line shows `door=open`. Type `door close` and it goes back (`door=closed`). This reported position is what the server receives on `garage/sensor/door`, because there is no separate door sensor. The ESP32-S3 must not reset while the servo moves. If it does, see the troubleshooting section below.

---

### Step 8 · Relay module → ceiling light (optional)

> **5 V model only. Never connect 220 V mains to the relay. ห้ามต่อไฟบ้าน 220V.**

Control side:

| Relay module pin | Connect to |
|---|---|
| VCC | **5V rail** |
| GND | **GND rail** |
| IN | **GPIO18** |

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

### Step 9 · Raspberry Pi 5: MPU-6050 door sensor (I2C)

The MPU-6050 (usually the blue **GY-521** board) is stuck on the **door leaf** and tells the
Pi how far the door is tilted. If the servo says "closed" but the MPU-6050 says the door is
tilted open, somebody pushed or pried it open: the server raises **ขโมยเข้า** and asks Gemini.

Shut down and unplug the Pi first.

```
 Pi 5 header (pin 1 is the corner nearest the SD card)     GY-521 / MPU-6050
   pin 1  3V3   ●  ● pin 2  5V
   pin 3  SDA   ●  ● pin 4  5V   <- don't touch             VCC ── pin 1  (3V3)
   pin 5  SCL   ●  ● pin 6  GND                             GND ── pin 6  (GND)
                                                            SCL ── pin 5  (GPIO3 / SCL)
                                                            SDA ── pin 3  (GPIO2 / SDA)
                                                            XDA, XCL, INT ── not connected
                                                            AD0 ── not connected or GND → 0x68
```

| MPU-6050 (GY-521) pin | Pi 5 header |
|---|---|
| VCC | **pin 1** (3V3) |
| GND | **pin 6** (GND) |
| SCL | **pin 5** (GPIO3 / SCL) |
| SDA | **pin 3** (GPIO2 / SDA) |
| AD0 | unconnected **or** GND → address **0x68** (AD0 to 3V3 → 0x69, then set `MPU_ADDR=0x69`) |
| XDA, XCL, INT | unconnected |

**Extra parts:** 4 flexible jumper wires long enough to reach the door, with some slack at the hinge.
The GY-521 already has its own regulator and I2C pull-ups.

> **ใช้ 3.3 V (pin 1)** — GY-521 มี regulator บนบอร์ด ต่อ 5 V ก็ทำงาน แต่ 3.3 V ปลอดภัยกว่าสำหรับขา I2C ของ Pi
> ระวังเลื่อนผิดช่อง: pin 4 เป็น **5 V** ติดกับ pin 5 (SCL)
> สาย I2C ไม่ควรยาวเกิน ~50 cm และต้องเผื่อให้งอตามบานพับได้ตอนประตูเปิด/ปิด (ใช้สายอ่อน มัดชิดบานพับ)

**Mounting:** stick the board flat on the inside of the door with **double-sided tape or hot glue**
so it cannot slide. With the door closed, one of the arrows printed on the board (**X** or **Y**)
should point straight down; by default the code uses **Y** (`MPU_AXIS=y`). The angle is measured from
vertical: closed ≈ 0°, a tilt-up door fully open ≈ 90°. The door counts as open above
`DOOR_OPEN_DEG` (default 30°, in `gateway/server/.env`).

> ใช้ accelerometer วัดมุมเทียบแรงโน้มถ่วง จึงเหมาะกับ **ประตูแบบยก/พับขึ้น (tilt-up)** แบบโมเดลนี้
> ถ้าเป็นประตูบานสวิงที่หมุนรอบแกนตั้ง มุมเทียบแรงโน้มถ่วงจะไม่เปลี่ยน ต้องใช้ gyro integrate แทน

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

The grid should show **68** (or **69** if AD0 is tied high). Nothing at all → SDA/SCL swapped, a loose
wire, or I2C is not enabled.

Read the angle on each axis without starting the whole service:

```bash
cd ~/iot/gateway/vision
.venv/bin/python -c '
import math, time
from smbus2 import SMBus
bus = SMBus(1)
bus.write_byte_data(0x68, 0x6B, 0)          # wake up
s16 = lambda h, l: ((h << 8) | l) - 65536 if h & 0x80 else (h << 8) | l
while True:
    r = bus.read_i2c_block_data(0x68, 0x3B, 6)
    a = [s16(r[i], r[i + 1]) / 16384 for i in (0, 2, 4)]
    g = math.sqrt(sum(v * v for v in a))
    print("  ".join(f"{n}={math.degrees(math.acos(min(1, abs(v) / g))):5.1f}" for n, v in zip("xyz", a)))
    time.sleep(0.3)
'
```

With the door closed, the axis you want reads close to **0**; open the door and it climbs towards 90.
If that is X instead of Y, add `Environment=MPU_AXIS=x` to `garage-vision.service` (or run
`vision.py --mpu-axis x`). Press Ctrl+C to stop. Once `vision.py` is running,
`mosquitto_sub -t garage/gateway/door_angle -v` shows `{"angle": 1.8, "gyro": 0.6}` every second,
and right away when the door moves.

**Break-in test:** close the door from the dashboard, wait 5 s, then lift the door by hand past 30°.
Within a second the dashboard turns red with "ขโมยเข้า! ประตูถูกเปิดทั้งที่ระบบสั่งปิดไว้", a snapshot
is saved and the Gemini analysis appears under the event. Opening it from the dashboard must **not**
raise it (mismatches are ignored for `DOOR_GRACE_S` seconds after each door command).

---

### Step 10 · Raspberry Pi 5: camera

Use **one** of these.

| Camera | Connect to | Test |
|---|---|---|
| USB webcam | any USB port on the Pi | `ls /dev/video*` lists a device |
| Pi Camera (CSI) | a CAM connector on the Pi 5 using the **22-pin Pi 5 camera cable**. The Pi 5 has the small 22-pin connector, so the old 15-pin cable from the Pi 4 does not fit. Connect it with the Pi powered off. | `rpicam-hello --list-cameras` lists the camera |

**Test it:** run the command in the table, then start `vision.py` and open `http://<pi-ip>:8000/` in a browser — the annotated picture should move. `curl -s localhost:8000/health` should say `"camera":true`.

---

## 5. Troubleshooting · แก้ปัญหา

| Symptom | Likely cause | Fix |
|---|---|---|
| Serial monitor stays empty | The "USB CDC On Boot" setting doesn't match the USB port you plugged into, or the baud rate is wrong | Native **USB** port → CDC On Boot **Enabled**. **COM** port → **Disabled**. Re-upload, set 115200 baud, and press RST. |
| DHT22 reads `nan` | No pull-up on DATA (bare 4-pin sensor), wrong pin order, loose wire, wrong GPIO, or read faster than every 2 s | Add 10 kΩ DATA → 3V3, check the pinout (pin 1 VCC, 2 DATA, 4 GND), make sure DATA is on GPIO15, and reseat the wires |
| Ultrasonic always `0` or `999` | No 5 V on VCC, TRIG/ECHO swapped, divider wired wrong (ECHO never reaches GPIO7), missing GND, or nothing within range | Check VCC = 5 V (3V3 for HC-SR04P), TRIG = GPIO6, ECHO → 1 kΩ → GPIO7 with 2 kΩ to GND, and check the common GND. Aim at a flat surface 5–200 cm away. |
| SW-520D always `1` (or always `0`) | Module powered from 5 V, DO on the wrong pin, missing common GND, or the trimmer is at one end | Power VCC from 3V3, DO → GPIO4, common GND, and turn the trimmer to the middle; check that the onboard LED changes when you tilt the switch. |
| WS2812B flicker or wrong colours | Missing common GND, no 330 Ω or capacitor, long data wire at 3.3 V logic, DIN/DOUT reversed, or the colour order setting doesn't match the LEDs (WS2812B is usually GRB) | Keep a common GND, add 330 Ω and 470–1000 µF, keep the data wire on GPIO16 short (or use a 74AHCT125 level shifter), follow the strip arrow, and check the colour-order setting in the firmware |
| Servo jitter, or the ESP32-S3 resets / prints "Brownout detector was triggered" | The servo current spike pulls the board's 5 V down, or there is no common ground | Power the servo from an external 5 V ≥ 2 A supply, connect its GND to the GND rail, and add 470 µF across the servo power |
| Board won't boot or flash after wiring | Something is pulling a strapping pin (GPIO0, 3, 45 or 46), or a part is wired to GPIO35–37 (PSRAM) | Keep GPIO3 and GPIO46 on the left header empty. Use only the pins in the sketch above. |
| `i2cdetect` shows nothing | I2C not enabled or no reboot after enabling it, SDA/SCL swapped, BCM numbers mixed up with physical pins, no 3V3/GND, or a loose jumper | Enable I2C in `raspi-config` and reboot (check that `ls /dev/i2c-1` exists). SDA = pin 3, SCL = pin 5, VCC = pin 1, GND = pin 6. Use bus 1 (`-y 1`). |
