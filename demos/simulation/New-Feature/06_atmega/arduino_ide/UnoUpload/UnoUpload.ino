// SPDX-License-Identifier: GPL-3.0-or-later
// Upload normally to CircuitAlive Uno R3 (simulation). Serial Monitor: 9600 baud.
void setup() { pinMode(LED_BUILTIN, OUTPUT); digitalWrite(LED_BUILTIN, LOW); Serial.begin(9600); }
void loop() { if (Serial.available()) { const char c = Serial.read(); Serial.write(c);
  if (c == '1') digitalWrite(LED_BUILTIN, HIGH); if (c == '0') digitalWrite(LED_BUILTIN, LOW); } }
