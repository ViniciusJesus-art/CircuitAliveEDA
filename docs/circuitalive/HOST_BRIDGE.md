# Host Bridge — base de integração com o computador

A Host Bridge centraliza o acesso ao sistema operacional. A implementação inicial
conecta UART elétrica a PTYs, portas seriais, TCP/UDP e interfaces Linux TUN/TAP.
USB e Wi-Fi têm componentes e contratos de extensão, mas **ainda não enumeram um
dispositivo USB nem executam firmware Wi-Fi de ESP8266/ESP32**. A cobertura STM32
continua experimental e está detalhada em [STM32_SIMULATION.md](STM32_SIMULATION.md).

## Arquitetura examinada

O editor entrega um `CIRCUIT_SNAPSHOT` ao `SESSION_RUNNER`, que faz IPC em sua própria
thread. Cada domínio analógico usa um processo `circuitalive-sim-worker` isolado.
O solver aceita pontos elétricos; somente esses pontos alimentam os periféricos
nativos e os snapshots de entrada dos microcontroladores. Iterações de Newton,
tentativas e recuos do ngspice não podem produzir tráfego externo duplicado.

Os modelos `.casim` descrevem pinos, parâmetros, fontes e recursos. O runtime
QuickJS executa firmware sem acesso direto a arquivos, sockets ou dispositivos.
O coordenador limita o avanço dos microcontroladores pelas barreiras elétricas;
eventos futuros são retidos até a janela correspondente. Os periféricos nativos
já participam desse caminho com `Observe`, `Deadline` e `Presentation`.

A integração reutiliza esse contrato:

```text
Propriedades / símbolos Host Interfaces
               ↓ configuração .casim
SESSION_RUNNER → IPC → worker de cada domínio
                         ├─ CPU / firmware / periféricos STM32, AVR, ...
                         ├─ solver: pontos elétricos aceitos
                         └─ HOST_INTERFACE_RUNTIME: codec UART e eventos elétricos
                                  ↕ filas limitadas
                              HOST_BRIDGE
                                  ↕ thread de I/O
                     PTY / serial / COM / TCP / UDP / TUN / TAP
```

`eeschema/sim/host_bridge.h` define configurações, estados e `HOST_BACKEND`.
O serviço possui as filas, reconexão, thread, relógio e recursos do sistema.
`host_bridge_uart.cpp` traduz apenas a UART elétrica e seu enquadramento de
pacotes. Os modelos individuais não implementam chamadas ao sistema operacional.
`RegisterBackend` permite acrescentar transportes antes de ativar o serviço.
Backends devem ter I/O não bloqueante ou com prazo curto e encerramento limitado.

Há um serviço por domínio do solver e um monitor agregado no editor. Um futuro
switch/rede Wi-Fi compartilhado entre domínios precisará de um broker ou de uma
dependência explícita no particionador; o registro de backends, sozinho, não cria
uma rede compartilhada. O protocolo IPC continua na versão 6, com a operação
adicional `host_pause`; aplicativo e worker devem ser atualizados juntos.

## Componentes e propriedades

Na aba **Host Interfaces** do painel de instrumentos é possível inserir:

| Componente | Funcionamento atual |
|---|---|
| Host UART | UART bidirecional para PTY, porta serial/COM ou socket |
| Host TCP / UDP over UART | Mesmo codec UART com socket TCP servidor como padrão; também permite cliente, UDP e SLIP |
| Host USB | VBUS, GND, D+ e D−; VBUS ideal de 5 V; estado indisponível enquanto falta o backend/controlador |
| Host virtual Wi-Fi | Configuração inicial de SSID, modo, RSSI, latência e perda; estado indisponível enquanto falta o backend ESP |

São símbolos embutidos no esquemático, com referência `HST`. Não é necessário
instalar uma biblioteca KiCad. A inserção e a atribuição de um modelo exclusivo
de simulação marcam exclusão de BOM, PCB e arquivos de posição e limpam o footprint.
Os modelos nativos `host_*` são sempre exclusivos de simulação. Não é necessário
alterar os leitores de netlist ou a associação esquemático/layout do KiCad.

