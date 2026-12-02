/*
 * ================================================================
 *  Heat-Activated Pet Water Dispenser  (v3 - single faucet servo)
 *  Board: Arduino Uno R3
 * ================================================================
 *
 *  WHAT IT DOES
 *  When it is hot (>= 33.0 C) OR the bowl is low (<= 10 %), a servo
 *  turns the faucet OPEN (only if the bowl is below 75 %). When the bowl reaches 75 %, the servo turns
 *  the faucet CLOSED again. An I2C LCD shows the temperature, status
 *  and water level. Safety rules protect against flooding:
 *    - no water detected within 60 s -> close faucet, show "NO WATER"
 *    - no filling progress for 120 s -> close faucet, show "NO WATER"
 *    - bad temperature read -> keep faucet closed, show "SENSOR ERROR"
 *
 *  WIRING
 *  Part                     Pin on part   ->  Arduino Uno
 *  ----------------------   -----------       -----------
 *  SG92R servo              orange (sig)  ->  D7
 *                           red (+)       ->  5V
 *                           brown (-)     ->  GND
 *  DS18B20 module           DAT           ->  D2
 *                           VCC           ->  5V
 *                           GND           ->  GND
 *  Water level sensor       S (signal)    ->  A3
 *                           + (power)     ->  D8  (powered only while reading)
 *                           - (ground)    ->  GND
 *  16x2 LCD + I2C backpack  SDA           ->  A4
 *                           SCL           ->  A5
 *                           VCC           ->  5V
 *                           GND           ->  GND
 *
 *  LIBRARIES (already listed in platformio.ini -> lib_deps)
 *    - OneWire            (Paul Stoffregen)
 *    - DallasTemperature  (Miles Burton)
 *    - LiquidCrystal_I2C  (Frank de Brabander / marcoschwartz)
 *    - Servo              (Arduino)
 */

#include <Arduino.h>
#include <Wire.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <LiquidCrystal_I2C.h>
#include <Servo.h>

// ================================================================
//  1. SETTINGS - change these to fit your own bowl and faucet
// ================================================================

// ---- Pins ----
const uint8_t PIN_SERVO        = 7;   // SG92R signal (orange wire)
const uint8_t PIN_TEMP         = 2;   // DS18B20 DAT
const uint8_t PIN_LEVEL_POWER  = 8;   // powers the water level sensor "+"
const uint8_t PIN_LEVEL_SIGNAL = A3;  // water level sensor "S"

// ---- LCD ----
// Most backpacks are 0x27. If the screen stays blank, try 0x3F.
const uint8_t LCD_ADDRESS = 0x27;
const uint8_t LCD_COLS    = 16;
const uint8_t LCD_ROWS    = 2;

// ---- Temperature ----
const float TEMP_THRESHOLD = 33.0;    // degrees C: "hot" at or above this

// ---- Water level (in percent, 0-100) ----
const int LEVEL_OPEN  = 10;           // open faucet when level is at/below this
const int LEVEL_CLOSE = 75;           // close faucet when level reaches this
const int FULL_HYSTERESIS = 5;        // stay "FULL" until level drops below 75-5 = 70 %
                                      // (stops the display flickering near 75 %)
const uint8_t LEVEL_SAMPLE_COUNT = 5; // median filter rejects isolated noisy samples
const uint8_t HOT_REOPEN_READINGS = 3; // consecutive low readings before a hot top-up

// ---- Water level calibration (raw analogRead values, 0-1023) ----
// HOW TO CALIBRATE:
//   1. Open the Serial Monitor (9600 baud) and watch "raw=".
//   2. Put the sensor in the EMPTY bowl  -> write that number in LEVEL_RAW_EMPTY.
//   3. Fill the bowl to your FULL mark   -> write that number in LEVEL_RAW_FULL.
// PROVISIONAL bench calibration from the latest 10 ms diagnostic medians.
// Dry run 3: 714; full run 2: 953. Intermediate depth is not yet validated:
// the partial capture exceeded the full capture. This is a sensor scale,
// not a verified percentage of bowl volume. See output/water_sensor_measurements.log.
const int LEVEL_RAW_EMPTY = 714;
const int LEVEL_RAW_FULL  = 953;
// Either sensor direction is supported; identical endpoints cannot be mapped.
static_assert(LEVEL_RAW_EMPTY != LEVEL_RAW_FULL,
              "Water level calibration endpoints must differ");
