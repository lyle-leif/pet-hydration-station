// Diagnostic only. Does not run the dispenser state machine or update the LCD.
// Serial commands at 9600 baud: d=dry, p=partly immersed, f=full mark.
// Each command captures 20 cycles; x cancels a capture.
#include <Arduino.h>
#include <Servo.h>

namespace {
const uint8_t POWER_PIN = 8;
const uint8_t SIGNAL_PIN = A3;
const uint8_t SERVO_PIN = 7;
const uint8_t CLOSED_ANGLE = 0; // Match main.cpp's installed faucet calibration.
const uint8_t CAPTURE_COUNT = 20;
const uint8_t TIMING_COUNT = 3;
const unsigned long SETTLE_MS[TIMING_COUNT] = {10, 50, 100};
Servo faucet;
int readings[TIMING_COUNT][CAPTURE_COUNT];
uint8_t captured = 0;
char condition = 0;
unsigned long lastCycleMs = 0;

void sortValues(int *values, uint8_t count) {
  for (uint8_t i = 1; i < count; ++i) {
    int value = values[i];
    uint8_t j = i;
    while (j > 0 && values[j - 1] > value) {
      values[j] = values[j - 1];
      --j;
    }
    values[j] = value;
  }
}

int medianSample() {
  analogRead(SIGNAL_PIN); // Discard first ADC conversion.
  int samples[5];
  for (uint8_t i = 0; i < 5; ++i) samples[i] = analogRead(SIGNAL_PIN);
  sortValues(samples, 5);
  return samples[2];
}

void summarize() {
  Serial.print(F("SUMMARY condition=")); Serial.println(condition);
  for (uint8_t t = 0; t < TIMING_COUNT; ++t) {
    sortValues(readings[t], CAPTURE_COUNT);
    Serial.print(F("settle_ms=")); Serial.print(SETTLE_MS[t]);
    Serial.print(F(" min=")); Serial.print(readings[t][0]);
    Serial.print(F(" median="));
    Serial.print((readings[t][9] + readings[t][10]) / 2);
    Serial.print(F(" max=")); Serial.println(readings[t][19]);
  }
  Serial.println(F("Capture complete. Send d, p, or f for another condition."));
  condition = 0;
}
} // namespace

void setup() {
  faucet.write(CLOSED_ANGLE);
  faucet.attach(SERVO_PIN);
  pinMode(POWER_PIN, OUTPUT);
  digitalWrite(POWER_PIN, LOW);
  pinMode(SIGNAL_PIN, INPUT); // No internal pull-up on the analog signal.
  Serial.begin(9600);
  Serial.println(F("WATER SENSOR DIAGNOSTIC - faucet commanded CLOSED"));
  Serial.println(F("LCD is not updated. Use Serial Monitor at 9600 baud."));
  Serial.println(F("Prepare condition, then send d=dry, p=partial, f=full; x=cancel."));
}

void loop() {
  while (Serial.available()) {
    char command = Serial.read();
    if (command == 'x') {
      condition = 0;
      Serial.println(F("Capture cancelled."));
    } else if (command == 'd' || command == 'p' || command == 'f') {
      condition = command;
      captured = 0;
      lastCycleMs = millis();
      Serial.print(F("Starting 20 readings for condition=")); Serial.println(condition);
    }
  }
  if (!condition || millis() - lastCycleMs < 1000UL) return;
  lastCycleMs = millis();
  int values[TIMING_COUNT];
  digitalWrite(POWER_PIN, HIGH);
  const unsigned long poweredAt = millis();
  for (uint8_t t = 0; t < TIMING_COUNT; ++t) {
    // All delays are relative to the same power-on edge, not cumulative.
    while (millis() - poweredAt < SETTLE_MS[t]) delay(1);
    values[t] = medianSample();
    readings[t][captured] = values[t];
  }
  digitalWrite(POWER_PIN, LOW);
  Serial.print(F("condition=")); Serial.print(condition);
  Serial.print(F(" sample=")); Serial.print(captured + 1);
  for (uint8_t t = 0; t < TIMING_COUNT; ++t) {
    Serial.print(F(" raw")); Serial.print(SETTLE_MS[t]);
    Serial.print('='); Serial.print(values[t]);
  }
  Serial.println();
  if (++captured == CAPTURE_COUNT) summarize();
}
