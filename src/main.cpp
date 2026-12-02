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
enum Fault : uint8_t {
  F_NONE, F_LEVEL, F_TEMP, F_NO_RISE, F_STALL, F_TIME, F_STALE, F_RESTART
};
// Explicit declarations also work with Arduino's automatic prototype generator.
uint16_t calibrationChecksum(const Calibration &c);
bool calibrationValid(const Calibration &c);
void trip(Fault reason);

OneWire oneWire(PIN_TEMP);
DallasTemperature tempSensor(&oneWire);
LiquidCrystal_I2C lcd(LCD_ADDRESS, 16, 2);
Servo faucet;
Calibration calibration;
bool calibrated = false, calibrationMode = true, filling = false;
bool lcdPresent = false, tempValid = false, levelValid = false;
Fault fault = F_NONE;
int levelRaw = 0, levelSpread = 0, instantPercent = 0, levelPercent = 0;
int history[HISTORY_COUNT] = {0, 0, 0};
uint8_t historySize = 0, historyIndex = 0, goodReadings = 0, openReadings = 0;
uint16_t pendingRaw[CAL_POINTS] = {0, 0, 0, 0, 0};
uint8_t captureMask = 0;
float temperatureC = DEVICE_DISCONNECTED_C;
unsigned long lastSensorMs = 0, lastGoodMs = 0, lastLcdMs = 0;
unsigned long fillStartMs = 0, lastProgressMs = 0;
int fillStartPercent = 0, progressPercent = 0;
bool sawRise = false;
char previousLine[2][17] = {"", ""};

void closeFaucet() {
  // Immediate command on every safety path; no slow closing animation.
  faucet.write(SERVO_CLOSED_ANGLE);
  filling = false;
  openReadings = 0;
}

uint16_t calibrationChecksum(const Calibration &c) {
  // Check fields explicitly: do not depend on compiler struct padding.
  uint16_t crc = 0xFFFF;
  for (uint8_t i = 0; i < 15; ++i) {
    uint8_t b;
    if (i < 4) b = (uint8_t)(c.magic >> (8 * i));
    else if (i == 4) b = c.version;
    else {
      uint8_t j = i - 5;
      b = (uint8_t)(c.raw[j / 2] >> (8 * (j % 2)));
    }
    crc ^= (uint16_t)b << 8;
    for (uint8_t bit = 0; bit < 8; ++bit)
      crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
  }
  return crc;
}

bool calibrationValid(const Calibration &c) {
  if (c.magic != CAL_MAGIC || c.version != CAL_VERSION ||
      c.checksum != calibrationChecksum(c)) return false;
  for (uint8_t i = 0; i < CAL_POINTS; ++i) {
    if (c.raw[i] >= HIGH_RAIL) return false;
    if (i && (int)c.raw[i] - (int)c.raw[i - 1] < MIN_CAL_GAP) return false;
  }
  return (int)c.raw[4] - (int)c.raw[0] >= MIN_CAL_SPAN;
}

void clearHistory() {
  historySize = historyIndex = goodReadings = openReadings = 0;
  levelValid = false;
}

void trip(Fault reason) {
  closeFaucet();
  if (fault == F_NONE) {
    fault = reason;  // preserve original cause while a fault is latched
    EEPROM.update(EEPROM_RUN_ADDRESS, RUN_FAULT);
    Serial.print(F("FAULT code=")); Serial.println((int)reason);
    Serial.println(F("Inspect cause; then send r. No automatic retry."));
  }
}

void sortInts(int *values, uint8_t count) {
  for (uint8_t i = 1; i < count; ++i) {
    int v = values[i];
    uint8_t j = i;
    while (j && values[j - 1] > v) { values[j] = values[j - 1]; --j; }
    values[j] = v;
  }
}

bool readLevelBatch() {
  digitalWrite(PIN_LEVEL_POWER, HIGH);
  delay(LEVEL_SETTLE_MS);
  analogRead(PIN_LEVEL_SIGNAL);  // discard initial ADC sample
  int samples[SAMPLE_COUNT];
  for (uint8_t i = 0; i < SAMPLE_COUNT; ++i) {
    samples[i] = analogRead(PIN_LEVEL_SIGNAL);
    delay(2);                  // spread samples over time, rather than one burst
  }
  digitalWrite(PIN_LEVEL_POWER, LOW);
  sortInts(samples, SAMPLE_COUNT);
  levelRaw = samples[SAMPLE_COUNT / 2];
  levelSpread = samples[SAMPLE_COUNT - 2] - samples[1];
  // Ignore one isolated extreme at each end; reject broader instability.
  // Zero is allowed: dry sensor and disconnected/grounded signal can look alike.
  return levelRaw < HIGH_RAIL && levelSpread <= MAX_BATCH_SPREAD;
}

