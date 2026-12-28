# ESP8266: SPI, I²C e UART / ESP8266: SPI, I2C and UART

Firmware Arduino verifica loopback SPI elétrico, NACK I²C e saída UART.

Abra `esp8266_io.kicad_pro`, abra o esquemático e pressione Play. Os arquivos necessários estão nesta pasta; firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada. O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.

Este exemplo não usa a Host Bridge e não pede autorização de conexão externa.

D1 acende quando SPI recebe 0xA5 e o endereço I²C 0x48 responde NACK. Não há escravo I²C neste circuito: o NACK é esperado. MOSI e MISO estão interligados. SCK=14, MOSI=13, MISO=12, CS=15; SDA=4, SCL=5. UART TX=GPIO1 em 115200/8N1 envia `CA_IO_OK`; use o probe TX no osciloscópio. RX=GPIO3 possui pull-up. Aguarde o boot; Stop/Play reinicia o teste.

D1 lights after SPI receives 0xA5 and absent I2C address 0x48 returns NACK. MOSI and MISO are wired together. TX=GPIO1, 115200/8N1, sends `CA_IO_OK`. Wait for boot; Stop/Play repeats the test. Cobertura ESP experimental / experimental ESP coverage.

## English

Original Arduino firmware checks electrical SPI loopback, I2C NACK and UART output.

Open `esp8266_io.kicad_pro`, open the schematic and press Play. All required firmware and memory images are included and use relative paths. No compiler or download is needed. Examples open directly. Use Save as to keep a separate working version.

This example does not use Host Bridge and requires no external connection authorization.

