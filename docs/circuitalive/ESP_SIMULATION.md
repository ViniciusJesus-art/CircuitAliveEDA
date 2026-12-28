# ESP8266 e ESP32 no CircuitAlive

O CircuitAlive executa instruções Xtensa de firmware compilado nos modelos
ESP8266EX, ESP-01, ESP-12E, ESP-12F, WEMOS D1 mini e ESP32-WROOM-32 clássico. Eles usam o mesmo
coordenador de tempo, alimentação, pinos elétricos e Host Bridge dos STM32 e AVR.
A integração é experimental: executar aplicações Arduino e tráfego TCP/IP não
significa reproduzir todos os periféricos, SDKs ou modos do silício.

## Modelos e firmware

| Símbolo KiCad | Modelo | CPU | Flash padrão |
|---|---|---|---|
| `MCU_Espressif:ESP8266EX` | `mcu_esp8266ex` | LX106, 80/160 MHz | 4 MiB |
| `RF_Module:ESP-01` | `module_esp01` | LX106, 80/160 MHz | 1 MiB |
| `RF_Module:ESP-12E` | `module_esp12e` | LX106, 80/160 MHz | 4 MiB |
| `RF_Module:ESP-12F` | `module_esp12f` | LX106, 80/160 MHz | 4 MiB |
| `RF_Module:WEMOS_D1_mini` | `module_wemos_d1_mini` | mesmo LX106 do ESP-12F, 80/160 MHz | 4 MiB |
| `RF_Module:ESP32-WROOM-32` | `module_esp32_wroom32` | dois LX6, 80/160/240 MHz | 4 MiB |

Cada encapsulamento descreve sua pinagem, alimentação e resistores de boot.
O ESP8266EX expõe também o pad central. A flash é um dispositivo virtual interno
ao backend; o modelo do chip nu não exige montar um circuito SPI flash externo.
Alimente os pinos VCC/VDDA/VDDPST exigidos com 3,0–3,6 V e conecte GND. EN e
RESET, quando disponíveis, controlam a execução. Alimentações auxiliares, RF,
cristal e consumo de corrente não têm uma reprodução elétrica completa.

O símbolo WEMOS recebe o modelo automaticamente. O perfil só adapta a pinagem
da placa ao mesmo `esp.js` e núcleo ESP8266, sem outro emulador. D0…D8 correspondem
a GPIO16, 5, 4, 0, 2, 14, 12, 13 e 15; RX/TX são GPIO3/1. Alimente **3V3 no
pino 8 e GND no pino 10**. EN é interno. O regulador de 5 V e a ponte USB-UART
da placa não estão modelados; alimentar somente o pino 5V não liga esse perfil.

## Programar pela IDE habitual

O fluxo padrão usa **o compilador e o esptool do próprio pacote ESP**. Não exige
script do CircuitAlive, conversor, ELF adicional ou arquivo `.caesp`.
O CA fornece uma porta serial virtual **RFC2217 em localhost**, anunciada no
Arduino IDE como `CircuitAlive esp8266 (U1)` ou `CircuitAlive esp32 (U1)`.
Ela transporta upload, reset e Monitor Serial. Não cria um dispositivo USB
CP2102/CH340 nem uma porta COM física. A implementação usa sockets portáveis
para Linux/Windows; Windows ainda não foi testado.

### Arduino IDE 2

1. Instale o pacote oficial pelo Gerenciador de Placas. As versões de referência
   são **ESP8266 3.1.2** e **ESP32 2.0.17** (ESP32 clássico).
2. No CA, monte e alimente o circuito, ou abra `esp8266_ide_upload` /
   `esp32_ide_upload` no menu **New Feature → ESP**. Esses dois exemplos começam
   com a flash vazia e incluem um sketch Arduino comum.
3. Em **Simulation model…**, habilite **IDE serial connection (esptool upload
   and monitor)**. O WEMOS D1 mini já traz essa opção habilitada; chips e módulos
   avulsos exigem habilitá-la. Use **Set up Arduino IDE…** depois de instalar os
   pacotes oficiais e reinicie a IDE quando o CA solicitar.
4. Pressione **Play** e autorize a criação da porta e a gravação no caminho
   mostrado. Deixe a simulação em execução durante o upload e o monitor.
5. Na IDE, selecione sua placa normal: **LOLIN(WEMOS) D1 mini** para o WEMOS,
   **Generic ESP8266 Module** para um módulo equivalente, ou **ESP32 Dev Module**
   para o ESP32 clássico. Ajuste a flash para a capacidade do modelo. Selecione
   a porta **CircuitAlive** correspondente ao componente e clique **Upload**.