As propriedades ficam em **Simulation model… / Modelo de simulação…**. A seleção
de porta sugere dispositivos existentes e aceita um caminho/nome manual. O
monitor mostra interface, estado, endpoint, contadores TX/RX, descartes, erros e
os últimos até 32 bytes em hexadecimal. A apresentação também expõe filas e
atraso em relação ao tempo real. Há traduções dos controles e estados em português
brasileiro e inglês; identificadores técnicos de transporte permanecem estáveis.

## UART e portas do computador

Ligar VIO à alimentação lógica e GND à referência do circuito. **TX da Host dirige
RX do micro; TX do micro entra em RX da Host.** RTS e CTS são ativos em LOW:
RTS da Host conecta a CTS do micro, e RTS do micro conecta a CTS da Host.

Baud rate, 5–8 bits de dados, paridade nenhuma/par/ímpar, 1/1,5/2 stop bits e
controle de fluxo são configuráveis. 1,5 stop bits exige 5 bits de dados. A UART
amostra os níveis resolvidos do circuito; baud/formato incompatíveis podem causar
erro de enquadramento. RTS/CTS controla também o início dos frames simulados.
O XON/XOFF é configurado no backend serial do sistema operacional; não há um
terminal nem um protocolo de aplicação embutido no componente.

Configurar o período de amostragem de entrada do MCU bem abaixo de meio bit,
conforme a velocidade usada. Os deadlines da Host preservam suas transições,
mas não aumentam automaticamente a resolução de entrada do microcontrolador.
O exemplo HTTP usa passo máximo de 0,5 µs e UART de 115200 baud.

| Transporte | Linux | Windows |
|---|---|---|
| `pty` | Cria `/dev/pts/N`, apresentado no monitor | Exige escolher uma porta de um par COM virtual instalado |
| `serial` | Porta existente, acesso exclusivo, termios | Porta COM existente, Win32 DCB |
| `virtual-com` | Abre caminho serial existente | Abre o lado do simulador de um par COM virtual existente |
| TCP/UDP | Sockets não bloqueantes | Winsock |
| `tun` / `tap` | Anexa interface previamente preparada e autorizada | Backend específico ainda pendente |

Cada PTY possui um master do simulador e um slave para o programa externo. Um
descritor slave interno mantém o endpoint ativo mesmo sem terminal aberto. O
slave fica em modo raw. A configuração elétrica continua definindo o tempo dos
bits; o PTY não reproduz uma linha RS-232 física. Portas físicas usam taxas padrão
disponíveis no backend, até 1 Mbaud; o driver pode rejeitar um formato/taxa.

