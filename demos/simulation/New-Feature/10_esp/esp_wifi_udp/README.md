# ESP8266 + ESP32: Wi-Fi UDP local / ESP8266 + ESP32: local Wi-Fi UDP

Dois firmwares trocam pacotes UDP na rede virtual local, sem conexões externas.

Abra `esp_wifi_udp.kicad_pro`, abra o esquemático e pressione Play. Os arquivos necessários estão nesta pasta; firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada. O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.

Este exemplo não usa a Host Bridge e não pede autorização de conexão externa.

U1 (ESP-12F) recebe DHCP 10.0.2.15 e responde `CA_ACK` a `CA_PEER` na porta UDP 4200. U2 (ESP32) recebe 10.0.2.16 e envia a mensagem a cada 100 ms simulados. Para repetir a carga de 100 pacotes/s, compile com -DCA_ESP_PEER_INTERVAL_MS=10. D1/D3 (GPIO4) indicam associação/DHCP; D2/D4 (GPIO2) acendem após a troca. Aguarde alguns segundos simulados para concluir o boot. Ambos usam network_group=ESP-demo e SSID aberto PICSimLabWifi. Não exige Wi-Fi físico, Internet, libslirp ou autorização Host. Pode selecionar velocidade acima de 1×; a velocidade efetiva depende do boot, firmware e computador.

U1 at 10.0.2.15 replies CA_ACK to U2 CA_PEER packets on UDP 4200. GPIO4 LEDs show DHCP readiness; GPIO2 LEDs show successful exchange. Wait for boot on both chips. No host sockets or external connection permissions are used. Cobertura ESP experimental / experimental ESP coverage.

## English

Two original firmwares exchange UDP packets on the local virtual network without host sockets.

Open `esp_wifi_udp.kicad_pro`, open the schematic and press Play. All required firmware and memory images are included and use relative paths. No compiler or download is needed. Examples open directly. Use Save as to keep a separate working version.

This example does not use Host Bridge and requires no external connection authorization.

