# Pet Hydration Station

A heat-activated pet water dispenser built on an **Arduino Uno R3**.
When it gets hot, or when the bowl drops to 10% or lower, a servo turns the faucet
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
   |  temp °C  |     |  read every |     |  IDLE         |     | 0° / 180° |
   +-----------+     |   1 second  |     |  REFILLING    |     +-----------+
   +-----------+     |  (millis()) |     |  FULL         |     +-----------+
   |  level %  | --> |             | --> |  FAULT        | --> |  LCD +    |
   +-----------+     +-------------+     +---------------+     |  Serial   |
                                                               +-----------+
```

### Open / close rules

On power-up or reset, the servo is commanded to 0 degrees (closed) before LCD initialization or sensor work.

| Faucet is... | It does this when...                                         |
|--------------|--------------------------------------------------------------|
| **OPENS**    | temperature **>= 33.0 °C** *and* bowl below 75 %              |
| **OPENS**    | bowl is **low (10% or lower)**, at any temperature           |
| **CLOSES**   | bowl reaches **≥ 75 %**                                      |
| **CLOSES**   | no water detected (at least 1%) within **60 s** of opening → `NO WATER` |
| **CLOSES**   | water detected, but no new highest percentage for **120 s** → `NO WATER` |
| **STAYS CLOSED** | temperature sensor reads -127 °C (disconnected) → `SENSOR ERROR` |

Once filling starts, it continues until 75%, even if the temperature drops below 33 C.
There is no overall fill time limit while the water level keeps making progress.
Water already present at opening (at least 1%) counts as detected. Each new highest
filtered percentage resets the two-minute stall timer; dips and returns to the same
percentage do not reset it. Both timers and the starting level reset on every opening.
After a successful fill, while the temperature is at or above 33 C, the faucet reopens after three consecutive readings above 10% and below 75%.
A low bowl (10% or lower) triggers opening immediately, unless a fault or cooldown prevents it.
Each water-level reading uses the median of five powered samples to reject isolated spikes.
Sensor failure and either water timeout override filling. A water timeout starts a 60-second cooldown;
temperature sensor failure or recovery does not erase or restart that cooldown.
Normal control resumes on the reading after the sensor is valid and the cooldown has ended.

### State machine

```
                      hot (>=33C) OR low (<=10%)
                          AND level < 75%
        +----------+ ---------------------------> +-------------+
        |          |                              |             |
        |   IDLE   |                              |  REFILLING  |
        | (closed) |                              |   (open)    |
        |          |                              |             |
        +----------+                              +-------------+
           ^    ^                                   |         |
           |    |                     level >= 75%  |         | water timeout
           |    |                                   v         v
           |    |  level < 70%  +----------+       +-----------------+
           |    +---------------|   FULL   |       |     FAULT       |
           |       (not hot)    | (closed) |       |    "NO WATER"   |
           |                    +----------+       |    (closed)     |
           |                      |   ^            +-----------------+
           | hot AND <75% x3     |   |                   |
           |      -> REFILLING ---+   |                   |
           |                          |                   |
           +------- after 60 s retry -+-------------------+

   Any state --(temp = -127C)--> FAULT "SENSOR ERROR" (closed)
   FULL --(water <=10%)--> REFILLING immediately
   Water timeout: no water within 60 s, or no new highest level for 120 s after detection
   FAULT "SENSOR ERROR" --(valid temp again)--> NO WATER if cooldown remains, otherwise IDLE
```

### A typical fill cycle

```
 level %
 100 |
  75 |- - - - - - - - - - - - - -/=========== FULL (closes)
     |                          /
  50 |                        /
     |                      /    FILLING (faucet open)
  25 |                    /
     |                  /
   0 |=================/
     +-----------------+---------+------------------> time
                       ^
                bowl low (<=10%) / hot -> servo 0° -> 180°
```

---

## LCD screens

Line 1 is always the temperature. Line 2 is the status plus water level.
The LCD is updated in place (no `lcd.clear()`), so it does not flicker.

**Test mode** (`LCD_SHOW_SERVO = true`, current setting) shows the last commanded servo angle: **180 degrees = OPEN**, **0 degrees = CLOSE**.
During an active fill, `OPEN` is shown until the level first rises above its opening
percentage, then `FILLING` stays visible until filling ends, including temporary stalls.
Both display modes show the live level beside `OPEN` or `FILLING`.
Fault messages override these labels in both display modes. Long messages such as
`SENSOR ERROR` alternate with the water level every two seconds; `NO WATER` fits beside the level.
The servo has no position feedback, so the angle label does not confirm physical movement:

```
+----------------+  +----------------+  +----------------+
|Temp: 33.5C     |  |Temp: 33.5C     |  |Temp: 29.6C     |
|OPEN     L:0%   |  |FILLING  L:40%  |  |CLOSE    L:75%  |
+----------------+  +----------------+  +----------------+
```

**Normal mode** (`LCD_SHOW_SERVO = false`):

```
+----------------+  +----------------+  +----------------+
|Temp: 33.5C     |  |Temp: 30.1C     |  |Temp: 34.0C     |
|FILLING  L:40%  |  |FULL     L:75%  |  |NO WATER L:0%   |
+----------------+  +----------------+  +----------------+

