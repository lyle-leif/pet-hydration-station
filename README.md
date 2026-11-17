# Pet Hydration Station

A heat-activated pet water dispenser built on an **Arduino Uno R3**.
When it gets hot, or when the bowl runs empty, a servo turns the faucet
open; when the bowl is full again, it turns the faucet closed.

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

## How it works

Every **1 second** the Uno reads the temperature and the water level,
decides what the faucet should do, and prints a line to the Serial Monitor.

```
   +-----------+     +-------------+     +---------------+     +-----------+
   |  DS18B20  | --> |             | --> | state machine | --> |   SERVO   |
   |  temp °C  |     |  read every |     |  IDLE         |     | 0° / 90°  |
   +-----------+     |   1 second  |     |  REFILLING    |     +-----------+
   +-----------+     |  (millis()) |     |  FULL         |     +-----------+
   |  level %  | --> |             | --> |  FAULT        | --> |  LCD +    |
   +-----------+     +-------------+     +---------------+     |  Serial   |
                                                               +-----------+
```

### Open / close rules

| Faucet is... | It does this when...                                         |
|--------------|--------------------------------------------------------------|
| **OPENS**    | temperature **≥ 33.0 °C** *and* bowl below 75 %              |
| **OPENS**    | bowl is **empty (0 %)**, at any temperature                  |
| **CLOSES**   | bowl reaches **≥ 75 %**                                      |
| **CLOSES**   | open for **20 s** without reaching 75 % → `NO WATER`         |
| **STAYS CLOSED** | temperature sensor reads -127 °C (disconnected) → `SENSOR ERROR` |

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
           |    |                     level >= 75%  |         | open > 20 s
           |    |                                   v         v
           |    |  level < 70%  +----------+       +-----------------+
           |    +---------------|   FULL   |       |     FAULT       |
           |       (not hot)    | (closed) |       |    "NO WATER"   |
           |                    +----------+       |    (closed)     |
           |                      |   ^            +-----------------+
           |      hot AND <75%    |   |                   |
           |      -> REFILLING ---+   |                   |
           |                          |                   |
           +------- after 60 s retry -+-------------------+

   Any state --(temp = -127C)--> FAULT "SENSOR ERROR" (closed)
   FAULT "SENSOR ERROR" --(valid temp again)--> IDLE
```

### A typical fill cycle

```
 level %
 100 |
  75 |- - - - - - - - - - - - - -/=========== FULL (closes)
     |                          /
  50 |                        /
     |                      /    REFILL (faucet open)
  25 |                    /
     |                  /
   0 |=================/
     +-----------------+---------+------------------> time
                       ^
                bowl empty / hot -> servo 0° -> 90°
```

---

## LCD screens

Line 1 is always the temperature. Line 2 is the status plus water level.
The LCD is updated in place (no `lcd.clear()`), so it does not flicker.

**Test mode** (`LCD_SHOW_SERVO = true`, current setting) shows what the servo is doing:

```
+----------------+      +----------------+
|Temp: 33.5C     |      |Temp: 29.6C     |
|OPEN     L:40%  |      |CLOSE    L:80%  |
+----------------+      +----------------+
```

**Normal mode** (`LCD_SHOW_SERVO = false`):

```
+----------------+  +----------------+  +----------------+
|Temp: 33.5C     |  |Temp: 30.1C     |  |Temp: 34.0C     |
|REFILL   L:40%  |  |FULL     L:78%  |  |NO WATER L:0%   |
+----------------+  +----------------+  +----------------+

