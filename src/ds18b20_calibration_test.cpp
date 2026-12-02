// ================================================================
//  DS18B20 calibration test (diagnostic only)
//  Faucet servo is commanded CLOSED. The dispenser logic does NOT run.
//  Upload with: pio run -e ds18b20_test -t upload
//  Serial Monitor: 9600 baud, line ending "Newline" (or "Both NL & CR").
// ================================================================
//
//  WHAT IT CHECKS
//   1. Is the sensor found, a real DS18B20 (family 0x28), with a valid ROM CRC?
//   2. Is it powered normally (not parasite mode) and set to 12-bit?
//   3. Every reading: is the data CRC OK? Any -127 (disconnected) or
//      85.0 C (power-on reset value, a classic false "hot" reading)?
//   4. How stable is it? Running min / max / mean / standard deviation.
//   5. How accurate is it? Compare against a known reference:
//        c 0      -> sensor in ice water (crushed ice + water, stirred) = 0.0 C
//        c 26.4   -> sensor next to a trusted thermometer reading 26.4 C
//      Each capture averages 30 readings and prints the offset.
//      Two captures at different temperatures give a two-point correction.
//
//  COMMANDS
//   c <ref>  capture 30 readings against reference temperature <ref> C
//   r        reset the running statistics and error counters
//   i        print sensor information again
//
//  DS18B20 datasheet accuracy: +/-0.5 C from -10 C to +85 C.

#include <Arduino.h>
#include <Wire.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <LiquidCrystal_I2C.h>
#include <Servo.h>

const uint8_t PIN_SERVO = 7;
const uint8_t PIN_TEMP  = 2;
const uint8_t LCD_ADDRESS = 0x27;
const int SERVO_CLOSED_ANGLE = 0;          // same as main.cpp
const float TEMP_THRESHOLD = 33.0;         // dispenser "hot" threshold, for reference
const float SPEC_TOLERANCE = 0.5;          // datasheet accuracy
const uint8_t CAPTURE_COUNT = 30;

OneWire oneWire(PIN_TEMP);
DallasTemperature sensor(&oneWire);
LiquidCrystal_I2C lcd(LCD_ADDRESS, 16, 2);
Servo faucet;

DeviceAddress addr;
bool haveAddr = false;
bool lcdPresent = false;

// Running statistics (Welford's method)
unsigned long nOk = 0, nDisconnected = 0, nCrcFail = 0, nPowerOn85 = 0;
float tMin = 1000, tMax = -1000;
double tMean = 0, tM2 = 0;

// Capture state
bool capturing = false;
float captureRef = 0;
uint8_t captureN = 0;
double captureSum = 0, captureSumSq = 0;

// Two-point calibration memory
bool havePoint1 = false;
float point1Ref = 0, point1Meas = 0;

char cmdBuf[24];
uint8_t cmdLen = 0;

void printAddress(const DeviceAddress a) {
  for (uint8_t i = 0; i < 8; i++) {
    if (a[i] < 16) Serial.print('0');
    Serial.print(a[i], HEX);
    if (i < 7) Serial.print(':');
  }
}

void printSensorInfo() {
  Serial.println(F("---- SENSOR INFO ----"));
  sensor.begin();
  uint8_t count = sensor.getDeviceCount();
  Serial.print(F("Devices found on D2: ")); Serial.println(count);
  if (count == 0) {
    Serial.println(F("FAIL: no sensor. Check DAT->D2, VCC->5V, GND, and the 4.7k pull-up."));
    haveAddr = false;
    return;
  }
  haveAddr = sensor.getAddress(addr, 0);
  if (!haveAddr) { Serial.println(F("FAIL: could not read ROM address.")); return; }

  Serial.print(F("ROM address: ")); printAddress(addr); Serial.println();
  bool romOk = (OneWire::crc8(addr, 7) == addr[7]);
  Serial.print(F("ROM CRC: ")); Serial.println(romOk ? F("OK") : F("FAIL (noisy wiring?)"));
  Serial.print(F("Family code: 0x")); Serial.print(addr[0], HEX);
  Serial.println(addr[0] == 0x28 ? F(" = DS18B20 OK") : F(" = NOT a DS18B20 (wrong part or clone)"));
  Serial.print(F("Power mode: "));
  Serial.println(sensor.isParasitePowerMode() ? F("PARASITE (VCC not connected?)") : F("normal (VCC connected) OK"));

  sensor.setResolution(addr, 12);
  Serial.print(F("Resolution: ")); Serial.print(sensor.getResolution(addr));
  Serial.println(F(" bit (12 = 0.0625 C steps)"));
  sensor.setWaitForConversion(true);   // simple blocking reads (~750 ms)
  Serial.println(F("Commands: c <ref> = capture vs reference, r = reset stats, i = info"));
  Serial.println(F("---------------------"));
}