int rawToPercent(int raw) {
  if (raw <= (int)calibration.raw[0]) return 0;
  if (raw >= (int)calibration.raw[4]) return 100;
  for (uint8_t i = 1; i < CAL_POINTS; ++i) {
    if (raw <= (int)calibration.raw[i]) {
      long rise = (long)(raw - calibration.raw[i - 1]);
      long span = calibration.raw[i] - calibration.raw[i - 1];
      return CAL_PERCENT[i - 1] + rise * (CAL_PERCENT[i] - CAL_PERCENT[i - 1]) / span;
    }
  }
  return 100;
}

void readSensors() {
  temperatureC = tempSensor.getTempCByIndex(0);
  tempValid = isfinite(temperatureC) && temperatureC != DEVICE_DISCONNECTED_C &&
              temperatureC >= TEMP_MIN_C && temperatureC <= TEMP_MAX_C;
  // Application range also rejects the DS18B20's 85 C power-on value.
  tempSensor.requestTemperatures();
  bool batchGood = readLevelBatch();
  levelValid = batchGood && calibrated;
  if (levelValid) {
    levelValid = levelRaw >= (int)calibration.raw[0] - RANGE_MARGIN &&
                 levelRaw <= (int)calibration.raw[4] + RANGE_MARGIN;
  }
  if (!levelValid) {
    clearHistory();
    return;
  }
  instantPercent = rawToPercent(levelRaw);
  history[historyIndex] = instantPercent;
  historyIndex = (historyIndex + 1) % HISTORY_COUNT;
  if (historySize < HISTORY_COUNT) ++historySize;
  int sorted[HISTORY_COUNT];
  for (uint8_t i = 0; i < historySize; ++i) sorted[i] = history[i];
  sortInts(sorted, historySize);
  levelPercent = sorted[historySize / 2];
  if (tempValid) {
    if (goodReadings < GOOD_READINGS_REQUIRED) ++goodReadings;
    lastGoodMs = millis();
  } else {
    goodReadings = 0;
  }
}

void startFill(unsigned long now) {
  // Mark first. Power lost after this point must not cause a blind retry.
  EEPROM.update(EEPROM_RUN_ADDRESS, RUN_FILLING);
  fillStartMs = lastProgressMs = now;
  fillStartPercent = progressPercent = levelPercent;
  sawRise = false;
  filling = true;
  openReadings = 0;
  faucet.write(SERVO_OPEN_ANGLE);
}

void updateControl(unsigned long now) {
  if (calibrationMode || !calibrated || fault != F_NONE) {
    closeFaucet();
    return;
  }
  if (!levelValid) { trip(F_LEVEL); return; }
  if (!tempValid) { trip(F_TEMP); return; }
  if (filling) {
    // Safety cutoff uses this batch directly; median display can lag two reads.
    if (instantPercent >= LEVEL_CLOSE || levelPercent >= LEVEL_CLOSE) {
      closeFaucet();
      EEPROM.update(EEPROM_RUN_ADDRESS, RUN_CLEAR);
      return;
    }
    if (now - fillStartMs >= MAX_FILL_MS) { trip(F_TIME); return; }
    if (levelPercent >= progressPercent + PROGRESS_PERCENT) {
      progressPercent = levelPercent;
      lastProgressMs = now;
      if (levelPercent >= fillStartPercent + PROGRESS_PERCENT) sawRise = true;
    }
    if (!sawRise && now - fillStartMs >= NO_RISE_MS) { trip(F_NO_RISE); return; }
    if (sawRise && now - lastProgressMs >= STALL_MS) { trip(F_STALL); return; }
    return;
  }
  if (goodReadings < GOOD_READINGS_REQUIRED) { openReadings = 0; return; }
  bool wantWater = levelPercent <= LEVEL_OPEN ||
                  (temperatureC >= TEMP_THRESHOLD && levelPercent < HOT_REOPEN_LEVEL);
  // Latest batch must also qualify; an old low median must not open a full bowl.
  bool latestQualifies = instantPercent <= LEVEL_OPEN ||
                         (temperatureC >= TEMP_THRESHOLD && instantPercent < HOT_REOPEN_LEVEL);
  if (!wantWater || !latestQualifies || instantPercent >= LEVEL_CLOSE) {
    openReadings = 0;
    return;
  }
  if (++openReadings >= OPEN_READINGS_REQUIRED) startFill(now);
}

