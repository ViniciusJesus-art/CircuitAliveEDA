# Original ESP regression firmware

`gpio.c` is CircuitAlive's own bare-metal Xtensa program, GPL-3.0-or-later.
The two BIN files contain only this program and its flash-image headers.
They do not bundle Arduino, ESP-IDF or Espressif ROM/SDK code.
`esp8266-gpio.caesp` wraps the same original image and its integrity metadata.

Rebuild with Xtensa GCC (LX106 for ESP8266 and LX6 for classic ESP32):

```sh
python3 qa/data/simulation/esp/build.py \
  --esp8266-cc /path/to/xtensa-lx106-elf-gcc \
  --esp32-cc /path/to/xtensa-esp32-elf-gcc
```

The code drives GPIO2 high, writes a RAM marker, then sleeps in `WAITI`.
ESP32 starts via its external ROM and a minimal image at offset 0x1000.
These fixtures exercise original CPU instructions, electrical drive, instance
isolation and EN reset. They are also used for the explicitly opt-in steady
state throughput measurement; they do not represent a busy application.

The network tests accept a user-built CAESP bundle. A small Arduino test may
connect to the open AP `PICSimLabWifi`, obtain an address, set GPIO4 high and
serve `HTTP/1.0 200 OK` with body `CircuitAlive ESP OK\n` on port 80. Build the
ESP8266 version with Arduino 3.1.2 and the ESP32 version with Arduino 2.0.17.
The PlatformIO environments in `network/` also build a request/reply UDP pair
and electrical SPI loopback / missing I²C peer / UART tests for both chips.
See [ESP_SIMULATION.md](../../../../docs/circuitalive/ESP_SIMULATION.md).
