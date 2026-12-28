# Firmware ESP / ESP firmware

Os CAESPs já estão prontos. Não compile para abrir ou simular o exemplo.
Precompiled CAESPs are included. Opening or simulating never builds firmware.

Para editar e gravar sem conversor, habilite a conexão IDE no modelo e use o Arduino IDE/PlatformIO com a porta CircuitAlive. Veja os exemplos esp8266_ide_upload e esp32_ide_upload.

Regeração opcional do pacote legado CAESP / Optional legacy CAESP rebuild (requires Python and PlatformIO):

```sh
python3 build.py
# python3 build.py --env esp8266blink
```

`--pio /caminho/para/pio` seleciona o executável. No Windows use `python` e o caminho para `pio.exe`. O primeiro build pode baixar pacotes. `src/main.cpp` é o programa completo; `platformio.ini` fixa as versões das plataformas. O build substitui somente os CAESPs deste exemplo.

Toolchains: ESP8266 Arduino 3.1.2 (espressif8266 4.2.1); ESP32 Arduino 2.0.17 / ESP-IDF 4.4.7 (espressif32 6.12.0). Flash: 4 MiB. O preparador mantém os bytes do firmware e confere SHA-256; o ESP8266 de rede também exige o ELF correspondente. Veja `licenses/NOTICE.md` para licenças e origem das dependências.