void startCalibration() {
  closeFaucet();
  calibrationMode = true;
  captureMask = 0;
  clearHistory();
  // Invalidate the saved calibration NOW. An interrupted recalibration must
  // not silently restart with old settings when power returns.
  EEPROM.update(0, 0);
  calibrated = false;
  Serial.println(F("CAL: set bowl to 0,10,50,75,100%; send 0,1,2,3,4 respectively."));
  Serial.println(F("Wait for stable raw at EACH mark. Send s to save/enable."));
}

void handleSerial() {
  // Bounded work: a flood of serial bytes must not starve valve checks.
  for (uint8_t n = 0; n < 16 && Serial.available(); ++n) {
    char command = Serial.read();
    if (command == 'c' || command == 'C') { startCalibration(); continue; }
    if (calibrationMode && command >= '0' && command <= '4') {
      // Fresh measurement after the command, not a cached previous bowl level.
      uint8_t index = command - '0';
      int captures[5];
      bool good = true;
      for (uint8_t i = 0; i < 5; ++i) {
        if (!readLevelBatch()) good = false;
        captures[i] = levelRaw;
        delay(20);
      }
      sortInts(captures, 5);
      if (!good || captures[4] - captures[0] > MAX_BATCH_SPREAD) {
        captureMask &= ~(1U << index);
        Serial.println(F("Capture rejected: unstable/rail signal; check wires and retry."));
        continue;
      }
      pendingRaw[index] = captures[2];
      captureMask |= 1U << index;
      Serial.print(F("Captured ")); Serial.print((int)CAL_PERCENT[index]);
      Serial.print(F("% raw=")); Serial.println(pendingRaw[index]);
    } else if (calibrationMode && (command == 's' || command == 'S')) {
      if (captureMask != 0x1F) { Serial.println(F("Capture all five marks first.")); continue; }
      Calibration candidate = {};
      candidate.magic = CAL_MAGIC;
      candidate.version = CAL_VERSION;
      for (uint8_t i = 0; i < CAL_POINTS; ++i) candidate.raw[i] = pendingRaw[i];
      candidate.checksum = calibrationChecksum(candidate);
      if (!calibrationValid(candidate)) {
        Serial.println(F("NOT SAVED: marks must increase by >=15 raw; total span >=120."));
        Serial.println(F("Sensor may be saturated/mispositioned. Do not force fake values."));
        continue;
      }
      EEPROM.put(0, candidate);
      EEPROM.get(0, calibration);
      if (!calibrationValid(calibration)) {
        Serial.println(F("EEPROM verify failed; faucet remains closed.")); continue;
      }
      EEPROM.update(EEPROM_RUN_ADDRESS, RUN_CLEAR);
      calibrated = true;
      calibrationMode = false;
      fault = F_NONE;
      clearHistory();
      lastSensorMs = millis();  // discard temperature results during long captures
      tempSensor.requestTemperatures();
      Serial.println(F("Saved. Automatic mode enabled after fresh good readings."));
    } else if (!calibrationMode && (command == 'r' || command == 'R')) {
      if (fault == F_NONE) continue; // do not interrupt a healthy fill
      if (!calibrated || !levelValid || !tempValid || goodReadings < GOOD_READINGS_REQUIRED) {
        Serial.println(F("Reset refused: need 5 fresh good readings; fix sensor/calibration."));
        continue;
      }
      closeFaucet();
      fault = F_NONE;
      EEPROM.update(EEPROM_RUN_ADDRESS, RUN_CLEAR);
      clearHistory();
      Serial.println(F("Fault acknowledged; waiting for fresh readings."));
    }
  }
}

const char *statusText() {
  if (calibrationMode) return "CALIBRATE";
  switch (fault) {
    case F_LEVEL: return "LEVEL ERROR";
    case F_TEMP: return "TEMP ERROR";
    case F_NO_RISE: return "NO RISE";
    case F_STALL: return "FILL STALL";
    case F_TIME: return "FILL LIMIT";
    case F_STALE: return "STALE READ";
    case F_RESTART: return "CHECK RESTART";
    default: break;
  }
  if (filling) return "FILLING";
  if (goodReadings < GOOD_READINGS_REQUIRED) return "CHECKING";
  return levelPercent >= LEVEL_CLOSE ? "FULL" : "MONITORING";
}

