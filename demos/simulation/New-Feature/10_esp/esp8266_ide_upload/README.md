# ESP8266: upload pelo Arduino / PlatformIO / ESP8266: upload from Arduino / PlatformIO

Placa virtual vazia recebe upload padrão e Monitor Serial; não exige conversor de firmware.

Abra `esp8266_ide_upload.kicad_pro`, abra o esquemático e pressione Play. Esta placa começa vazia: compile e grave pela IDE como em uma placa física; o fonte está em firmware/. O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.

Play pede autorização antes de abrir recursos externos. Negar cancela a simulação. Os destinos padrão são locais; Pause desconecta o cliente serial e mantém a porta e Stop fecha e revoga a permissão.

Abra firmware/esp_upload/esp_upload.ino no Arduino IDE. Instale o pacote oficial ESP8266 3.1.2 e selecione LOLIN(WEMOS) D1 mini. No CA, use Simulation model → Set up Arduino IDE, depois Play e autorize a porta serial virtual. Reinicie a IDE após a configuração e selecione a porta CircuitAlive correspondente a U1. Clique Upload normalmente; D1 pisca e o Monitor Serial (115200) mostra CA_ESP_IDE_READY. O firmware fica salvo em firmware/circuitalive por componente. Não há firmware inicial. PlatformIO: abra firmware e configure upload_port/monitor_port com a URL rfc2217 exibida no painel Host. A simulação deve continuar rodando durante upload/monitor. Host em 1× por padrão.

Start simulation, authorize its virtual serial port, select your official board and CircuitAlive port, then Upload. No custom build script or firmware container is required. See firmware/README.md.

## English

Blank virtual board accepts normal esptool uploads and Serial Monitor; no custom image converter.

Open `esp8266_ide_upload.kicad_pro`, open the schematic and press Play. This virtual board starts blank. Compile and upload its firmware using your normal IDE. Examples open directly. Use Save as to keep a separate working version.

Play requests authorization before opening external resources. Deny cancels the simulation. Defaults use localhost; Pause disconnects the serial client and retains the port, Stop closes them and revokes access.

