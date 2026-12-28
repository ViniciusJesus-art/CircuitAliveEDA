# Exemplos CircuitAliveEDA / CircuitAliveEDA examples

Abra pelo menu **Arquivo → Exemplos New Feature** no gerenciador ou editor, ou abra o `.kicad_pro` de cada pasta normalmente. O menu abre o original diretamente e nunca inicia Play, scripts ou conexões automaticamente. Cada projeto inclui instruções, símbolos embutidos e seus dados/firmwares relativos. Os exemplos esp8266_ide_upload e esp32_ide_upload começam vazios: compile e grave pela IDE habitual, como em uma placa física.

Use Save as / Salvar como para manter uma versão separada. Exemplos que usam Host Bridge pedem autorização somente em Play. Os exemplos de rede usam 127.0.0.1 e devem ser executados um de cada vez na porta 7777. O terminal TCP usa 7778; Ethernet lwIP usa 8080, ESP32 HTTP usa 8081 e USB/IP usa 3240. A categoria ESP executa firmware Xtensa nos ESP8266/ESP32; o exemplo Wi-Fi AT da categoria Host é uma abstração de protocolo. USB CDC tem exemplos funcionais por USB/IP; o diagnóstico separado usa firmware sem USB.

Open **File → Examples New Feature**, or open any project directly. The menu never starts simulation, scripts or host connections. Read each project README for controls, expected results and limitations. The original opens directly.

## Coleção / Collection

- [LED e resistor](01_basico/led_resistor/README.md) / LED and resistor
- [RC, chave e LED](01_basico/rc_chave_led/README.md) / RC, switch and LED
- [Medições de tensão, corrente e potência](01_basico/medicoes/README.md) / Voltage, current and power probes
- [Osciloscópio RC](02_analogico/osciloscopio_rc/README.md) / RC oscilloscope
- [Retificador e capacitor](02_analogico/retificador/README.md) / Rectifier and capacitor
- [NE555 astável](02_analogico/ne555/README.md) / NE555 astable
- [Reguladores lineares](02_analogico/reguladores/README.md) / Linear regulators
- [Portas lógicas 74HC00](03_digital/portas_nand/README.md) / 74HC00 logic gates
- [Pipeline NE555 e 74HC74](03_digital/pipeline/README.md) / NE555 and 74HC74 pipeline
- [Imagens de EPROM e SRAM](04_memoria/eprom_sram/README.md) / EPROM and SRAM images
- [Enlace IR, display e áudio](05_infravermelho/ir_audio/README.md) / IR link, display and audio
- [ATmega328P: ADC e LED](06_atmega/uno_adc/README.md) / ATmega328P ADC and LED
- [Arduino IDE: upload e Monitor Serial](06_atmega/arduino_ide/README.md) / Arduino IDE upload and Serial Monitor
- [Arduino Uno e display 16×2](06_atmega/Uno_Display_16x2/README.md) / Arduino Uno and 16x2 LCD
- [WEMOS D1 mini: blink simples](10_esp/esp8266_blink/README.md) / WEMOS D1 mini: simple blink
- [ESP8266: SPI, I²C e UART](10_esp/esp8266_io/README.md) / ESP8266: SPI, I2C and UART
- [ESP32: SPI, I²C e UART](10_esp/esp32_io/README.md) / ESP32: SPI, I2C and UART
- [ESP8266 + ESP32: Wi-Fi UDP local](10_esp/esp_wifi_udp/README.md) / ESP8266 + ESP32: local Wi-Fi UDP
- [ESP32: Wi-Fi HTTP pela Host Bridge](10_esp/esp32_wifi_http/README.md) / ESP32: Wi-Fi HTTP through Host Bridge
- [STM32F103: GPIO e interrupções](07_stm32/stm32f103_gpio/README.md) / STM32F103 GPIO and interrupts
- [STM32F427: GPIO e interrupções](07_stm32/stm32f427_gpio/README.md) / STM32F427 GPIO and interrupts
- [STM32F427: saída DAC](07_stm32/stm32f427_dac/README.md) / STM32F427 DAC output
- [Teste avançado: Terminal UART STM32 (TCP)](08_host_interfaces/terminal_tcp/README.md) / Advanced test: STM32 UART terminal (TCP)
- [Teste avançado: Terminal UART STM32 (PTY Linux)](08_host_interfaces/terminal_pty/README.md) / Advanced test: STM32 UART terminal (Linux PTY)
- [Teste avançado: STM32: HTTP pela ponte UART](08_host_interfaces/stm32_http/README.md) / Advanced test: STM32 HTTP over UART bridge
- [Teste avançado: Wi-Fi AT virtual: servidor HTTP STM32](08_host_interfaces/wifi_at_http/README.md) / Advanced test: Virtual Wi-Fi AT: STM32 HTTP server
- [STM32F103: USB CDC com conector Micro-B](08_host_interfaces/stm32f103_usb_cdc/README.md) / STM32F103: USB CDC with Micro-B connector
- [STM32F427: USB CDC com conector Micro-B](08_host_interfaces/stm32f427_usb_cdc/README.md) / STM32F427: USB CDC with Micro-B connector
- [STM32F427: Ethernet lwIP HTTP / UDP](08_host_interfaces/stm32f427_ethernet_http/README.md) / STM32F427: Ethernet lwIP HTTP / UDP
- [Diagnóstico USB: firmware sem pilha USB](08_host_interfaces/usb_diagnostico/README.md) / USB diagnostic: firmware without a USB stack
- [Dois STM32: UART, SPI, ADC/DMA e PWM](09_sistemas/stm32_duplo/README.md) / Two STM32s: UART, SPI, ADC/DMA and PWM

- [ESP8266: upload pelo Arduino / PlatformIO](10_esp/esp8266_ide_upload/README.md) / ESP8266: standard IDE upload

- [ESP32: upload pelo Arduino / PlatformIO](10_esp/esp32_ide_upload/README.md) / ESP32: standard IDE upload

Regeneração para desenvolvedores / Developer regeneration: `python3 tools/circuitalive/examples/generate.py`. Símbolos KiCad: CC BY-SA 4.0 com exceção para projetos. Código e exemplos originais: GPL-3.0-or-later. Firmwares HAL preservam avisos ST (BSD) e CMSIS (Apache-2.0) dentro de firmware/.