+----------------+  +----------------+
|Temp: 30.1C     |  |Temp: --.-C     |   long messages swap with
|Monitoring...   |  |SENSOR ERROR    |   "Level: 40%" every 2 s
+----------------+  +----------------+
```

---

## Serial Monitor (9600 baud)

One line every second. Example output for a fill cycle:

```
Pet Water Dispenser starting...
[setup] LCD found on I2C
[setup] Servo commanded closed, starting temperature sensor...
[setup] DS18B20 sensors found: 1
>> State changed to: OPEN
Temp=30.62C  raw=5 (off=2)    level=0%    servo=180deg  target=180deg  status=OPEN
Temp=30.69C  raw=6 (off=2)    level=0%    servo=180deg  target=180deg  status=OPEN
Temp=30.62C  raw=273 (off=7)  level=41%   servo=180deg  target=180deg  status=FILLING
>> State changed to: FULL
Temp=30.69C  raw=415 (off=2)  level=75%   servo=0deg   target=0deg   status=FULL
```

- `raw` is the median water sensor reading (0-1023) while powered.
- `servo` is the last commanded angle, updated before logging; `target` is the requested angle.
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
| `LEVEL_OPEN`         | 10      | % at or below which low water triggers a refill |
| `LEVEL_CLOSE`        | 75      | % at which the faucet closes                   |
| `LEVEL_SAMPLE_COUNT` | 5       | powered samples used for the median            |
| `HOT_REOPEN_READINGS`| 3       | consecutive low readings for a hot top-up       |
| `LEVEL_RAW_EMPTY`    | 100     | raw reading for an empty bowl (calibrate)      |
| `LEVEL_RAW_FULL`     | 520     | raw reading for a full bowl (calibrate)        |
| `SERVO_CLOSED_ANGLE` | 0       | faucet closed                                  |
| `SERVO_OPEN_ANGLE`   | 180     | faucet open                                    |
| `SERVO_STEP_DEG`     | 180     | degrees per 15 ms step (180 = full speed)      |
| `NO_WATER_TIMEOUT_MS` | 60000  | max initial wait for at least 1% water         |
| `FILL_STALL_TIMEOUT_MS` | 120000 | max time without a new highest percentage after water detection |
| `NO_WATER_RETRY_MS`  | 60000   | wait before trying again after `NO WATER`      |
| `LCD_ADDRESS`        | 0x27    | change to 0x3F if the LCD is not found         |
| `LCD_SHOW_SERVO`     | true    | LCD shows OPEN/FILLING/CLOSE; faults take priority |

### Calibrating the water level

1. Upload the main program and open the Serial Monitor.
2. Put the sensor in the **empty** bowl and note `raw=` → `LEVEL_RAW_EMPTY`.
3. Fill the bowl to your **full** mark and note `raw=` → `LEVEL_RAW_FULL`.
4. Upload again.

Measured on our hardware: dry ≈ 3-70, in water ≈ 430-565.

Calibration remains 100 for empty and 520 for full. A disconnected sensor can still look like
an empty bowl; filtering cannot distinguish those cases. No water within one minute or
no filling progress for two minutes closes the faucet and starts the retry cooldown.

---

## Troubleshooting

| Symptom                                   | Likely cause                                     |
|-------------------------------------------|--------------------------------------------------|
| `LCD NOT found`, I2C scan finds nothing   | SDA/SCL not on A4/A5, or LCD not powered         |
| Level always 100 %, `off=` ≈ 1013         | wire in A3 is on 5V / sensor `+` / LCD SDA       |
| `SENSOR ERROR`, `Temp=ERROR(-127)`        | DS18B20 DAT not on D2, or loose wire             |
| Opens, then `NO WATER` after 60 s         | no water detected, faucet not turned far enough, or sensor not in bowl |
| `NO WATER` after level stalls for 120 s   | source ran out, flow blocked, or level sensor stopped registering progress |
| Servo buzzes at end of travel             | angle past the servo's limit, try 170-175        |
| Uno resets when servo moves               | servo drawing too much current from USB          |
