# Componentes de interface e módulo AT virtual

Os símbolos da categoria **Host Interfaces** continuam exclusivos de simulação.
Os modelos abaixo ficam em **Interface modules** e preservam BOM, PCB, arquivos de
posição e footprint. Todos usam a mesma Host Bridge e a mesma janela de autorização.

| Modelo | Aplicação |
|---|---|
| `module_uart_host` | Módulo UART/serial de seis pinos, inserido pelo painel; header 1×6 |
| `converter_ft232rl_host` | Adaptador do lado UART de `Interface_USB:FT232RL`; selecionar explicitamente em Modelo de simulação |
| `module_wifi_at_host` | Módulo AT virtual com VIO/GND/TX/RX/EN/RESET e dois GPIOs sem função, header 1×8; também pode ser atribuído a `RF_Module:ESP-01` |
| `module_esp32_at_host` | Abstração AT para `RF_Module:ESP32-WROOM-32`, com VDD, GND, UART0 e EN; seleção explícita |

A associação não é automática: um símbolo recebido não passa a usar interfaces
reais apenas por ter o nome de um conversor/módulo. A escolha do modelo também
não concede permissão; Play pede a revisão. Aplicar esses modelos a um componente
existente não limpa seu footprint. Os módulos inseridos pelo painel recebem uma
referência `U` e um footprint de header compatível com seus pinos declarados.

## Conversor e alimentação

O módulo UART genérico tem VIO=1, GND=2, TXD=3, RXD=4, RTS=5 e CTS=6. Esse é o
header definido pelo modelo, não uma afirmação de compatibilidade com qualquer
breakout comercial. TXD dirige o RX do MCU; RXD recebe o TX do MCU.

O adaptador FT232RL mapeia TXD=1, RXD=5, RTS=3, CTS=11 e VCCIO=4. VCC=20 e
RESET=19 também controlam a atividade da UART. Os pinos GND compartilham referência.
Esta abstração não implementa USB, D2XX, EEPROM, CBUS, relógio ou os demais sinais
de modem do chip. Ligá-lo ao Host USB não produz enumeração USB.

Nos módulos AT, EN e RESET devem estar em HIGH para executar. Há pull-ups
funcionais de 100 kΩ no módulo genérico/ESP-01. EN controla também o módulo
ESP32. VIO usa faixa funcional de 3,0–3,6 V. Desabilitar/resetar fecha o endpoint
pela thread central e limpa o estado virtual. GPIOs e pinos de boot não usados
pelo adaptador não são emulados.

Pinos sem função emulada mantêm impedância de 1 TΩ para referência numérica.
Isso permite observá-los no editor mesmo quando estão abertos, sem acrescentar
uma função GPIO ou USB inexistente ao modelo.

## Abstração AT de rede

É uma implementação própria de um subconjunto dos formatos documentados de
[TCP/IP](https://docs.espressif.com/projects/esp-at/en/latest/esp32/AT_Command_Set/TCP-IP_AT_Commands.html)
e [Wi-Fi do ESP-AT](https://docs.espressif.com/projects/esp-at/en/latest/esp32/AT_Command_Set/Wi-Fi_AT_Commands.html).
Não incorpora código ESP-AT nem executa firmware ESP. O firmware do MCU externo
continua executando normalmente e conversa com esse adaptador por sinais UART.
O sistema operacional executa TCP/IP; não há RF, AP físico nem mudança das
configurações Wi-Fi do computador.

Configurar um único destino/porta TCP ou UDP, ou uma única escuta TCP, nas
propriedades. O socket abre sob demanda por AT, depois da autorização em Play.
`CIPSTART` não pode trocar endereço, protocolo ou porta. A reconexão dos modelos
AT é comandada pelo firmware, com um novo `CIPSTART`. SSID e senha pertencem
à rede **virtual**; o IP padrão `192.0.2.2` é um identificador do modelo e não
configura IPs/rotas reais. A associação virtual implementa somente Station.

Comandos suportados: `AT`, `ATE0/1`, `GMR`, `RST`, `CWMODE=1`, `CWMODE?`, `CWJAP`,
`CWQAP`, `CIFSR`, conexão única `CIPMUX=0`, `CIPMODE=0`, `CIPSTART`, `CIPSEND`,
`CIPCLOSE`, `CIPSERVER=1,<porta>` e `CIPSERVER=0`. Dados recebidos usam
`+IPD,<tamanho>:` e preservam bytes binários. `SEND OK` confirma entrega à pilha
do sistema, não o processamento pela aplicação remota. O servidor simplificado
também usa conexão única e não reproduz o gerenciamento multi-link do ESP-AT.
Comandos não suportados retornam `ERROR` sem abrir recursos.

Ainda não há SoftAP, modo transparente, múltiplos links dentro do mesmo módulo,
DNS, IPv6, TLS, comandos persistentes ou compatibilidade completa com ESP-AT.
Vários módulos independentes continuam possíveis. Isso é separado da futura
emulação de CPU/ROM/registradores Wi-Fi para executar firmware ESP original.

## Exemplo de cliente

Configurar o módulo para `tcp-client`, `127.0.0.1:7777`, SSID `CircuitAlive`, senha
virtual vazia e UART 115200/8N1, sem controle de fluxo. Executar um servidor TCP
real nesse destino e autorizar a conexão ao iniciar a simulação. O firmware do
MCU externo deve aguardar a resposta de cada comando:

```text
ATE0
AT+CWMODE=1
AT+CWJAP="CircuitAlive",""
AT+CIPSTART="TCP","127.0.0.1",7777
AT+CIPSEND=5
hello
AT+CIPCLOSE
```

Após o prompt `>`, enviar exatamente cinco bytes (`hello`), sem CR/LF no payload.
Os outros comandos terminam em CR/LF. Usar período de entrada do MCU e passo
elétrico suficientemente menores que meio bit. O monitor mostra o SSID, estado
de associação, IP virtual e estado do endpoint real separadamente.
