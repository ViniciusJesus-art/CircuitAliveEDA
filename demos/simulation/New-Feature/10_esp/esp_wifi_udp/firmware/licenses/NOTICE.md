# Firmware dependency notices

The demo application (`src/main.cpp`) and rebuild scripts are original CircuitAlive
code under GPL-3.0-or-later. The copied `network_profile.py` utility is from
digitake/esp8266-emulator (MIT), revision c4c840d59b6081c01cab56c6079fc089243c294d,
with CircuitAlive changes; see `ESP8266-PROFILE-MIT.txt`. The compiled CAESP images also contain unmodified
Arduino framework and SDK components with their own licenses.

- ESP8266 Arduino core 3.1.2, packaged by PlatformIO espressif8266 4.2.1:
  https://github.com/esp8266/Arduino/tree/3.1.2
  Arduino core: LGPL-2.1-or-later (`ARDUINO-LGPL-2.1.txt`).
  SDK libraries: Espressif SDK license (`ESP8266-SDK.txt`).
  Eboot: `ESP8266-EBOOT.txt`. LwIP, Newlib and other upstream components
  retain the copyright and license notices in that source tree.
- ESP32 Arduino core 2.0.17, packaged by PlatformIO espressif32 6.12.0:
  https://github.com/espressif/arduino-esp32/tree/2.0.17
  Arduino core: LGPL-2.1-or-later (`ARDUINO-LGPL-2.1.txt`).
  ESP-IDF 4.4.7: https://github.com/espressif/esp-idf/tree/v4.4.7
  Espressif components: Apache-2.0 (`ESP-IDF-APACHE-2.0.txt`), except components
  carrying a different license in their respective sources, such as LwIP,
  FreeRTOS and Newlib. Bluetooth/BLE is not used by these demos.

`platformio.ini` pins the platforms and `build.py` recompiles the complete
application against their toolchains and frameworks without changing the SDK.
The recipe supports replacing and rebuilding the framework packages as well.
The supplied ESP images target only their corresponding Espressif devices and
CircuitAlive's experimental models of those devices. These notices do not
change or replace any upstream license.