6. Abra o **Monitor Serial**, com a mesma velocidade usada no sketch. Os exemplos
   usam 115200 baud, piscam GPIO2 e enviam `CA_ESP_IDE_READY`.

A configuração acrescenta um bloco próprio em `platform.local.txt` e `boards.local.txt` dos pacotes
oficiais instalados, com descoberta de porta e monitor. Preserva receitas de
compilação/upload e configurações existentes, inclusive o acesso a placas
físicas. Depois de atualizar ou reinstalar um pacote de placas, execute
**Set up Arduino IDE…** novamente. A IDE deve conseguir executar o helper do CA;
uma instalação isolada por sandbox precisa permitir esse acesso.

### PlatformIO / VS Code e ESP-IDF

Use um projeto Arduino/PlatformIO normal. No painel Host do CA, copie a URL da
porta ativa e coloque-a nas opções usuais:

```ini
upload_protocol = esptool
upload_port = rfc2217://127.0.0.1:PORTA
monitor_port = rfc2217://127.0.0.1:PORTA
monitor_speed = 115200
```

Use **Upload** e **Monitor** normalmente. Os exemplos incluem `platformio.ini`.
ESP-IDF usa seu próprio build e esptool: `idf.py -p rfc2217://127.0.0.1:PORTA flash`
e `idf.py -p rfc2217://127.0.0.1:PORTA monitor`. O protocolo esptool é exercitado
nos testes; isso não garante todos os periféricos ou versões de ESP-IDF.
A porta é atribuída pelo sistema em cada sessão: copie a URL atual ao reiniciar.

O esptool envia os BINs normais nos offsets de flash, inclusive bootloader,
tabela de partições e aplicação do ESP32. O CA oferece os serviços seriais de
ROM/stub usados por gravação comprimida, checksum, verificação MD5, leitura e
apagamento. O stub é atendido por serviços equivalentes do CA; programas RAM
arbitrários, gravação de eFuses e depuração JTAG/GDB ESP não são implementados.

### Persistência e compatibilidade

Uma gravação completa reinicia o MCU e mantém o tempo global do circuito.
Uploads interrompidos são descartados. A flash fica salva por componente em
`firmware/circuitalive/`, no caminho apresentado na autorização, e é restaurada
no próximo Play. Não sobrescreve o BIN original selecionado como recurso.
Stop fecha a porta; pausar desconecta o cliente. Uma porta aceita um cliente
por vez, como uma UART física: feche o monitor antes de usar outro gravador.

Também é possível selecionar uma imagem BIN mesclada, Intel HEX com offsets de
flash ou um `.caesp` antigo em **Simulation model… → firmware**. Essa alternativa
é útil para exemplos pré-compilados e automação; o preparador de CAESP continua
como ferramenta opcional de desenvolvimento. Um ELF Xtensa usa endereços
virtuais e não substitui os offsets de flash. No ESP32, uma imagem mesclada deve
incluir bootloader em `0x1000`, partições e aplicação nos offsets do projeto.

O Wi-Fi virtual do ESP8266 reconhece internamente funções do SDK
**Arduino ESP8266 3.1.2/lwIP2** a partir do BIN gravado. Não precisa de ELF nem
perfil gerado pelo usuário. A identificação exige assinaturas completas e
únicas; SDKs desconhecidos ou funções alteradas não habilitam esse adaptador.
Executar um BIN não implica suportar o Wi-Fi de qualquer SDK. No ESP32, o
backend de referência continua sendo o ESP32 clássico, Arduino 2.0.17 / IDF 4.4.7.
Bluetooth/BLE, todos os periféricos e novos ESP32 RISC-V não estão cobertos.

Para dois ESPs sem conexões externas, use o mesmo `network_group`. Para HTTP no
computador, use Host Wi-Fi e autorize a porta no Play. A conexão de upload é
independente da conexão de rede do firmware. Exemplos pré-compilados mantêm a
porta IDE desabilitada para preservar sua execução local acima de 1×.

## Tempo e isolamento

Cada MCU tem um processo `circuitalive-esp-worker`, com CPU, RAM e estado de
periféricos próprios. Ele recebe snapshots de tensão e concede transições ao
solver por IPC limitado. Mudanças de saída interrompem o avanço; leituras
também interrompem quando não existe prova de que as entradas estão estáveis;
saídas futuras não podem ser publicadas antes do tempo aceito. No ESP32 há ainda
uma retenção de instruções que terminam alguns nanossegundos depois do deadline.

