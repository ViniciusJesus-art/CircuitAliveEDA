# ESP32: Wi-Fi HTTP pela Host Bridge / ESP32: Wi-Fi HTTP through Host Bridge

Firmware ESP32 atende HTTP com sua pilha TCP/IP e Wi-Fi virtual; NAT encaminha localhost.

Abra `esp32_wifi_http.kicad_pro`, abra o esquemático e pressione Play. Os arquivos necessários estão nesta pasta; firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada. O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.

Play pede autorização antes de abrir recursos externos. Negar cancela a simulação. Os destinos padrão são locais; Pause mantém conexões e Stop fecha e revoga a permissão.

Play → autorize TCP 127.0.0.1:8081 → 10.0.2.15:80. Aguarde D1 (GPIO4, DHCP pronto), então abra `http://127.0.0.1:8081/`. A resposta é `CircuitAlive ESP OK`; D2 (GPIO2) acende após a requisição. A Host Bridge fica em 1× por padrão, mas o boot pode executar abaixo de tempo real. Em clientes use timeout longo, por exemplo `curl --max-time 120 http://127.0.0.1:8081/`. HST1 aponta para U1 e requer libslirp >=4.9 e <5 (Linux: libslirp.so.0; Windows: libslirp-0.dll). Não requer driver, TAP ou controle do Wi-Fi físico. Saída para Internet está bloqueada. Windows foi considerado no código, mas não testado. Stop fecha a porta.

Authorize localhost TCP 8081 to guest 10.0.2.15:80, wait for D1, then open the URL. D2 lights after a successful request. Requires libslirp >=4.9 and <5; Windows has not been tested. Cobertura ESP experimental / experimental ESP coverage.

## English

ESP32 firmware serves HTTP using its TCP/IP stack and virtual Wi-Fi; localhost is forwarded by NAT.

Open `esp32_wifi_http.kicad_pro`, open the schematic and press Play. All required firmware and memory images are included and use relative paths. No compiler or download is needed. Examples open directly. Use Save as to keep a separate working version.

Play requests authorization before opening external resources. Deny cancels the simulation. Defaults use localhost; Pause retains connections, Stop closes them and revokes access.