void lcdLine(uint8_t row, const char *message) {
  if (!lcdPresent) return;
  char padded[17];
  uint8_t i = 0;
  while (i < 16 && message[i]) { padded[i] = message[i]; ++i; }
  while (i < 16) padded[i++] = ' ';
  padded[16] = '\0';
  if (strcmp(padded, previousLine[row]) != 0) {
    lcd.setCursor(0, row);
    lcd.print(padded);
    strcpy(previousLine[row], padded);
  }
#if defined(WIRE_HAS_TIMEOUT)
  if (Wire.getWireTimeoutFlag()) {
    lcdPresent = false;
    Wire.clearWireTimeoutFlag();
    Serial.println(F("LCD disabled after I2C timeout; control continues."));
  }
#endif
}

void updateLcd() {
  char line[17], t[9], level[6];
  if (tempValid) dtostrf(temperatureC, 4, 1, t);
  else strcpy(t, "--.-");
  if (levelValid && !calibrationMode) snprintf(level, sizeof(level), "%d%%", levelPercent);
  else strcpy(level, "--");
  snprintf(line, sizeof(line), "T:%s L:%s", t, level);
  lcdLine(0, line);
  lcdLine(1, statusText());
}

void printSerial() {
  Serial.print(F("raw=")); Serial.print(levelRaw);
  Serial.print(F(" spread=")); Serial.print(levelSpread);
  Serial.print(F(" level="));
  if (levelValid && !calibrationMode) { Serial.print(levelPercent); Serial.print('%'); }
  else Serial.print(F("INVALID/CAL"));
  Serial.print(F(" temp="));
  if (tempValid) Serial.print(temperatureC, 1); else Serial.print(F("INVALID"));
  Serial.print(F(" status=")); Serial.println(statusText());
}

void setup() {
  // Preload the Servo angle before attaching to avoid a default midpoint pulse.
  faucet.write(SERVO_CLOSED_ANGLE);
  faucet.attach(PIN_SERVO);
  closeFaucet();
  digitalWrite(PIN_LEVEL_POWER, LOW);
  pinMode(PIN_LEVEL_POWER, OUTPUT);
  pinMode(PIN_LEVEL_SIGNAL, INPUT); // never INPUT_PULLUP for this analog signal
  Serial.begin(9600);
  Wire.begin();
#if defined(WIRE_HAS_TIMEOUT)
  Wire.setWireTimeout(25000UL, true);
  Wire.beginTransmission(LCD_ADDRESS);
  lcdPresent = Wire.endTransmission() == 0;
  if (lcdPresent) { lcd.init(); lcd.backlight(); }
#else
  // An old Wire library without timeouts must not hang valve control.
  Serial.println(F("LCD skipped: update Arduino AVR Boards for Wire timeout support."));
#endif
  tempSensor.begin();
  tempSensor.setResolution(12);
  tempSensor.setWaitForConversion(false);
  tempSensor.requestTemperatures();
  EEPROM.get(0, calibration);
  calibrated = calibrationValid(calibration);
  calibrationMode = !calibrated;
  uint8_t marker = EEPROM.read(EEPROM_RUN_ADDRESS);
  if (marker != RUN_CLEAR && marker != 0xFF) fault = F_RESTART;
  if (calibrationMode) {
    Serial.println(F("No valid calibration. Faucet CLOSED. Send c, then calibrate 0..4, s."));
  } else {
    Serial.println(F("Calibration loaded. c=recalibrate; r=acknowledge corrected fault."));
    if (fault != F_NONE) Serial.println(F("Previous fill/fault remembered; inspect then send r."));
  }
  lastSensorMs = lastGoodMs = millis();
}

void loop() {
  unsigned long now = millis();
  // These independent guards do not depend on a new sensor reading.
  if (filling && now - fillStartMs >= MAX_FILL_MS) trip(F_TIME);
  if (filling && now - lastGoodMs >= STALE_MS) trip(F_STALE);
  handleSerial();
  now = millis();
  if (now - lastSensorMs >= SENSOR_INTERVAL_MS) {
    lastSensorMs = now;
    readSensors();
    updateControl(millis());
    printSerial();
  }
  now = millis();
  if (now - lastLcdMs >= 500UL) {
    lastLcdMs = now;
    updateLcd();
  }
}
