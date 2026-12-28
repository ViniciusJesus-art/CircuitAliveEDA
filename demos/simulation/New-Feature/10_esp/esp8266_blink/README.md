# WEMOS D1 mini: blink simples / WEMOS D1 mini: simple blink

Firmware ESP8266 pisca D4 / GPIO2 a cada 250 ms, sem Wi-Fi ou Host Bridge.

Abra `esp8266_blink.kicad_pro`, abra o esquemático e pressione Play. Os arquivos necessários estão nesta pasta; firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada. O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.

Este exemplo não usa a Host Bridge e não pede autorização de conexão externa.

D1 acende por 250 ms e apaga por 250 ms. LED ativo em LOW, ligado ao 3V3 por R1. U1 usa o mesmo núcleo ESP8266 do ESP-12F, com a pinagem WEMOS D1 mini. Alimente 3V3 (pino 8) e GND (pino 10). O regulador de 5 V e a ponte USB da placa não estão modelados; o pino 5V não alimenta o MCU neste perfil. Aguarde o boot; Stop/Play reinicia o firmware. O fonte está em firmware/src/main.cpp (CA_ESP_BLINK).

D1 is active LOW, 250 ms on / 250 ms off. Supply 3.3 V at pin 8 and ground at pin 10. The 5 V regulator and onboard USB bridge are not modeled. Wait for boot, then inspect D1 or GPIO2 on the scope.

## English

ESP8266 firmware blinks D4 / GPIO2 every 250 ms without Wi-Fi or Host Bridge.

Open `esp8266_blink.kicad_pro`, open the schematic and press Play. All required firmware and memory images are included and use relative paths. No compiler or download is needed. Examples open directly. Use Save as to keep a separate working version.

This example does not use Host Bridge and requires no external connection authorization.

