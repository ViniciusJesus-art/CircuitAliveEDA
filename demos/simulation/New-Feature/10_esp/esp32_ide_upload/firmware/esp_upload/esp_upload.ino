// SPDX-License-Identifier: MIT
#include <Arduino.h>
void setup() { pinMode(2, OUTPUT); Serial.begin(115200); }
void loop() {
  digitalWrite(2, HIGH); Serial.println("CA_ESP_IDE_READY"); delay(250);
  digitalWrite(2, LOW); delay(250);
  while (Serial.available()) Serial.write(Serial.read());
}