static_assert(LEVEL_RAW_EMPTY >= 0 && LEVEL_RAW_EMPTY <= 1023 &&
              LEVEL_RAW_FULL >= 0 && LEVEL_RAW_FULL <= 1023,
              "Water level calibration must be within the ADC range");

// ---- Servo (SG92R) ----
// Adjust these angles so they match your faucet's closed and open positions.
// If the servo turns the wrong way for your faucet, swap the two numbers
// (for example CLOSED = 180, OPEN = 0) or mount the servo the other way round.
const int SERVO_CLOSED_ANGLE = 0;
const int SERVO_OPEN_ANGLE   = 180;

// ---- LCD test mode ----
// true  = line 2 shows "OPEN" / "CLOSE" for the last commanded servo angle
// false = line 2 shows the normal status (OPEN, FILLING, FULL, Monitoring..., ...)
// Filling progress and fault messages take priority in both modes.
const bool LCD_SHOW_SERVO = false;
const int SERVO_STEP_DEG     = 180;   // move 180 degrees at once = full servo speed
const unsigned long SERVO_STEP_MS = 15;  // (use a small step like 2 for a slow, gentle turn)
                                         // Bigger step = faster. 180 = jump at full servo speed.

// ---- Timing ----
const unsigned long SENSOR_INTERVAL_MS = 1000;   // read sensors + print every 1 s
const unsigned long LCD_INTERVAL_MS    = 250;    // refresh LCD 4 times per second
const unsigned long NO_WATER_TIMEOUT_MS = 60000; // max wait for at least 1% water
const unsigned long FILL_STALL_TIMEOUT_MS = 120000; // max time without a new highest level
const unsigned long NO_WATER_RETRY_MS  = 60000;  // after "NO WATER", try again after 60 s
const unsigned long LEVEL_SETTLE_MS    = 10;     // let level sensor power up before reading
const unsigned long LCD_ALTERNATE_MS   = 2000;   // swap long status text / level every 2 s

// ================================================================
//  2. OBJECTS (one for each library)
// ================================================================
OneWire           oneWire(PIN_TEMP);
DallasTemperature tempSensor(&oneWire);
LiquidCrystal_I2C lcd(LCD_ADDRESS, LCD_COLS, LCD_ROWS);
Servo             faucetServo;

// ================================================================
//  3. STATE MACHINE
// ================================================================
//  IDLE      -> waiting ("Monitoring..."). Opens when hot OR bowl low (<= 10%).
//  REFILLING -> "OPEN" until the level rises, then "FILLING". Closes at 75 % or timeout.
//  FULL      -> faucet closed after a good fill ("FULL").
//  FAULT     -> faucet closed because of a problem ("NO WATER" / "SENSOR ERROR").
enum State { IDLE, REFILLING, FULL, FAULT };
enum Fault { FAULT_NONE, FAULT_NO_WATER, FAULT_SENSOR };

State state = IDLE;
Fault fault = FAULT_NONE;

// ================================================================
//  4. GLOBAL VARIABLES (latest readings and timers)
// ================================================================
float temperatureC = DEVICE_DISCONNECTED_C;  // last temperature reading
bool  tempValid    = false;                  // true when the reading is OK
bool  haveFirstReading = false;              // false until the first 1 s read

int levelRaw     = 0;    // 0-1023 from the sensor
int levelPercent = 0;    // 0-100 %

int servoAngle  = SERVO_CLOSED_ANGLE;  // last commanded angle (no position feedback)
int servoTarget = SERVO_CLOSED_ANGLE;  // where the servo is moving to

unsigned long lastSensorMs    = 0;
unsigned long lastLcdMs       = 0;
unsigned long lastServoStepMs = 0;
unsigned long fillStartMs     = 0;   // when the faucet was opened
unsigned long fillLastProgressMs = 0; // opening time or latest new highest level
int fillStartLevel = 0;              // percentage when this fill started
int fillPeakLevel  = 0;              // highest percentage during this fill
unsigned long faultStartMs    = 0;   // when a water timeout started its cooldown
bool noWaterCooldownActive   = false; // independent of temperature sensor faults
uint8_t hotBelowFullReadings = 0;

bool lcdPresent = false;   // set in setup(); if false we skip LCD writes

// Remember what is on the LCD so we only rewrite a line when it changes
char lcdLine[2][LCD_COLS + 1] = { "", "" };

// ================================================================
//  5. HELPER FUNCTIONS
// ================================================================