A execução local não espera o relógio do computador. Janelas de até 1 ms são
usadas quando o solver ou a topologia comprovam entradas estáveis; sinais
externos dinâmicos continuam limitados pelo período de amostragem, padrão 1 µs.
Isso inclui interrupções GPIO de um processador em espera. Aumentar o período
pode perder pulsos curtos. A CPU mantém a frequência configurada, sem reduzir
seu clock para produzir um número maior de vezes o tempo real.

A prova de entradas estáveis reconhece os LEDs padrão, resistores e probes sem
armazenamento. Capacitores, modelos personalizados com armazenamento e GPIOs de
outro MCU continuam exigindo sincronização elétrica. A permissão também cobre
EN e RESET: uma alimentação constante não torna um reset externo constante.

O desempenho acima de 1× depende do firmware, boot, circuito, amostragem e
computador. Os testes de throughput são medições de um firmware em `WAITI`
após o boot; não são garantia para aplicações com CPU ocupada ou circuitos
analógicos complexos. Sessões com endpoints reais da Host Bridge mantêm o
limite padrão de 1×; pausas e filas seguem o contrato existente da Host Bridge.

Na medição Linux dos projetos completos, a classificação antiga dos LEDs fazia
o UDP executar cerca de **1,9 milhão de janelas para 0,8 s simulados**,
com trechos próximos de 0,006×. Com a prova elétrica e snapshots retidos, o mesmo
firmware de 100 pacotes/s passou a aproximadamente **5,9 mil janelas** nesse
intervalo; em regime ficou próximo de 0,79× neste computador. Isso distingue a
melhoria do emulador da redução de carga dos exemplos.

Os exemplos atuais enviam UDP a cada 100 ms e consultam HTTP ocioso a cada 10 ms.
`-DCA_ESP_PEER_INTERVAL_MS=10` repete a carga UDP anterior de 100 pacotes/s.
Após o boot, entre 1,5 e 2,5 s simulados, a simulação elétrica completa mediu:

| Projeto | Tempo simulado / tempo real, sem pacing do editor |
|---|---|
| WEMOS blink | 6,52× |
| ESP8266 + ESP32, UDP local | 1,82× |
| ESP32 HTTP com NAT real | 1,78× de capacidade; o editor aplica o limite Host padrão de 1× |

Os testes continuaram até 5 s simulados sem overflow. O boot/aplicação de rede
ainda consumiu cerca de 7–8 s reais até 0,85–0,88 s simulados, portanto a
velocidade inicial continua abaixo de 1×. As medições incluem captura do
esquemático, particionamento e solver, e não incluem desenho da interface.
Não extrapole esses números para outros firmwares, computadores ou Windows.

## Wi-Fi local e Host Bridge

`network_group` identifica a rede virtual local. ESPs com o mesmo grupo trocam
frames em tempo simulado, com DHCP IPv4 em `10.0.2.0/24`. Endereços são atribuídos
por instância, a partir de `10.0.2.15`, e cada chip recebe MAC próprio. Grupo
vazio desabilita essa ligação. O ESP8266 só participa se possuir perfil de rede.
Essa rede não abre sockets do computador nem fornece Internet ou DNS. A pilha
TCP/IP e os servidores de aplicação continuam executando dentro do firmware.

O switch local entrega pacotes em barreiras de **1 ms de tempo simulado**.
Nenhum MCU executa privadamente além da próxima barreira. Isso evita que CPUs
com janelas diferentes deixem um peer sem receber pacotes até encher a fila.
Pacotes transmitidos seguem junto com a resposta de execução do helper e ficam
retidos até a fronteira comum; consultas vazias não exigem outra chamada IPC.
Essa resolução modela a rede virtual, sem alterar a amostragem elétrica dos GPIOs.

No ESP32 o backend apresenta os APs abertos do PICSimLab, incluindo
`PICSimLabWifi`; use esse SSID nos testes. O grupo do circuito é separado do
nome do AP anunciado. O adaptador ESP8266 emula a associação na fronteira do
SDK; ele não reproduz registradores e temporização de um rádio físico.

