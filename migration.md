# Pet Hydration Station: migration and program flow

## Continue in Codex Desktop

Open this existing project folder and read this file before making changes:

```text
C:\Users\Lyle Daniel\OneDrive\Documents\PlatformIO\Projects\pet-hydration-station
```

This is an Arduino Uno R3 / PlatformIO project for a heat-activated pet water dispenser.
The main firmware now starts refilling at 10% or lower and has been checked and uploaded.
It includes the water-detection and stall timers, the FILLING display, and the 180-degree
opening angle. Continue from the existing files; do not recreate the project or replace
the firmware with the servo test.

User preference: do not add attribution, signatures, or AI-generated contribution comments.
Preserve existing edits. Do not upload just because this handoff file is being read.

## Files and working state

| File | Purpose |
|---|---|
| [src/main.cpp](src/main.cpp) | Main dispenser firmware; source of truth for current behavior. |
| [platformio.ini](platformio.ini) | Default `uno` environment and separate `servo_test` environment. |
| [src/servo_test.cpp](src/servo_test.cpp) | Standalone diagnostic that alternates 0 and 180 degrees every six seconds. Uploading it replaces the main program. |
| [README.md](README.md) | Wiring, settings, operating rules, and example output. |
| `.pio/firmware_host_check.cpp` | Local host simulation of the firmware with mocked hardware and behavior checks. |
| `.pio/firmware_host_check.exe` | Compiled host simulation on this Windows machine. |
| `.pio/build/uno/firmware.hex` | Built main firmware image. |

At handoff, `src/main.cpp`, `README.md`, and `platformio.ini` have uncommitted changes.
The `platformio.ini` change already existed before the recent control fixes; preserve it.
No commit or push was made during this session.

The `.pio` directory is ignored by Git. Its simulation and build artifacts are available
in this workspace but will not follow a Git-only migration. Keep the full workspace if
those artifacts are needed. The embedded firmware copy in the host simulation must be
refreshed from `src/main.cpp` before testing later firmware edits. Run
`.pio/refresh_firmware_host_check.py` to combine the current firmware with the existing
hardware mocks and `.pio/firmware_host_cases.inc` behavior checks.

## Confirmed operating rules

Water percentages and servo angles are different units: the closing water threshold
is **75%**, while the opening servo angle is **180 degrees**.

| Condition or feature | Current behavior |
|---|---|
| Startup or reset | Command the servo to **0 degrees, closed**, before LCD initialization and sensor work. |
| Water at 10% or lower | Open to **180 degrees** on the next sensor evaluation, unless a fault or cooldown prevents it. |
| Temperature at least 33 degrees C | Open even when water is above 10%, provided water is below 75%. |
| Water at least 75% | Keep closed, or close an active fill to **0 degrees**. |
| Temperature falls during filling | Continue filling until 75%, unless a safety condition stops it. |
| Hot top-up after a successful fill | Above 10%, require **three consecutive readings below 75%** while temperature is at least 33 degrees C, then reopen. |
| Low bowl after a successful fill | At 10% or lower, open immediately on that sensor evaluation; no three-reading wait. |
| Not hot after a successful fill | Stay closed above 10%; return from `FULL` to `IDLE` below 70%, or refill immediately at 10% or lower. |
| Water filtering | Power sensor, wait 10 ms, discard one reading, take five samples, use their median, then convert to percentage. |
| Temperature disconnected | Close and enter `FAULT` with `SENSOR ERROR`. |
| Water detection | Allow 60 seconds after opening to detect at least 1% water. Water already present at opening counts. If none is detected, close and show `NO WATER`. |
| Filling progress | After detecting water, fill until 75% with no overall time limit. Each new highest filtered percentage resets a 120-second stall timer. |
| Stalled filling | No new highest percentage for 120 seconds after detection: close and show `NO WATER`. Dips and returns to the same level do not reset the timer. |
| Retry cooldown | Wait 60 seconds after either water timeout. Temperature failure/recovery does not erase or restart this timer. |
| Fault recovery | When temperature is valid and cooldown has ended, return to `IDLE`; normal opening is evaluated on the next sensor reading. |

The opening condition in `IDLE` is:

```cpp
(temperatureC >= 33.0 || levelPercent <= 10) && levelPercent < 75
```

Safety checks take priority over that expression. Once `REFILLING`, temperature dropping
below 33 degrees C does not itself stop filling.

Every opening, including hot top-ups and retries, resets the opening level, highest
percentage, opening time, and last-progress time. Once water has been detected, a later
drop to 0% stays under the stall timer rather than restarting initial detection. Reaching
75% takes priority over water timeouts on the same reading. Timing follows the existing
one-second sensor evaluations.

The hot top-up counter resets when temperature falls below 33 degrees C, water reaches
75%, a fault prevents operation, or the program changes state. The three-reading check
also applies when hot water readings fall below 70% but remain above 10%; that path
must not bypass the counter. At 10% or lower, low-water refilling takes priority.