// ---- Write one LCD row, padded with spaces to 16 chars (no lcd.clear()) ----
void lcdPrintLine(uint8_t row, const char *text) {
  char padded[LCD_COLS + 1];
  uint8_t i = 0;
  while (i < LCD_COLS && text[i] != '\0') { padded[i] = text[i]; i++; }
  while (i < LCD_COLS) { padded[i++] = ' '; }   // fill the rest with spaces
  padded[LCD_COLS] = '\0';

  if (lcdPresent && strcmp(padded, lcdLine[row]) != 0) {  // only redraw if changed
    lcd.setCursor(0, row);
    lcd.print(padded);
    strcpy(lcdLine[row], padded);
  }
}

// ---- Read the water level sensor and convert to 0-100 % ----
int levelRawOff = 0;   // reading with the sensor switched OFF (should be near 0)

void readWaterLevel() {
  levelRawOff = analogRead(PIN_LEVEL_SIGNAL);  // wiring check: sensor is OFF now
  digitalWrite(PIN_LEVEL_POWER, HIGH);   // power the sensor ON
  delay(LEVEL_SETTLE_MS);                // very short wait (10 ms) for it to settle
  analogRead(PIN_LEVEL_SIGNAL);          // first reading is thrown away
  int samples[LEVEL_SAMPLE_COUNT];
  for (uint8_t i = 0; i < LEVEL_SAMPLE_COUNT; i++) {
    samples[i] = analogRead(PIN_LEVEL_SIGNAL);
  }
  digitalWrite(PIN_LEVEL_POWER, LOW);    // power OFF again (less corrosion)

  // Sort the five readings and use the middle one, not a single spike.
  for (uint8_t i = 1; i < LEVEL_SAMPLE_COUNT; i++) {
    int sample = samples[i];
    uint8_t j = i;
    while (j > 0 && samples[j - 1] > sample) {
      samples[j] = samples[j - 1];
      j--;
    }
    samples[j] = sample;
  }
  levelRaw = samples[LEVEL_SAMPLE_COUNT / 2];

  // Straight-line conversion: EMPTY -> 0 %, FULL -> 100 %
  long pct = (long)(levelRaw - LEVEL_RAW_EMPTY) * 100L / (LEVEL_RAW_FULL - LEVEL_RAW_EMPTY);
  levelPercent = constrain(pct, 0, 100);
}

// ---- Read the temperature that was requested 1 s ago, then start a new one ----
// The DS18B20 needs up to 750 ms to measure. Instead of waiting with delay(),
// we ask for a measurement, come back 1 s later to collect it, and ask again.
void readTemperature() {
  temperatureC = tempSensor.getTempCByIndex(0);
  tempValid = (temperatureC != DEVICE_DISCONNECTED_C);  // -127 C = disconnected
  tempSensor.requestTemperatures();                     // start the next measurement
}

// ---- Tell the servo where to go (it moves there step by step) ----
void openFaucet()  { servoTarget = SERVO_OPEN_ANGLE; }
void closeFaucet() { servoTarget = SERVO_CLOSED_ANGLE; }

// ---- Move the servo a small step toward its target (called every loop) ----
void updateServo(unsigned long now) {
  if (servoAngle == servoTarget) return;
  if (now - lastServoStepMs < SERVO_STEP_MS) return;
  lastServoStepMs = now;

  if (servoAngle < servoTarget) servoAngle = min(servoAngle + SERVO_STEP_DEG, servoTarget);
  else                          servoAngle = max(servoAngle - SERVO_STEP_DEG, servoTarget);
  faucetServo.write(servoAngle);
}

// ---- Status text for line 2 of the LCD ----
const char *statusText() {
  switch (state) {
    case REFILLING: return (fillPeakLevel > fillStartLevel) ? "FILLING" : "OPEN";
    case FULL:      return "FULL";
    case FAULT:     return (fault == FAULT_SENSOR) ? "SENSOR ERROR" : "NO WATER";
    default:        return "Monitoring...";
  }
}

// ---- Switch to a new state and print it ----
void enterState(State newState, Fault newFault = FAULT_NONE) {
  state = newState;
  fault = newFault;
  hotBelowFullReadings = 0;
  Serial.print(F(">> State changed to: "));
  Serial.println(statusText());
}

// ---- Start each fill with fresh water-detection and progress tracking ----
void startFill(unsigned long now) {
  fillStartMs = now;
  fillLastProgressMs = now;
  fillStartLevel = levelPercent;
  fillPeakLevel = levelPercent;
  openFaucet();
  enterState(REFILLING);
}