Para um cliente real no computador, insira **Host virtual Wi-Fi**, defina
`target` com a referência do MCU (por exemplo `U1`) e configure NAT
ou TAP. NAT permite encaminhar uma porta TCP/UDP local à porta da aplicação no
guest. A autorização por execução e a política de saída bloqueada por padrão
são as mesmas de Host Ethernet. TAP depende do backend Linux existente.
Não é necessário associar a placa Wi-Fi física do computador. O alvo com Host
Wi-Fi conectado sai do switch local; não há duas redes concorrentes no mesmo MCU.
Pinos UART também podem usar Host UART, PTY, COM e sockets pelos fios do circuito.

O particionador reúne ESPs do mesmo grupo e seus anexos Host no mesmo domínio
de coordenação. Assim, instâncias sem conexão de cobre ainda compartilham
tempo e pacotes; não existe um broker de rádio entre processos analógicos.

## Cobertura e limites atuais

| Área | Implementação / limite |
|---|---|
| CPU e boot | LX106 com ROM funcional em C e boot de flash; boot UART por strap GPIO0 do ESP8266 ainda pendente. ESP32 com QEMU TCG, ROM e dois LX6 |
| GPIO | Entrada de tensão resolvida, saída, alta impedância, pulls, open drain e reset por EN/RESET |
| UART | TX/RX elétricos em 8N1; outros formatos e inversão ainda não implementados |
| SPI | HSPI ESP8266 e HSPI/VSPI ESP32, clock, seleção de chip e amostragem nos fios; cobertura de modos avançados incompleta |
| I²C | ESP8266 por software nos GPIOs; controladores ESP32 com ACK/NACK e espera limitada por clock stretching |
| Timers/PWM | Timers/IRQ dos backends; PWM por software no ESP8266, LEDC e RMT no ESP32; modelos funcionais |
| ADC | Entrada ADC ESP32 encaminhada ao modelo do QEMU; ADC ESP8266 ainda pendente |
| Wi-Fi | ESP8266 Arduino 3.1.2 por adaptador SDK; ESP32 com MAC/DMA e AP virtual do fork; DHCP e HTTP validados |
| Bluetooth/BLE | Não integrado |
| Outros periféricos | DAC, touch, I²S, SDIO, modos de sono e rádio não têm cobertura completa validada no CA |
| IDE/gravação | Carga inicial por arquivo; upload esptool, integração de IDE e GDB ESP não estão implementados como o GDB STM32 |
| Outras famílias | C3/C6/S2/S3 e demais ESP RISC-V não são alvos destes dois backends |

A temporização é funcional, não uma reprodução exata por ciclo dos barramentos,
cache, RF ou coexistência Bluetooth. Não use o modelo como validação de consumo,
antena, ruído ou cumprimento de deadlines do silício real.

## Build, Linux e Windows