## Main program flow

```mermaid
flowchart TD
    A[Power on or reset] --> B[Command servo to 0 degrees CLOSED]
    B --> C[Keep water sensor power off]
    C --> D[Start serial at 9600 baud and initialize LCD]
    D --> E[Initialize temperature sensor and request first conversion]
    E --> L[Main loop]
    L --> T{One second since last sensor read?}
    T -->|No| M[Update servo command toward target]
    T -->|Yes| R[Collect temperature and request next conversion]
    R --> W[Read water sensor using median of five samples]
    W --> X[Expire water cooldown if 60 seconds elapsed]
    X --> V{Temperature valid?}
    V -->|No| F[Close and enter SENSOR ERROR fault]
    V -->|Yes| Q{Water cooldown active?}
    Q -->|Yes| N[Close and enter NO WATER fault]
    Q -->|No| S[Evaluate current state and update servo target]
    F --> M
    N --> M
    S --> M
    M --> P[Print serial status if sensors were updated]
    P --> U[Refresh LCD if 250 milliseconds elapsed]
    U --> L
```

The servo update is checked every loop and applies a step only when at least 15 ms
has elapsed since the last movement step. With the configured 180-degree step, the
0-to-180-degree command completes in one step. This is a command, not position feedback.

## State transitions

```mermaid
stateDiagram-v2
    [*] --> IDLE
    IDLE --> REFILLING: Hot OR water at most 10%, and water below 75%
    REFILLING --> FULL: Water at least 75% / close
    REFILLING --> FAULT: No water within 60 seconds / close and start cooldown
    REFILLING --> FAULT: No progress for 120 seconds after detection / close and start cooldown
    FULL --> REFILLING: Water at most 10% / open immediately
    FULL --> REFILLING: Hot and three consecutive readings above 10% and below 75% / open
    FULL --> IDLE: Not hot and water above 10% and below 70%
    IDLE --> FAULT: Temperature disconnected / close
    REFILLING --> FAULT: Temperature disconnected / close
    FULL --> FAULT: Temperature disconnected / close
    FAULT --> IDLE: Temperature valid and no active cooldown

    note right of FAULT
        Remain closed while temperature is invalid
        or the water-fault cooldown is active.
        SENSOR ERROR takes display priority.
        Keep the cooldown timer independent.
    end note
```

`IDLE` means waiting, `REFILLING` means an active fill, `FULL` means a completed fill,
and `FAULT` means operation is blocked. Starting with an already-full bowl can remain
in `IDLE` with the servo closed; `FULL` is entered after a successful active fill.

## LCD and serial output

- LCD: 16 columns by 2 rows, I2C address `0x27`.
- During startup, line 1 shows `Starting...`; normal readings begin after the first sensor cycle.
- Normal line 1: temperature, for example `Temp: 29.1C`.
- Normal line 2: `OPEN` until the first increase above the opening percentage, then
  `FILLING` until filling ends, with the live level, for example `FILLING  L:45%`.
- `LCD_SHOW_SERVO = true`: **180 degrees = OPEN**, **0 degrees = CLOSE**;
  filling progress overrides the servo label. A completed fill shows `CLOSE    L:75%`.
- `FILLING` stays visible during temporary stalls or level dips. Fault messages override
  OPEN/FILLING/CLOSE. `NO WATER` fits beside the level.
- `SENSOR ERROR` alternates with the water level every two seconds because both do not fit on one row.
- LCD refresh is every 250 ms; changed rows are padded and rewritten without clearing the screen.
- Sensors and serial status update every 1,000 ms.
- Serial status includes `Temp`, median `raw`, unpowered `off`, `level`, `servo`, `target`, and `status`.
- Apply the servo update before printing status so the angle does not lag the state transition.

## Wiring and calibration

| Component | Component connection | Arduino Uno connection |
|---|---|---|
| SG92R servo | Orange signal | D7 |
| SG92R servo | Red power / brown ground | 5V / GND |
| DS18B20 module | DAT / VCC / GND | D2 / 5V / GND |
| Water level sensor | S / + / - | A3 / D8 / GND |
| I2C LCD | SDA / SCL | A4 / A5 |
| I2C LCD | VCC / GND | 5V / GND |

All grounds must be common. The water sensor is powered from D8 only while reading.
For a separate regulated 5V servo supply, connect servo red to supply positive and
servo brown to supply ground, connect supply ground to Uno GND, and keep signal on D7.
A bare DS18B20 needs a pull-up resistor; the configured hardware is a sensor module.

Calibration was deliberately preserved at raw **100 empty** and **520 full**.
The percentage calculation is `(raw - 100) * 100 / (520 - 100)`, clamped to 0-100.
Thus raw 415 corresponds to 75%. The percentage is calculated from sensor calibration;
it is not an independently measured water volume.

