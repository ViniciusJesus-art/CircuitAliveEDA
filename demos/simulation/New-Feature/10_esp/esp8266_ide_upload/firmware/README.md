# Upload padrão ESP / Standard ESP upload

Arduino IDE: abra `esp_upload/esp_upload.ino`, escolha a placa oficial LOLIN(WEMOS) D1 mini (ESP8266 core 3.1.2), a porta CircuitAlive de U1 e clique Upload. Configure a integração no diálogo do modelo e reinicie a IDE após instalar o pacote oficial. Mantenha Play durante upload e Monitor Serial (115200).

PlatformIO / VS Code: abra esta pasta como projeto. Copie a URL `rfc2217://127.0.0.1:PORT` do painel Host para `upload_port` e `monitor_port` no `platformio.ini`. Use Upload e Monitor normalmente.

D1 pisca em GPIO2. O monitor mostra `CA_ESP_IDE_READY` e ecoa caracteres recebidos. O `.bin` padrão é gravado e persistido pelo CA, sem executar scripts específicos. A porta RFC2217 é virtual; não cria um dispositivo USB ou COM físico. Windows contemplado no código, sem teste nesta sessão.