// ================================================================
//  6. STATE MACHINE LOGIC (runs once per second, after new readings)
// ================================================================
void updateStateMachine(unsigned long now) {
  if (noWaterCooldownActive && now - faultStartMs >= NO_WATER_RETRY_MS) {
    noWaterCooldownActive = false;
  }

  // Safety rule 7: a bad temperature reading always wins -> close faucet.
  if (!tempValid) {
    closeFaucet();
    hotBelowFullReadings = 0;
    if (!(state == FAULT && fault == FAULT_SENSOR)) enterState(FAULT, FAULT_SENSOR);
    return;
  }

  // A sensor error must not erase or restart an existing fill-fault cooldown.
  if (noWaterCooldownActive) {
    closeFaucet();
    hotBelowFullReadings = 0;
    if (!(state == FAULT && fault == FAULT_NO_WATER)) enterState(FAULT, FAULT_NO_WATER);
    return;
  }

  bool isHot      = (temperatureC >= TEMP_THRESHOLD);
  bool bowlLow    = (levelPercent <= LEVEL_OPEN);
  bool bowlFilled = (levelPercent >= LEVEL_CLOSE);
  if (!isHot || bowlFilled) hotBelowFullReadings = 0;

  switch (state) {

    case IDLE:
      // Rule 3: open when it is hot OR the bowl is at/below the low-water threshold
      // (but never when the bowl is already filled to 75 % or more).
      if ((isHot || bowlLow) && !bowlFilled) {
        startFill(now);
      }
      break;

    case REFILLING:
      if (bowlFilled) {
        // Rule 4: bowl reached 75 % -> close the faucet.
        closeFaucet();
        enterState(FULL);
        break;
      }

      // Only a new highest filtered percentage counts as progress. Dips and
      // recovery to the same level must not keep an empty source running.
      if (levelPercent > fillPeakLevel) {
        fillPeakLevel = levelPercent;
        fillLastProgressMs = now;
      }

      if ((fillPeakLevel < 1 && now - fillStartMs >= NO_WATER_TIMEOUT_MS) ||
          (fillPeakLevel >= 1 && now - fillLastProgressMs >= FILL_STALL_TIMEOUT_MS)) {
        // No water arrived, or filling stopped before reaching 75%.
        closeFaucet();
        faultStartMs = now;
        noWaterCooldownActive = true;
        enterState(FAULT, FAULT_NO_WATER);
      }
      break;

    case FULL:
      if (bowlLow || (isHot && !bowlFilled &&
                        ++hotBelowFullReadings >= HOT_REOPEN_READINGS)) {
        // At/below 10%, refill immediately; hot top-ups above 10% need three low readings.
        startFill(now);
      } else if (!isHot && levelPercent < LEVEL_CLOSE - FULL_HYSTERESIS) {
        // Not hot: wait until the pet has drunk a little (below 70 %),
        // then go back to IDLE ("Monitoring...").
        enterState(IDLE);
      }
      break;

    case FAULT:
      // Both safety checks above have cleared. Resume on the next reading.
      enterState(IDLE);
      break;
  }
}

// ================================================================
//  7. LCD AND SERIAL OUTPUT
// ================================================================
void updateLcd(unsigned long now) {
  char line[LCD_COLS + 1];
  char tempStr[8];

  // ---- Line 1: temperature ----
  if (!haveFirstReading)      snprintf(line, sizeof(line), "Starting...");
  else if (!tempValid)        snprintf(line, sizeof(line), "Temp: --.-C");
  else {
    dtostrf(temperatureC, 4, 1, tempStr);   // AVR snprintf can't print floats
    snprintf(line, sizeof(line), "Temp: %sC", tempStr);
  }
  lcdPrintLine(0, line);

  // ---- Line 2: status + water level ----
  if (!haveFirstReading) { lcdPrintLine(1, ""); return; }

  const char *status = statusText();
  if (LCD_SHOW_SERVO && state != FAULT && state != REFILLING) {
    // Show the angle last commanded to the servo: 180 degrees OPEN, 0 CLOSE.
    status = (servoAngle == SERVO_OPEN_ANGLE) ? "OPEN" : "CLOSE";
  }
  char levelStr[8];
  snprintf(levelStr, sizeof(levelStr), "L:%d%%", levelPercent);

  if (strlen(status) <= 9) {
    // Short status fits next to the level, e.g. "FILLING  L:40%"
    snprintf(line, sizeof(line), "%-9s%s", status, levelStr);
  } else {
    // "Monitoring..." and "SENSOR ERROR" are too long for both on one line,
    // so switch between the status and the level every 2 seconds.
    if ((now / LCD_ALTERNATE_MS) % 2 == 0) snprintf(line, sizeof(line), "%s", status);
    else snprintf(line, sizeof(line), "Level: %d%%", levelPercent);
  }
  lcdPrintLine(1, line);
}