+----------------+  +----------------+
|Temp: 30.1C     |  |Temp: --.-C     |   long messages swap with
|Monitoring...   |  |SENSOR ERROR    |   "Level: 40%" every 2 s
+----------------+  +----------------+
```

---

## Serial Monitor (9600 baud)

One line every second. Example from the real hardware:

```
Pet Water Dispenser starting...
[setup] LCD found on I2C
[setup] Servo OK, starting temperature sensor...
[setup] DS18B20 sensors found: 1
>> State changed to: REFILL
Temp=30.62C  raw=5 (off=2)    level=0%    servo=0deg   status=REFILL
Temp=30.69C  raw=6 (off=2)    level=0%    servo=90deg  status=REFILL
Temp=30.62C  raw=273 (off=7)  level=41%   servo=90deg  status=REFILL
>> State changed to: FULL
Temp=30.69C  raw=441 (off=2)  level=81%   servo=0deg   status=FULL
```

- `raw` is the water sensor reading (0-1023) while powered.
- `off` is the reading with the sensor switched **off**. It should stay near 0.
  If it is near 1023, the wire in A3 is not connected to the sensor's `S` pin.

---

## Hardware

| Part                                   | Notes                                   |
|----------------------------------------|-----------------------------------------|
| Arduino Uno R3                         |                                         |
| SG92R micro servo (180°)               | orange = signal, red = 5V, brown = GND  |
| DS18B20 waterproof probe on a module   | module has the pull-up resistor built in|
| Water level sensor module (strip)      | pins `+`, `-`, `S`                      |
| 16x2 LCD with I2C backpack (PCF8574)   | address `0x27` (some are `0x3F`)        |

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

### Build and upload

| Program          | File                  | Command                             |
|------------------|-----------------------|-------------------------------------|
| Dispenser (main) | `src/main.cpp`        | `pio run -t upload`                 |
| Servo test       | `src/servo_test.cpp`  | `pio run -e servo_test -t upload`   |

Open the Serial Monitor with `pio device monitor`.

The **servo test** only moves the servo: open → wait 6 s → close → wait 6 s,
forever. Use it to check that the servo can actually turn your faucet.

### Settings (top of `src/main.cpp`)

| Constant             | Value   | Meaning                                        |
|----------------------|---------|------------------------------------------------|
| `TEMP_THRESHOLD`     | 33.0    | °C at or above which it counts as "hot"        |
| `LEVEL_OPEN`         | 0       | % at or below which the bowl is "empty"        |
| `LEVEL_CLOSE`        | 75      | % at which the faucet closes                   |
| `LEVEL_RAW_EMPTY`    | 100     | raw reading for an empty bowl (calibrate)      |
| `LEVEL_RAW_FULL`     | 520     | raw reading for a full bowl (calibrate)        |
| `SERVO_CLOSED_ANGLE` | 0       | faucet closed                                  |
| `SERVO_OPEN_ANGLE`   | 90      | faucet open                                    |
| `SERVO_STEP_DEG`     | 180     | degrees per 15 ms step (180 = full speed)      |
| `FILL_TIMEOUT_MS`    | 20000   | max time open before `NO WATER`                |
| `NO_WATER_RETRY_MS`  | 60000   | wait before trying again after `NO WATER`      |
| `LCD_ADDRESS`        | 0x27    | change to 0x3F if the LCD is not found         |
| `LCD_SHOW_SERVO`     | true    | LCD shows OPEN/CLOSE instead of status         |

### Calibrating the water level

1. Upload the main program and open the Serial Monitor.
2. Put the sensor in the **empty** bowl and note `raw=` → `LEVEL_RAW_EMPTY`.
3. Fill the bowl to your **full** mark and note `raw=` → `LEVEL_RAW_FULL`.
4. Upload again.

Measured on our hardware: dry ≈ 3-70, in water ≈ 430-565.

---

## Troubleshooting

| Symptom                                   | Likely cause                                     |
|-------------------------------------------|--------------------------------------------------|
| `LCD NOT found`, I2C scan finds nothing   | SDA/SCL not on A4/A5, or LCD not powered         |
| Level always 100 %, `off=` ≈ 1013         | wire in A3 is on 5V / sensor `+` / LCD SDA       |
| `SENSOR ERROR`, `Temp=ERROR(-127)`        | DS18B20 DAT not on D2, or loose wire             |
| Opens, then `NO WATER` after 20 s         | no water flowing, faucet not turned far enough, or sensor not in bowl |
| Servo buzzes at end of travel             | angle past the servo's limit, try 170-175        |
| Uno resets when servo moves               | servo drawing too much current from USB          |