O núcleo ESP8266 MIT está versionado em `thirdparty/esp8266-emulator`, revisão
`c4c840d59b6081c01cab56c6079fc089243c294d`, com mudanças locais documentadas no NOTICE.
O ESP32 usa [lcgamboa/qemu, PICSimLab](https://github.com/lcgamboa/qemu), revisão
`1d913c12dcc73f03b511d803592183382d818fd9`, e a ABI aplicada por
`tools/circuitalive/patch_esp32_qemu.py`. O binário oficial esp-emulator não é uma
dependência. O QEMU oficial sem essa ABI não pode substituir a biblioteca.

Em Linux, instale ferramentas C/C++, Ninja, Git, Python, GLib, libgcrypt e
libslirp de desenvolvimento e execute antes de configurar CMake:

```sh
python3 tools/circuitalive/build_esp32_backend.py --jobs 3
bash tools/circuitalive/configure.sh
cmake --build build/circuitalive --target eeschema qa_interactive_sim -j2
```

O diretório de build do QEMU deve estar fora de caminhos com espaços; o script
usa um diretório temporário por padrão. O resultado fica em `.circuitalive/esp32`.
O preparador de firmware e seu perfil de símbolos também são instalados em
`share/circuitalive/tools`. O arquivo de fontes QEMU permite reconstruir usando
`--source /caminho/extraido/qemu`; preserve-o junto ao binário distribuído.
CMake instala helper, biblioteca, ROMs, licenças, manifesto e arquivo dos fontes
correspondentes. A receita de release Linux prepara esse backend na fase de
dependências. Firmware de usuário e toolchains Xtensa não são distribuídos pelo CA.

No Windows, o helper usa `CreateProcessW`, pipes privados com I/O overlapped e
prazo de encerramento. O núcleo LX106 tem dispatch em C portátil para MSVC.
Compile a biblioteca QEMU com o ambiente MSYS2 UCRT64 e o mesmo script, escolhendo
um `--work` sem espaços. Configure CMake com
`-DCIRCUITALIVE_ESP32_QEMU_LIBRARY=C:/.../libqemu-xtensa.dll`; as DLLs dependentes
do QEMU devem estar no caminho de busca do processo. O editor pode usar MSVC.
Esse caminho foi preparado no código e **não foi executado no Windows**.
O dispatch C portátil foi compilado e exercitado em Linux. Também pode ser
selecionado com `-DCIRCUITALIVE_PORTABLE_XTENSA=ON` para verificação.

Para desenvolvimento, `CIRCUITALIVE_ESP_WORKER` e
`CIRCUITALIVE_ESP32_QEMU_LIBRARY` substituem as localizações dos binários.
`CIRCUITALIVE_ESP_TRACE_UART=1` imprime UART0 no stderr do helper, apenas para
diagnóstico explícito.

## Verificação

`qa/tests/spice/test_esp.cpp` cobre firmware Xtensa original, limites de tempo,
isolamento de instâncias, alimentação/reset, modelos, rede local e ligação
ESP8266→STM32 pelo circuito analógico. Os fixtures mínimos são recompiláveis em
`qa/data/simulation/esp`; não contêm SDK de terceiros.

Os testes opt-in `EspFirmwareUsesLocalVirtualWifiWithoutHostEndpoints` e
`EspFirmwareServesHttpThroughHostBridge` recebem um CAESP de aplicação pelo
ambiente `CIRCUITALIVE_ESP_NETWORK_BUNDLE`, e `CIRCUITALIVE_ESP_NETWORK_CHIP`
seleciona `esp8266` ou `esp32`. O segundo abre somente loopback TCP durante o
teste. `EspLocalBackendReportsMeasuredThroughput` mede tempo simulado por tempo
real, selecionando chip com `CIRCUITALIVE_ESP_BENCH_CHIP`.
`EspFirmwarePeersExchangeUdpOnLocalVirtualWifi` usa os CAESPs de teste de peer
indicados por `CIRCUITALIVE_ESP_PEER_8266` e `CIRCUITALIVE_ESP_PEER_32` e verifica
requisição/resposta UDP entre os dois chips sem Host. Os quatro ambientes
PlatformIO de rede em `qa/data/simulation/esp/network` recompilam essas aplicações.
Os ambientes adicionais `esp8266io` e `esp32io` exercitam SPI em loopback, NACK
de um endereço I²C sem componente e a mensagem UART elétrica em 115200 8N1.
`EspFirmwareUsesElectricalSpiI2cAndUart` recebe a imagem BIN mesclada por
`CIRCUITALIVE_ESP_IO_BUNDLE` e escolhe o chip com `CIRCUITALIVE_ESP_NETWORK_CHIP`.

Na medição local com o firmware mínimo em espera, após desativar os watchdogs
de boot pelos registradores do próprio firmware, os backends atingiram cerca de
46× (ESP8266) e 19× (ESP32). O boot do ESP32 e workloads ativos podem ser mais
lentos que tempo real; esses números não são uma garantia geral de desempenho.

Na validação Linux, o build de `eeschema` e `qa_interactive_sim`, os oito casos
ESP padrão, DHCP/HTTP nos dois chips, UDP entre chips, SPI/I²C/UART elétricos,
integridade de firmware e assets instalados passaram. O dispatch C portátil
também executou o firmware Arduino ESP8266 e respondeu HTTP pela Host Bridge.
A instalação foi exercitada em caminhos com espaços, acentos e vírgula.

## Exemplos pelo menu

Em **Arquivo → Exemplos New Feature → ESP8266 e ESP32** há cinco projetos
autossuficientes em `demos/simulation/New-Feature/10_esp`:

- `esp8266_blink`: WEMOS D1 mini, D4/GPIO2 ativo LOW, 250 ms aceso e 250 ms apagado,
  sem Wi-Fi ou Host Bridge.
- `esp8266_io`: ESP-12F, loopback SPI, NACK I²C esperado e UART elétrica.
- `esp32_io`: os mesmos testes com ESP32-WROOM-32.
- `esp_wifi_udp`: troca UDP ESP8266↔ESP32 na rede virtual local, sem Host.
- `esp32_wifi_http`: servidor HTTP do firmware por NAT em `127.0.0.1:8081`,
  com autorização Host em Play e limite padrão de 1×.

Os firmwares `.caesp`, fontes e receitas PlatformIO estão em cada projeto.
Abrir ou simular não exige compilar ou baixar nada. A instalação deve conter
os backends ESP; o exemplo HTTP também requer libslirp. Aguarde o boot antes
de avaliar os LEDs. A documentação de cada projeto descreve pinos e resultados.

Para conferir um projeto pelo mesmo caminho de captura, particionamento e
solver usado no editor, selecione seu ID em `CIRCUITALIVE_EXAMPLE_FUNCTIONAL`
e execute `qa_spice --run_test=BundledNewFeatureFunctionalFirmwareCheck`.
O teste aceita os cinco IDs acima e `Uno_Display_16x2`; no HTTP usa uma porta
loopback livre. O cliente HTTP desse teste é Linux; o firmware e os projetos
não dependem desse cliente. As receitas `firmware/build.py` foram exercitadas
para os firmwares incluídos nos projetos ESP.

`CIRCUITALIVE_EXAMPLE_BENCHMARK=1` habilita aquecimento até 1,5 s, medição de
1 s em passos de 25 ms com snapshots e continuação até 5 s. No HTTP verifica
uma nova requisição depois desse avanço. Essa medição não aplica pacing de
tempo real; a configuração padrão da Host Bridge no editor continua em 1×.

Os projetos passaram pela simulação elétrica: os dois testes de I/O
acenderam seus LEDs, o UDP acendeu os indicadores dos dois chips e o HTTP
respondeu a um cliente TCP real na porta loopback do teste. O projeto
`Uno_Display_16x2`, adicionado ao catálogo ATmega, exibiu `CircuitAliveEDA!` e
`Running` com o binário fornecido pelo usuário.

O teste UDP revelou uma fronteira de pausa aceita cedo demais pelo solver DC.
O caminho sem armazenamento analógico agora usa a mesma tolerância de
arredondamento do coordenador, preservando as janelas privadas dos MCUs entre
Play/Pause. O caso `ProgrammableStatelessCheckpointDoesNotSkipRetainedPeerWindows`
reproduziu a falha antes da correção e passou depois dela. Outro caso,
`ProgrammableStatelessResumeDrainsRoundedBackendCatchupBeforeJumping`, reproduziu
o salto de uma fronteira ao retomar HTTP: o backend podia apenas alcançar o
tempo do solver, sem ainda preparar uma janela futura. O solver DC agora resolve
esse ponto e agenda novamente antes de avançar. Os 28 casos selecionados
de coordenação e ESP passaram. O solver transiente mantém sua tolerância
de amostragem elétrica.

A regressão nativa ampliada percorreu 536 casos; sua única falha foi a antiga
expectativa de ausência de associação automática para ESP-01. Essa expectativa
foi atualizada e seu reteste passou. A auditoria exaustiva de instruções AVR foi
excluída dessa execução após uma tentativa interrompida por duração. Separadamente,
os testes Node `qa_avr_serial`, `qa_avr_peripherals` e `qa_avr_timing` tiveram
seus pontos de instrumentação atualizados para o adaptador com gravação Arduino.
Os três passaram, incluindo 190.001 comparações de fronteiras de tempo; isso
não altera o runtime AVR instalado. Os testes STM32, inclusive GDB e controle
de autorização Host, passaram.

## Validação do upload padrão

Os testes opcionais `qa/tests/cli/test_esp_ide.py` e `test_esp_upload.py`
compilam/gravam com ferramentas reais em um circuito temporário. Foram
exercitados no Linux com Arduino CLI 1.6.1, os pacotes oficiais ESP8266 3.1.2 /
ESP32 2.0.17, esptool 4.9 e PlatformIO. Verificam descoberta e identificação da
placa, upload dos BINs nos offsets originais, GPIO no solver elétrico,
persistência e, no Arduino, saída e eco pelo monitor serial. O esptool também
faz leitura da flash pelo protocolo stub com confirmação de blocos e MD5.

A recepção UART observa as bordas no instante de entrada aceito, inclusive
com CPU em WAITI. O backend ESP32 ABI 2 limita também os saltos do relógio
ocioso à concessão atual: rearmar o timeout RX não pode pular os próximos
bits da UART. A flash GD25Q implementa leitura/gravação do bit QE em SR2,
necessário para o SDK QIO padrão do Arduino. O firmware recebido não é
reescrito para contornar essas lacunas do emulador.

Esses testes não usam portas físicas nem comprovam funcionamento no Windows.