void resetStats() {
  nOk = nDisconnected = nCrcFail = nPowerOn85 = 0;
  tMin = 1000; tMax = -1000; tMean = 0; tM2 = 0;
  Serial.println(F(">> Statistics reset."));
}

void startCapture(float ref) {
  capturing = true;
  captureRef = ref;
  captureN = 0;
  captureSum = captureSumSq = 0;
  Serial.print(F(">> Capturing ")); Serial.print(CAPTURE_COUNT);
  Serial.print(F(" readings against reference ")); Serial.print(ref, 2);
  Serial.println(F(" C. Keep the sensor still."));
}

void finishCapture() {
  capturing = false;
  float mean = captureSum / captureN;
  float var = captureSumSq / captureN - (double)mean * mean;
  float sd = var > 0 ? sqrt(var) : 0;
  float offset = captureRef - mean;
  Serial.println(F("==== CAPTURE RESULT ===="));
  Serial.print(F("Reference:  ")); Serial.print(captureRef, 2); Serial.println(F(" C"));
  Serial.print(F("Sensor mean: ")); Serial.print(mean, 3); Serial.print(F(" C  (sd "));
  Serial.print(sd, 3); Serial.println(F(" C)"));
  Serial.print(F("Offset to add: ")); Serial.print(offset, 3); Serial.println(F(" C"));
  Serial.println(fabs(offset) <= SPEC_TOLERANCE ? F("PASS: within datasheet +/-0.5 C")
                                                : F("OUT OF SPEC: error larger than +/-0.5 C"));
  if (sd > 0.2) Serial.println(F("WARNING: noisy readings (sd > 0.2 C) - temperature not settled or wiring noise"));

  if (havePoint1 && fabs(captureRef - point1Ref) >= 5.0) {
    float gain = (captureRef - point1Ref) / (mean - point1Meas);
    float off2 = captureRef - gain * mean;
    Serial.println(F("---- Two-point correction ----"));
    Serial.print(F("corrected = ")); Serial.print(gain, 4);
    Serial.print(F(" * reading + ")); Serial.println(off2, 3);
  }
  point1Ref = captureRef; point1Meas = mean; havePoint1 = true;
  Serial.println(F("========================"));
}

void handleCommand(char *cmd) {
  while (*cmd == ' ') cmd++;
  if (*cmd == 'r') resetStats();
  else if (*cmd == 'i') printSensorInfo();
  else if (*cmd == 'c') {
    char *num = cmd + 1;
    while (*num == ' ') num++;
    if (*num == '\0') { Serial.println(F("Usage: c <reference C>, e.g. c 0 or c 26.4")); return; }
    startCapture(atof(num));
  } else if (*cmd) {
    Serial.println(F("Unknown command. Use: c <ref>, r, i"));
  }
}

void readCommands() {
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch == '\n' || ch == '\r') {
      cmdBuf[cmdLen] = '\0';
      if (cmdLen) handleCommand(cmdBuf);
      cmdLen = 0;
    } else if (cmdLen < sizeof(cmdBuf) - 1) {
      cmdBuf[cmdLen++] = ch;
    }
  }
}

