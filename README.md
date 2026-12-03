# PawTemp — Pet Hydration Station

A heat-activated, gravity-fed pet water dispenser built on an **Arduino Uno R3**.
When it gets hot, or when the bowl runs empty, a servo turns the faucet open;
when the bowl reaches 75 %, it turns the faucet closed.

## Blueprint

![PawTemp blueprint — front and right views](docs/pawtemp-blueprint.png)

| #  | Part               | Role                                                        |
|----|--------------------|-------------------------------------------------------------|
| 01 | Bottle reservoir   | Water supply, mounted above the bowl                        |
| 02 | Gravity-fed hose   | Carries water from the reservoir to the bowl (faucet + servo) |
| 03 | Steel bowl         | The pet's bowl                                              |
| 04 | Water-level sensor | Strip sensor hanging into the bowl                          |
| 05 | LCD                | 16x2 I2C display: temperature, status, level                |
| 06 | Arduino enclosure  | Arduino Uno and wiring                                      |
| 07 | DS18B20 air probe  | Air temperature, shaded behind the sign                     |

The blueprint shows the refill rule as *air ≥ 33 °C and bowl < 75 %, or bowl ≤ 10 %*.
That matches the replacement sketch (`src/main.cpp`). The firmware currently on the
board (`src/main_2026-11-17.cpp`) opens for a low bowl only at **0 %**; see
[Firmware versions](#firmware-versions).

```
        ~~~ faucet ~~~
             ||                         +-----------------+
         [ SERVO ] <---- D7 ------------|                 |
             ||                         |                 |
             \/   water                 |   ARDUINO UNO   |
       .-----------------.              |                 |
       |  ~~~~~~~~~~~~~~ | <-- level -->| D8 (power) A3   |
       |  ~~ BOWL ~~~~~~ |    sensor    |                 |
       '-----------------'              |                 |
                                        |  D2  <---- DS18B20 temp probe
       +----------------+               |                 |
       | Temp: 33.5C    | <--- I2C -----| A4 (SDA) A5(SCL)|
       | OPEN     L:40% |               +-----------------+
       +----------------+
          16x2 LCD
```

---

## Firmware versions

| Program | File | Build / upload | Notes |
|---------|------|----------------|-------|
| **Nov 17 dispenser (on the board)** | `src/main_2026-11-17.cpp` | `pio run -e uno_nov17 -t upload` | Restored Nov 17 sketch with calibration and safety fixes. Described in this README. |
| Replacement dispenser | `src/main.cpp` | `pio run -t upload` | EEPROM multi-point calibration over Serial (`c`, `0`–`4`, `s`), latched faults acknowledged with `r`. Opens at ≤ 10 %. Not run on the board until calibrated. |
| Servo test | `src/servo_test.cpp` | `pio run -e servo_test -t upload` | Open 180° → 6 s → close 0° → 6 s, forever. |
| Servo zero | `src/servo_zero.cpp` | `pio run -e servo_zero -t upload` | Holds the servo at 0° so the horn can be re-seated at the closed faucet position. |
| Water sensor test | `src/water_sensor_test.cpp` | `pio run -e water_sensor_test -t upload` | Dry / partial / full captures; see `WATER_SENSOR_DIAGNOSTIC.md`. |
| Water sensor live | `src/water_sensor_live.cpp` | `pio run -e water_sensor_live -t upload` | Live off / pull-up / on readings twice per second. |
| DS18B20 test | `src/ds18b20_calibration_test.cpp` | `pio run -e ds18b20_test -t upload` | Sensor ID, CRC, stability and reference-point accuracy. |

All diagnostic sketches command the faucet closed. Open the Serial Monitor with
`pio device monitor` (9600 baud).

---

## How it works (Nov 17 dispenser)

Every **1 second** the Uno reads the temperature and the water level,
decides what the faucet should do, and prints a line to the Serial Monitor.

```
   +-----------+     +-------------+     +---------------+     +-----------+
   |  DS18B20  | --> |             | --> | state machine | --> |   SERVO   |
   |  temp °C  |     |  read every |     |  IDLE         |     | 0° / 180° |
   +-----------+     |   1 second  |     |  REFILLING    |     +-----------+
   +-----------+     |  (millis()) |     |  FULL         |     +-----------+
   |  level %  | --> |             | --> |  FAULT        | --> |  LCD +    |
   +-----------+     +-------------+     +---------------+     |  Serial   |
                                                               +-----------+
```

On power-up the servo is set to 0° (closed) before it is attached, so it does not jump.
Each level reading is the median of 5 samples taken 10 ms after powering the sensor.

### Open / close rules

| Faucet is...     | It does this when...                                          |
|------------------|---------------------------------------------------------------|
| **OPENS**        | temperature **≥ 33.0 °C** *and* bowl below 75 %               |
| **OPENS**        | bowl reads **0 %** (empty), at any temperature                |
| **CLOSES**       | bowl reaches **≥ 75 %**                                       |
| **CLOSES**       | still below 75 % **20 s** after opening → `NO WATER`          |
| **STAYS CLOSED** | temperature reads −127 °C (disconnected) or 85.0 °C (power-on glitch) → `SENSOR ERROR` |
| **STAYS CLOSED** | level raw reading below 600 or above 1015 (loose / shorted sensor) → `LEVEL ERROR` |

After a fill, while it stays hot, the faucet tops up again only after the level reads
below 75 % for **3 readings in a row**, so a level hovering at 74–75 % does not flutter.
When it is not hot, the dispenser waits until the level drops below 70 % before going
back to monitoring. `NO WATER` retries after 60 s; sensor errors clear as soon as the
reading is valid again.

### State machine

```
                      hot (>=33C) OR empty (0%)
                          AND level < 75%
        +----------+ ---------------------------> +-------------+
        |          |                              |             |
        |   IDLE   |                              |  REFILLING  |
        | (closed) |                              |   (open)    |
        |          |                              |             |
        +----------+                              +-------------+
           ^    ^                                   |         |
           |    |                     level >= 75%  |         | 20 s timeout
           |    |                                   v         v
           |    |  level < 70%  +----------+       +-----------------+
           |    +---------------|   FULL   |       |     FAULT       |
           |       (not hot)    | (closed) |       |    "NO WATER"   |
           |                    +----------+       |    (closed)     |
           |                      |                +-----------------+
           |   hot AND <75% x3    |                         |
           |   -> REFILLING ------+                         |
           |                                                |
           +------------------ after 60 s retry ------------+

   Any state --(temp -127C or 85C)--> FAULT "SENSOR ERROR" (closed)
   Any state --(level raw <600 or >1015)--> FAULT "LEVEL ERROR" (closed)
   SENSOR ERROR / LEVEL ERROR --(valid reading again)--> IDLE
```

---

## LCD screens

Line 1 is always the temperature. Line 2 is the status plus water level.
The LCD is updated in place (no `lcd.clear()`), so it does not flicker.

**Test mode** (`LCD_SHOW_SERVO = true`, current setting) shows the commanded servo
position, `OPEN` (180°) or `CLOSE` (0°). Faults always replace it:

```
+----------------+  +----------------+  +----------------+
|Temp: 33.5C     |  |Temp: 29.6C     |  |Temp: 34.0C     |
|OPEN     L:40%  |  |CLOSE    L:75%  |  |NO WATER L:0%   |
+----------------+  +----------------+  +----------------+
```

**Normal mode** (`LCD_SHOW_SERVO = false`):

```
+----------------+  +----------------+  +----------------+
|Temp: 33.5C     |  |Temp: 30.1C     |  |Temp: --.-C     |
|REFILL   L:40%  |  |FULL     L:75%  |  |SENSOR ERROR    |
+----------------+  +----------------+  +----------------+
```

Long messages (`Monitoring...`, `SENSOR ERROR`, `LEVEL ERROR`) swap with
`Level: 40%` every 2 s. The servo has no position feedback, so `OPEN`/`CLOSE`
is the command, not a confirmed faucet position.

---

## Serial Monitor (9600 baud)

One line every second:

```
Pet Water Dispenser starting...
[setup] LCD found on I2C
[setup] Servo OK, starting temperature sensor...
[setup] DS18B20 sensors found: 1
Temp=30.62C  raw=712 (off=2)  level=0%  servo=0deg  status=Monitoring...
>> State changed to: REFILL
Temp=30.69C  raw=890 (off=3)  level=73%  servo=180deg  status=REFILL
>> State changed to: FULL
```

- `raw` is the median water sensor reading (0–1023) while powered.
- `off` is the reading with the sensor switched **off**. It should stay near 0.
  If it is near 1023, the wire in A3 is not connected to the sensor's `S` pin.

---

## Hardware

| Part                                   | Notes                                   |
|----------------------------------------|-----------------------------------------|
| Arduino Uno R3                         |                                         |
| SG92R micro servo (180°)               | orange = signal, red = 5V, brown = GND  |
| DS18B20 probe on a module              | module has the pull-up resistor built in |
| Water level sensor module (strip)      | pins `+`, `-`, `S`                      |
| 16x2 LCD with I2C backpack (PCF8574)   | address `0x27` (some are `0x3F`)        |
| Bottle reservoir + gravity-fed hose    | faucet turned by the servo              |
| Steel bowl                             |                                         |

### Wiring

```
  Part                 Pin            Arduino Uno
  -------------------  -------------  -----------
  SG92R servo          orange (sig)   D7
                       red            5V
                       brown          GND
  DS18B20 module       DAT            D2
                       VCC            5V
                       GND            GND
  Water level sensor   S              A3
                       +              D8   (powered only while reading)
                       -              GND
  LCD I2C backpack     SDA            A4
                       SCL            A5
                       VCC            5V
                       GND            GND
```

```
            ARDUINO UNO (analog side)
   .------------------------------------.
   |  A0   A1   A2   A3   A4   A5       |
   '-----------------+----+----+--------'
                     |    |    |
                     |    |    '------ LCD SCL
                     |    '----------- LCD SDA
                     '---------------- level sensor S

   Careful: A3 and A4 are next to each other. Swapping them makes the
   LCD "not found" AND the level read 100% all the time.
```

> **Servo power:** if the Uno resets or USB disconnects when the servo moves,
> power the servo from a separate 5 V supply and connect its GND to the Uno's GND.

---

## Software

### Libraries

Installed automatically by PlatformIO (`platformio.ini` → `lib_deps`):

- OneWire (Paul Stoffregen)
- DallasTemperature (Miles Burton)
- LiquidCrystal_I2C
- Servo (Arduino)

### Settings (top of `src/main_2026-11-17.cpp`)

| Constant              | Value  | Meaning                                         |
|-----------------------|--------|-------------------------------------------------|
| `TEMP_THRESHOLD`      | 33.0   | °C at or above which it counts as "hot"         |
| `LEVEL_OPEN`          | 0      | % at or below which the bowl counts as empty    |
| `LEVEL_CLOSE`         | 75     | % at which the faucet closes                    |
| `FULL_HYSTERESIS`     | 5      | stay FULL until below 70 % (when not hot)       |
| `LEVEL_RAW_EMPTY`     | 714    | raw reading, dry sensor                         |
| `LEVEL_RAW_FULL`      | 953    | raw reading at the full mark                    |
| `LEVEL_RAW_MIN_VALID` | 600    | below this → `LEVEL ERROR`                      |
| `LEVEL_RAW_MAX_VALID` | 1015   | above this → `LEVEL ERROR`                      |
| `LEVEL_SAMPLE_COUNT`  | 5      | samples per reading (median)                    |
| `HOT_REOPEN_READINGS` | 3      | consecutive low readings for a hot top-up       |
| `SERVO_CLOSED_ANGLE`  | 0      | faucet closed                                   |
| `SERVO_OPEN_ANGLE`    | 180    | faucet open                                     |
| `SERVO_STEP_DEG`      | 180    | degrees per 15 ms step (180 = full speed)       |
| `FILL_TIMEOUT_MS`     | 20000  | max time the faucet may stay open               |
| `NO_WATER_RETRY_MS`   | 60000  | wait before trying again after `NO WATER`       |
| `LCD_ADDRESS`         | 0x27   | change to 0x3F if the LCD is not found          |
| `LCD_SHOW_SERVO`      | true   | LCD shows OPEN/CLOSE; faults take priority      |

### Calibrating the water level

1. Upload `water_sensor_test` (or watch `raw=` from the dispenser) and open the Serial Monitor.
2. Dry sensor → note the reading → `LEVEL_RAW_EMPTY`.
3. Sensor at your **full** mark → note the reading → `LEVEL_RAW_FULL`.
4. Upload the dispenser again.

Measured on this hardware (`output/water_sensor_measurements.log`): dry ≈ 672–717,
full ≈ 949–955. A partly immersed reading (≈ 965) came out *higher* than full, so the
percentages between empty and full are approximate, not a measured water volume.
Validate with the sensor mounted in the bowl before leaving it unattended.

---

## Troubleshooting

| Symptom                                   | Likely cause                                     |
|-------------------------------------------|--------------------------------------------------|
| `LCD NOT found`, I2C scan finds nothing   | SDA/SCL not on A4/A5, or LCD not powered         |
| `LEVEL ERROR`                             | level sensor unplugged, `S` not on A3, or shorted |
| Level always 100 %, `off=` ≈ 1013         | wire in A3 is on 5V / sensor `+` / LCD SDA       |
| `SENSOR ERROR`, `Temp=ERROR(-127)`        | DS18B20 DAT not on D2, or loose wire             |
| Opens, then `NO WATER` after 20 s         | reservoir empty, hose blocked, faucet not turned far enough, or sensor not in bowl |
| Servo not at closed position              | upload `servo_zero`, re-seat the horn at 0°      |
| Servo buzzes at end of travel             | angle past the servo's limit, try 170–175        |
| Uno resets when servo moves               | servo drawing too much current from USB          |