No Windows, criar automaticamente um par COM exige um driver, não apenas uma API
de aplicação. A base abre pares existentes; não instala nem fornece esse driver.
O [exemplo oficial de serial virtual da Microsoft](https://learn.microsoft.com/en-us/samples/microsoft/windows-driver-samples/virtual-serial-driver-sample-v2/)
é uma referência para o desenvolvimento de um pacote separado. O backend Win32
está implementado no código, mas não foi compilado nem validado neste ambiente Linux.

## Rede: distinguir transporte e periférico emulado

`tcp-server` aceita um cliente por conexão Host; componentes independentes podem
usar portas diferentes. `tcp-client` conecta a um destino. UDP preserva datagramas
na API de pacotes e permite uma porta local de recepção. A configuração inicial
usa IPv4 numérico, normalmente `127.0.0.1`; DNS e IPv6 ainda não estão implementados.

`stream` encaminha bytes UART. `line` envia um pacote ao receber LF. `slip` delimita
pacotes com C0 e escape DB/DC/DD. UDP sem enquadramento explícito envia os bytes
recebidos como datagramas individuais. A recepção UART em `stream` não preserva
fronteiras de datagramas; usar SLIP quando essas fronteiras forem relevantes.

Em um socket UART, o sistema operacional executa TCP/IP; o firmware recebe o fluxo
serial e pode implementar HTTP, MQTT ou outro protocolo de aplicação. Não há
cliente HTTP no simulador. O exemplo em
[qa/data/simulation/host_bridge](../../qa/data/simulation/host_bridge/README.md)
produz uma resposta HTTP no próprio Cortex-M3 e a entrega a um cliente TCP real.
Isso não transforma esse firmware em um driver Ethernet nem oferece a ele a
criação/fechamento de sockets por registradores. HTTPS requer TLS no firmware ou
em software externo; a ponte não termina TLS automaticamente.

Para firmware que possui uma pilha IP sobre SLIP, `tun` encaminha pacotes IP
completos. `tap` encaminha frames Ethernet completos, também encapsulados em SLIP
na UART; exige firmware com esse adaptador explícito. Não existe tradução oculta
de UART para o MAC Ethernet STM32. IP, ARP, TCP, UDP e protocolos superiores podem
então permanecer no firmware. A interface, endereçamento, rotas e eventual NAT
devem estar preparados pelo usuário no sistema operacional. Esta versão não
altera firewall, privilégios, rotas ou NAT. TUN/TAP ainda não foi testado com uma
interface privilegiada real; o caminho binário SLIP é validado com backend de teste.

A [arquitetura de rede do QEMU](https://www.qemu.org/docs/master/system/devices/net.html)
separa NIC e backend, com opções TAP, rede de usuário e conexões entre instâncias.
Essa separação orienta a extensão: um backend NAT, como libslirp ou um serviço
externo, pode ser acrescentado sem substituir a emulação do periférico. Nenhum
código QEMU/libslirp foi incorporado nesta mudança. Uma integração futura deve
fixar versões e revisar licenças de cada módulo e condições de distribuição.

## USB: contrato e implementação ainda necessária

`host_bridge_protocols.h` define transferências com identificação, endereço de
dispositivo, endpoint, direção, SETUP de oito bytes, payload, prazo e resultado.
Inclui conexão, desconexão, reset, control, bulk, interrupt e isochronous, além de
STALL, cancelamento e timeout. Transferências de tamanho zero são válidas.
O contrato `HOST_USB_CONTROLLER` é separado de fluxos seriais.

O caminho completo deverá encaminhar SETUP/transações do sistema operacional ao
controlador USB emulado, aos FIFOs/memória/registradores e às interrupções do MCU.
Descritores, VID/PID, configuração e respostas de endpoints devem vir do firmware.
CDC, HID, MIDI, Mass Storage e protocolos personalizados dependem desse caminho,
não apenas de cadastrar uma classe no componente. Os campos VID/PID atuais são
metadados de preparação e não substituem descritores de firmware.

No Linux, [Raw Gadget](https://docs.kernel.org/usb/raw-gadget.html) fornece controle
de transações por `/dev/raw-gadget`, ligado a um UDC. Seus ioctls de endpoint
bloqueiam e exigiriam threads próprias canceláveis. A documentação do kernel o
classifica para depuração e recomenda GadgetFS para produção. O
[Dummy HCD](https://github.com/xairy/raw-gadget/blob/master/dummy_hcd/README.md)
permite um host e UDC em software no mesmo computador. Ainda são necessários
módulos de kernel, permissões e a implementação do adaptador de transações.

No Windows, [USB Device Emulation](https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/developing-windows-drivers-for-emulated-usb-host-controllers-and-devices)
combina controlador host e dispositivo em um driver KMDF com UdeCx, desenvolvido
com WDK. É um pacote de driver separado, com instalação e assinatura, ainda não
fornecido. O componente atual informa indisponibilidade; não enumera CDC/HID e
não redireciona USB silenciosamente para uma porta serial.

## Wi-Fi virtual sem RF

O contrato prepara Station/AP, associação/autenticação, SSID, endereços MAC, RSSI,
latência, perda e identificador de rede. Frames distinguem IPv4, IPv6, Ethernet e
dados Wi-Fi. Não há simulação de portadora de 2,4 GHz nem de campos eletromagnéticos.

Isso ainda não implementa CPU, ROM, registradores do rádio e interrupções dos
ESP8266/ESP32. Esses contratos devem ser atendidos antes de afirmar que firmware
Wi-Fi original funciona sem modificações. A
[matriz oficial do QEMU da Espressif](https://github.com/espressif/esp-toolchain-docs/blob/main/qemu/README.md)
lista Wi-Fi como não suportado e oferece Ethernet OpenCores virtual como
alternativa. Usar essa alternativa exige firmware compatível; não equivale à
emulação do Wi-Fi real. O componente atual mantém essa diferença explícita.

## Tempo, concorrência e ciclo de vida

| Ação | Comportamento |
|---|---|
| Configurar | Valida opções e prepara canais; ainda não abre recursos externos |
| Play / primeiro ponto aceito | Abre recursos na thread de I/O e inicia a época de tempo real |
| Execução | Não avança à frente do relógio real; entradas entram no próximo ponto aceito, depois do polling e da duração UART |
| Pause | Congela tempo e pinos; endpoints continuam abertos; I/O continua em filas limitadas |
| Resume | Reancora a época; não tenta recuperar o tempo da pausa |
| Step | Avança a duração pedida e pausa novamente; pode consumir entradas acumuladas |
| Fim do horizonte | Mantém recursos como Pause, até Stop |
| Stop / fechamento | Encerra o worker, une a thread de I/O e fecha descritores/sockets; PTY deixa de existir |

O `SESSION_RUNNER` limita a velocidade a no máximo 1× quando há Host Interfaces.
Velocidades menores continuam permitidas, mas programas externos veem respostas
mais lentas e podem atingir seus próprios timeouts. O processamento pode ser mais
lento que o relógio; não se garante execução em tempo real. O atraso é reportado,
sem descartar instruções ou acelerar artificialmente o firmware. A espera ocorre
no worker, nunca na thread da interface gráfica. Durante Pause, o monitor consulta
estados a cada 100 ms sem avançar o circuito.

Cada domínio admite até 32 conexões. As filas de cada direção têm capacidade
configurável de 256 bytes a 1 MiB e no máximo 1024 pacotes; um pacote admite até
65535 bytes. Filas e estados usam mutex; somente a thread de I/O toca o backend.
O polling externo é de aproximadamente 1 ms. A UART usa seus próprios deadlines
para bits e uma fila local também limitada. Não há promessa de replay determinístico
de tráfego real nem rollback de efeitos já enviados ao sistema operacional.

Overflow descarta a nova entrada e registra o erro/contador. Desconexão fecha o
recurso, descarta filas antigas e tenta reconectar após um segundo, quando habilitado.
Bytes já aceitos pelo sistema operacional não são reenviados. A pausa não congela
programas externos: eles podem desconectar, exceder timeout ou encher buffers.
Esse comportamento é observável no monitor, inclusive enquanto pausado.

## Validação

Os testes `HostBridge*` cobrem catálogo e opções de texto, filas limitadas,
indisponibilidade explícita, SLIP binário, dois PTYs independentes, TCP cliente e
servidor, UDP com fronteiras e datagrama vazio, Pause e fechamento seguro. Dois
testes usam firmware ARM real no worker: HAL UART com um programa externo via
PTY e resposta HTTP produzida pelo firmware via cliente TCP real. O teste
`HostInterfaceSymbols*` verifica pinos, modelos, referências e exclusões de
fabricação dos quatro símbolos. Testes locais de sockets/PTY são Linux; não
constituem validação de Windows, USB, ESP ou de todas as funções STM32.
