/*
 * ================================================================
 *  SERVO TEST - can the servo open the faucet?
 * ================================================================
 *  Repeats forever:
 *    OPEN  (180 deg) -> wait 6 s -> CLOSE (0 deg) -> wait 6 s -> ...
 *  Nothing else runs (no sensors, no LCD).
 *
 *  Wiring: orange -> D7, red -> 5V, brown -> GND
 *
 *  Upload with:  pio run -e servo_test -t upload
 */

#include <Arduino.h>
#include <Servo.h>

const uint8_t PIN_SERVO    = 7;
const int     CLOSED_ANGLE = 0;     // faucet closed
const int     OPEN_ANGLE   = 180;   // faucet open
const unsigned long WAIT_MS = 6000; // time between moves (6 seconds)

Servo testServo;
int cycle = 0;

void setup() {
  Serial.begin(9600);
  Serial.println(F("=== SERVO TEST: open/close every 6 s ==="));

  // Start closed
  testServo.write(CLOSED_ANGLE);
  testServo.attach(PIN_SERVO);
  Serial.println(F("Servo at 0 deg (closed)."));
  delay(WAIT_MS);
}

void loop() {
  cycle++;

  // OPEN: rotate to 180 deg (full speed) and hold for 6 s
  Serial.print(F("Cycle "));
  Serial.print(cycle);
  Serial.println(F(": OPEN  -> 180 deg"));
  testServo.write(OPEN_ANGLE);
  delay(WAIT_MS);

  // CLOSE: rotate back to 0 deg (full speed) and hold for 6 s
  Serial.print(F("Cycle "));
  Serial.print(cycle);
  Serial.println(F(": CLOSE -> 0 deg"));
  testServo.write(CLOSED_ANGLE);
  delay(WAIT_MS);
}
