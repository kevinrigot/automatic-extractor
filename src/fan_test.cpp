// Fan wiring test app (env: fan_test).
// Drives the test pin HIGH forever. Pressing the test switch closes the path
// to R1 -> Q2 base -> fan ON. Release it -> R2 pulls the base down -> fan OFF.
//
// Build/flash: pio run -e fan_test -t upload

#include <Arduino.h>
#include <ESP8266WiFi.h>

constexpr uint8_t PIN_TEST = D1;  // GPIO4

void setup() {
  WiFi.persistent(false);
  WiFi.mode(WIFI_OFF);
  WiFi.forceSleepBegin();

  pinMode(PIN_TEST, OUTPUT);
  digitalWrite(PIN_TEST, HIGH);

  Serial.begin(115200);
  Serial.println();
  Serial.println("Fan test: D1 HIGH. Press the switch to run the fan.");
}

void loop() {
  delay(1000);
}