void printSerial() {
  Serial.print(F("Temp="));
  if (tempValid) { Serial.print(temperatureC, 2); Serial.print(F("C")); }
  else           { Serial.print(F("ERROR(-127)")); }
  Serial.print(F("  raw="));     Serial.print(levelRaw);
  Serial.print(F(" (off="));     Serial.print(levelRawOff); Serial.print(F(")"));
  Serial.print(F("  level="));   Serial.print(levelPercent); Serial.print(F("%"));
  Serial.print(F("  servo="));   Serial.print(servoAngle);   Serial.print(F("deg"));
  Serial.print(F("  target="));  Serial.print(servoTarget);  Serial.print(F("deg"));
  Serial.print(F("  status="));  Serial.println(statusText());
}

// ================================================================
//  8. SETUP - runs once at power-on
// ================================================================
void setup() {
  // Command CLOSED before any LCD initialization or sensor work.
  faucetServo.write(SERVO_CLOSED_ANGLE);
  faucetServo.attach(PIN_SERVO);
  servoAngle  = SERVO_CLOSED_ANGLE;
  servoTarget = SERVO_CLOSED_ANGLE;

  pinMode(PIN_LEVEL_POWER, OUTPUT);
  digitalWrite(PIN_LEVEL_POWER, LOW);
  pinMode(PIN_LEVEL_SIGNAL, INPUT); // Explicitly disable the signal pin pull-up.

  Serial.begin(9600);
  Serial.println(F("Pet Water Dispenser starting..."));
  Serial.print(F("[setup] PROVISIONAL water calibration: empty="));
  Serial.print(LEVEL_RAW_EMPTY);
  Serial.print(F(" full="));
  Serial.println(LEVEL_RAW_FULL);
  Serial.println(F("[setup] Intermediate level accuracy is not yet validated."));

  // LCD
  // Start I2C with a timeout so a loose LCD wire can't freeze the program
  Wire.begin();
  Wire.setWireTimeout(25000, true);   // 25 ms, reset the bus if stuck
  Wire.beginTransmission(LCD_ADDRESS);
  lcdPresent = (Wire.endTransmission() == 0);
  if (lcdPresent) {
    Serial.println(F("[setup] LCD found on I2C"));
  } else {
    Serial.println(F("[setup] LCD NOT found! Check SDA->A4, SCL->A5, or try address 0x3F"));
    // Scan every I2C address and print the ones that answer
    Serial.print(F("[setup] I2C scan found:"));
    uint8_t found = 0;
    for (uint8_t addr = 1; addr < 127; addr++) {
      Wire.beginTransmission(addr);
      if (Wire.endTransmission() == 0) { Serial.print(F(" 0x")); Serial.print(addr, HEX); found++; }
    }
    if (found == 0) Serial.print(F(" nothing (check LCD wiring/power)"));
    Serial.println();
  }
  if (lcdPresent) {
    lcd.init();
    lcd.backlight();
  }
  lcdPrintLine(0, "Starting...");
  lcdPrintLine(1, "");

  // Temperature sensor: non-blocking mode, start the first measurement now
  Serial.println(F("[setup] Servo commanded closed, starting temperature sensor..."));
  tempSensor.begin();
  Serial.print(F("[setup] DS18B20 sensors found: "));
  Serial.println(tempSensor.getDeviceCount());   // should be 1
  tempSensor.setWaitForConversion(false);
  tempSensor.requestTemperatures();

  lastSensorMs = millis();   // first reading will happen 1 s from now
}

// ================================================================
//  9. LOOP - runs over and over, never blocks for long
// ================================================================
void loop() {
  unsigned long now = millis();
  bool sensorsUpdated = false;

  // Every 1 s: read sensors, decide what to do, print to Serial
  if (now - lastSensorMs >= SENSOR_INTERVAL_MS) {
    lastSensorMs = now;
    readTemperature();
    readWaterLevel();
    haveFirstReading = true;
    now = millis();
    updateStateMachine(now);
    sensorsUpdated = true;
  }

  // Every 15 ms: move the servo a little toward its target
  updateServo(now);
  if (sensorsUpdated) printSerial();

  // Every 250 ms: refresh the LCD (only changed lines are redrawn)
  if (now - lastLcdMs >= LCD_INTERVAL_MS) {
    lastLcdMs = now;
    updateLcd(now);
  }
}