## Validation and latest device status

The current 10% refill-threshold change builds successfully for both `uno` and `servo_test`.
Main image size: **15,520 bytes**; static RAM usage: **738 of 2,048 bytes**.
The behavior checks passed again, including the 10% boundary checks, and both builds
passed before uploading the main firmware to the Uno on **COM9**. Flash verification
passed for all **15,520 bytes**.

The previous uploaded timer/display firmware used the 0% refill threshold. Its checks
and both builds passed before uploading to the Uno on **COM9**, where flash verification
passed for all **15,514 bytes**.

The previous main firmware with the 180-degree opening angle was successfully uploaded
to the Uno on **COM9**, and flash verification passed (15,344 bytes flash, 728 bytes RAM).

The local host simulation passed checks for:

- Servo closure before LCD initialization.
- Immediate opening at 0%, 9%, and 10% from both IDLE and FULL, even when cool.
- Staying closed at 11% when cool; temperature triggering at exactly 33 degrees C.
- Continued filling after cooling and closure at 75%.
- Three-reading hot top-ups, including counter resets and levels below 70%.
- Immediate low-water opening from `FULL`, with faults and cooldown retaining priority.
- One-minute no-water deadline, including water first detected at the deadline.
- Water already present at opening and continued filling beyond one minute.
- Two-minute stalls at 45%, new-high timer resets, and dips/rebounds that do not reset it.
- Closure at 75% taking priority over timeouts; tracking reset on hot top-ups and retries.
- Both water timeouts and cooldown surviving temperature failure/recovery.
- Water-detection, stall, and cooldown timers across the 32-bit rollover.
- Median water readings and sensor power-off after sampling.
- LCD OPEN/FILLING/CLOSE labels, retained FILLING during dips, and fault-message priority.
- Serial angle and target values after movement commands in the main loop.

Historical live readings before the latest opening-angle upload: approximately **29.06 degrees C**, water
**64-67%**, servo **0 degrees**, target **0 degrees**, status `Monitoring...`.
The LCD acknowledged on I2C and one temperature sensor was detected.

An earlier monitoring attempt failed because COM9 disappeared; a later upload succeeded
on COM9. Enumerate ports before further hardware checks rather than assuming the board
will always return as COM9. No hardware monitoring was performed for the timer/display changes.

## Build and diagnostic commands

Run from the project root in PowerShell. This machine has PlatformIO installed here;
`pio` was not available directly on PATH during this session.

```powershell
# Build only; does not upload.
& "$env:USERPROFILE\.platformio\penv\Scripts\platformio.exe" run -e uno

# Enumerate serial ports without opening or resetting the board.
& "$env:USERPROFILE\.platformio\penv\Scripts\python.exe" -m serial.tools.list_ports -v

# Upload the main program when requested and the device is connected.
& "$env:USERPROFILE\.platformio\penv\Scripts\platformio.exe" run -e uno -t upload

# Monitor only after confirming the actual port; opening the port can reset the Uno.
& "$env:USERPROFILE\.platformio\penv\Scripts\platformio.exe" device monitor --port COM9 --baud 9600
```

PlatformIO may need environment permission to write its cache outside the workspace.
Do not delete its installation or change firmware settings to work around a permissions error.
Close any serial monitor before uploading.

The existing host check can be compiled and run with the installed compiler:

```powershell
& "$env:USERPROFILE\.platformio\penv\Scripts\python.exe" .pio/refresh_firmware_host_check.py
& 'C:/msys64/ucrt64/bin/g++.exe' -std=c++11 -Wall -Wextra .pio/firmware_host_check.cpp -o .pio/firmware_host_check.exe
if ($LASTEXITCODE -eq 0) { & ./.pio/firmware_host_check.exe }
```

The refresh script embeds the current `src/main.cpp` without its hardware library includes.
The checks use mocked hardware; rerun the refresh before compiling after future firmware edits.

## Remaining hardware checks

1. Reconnect the Arduino and confirm its actual serial port.
2. Observe physical servo movement: 180 degrees must open the mounted faucet and 0 degrees must close it.
3. Verify LCD labels against the commanded positions and observe fault messages when testing faults.
4. Check immediate filling at 10% or lower through to 75%, a hot opening above 10%,
   and stable hot top-ups after a completed fill.
5. Verify OPEN changes to FILLING on a rise, one-minute closure
   with no water, and two-minute closure when filling stalls before 75%.

Software tests, serial output, and flash verification do not establish physical servo
movement or prove the displayed water percentage matches the real bowl. The earlier
report of an unresponsive servo has not been independently resolved by physical observation.
A disconnected water sensor may resemble an empty bowl; median filtering cannot reliably
distinguish those conditions. The detection and stall timeouts close unsuccessful fills
and retry after the cooldown; they are not a permanent lockout or a flow sensor.