void lcdShow(const char *l1, const char *l2) {
  if (!lcdPresent) return;
  char buf[17];
  snprintf(buf, sizeof(buf), "%-16s", l1); lcd.setCursor(0, 0); lcd.print(buf);
  snprintf(buf, sizeof(buf), "%-16s", l2); lcd.setCursor(0, 1); lcd.print(buf);
}

void setup() {
  faucet.write(SERVO_CLOSED_ANGLE);   // faucet closed before anything else
  faucet.attach(PIN_SERVO);
  Serial.begin(9600);
  Serial.println(F("DS18B20 CALIBRATION TEST - faucet commanded CLOSED"));

  Wire.begin();
  Wire.setWireTimeout(25000, true);
  Wire.beginTransmission(LCD_ADDRESS);
  lcdPresent = (Wire.endTransmission() == 0);
  if (lcdPresent) { lcd.init(); lcd.backlight(); }
  lcdShow("DS18B20 TEST", "starting...");

  printSensorInfo();
}

void loop() {
  readCommands();
  static unsigned long last = 0;
  if (millis() - last < 1000) return;
  last = millis();

  if (!haveAddr) {                       // keep retrying so a reconnect is noticed
    lcdShow("DS18B20 TEST", "NO SENSOR");
    printSensorInfo();
    return;
  }

  sensor.requestTemperaturesByAddress(addr);
  uint8_t sp[9];                         // scratchpad: byte 0 = temp LSB, byte 1 = temp MSB
  char l1[17], l2[17], tbuf[8];

  if (!sensor.isConnected(addr, sp)) {   // also fails on a scratchpad CRC error
    // Distinguish "gone" from "answered with bad CRC"
    bool present = oneWire.reset();
    if (present) nCrcFail++; else nDisconnected++;
    Serial.print(F("READ ERROR: "));
    Serial.print(present ? F("CRC fail (noise / loose wire)") : F("sensor not responding (-127)"));
    Serial.print(F("  disconnects=")); Serial.print(nDisconnected);
    Serial.print(F(" crcFails=")); Serial.println(nCrcFail);
    lcdShow("TEMP READ ERROR", "check wiring");
    return;
  }

  int16_t raw = (int16_t)(((uint16_t)sp[1] << 8) | sp[0]);
  float t = raw / 16.0;
  bool is85 = (raw == 0x0550);            // 85.0 C power-on reset value
  if (is85) nPowerOn85++;

  nOk++;
  if (t < tMin) tMin = t;
  if (t > tMax) tMax = t;
  double d = t - tMean; tMean += d / nOk; tM2 += d * (t - tMean);
  float sd = nOk > 1 ? sqrt(tM2 / (nOk - 1)) : 0;

  Serial.print(F("n=")); Serial.print(nOk);
  Serial.print(F("  T=")); Serial.print(t, 4); Serial.print(F("C"));
  Serial.print(F("  raw=0x")); Serial.print((uint16_t)raw, HEX);
  Serial.print(F("  min=")); Serial.print(tMin, 2);
  Serial.print(F(" max=")); Serial.print(tMax, 2);
  Serial.print(F(" mean=")); Serial.print(tMean, 3);
  Serial.print(F(" sd=")); Serial.print(sd, 3);
  Serial.print(F("  errors=")); Serial.print(nDisconnected + nCrcFail);
  Serial.print(F("  85C=")); Serial.print(nPowerOn85);
  Serial.print(t >= TEMP_THRESHOLD ? F("  [HOT >=33]") : F("  [not hot]"));
  if (is85) Serial.print(F("  <-- 85.0C power-on value, NOT a real reading"));
  Serial.println();

  dtostrf(t, 6, 2, tbuf);
  snprintf(l1, sizeof(l1), "T:%sC %s", tbuf, t >= TEMP_THRESHOLD ? "HOT" : "");
  snprintf(l2, sizeof(l2), "err:%lu n:%lu", nDisconnected + nCrcFail, nOk);
  lcdShow(l1, l2);

  if (capturing) {
    captureSum += t; captureSumSq += (double)t * t;
    if (++captureN >= CAPTURE_COUNT) finishCapture();
  }
}
