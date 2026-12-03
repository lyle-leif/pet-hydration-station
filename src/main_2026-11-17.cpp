/*
 * ================================================================
 *  Heat-Activated Pet Water Dispenser  (v3 - single faucet servo)
 *  Board: Arduino Uno R3
 * ================================================================
 *
 *  WHAT IT DOES
 *  When it is hot (>= 33.0 C) OR the bowl is empty (0 %), a servo
 *  turns the faucet OPEN (only if the bowl is below 75 %). When the bowl reaches 75 %, the servo turns
 *  the faucet CLOSED again. An I2C LCD shows the temperature, status
 *  and water level. Two safety rules protect against flooding:
 *    - fill timeout (20 s)  -> close faucet, show "NO WATER"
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
const int LEVEL_OPEN  = 0;            // open faucet when level is at/below this
const int LEVEL_CLOSE = 75;           // close faucet when level reaches this
const int FULL_HYSTERESIS = 5;        // stay "FULL" until level drops below 75-5 = 70 %
                                      // (stops the display flickering near 75 %)

// ---- Water level calibration (raw analogRead values, 0-1023) ----
// HOW TO CALIBRATE:
//   1. Open the Serial Monitor (9600 baud) and watch "raw=".
//   2. Put the sensor in the EMPTY bowl  -> write that number in LEVEL_RAW_EMPTY.
//   3. Fill the bowl to your FULL mark   -> write that number in LEVEL_RAW_FULL.
// Measured on this sensor (output/water_sensor_measurements.log): dry ~675-714, full ~951-954.
const int LEVEL_RAW_EMPTY = 714;
const int LEVEL_RAW_FULL  = 953;

// Readings outside this window mean the level sensor is unplugged, broken or shorted
// (a loose wire reads near 0, which would otherwise look like an "empty" bowl).
const int LEVEL_RAW_MIN_VALID = 600;
const int LEVEL_RAW_MAX_VALID = 1015;
const uint8_t LEVEL_SAMPLE_COUNT = 5;   // median of 5 samples rejects single noisy readings

// While FULL and hot, the level must read below 75 % this many seconds in a row
// before topping up again (stops the faucet fluttering when the level hovers at 74-75 %).
const uint8_t HOT_REOPEN_READINGS = 3;

// The DS18B20 reports exactly 85.0 C after a power glitch / unfinished conversion.
const float TEMP_POWER_ON_VALUE = 85.0;

// ---- Servo (SG92R) ----
// Adjust these angles so they match your faucet's closed and open positions.
// If the servo turns the wrong way for your faucet, swap the two numbers
// (for example CLOSED = 90, OPEN = 0) or mount the servo the other way round.
const int SERVO_CLOSED_ANGLE = 0;
const int SERVO_OPEN_ANGLE   = 180;

// ---- LCD test mode ----
// true  = line 2 shows "OPEN" / "CLOSE" (what the servo is doing) - for testing
// false = line 2 shows the normal status (REFILL, FULL, Monitoring..., ...)
const bool LCD_SHOW_SERVO = true;
const int SERVO_STEP_DEG     = 180;   // move 180 degrees at once = full servo speed
const unsigned long SERVO_STEP_MS = 15;  // (use a small step like 2 for a slow, gentle turn)
                                         // Bigger step = faster. 180 = jump at full servo speed.

// ---- Timing ----
const unsigned long SENSOR_INTERVAL_MS = 1000;   // read sensors + print every 1 s
const unsigned long LCD_INTERVAL_MS    = 250;    // refresh LCD 4 times per second
const unsigned long FILL_TIMEOUT_MS    = 20000;  // max time the faucet may stay open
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
//  IDLE      -> waiting ("Monitoring..."). Opens when hot OR bowl empty.
//  REFILLING -> faucet open ("REFILL"). Closes at 75 % or after timeout.
//  FULL      -> faucet closed after a good fill ("FULL").
//  FAULT     -> faucet closed because of a problem ("NO WATER" / "SENSOR ERROR").
enum State { IDLE, REFILLING, FULL, FAULT };
enum Fault { FAULT_NONE, FAULT_NO_WATER, FAULT_SENSOR, FAULT_LEVEL };

State state = IDLE;
Fault fault = FAULT_NONE;

// ================================================================
//  4. GLOBAL VARIABLES (latest readings and timers)
// ================================================================
float temperatureC = DEVICE_DISCONNECTED_C;  // last temperature reading
bool  tempValid    = false;                  // true when the reading is OK
bool  haveFirstReading = false;              // false until the first 1 s read

int levelRaw     = 0;    // 0-1023 from the sensor (median of LEVEL_SAMPLE_COUNT)
int levelPercent = 0;    // 0-100 %
bool levelValid  = false;          // false when the raw reading is out of range
uint8_t hotLowCount = 0;           // consecutive "hot and below 75 %" readings while FULL

int servoAngle  = SERVO_CLOSED_ANGLE;  // where the servo is right now
int servoTarget = SERVO_CLOSED_ANGLE;  // where the servo is moving to

unsigned long lastSensorMs    = 0;
unsigned long lastLcdMs       = 0;
unsigned long lastServoStepMs = 0;
unsigned long fillStartMs     = 0;   // when the faucet was opened
unsigned long faultStartMs    = 0;   // when the fault happened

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

  // Sort the few samples and take the middle one (median)
  for (uint8_t i = 1; i < LEVEL_SAMPLE_COUNT; i++) {
    int v = samples[i];
    int8_t j = i - 1;
    while (j >= 0 && samples[j] > v) { samples[j + 1] = samples[j]; j--; }
    samples[j + 1] = v;
  }
  levelRaw = samples[LEVEL_SAMPLE_COUNT / 2];

  levelValid = (levelRaw >= LEVEL_RAW_MIN_VALID && levelRaw <= LEVEL_RAW_MAX_VALID);

  // Straight-line conversion: EMPTY -> 0 %, FULL -> 100 %
  long pct = (long)(levelRaw - LEVEL_RAW_EMPTY) * 100L / (LEVEL_RAW_FULL - LEVEL_RAW_EMPTY);
  levelPercent = constrain(pct, 0, 100);
}

// ---- Read the temperature that was requested 1 s ago, then start a new one ----
// The DS18B20 needs up to 750 ms to measure. Instead of waiting with delay(),
// we ask for a measurement, come back 1 s later to collect it, and ask again.
void readTemperature() {
  temperatureC = tempSensor.getTempCByIndex(0);
  tempValid = (temperatureC != DEVICE_DISCONNECTED_C)   // -127 C = disconnected
           && (temperatureC != TEMP_POWER_ON_VALUE);    // 85 C = power-on/glitch value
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
    case REFILLING: return "REFILL";
    case FULL:      return "FULL";
    case FAULT:
      if (fault == FAULT_SENSOR) return "SENSOR ERROR";
      if (fault == FAULT_LEVEL)  return "LEVEL ERROR";
      return "NO WATER";
    default:        return "Monitoring...";
  }
}

// ---- Switch to a new state and print it ----
void enterState(State newState, Fault newFault = FAULT_NONE) {
  if (newState == FULL) hotLowCount = 0;
  state = newState;
  fault = newFault;
  Serial.print(F(">> State changed to: "));
  Serial.println(statusText());
}

// ================================================================
//  6. STATE MACHINE LOGIC (runs once per second, after new readings)
// ================================================================
void updateStateMachine(unsigned long now) {
  // Safety rule 7: a bad temperature reading always wins -> close faucet.
  if (!tempValid) {
    closeFaucet();
    if (!(state == FAULT && fault == FAULT_SENSOR)) enterState(FAULT, FAULT_SENSOR);
    return;
  }

  // A broken / unplugged level sensor also closes the faucet (never "looks empty").
  if (!levelValid) {
    closeFaucet();
    if (!(state == FAULT && fault == FAULT_LEVEL)) enterState(FAULT, FAULT_LEVEL);
    return;
  }

  bool isHot      = (temperatureC >= TEMP_THRESHOLD);
  bool bowlEmpty  = (levelPercent <= LEVEL_OPEN);
  bool bowlFilled = (levelPercent >= LEVEL_CLOSE);

  switch (state) {

    case IDLE:
      // Rule 3: open when it is hot OR the bowl is empty
      // (but never when the bowl is already filled to 75 % or more).
      if ((isHot || bowlEmpty) && !bowlFilled) {
        openFaucet();
        fillStartMs = now;
        enterState(REFILLING);
      }
      break;

    case REFILLING:
      if (bowlFilled) {
        // Rule 4: bowl reached 75 % -> close the faucet.
        closeFaucet();
        enterState(FULL);
      } else if (now - fillStartMs >= FILL_TIMEOUT_MS) {
        // Rule 6: open too long without filling -> tank empty or blocked.
        closeFaucet();
        faultStartMs = now;
        enterState(FAULT, FAULT_NO_WATER);
      }
      break;

    case FULL:
      if (isHot && !bowlFilled) {
        // Hot (>= 33 C) and the level dropped below 75 %: top up,
        // even though the bowl is not empty - but only after several
        // readings in a row, so a level hovering at 74-75 % does not flutter.
        if (hotLowCount < HOT_REOPEN_READINGS) hotLowCount++;
        if (hotLowCount >= HOT_REOPEN_READINGS) {
          hotLowCount = 0;
          openFaucet();
          fillStartMs = now;
          enterState(REFILLING);
        }
        break;
      }
      hotLowCount = 0;   // condition broken: start counting again next time
      if (levelPercent < LEVEL_CLOSE - FULL_HYSTERESIS) {
        // Not hot: wait until the pet has drunk a little (below 70 %),
        // then go back to IDLE ("Monitoring...").
        enterState(IDLE);
      }
      break;

    case FAULT:
      if (fault == FAULT_SENSOR || fault == FAULT_LEVEL) {
        // Sensors are OK again (we got past the checks at the top) -> resume.
        enterState(IDLE);
      } else if (now - faultStartMs >= NO_WATER_RETRY_MS) {
        // "NO WATER": wait a while (someone may refill the tank), then try again.
        enterState(IDLE);
      }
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
  if (LCD_SHOW_SERVO && state != FAULT) {
    // Test mode: show where the servo is going (OPEN or CLOSE).
    // Faults (NO WATER / SENSOR ERROR / LEVEL ERROR) are always shown.
    status = (servoTarget == SERVO_OPEN_ANGLE) ? "OPEN" : "CLOSE";
  }
  char levelStr[8];
  snprintf(levelStr, sizeof(levelStr), "L:%d%%", levelPercent);

  if (strlen(status) <= 9) {
    // Short status fits next to the level, e.g. "REFILL   L:40%"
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
  Serial.print(F("  status="));  Serial.println(statusText());
}

// ================================================================
//  8. SETUP - runs once at power-on
// ================================================================
void setup() {
  Serial.begin(9600);
  Serial.println(F("Pet Water Dispenser starting..."));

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

  // Water level sensor: keep it switched OFF until we read it
  pinMode(PIN_LEVEL_POWER, OUTPUT);
  digitalWrite(PIN_LEVEL_POWER, LOW);

  // Servo: set the CLOSED angle BEFORE attach so it does not jump on power-up
  faucetServo.write(SERVO_CLOSED_ANGLE);
  faucetServo.attach(PIN_SERVO);
  servoAngle  = SERVO_CLOSED_ANGLE;
  servoTarget = SERVO_CLOSED_ANGLE;

  // Temperature sensor: non-blocking mode, start the first measurement now
  Serial.println(F("[setup] Servo OK, starting temperature sensor..."));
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

  // Every 1 s: read sensors, decide what to do, print to Serial
  if (now - lastSensorMs >= SENSOR_INTERVAL_MS) {
    lastSensorMs = now;
    readTemperature();
    readWaterLevel();
    haveFirstReading = true;
    updateStateMachine(now);
    printSerial();
  }

  // Every 15 ms: move the servo a little toward its target
  updateServo(now);

  // Every 250 ms: refresh the LCD (only changed lines are redrawn)
  if (now - lastLcdMs >= LCD_INTERVAL_MS) {
    lastLcdMs = now;
    updateLcd(now);
  }
}
