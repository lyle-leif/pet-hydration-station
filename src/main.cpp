/*
  Uno R3 pet water dispenser -- replacement sketch.
  Libraries: OneWire, DallasTemperature, LiquidCrystal_I2C, Servo.
  EEPROM and Wire are included with the Arduino AVR board package.

  Wiring is the same as the supplied sketch:
    Servo D7; DS18B20 DAT D2; level S A3, + D8, - GND;
    LCD SDA A4, SCL A5. Verify servo closed/open angles below first.
  D8 may power ONLY a sensor whose current is within the Uno pin rating.
  Use a suitable switched supply if that has not been verified.

  FIRST USE / RECALIBRATION (Serial Monitor, 9600 baud):
    Send c. The faucet stays CLOSED throughout calibration.
    Leave the sensor mounted vertically, with its electronics above water.
    Manually set the actual bowl water level, wait for raw to settle, then:
      empty bowl -> send 0
      10% level  -> send 1
      50% level  -> send 2
      75% level  -> send 3 (automatic shutoff mark)
      100% level -> send 4 (SAFE full mark, below the rim)
    Send s to validate and save to EEPROM. This ENABLES automatic operation.
    Marks refer to your chosen bowl levels, not the fraction of metal touched.
    Do not touch the strips while measuring. Recalibrate after changing sensor,
    mounting, wiring, or water type. Calibration is approximate, not volume metering.

  Serial r: acknowledge a fault ONLY after inspecting/correcting its cause.
  Serial c: stop operation and start a fresh calibration.
  No automatic retries after a fault. An interrupted fill is remembered at boot.

  Failure handling:
    - Invalid/missing calibration: closed; no automatic operation.
    - Noisy batch, ADC near high rail, calibrated-range violation: latched fault.
    - Invalid/unreasonable temperature, including 85 C: latched fault.
    - 5 fresh good readings required before opening/resetting a fault.
    - 3 qualifying readings required to open; hot top-ups start below 70%.
    - Stop at 75% using the latest valid batch, without display-filter delay.
    - No meaningful rise, stalled fill, absolute fill limit: latched fault.
    - Missing LCD: Serial and control continue; I2C timeout disables bad LCD.
    - Power interrupted during fill: fault on restart, not another blind fill.

  LIMITATIONS: a single analog strip cannot prove that a low value is a dry
  bowl rather than an unplugged/grounded signal. A plausible stuck value can
  also pass software checks. A servo command does not confirm valve closure.
  For unattended use, add an independent high-level cutoff and a normally
  closed valve. Software cannot close this servo-operated faucet without power.
  The timeout defaults below MUST be checked against your actual flow/bowl.
*/

#include <Arduino.h>
#include <Wire.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <LiquidCrystal_I2C.h>
#include <Servo.h>
#include <EEPROM.h>
#include <math.h>
#include <string.h>
#include <stdio.h>

const uint8_t PIN_SERVO = 7, PIN_TEMP = 2;
const uint8_t PIN_LEVEL_POWER = 8, PIN_LEVEL_SIGNAL = A3;
const uint8_t LCD_ADDRESS = 0x27;
const int SERVO_CLOSED_ANGLE = 0, SERVO_OPEN_ANGLE = 180;
const float TEMP_THRESHOLD = 33.0f;
// These are application limits for a pet bowl, not DS18B20 hardware limits.
const float TEMP_MIN_C = -10.0f, TEMP_MAX_C = 60.0f;
const int LEVEL_OPEN = 10, LEVEL_CLOSE = 75, HOT_REOPEN_LEVEL = 70;

const unsigned long SENSOR_INTERVAL_MS = 1000UL;
const unsigned long LEVEL_SETTLE_MS = 50UL;
const unsigned long MAX_FILL_MS = 30000UL;
const unsigned long NO_RISE_MS = 10000UL;
const unsigned long STALL_MS = 10000UL;
const unsigned long STALE_MS = 2500UL;
// Pick MAX_FILL_MS shorter than the time to overflow at maximum faucet flow.
// Do not increase this just to hide a fault. Test with water supply controlled.
const uint8_t GOOD_READINGS_REQUIRED = 5, OPEN_READINGS_REQUIRED = 3;
const uint8_t PROGRESS_PERCENT = 3;
const uint8_t SAMPLE_COUNT = 9, HISTORY_COUNT = 3, CAL_POINTS = 5;
const uint8_t CAL_PERCENT[CAL_POINTS] = {0, 10, 50, 75, 100};
const int MAX_BATCH_SPREAD = 40;  // middle seven samples, in raw ADC units
const int MIN_CAL_GAP = 15;       // reject practically indistinguishable marks
const int MIN_CAL_SPAN = 120;
const int RANGE_MARGIN = 40;
const int HIGH_RAIL = 1018;
const uint32_t CAL_MAGIC = 0x50455435UL;
const uint8_t CAL_VERSION = 1;
const int EEPROM_RUN_ADDRESS = 64;
const uint8_t RUN_CLEAR = 0, RUN_FILLING = 0xA1, RUN_FAULT = 0xA2;

struct Calibration {
  uint32_t magic;
  uint8_t version;
  uint16_t raw[CAL_POINTS];
  uint16_t checksum;
};
