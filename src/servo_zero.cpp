/*
 * SERVO ZERO - drive the faucet servo to 0 deg and hold it there.
 * Use this to re-seat the servo horn / faucet at the CLOSED position.
 * Nothing else runs (no sensors, no LCD).
 *
 * Wiring: orange -> D7, red -> 5V, brown -> GND
 * Upload with:  pio run -e servo_zero -t upload
 */

#include <Arduino.h>
#include <Servo.h>

const uint8_t PIN_SERVO = 7;
const int ZERO_ANGLE = 0;

Servo zeroServo;

void setup() {
  Serial.begin(9600);
  zeroServo.write(ZERO_ANGLE);   // set angle before attach so the first pulse is 0 deg
  zeroServo.attach(PIN_SERVO);
  Serial.println(F("=== SERVO ZERO: holding 0 deg (closed) ==="));
}

void loop() {
  zeroServo.write(ZERO_ANGLE);   // keep commanding 0 deg
  delay(1000);
}
