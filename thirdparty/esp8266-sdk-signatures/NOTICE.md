# ESP8266 SDK identification data

`eeschema/sim/esp_8266_signatures.inc` contains function names, lengths and
hashes of normalized Xtensa instructions for the Arduino ESP8266 3.1.2/lwIP2
SDK adapter. It contains no executable SDK or Arduino function bodies.

The relocatable fingerprints identify the supported routines in ordinary BIN
uploads. Full fingerprints and the SDK object layout must agree. Missing or
ambiguous matches receive no hooks. Other SDK versions are not inferred.

The developer regeneration recipe is
`tools/circuitalive/generate_esp8266_signatures.py --elf firmware.elf ...`.
Reference ELFs come from the pinned PlatformIO recipes of `esp_wifi_udp`,
`esp8266_io` and `esp8266_blink` under `demos/simulation/New-Feature/10_esp`.
The corresponding SDK/toolchain licenses are preserved with those examples.
Users never need this recipe, an ELF, or a proprietary firmware container to
upload through the standard serial flasher.
