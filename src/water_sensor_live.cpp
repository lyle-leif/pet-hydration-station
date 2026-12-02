// Live water sensor diagnostic. Faucet is commanded CLOSED; LCD is not used.
// Prints twice per second at 9600 baud:
//   off    = A3 with sensor power (D8) LOW          -> should be ~0
//   pullup = A3 with D8 LOW and internal pull-up ON -> ~1023 = nothing drives S
//                                                       (S wire loose OR sensor off)
//   on10   = median of 5 reads, 10 ms after D8 HIGH -> the real level reading
//   on200  = median of 5 reads, 200 ms after D8 HIGH-> checks if it keeps drifting
#include <Arduino.h>
#include <Servo.h>

const uint8_t POWER_PIN = 8;
const uint8_t SIGNAL_PIN = A3;
const uint8_t SERVO_PIN = 7;
Servo faucet;

int median5() {
  analogRead(SIGNAL_PIN);
  int s[5];
  for (uint8_t i = 0; i < 5; i++) s[i] = analogRead(SIGNAL_PIN);
  for (uint8_t i = 1; i < 5; i++) {
    int v = s[i]; uint8_t j = i;
    while (j > 0 && s[j - 1] > v) { s[j] = s[j - 1]; j--; }
    s[j] = v;
  }
  return s[2];
}

void setup() {
  faucet.write(0);
  faucet.attach(SERVO_PIN);
  pinMode(POWER_PIN, OUTPUT);
  digitalWrite(POWER_PIN, LOW);
  pinMode(SIGNAL_PIN, INPUT);
  Serial.begin(9600);
  Serial.println(F("LIVE WATER SENSOR TEST - faucet CLOSED"));
}

void loop() {
  digitalWrite(POWER_PIN, LOW);
  delay(50);
  int off = median5();

  pinMode(SIGNAL_PIN, INPUT_PULLUP);
  delay(5);
  int pullup = median5();
  pinMode(SIGNAL_PIN, INPUT);

  digitalWrite(POWER_PIN, HIGH);
  delay(10);
  int on10 = median5();
  delay(190);
  int on200 = median5();
  digitalWrite(POWER_PIN, LOW);

  Serial.print(F("t=")); Serial.print(millis() / 1000);
  Serial.print(F(" off=")); Serial.print(off);
  Serial.print(F(" pullup=")); Serial.print(pullup);
  Serial.print(F(" on10=")); Serial.print(on10);
  Serial.print(F(" on200=")); Serial.println(on200);
  delay(250);
}
