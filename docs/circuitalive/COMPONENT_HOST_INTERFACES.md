# Componentes e conexões externas / Components and external connections

## Comportamento padrão

A interface externa pertence ao componente `.casim`. O circuito determina qual
controlador está conectado; o firmware determina descritores, endpoints, MAC,
pacotes e protocolos que esse controlador oferece. A família da CPU não é um
critério de associação. Colocar um conector sem um controlador compatível não
cria uma serial nem um dispositivo USB fictício.

Os conectores `Connector:USB_B`, `USB_B_Micro` e `USB_B_Mini` têm modelos associados
automaticamente. Micro-B e Mini-B compartilham o mesmo modelo e pinagem. Conecte
D+/D− ao controlador USB device, com GND comum. Resistores em série de até 100 Ω
por elemento são atravessados na resolução funcional; não são eliminados do
circuito elétrico. Capacitores, isolamento galvânico, buffers e resistores maiores
não são tratados como fios. A simulação não valida integridade de sinal USB.

O cabo virtual está conectado por padrão. Em **Modelo de simulação → Parâmetros**,
**Cabo do host conectado** permite desconectá-lo e salvar essa escolha no projeto.
O cabo ligado fornece VBUS de 5 V por uma fonte funcional com resistência de
0,5 Ω; desligado, a fonte fica isolada por 1 TΩ. Limite de corrente, proteção e
negociação de alimentação não são simulados. USB-C/PD, USB host/OTG, hubs,
USB high-speed e conversores USB–UART completos ainda não são cobertos por esses
modelos. O conector real mantém footprint, BOM e associação ao PCB.

`Interface_Ethernet:LAN8742A` também tem associação automática. Os nove sinais
RMII/MDIO conectam o PHY ao MAC da MCU. O firmware executa MAC/DMA e sua pilha
TCP/IP. O modelo verifica VDDIO, VDD1A/VDD2A e nRST, e lê PHYAD0 ao liberar reset
ou alimentar. Usa o modo REFCLKO no pino 14; o clock não gera ondas de 50 MHz.
O cabo virtual termina no PHY, dispensando um símbolo de teste Host Ethernet.
MDI, magnetismo, regulador VDDCR, LEDs, temporizações analógicas e todos os modos
avançados do PHY não são reproduzidos. O reset elétrico bloqueia o link; a
reinicialização completa dos registradores PHY por nRST continua uma limitação.
Os valores e a pinagem seguem o [datasheet Microchip LAN8742A](https://ww1.microchip.com/downloads/en/DeviceDoc/DS_LAN8742_00001989A.pdf).

## Autorização e recursos do computador

Só componentes com cabo habilitado e controlador compatível entram no plano de
acesso. O diálogo mostra os recursos concretos antes de abrir qualquer interface.
Negar cancela o início. Componentes desconectados ou sem controlador continuam
no monitor como `disconnected`/`unattached`, sem abrir portas nem pedir autorização.
Dois conectores no mesmo controlador são um erro de ligação, não dois dispositivos.
Um controlador não pode ser exportado ao mesmo tempo por um conector físico e
por um símbolo de teste.

A porta de serviço é escolhida automaticamente: USB/IP começa em 3240; o
encaminhamento Ethernet começa em 8080. Várias conexões recebem portas distintas
dentro do projeto, preservando portas explicitamente configuradas. A seleção é
feita antes do consentimento, sem sondar ou reservar portas no SO; uma porta já
ocupada por outro programa produz um erro de conexão. Os valores podem ser
ajustados em **Mostrar configurações avançadas de conexão**.

A primeira inicialização USB ainda pode ser lenta; um cliente que atingir timeout
pode precisar aguardar o firmware e repetir a conexão.

USB usa o backend USB/IP existente. O firmware fornece os descritores e os dados
CDC/HID/outros endpoints que implementar. A aparição no SO ainda exige controlador
USB/IP instalado e anexação explícita. O simulador não instala drivers, carrega
módulos nem executa comandos privilegiados. `usbip_probe.py` apenas testa o
protocolo; não instala um dispositivo no SO. Uma porta de serviço diferente de
3240 pode exigir cliente USB/IP que aceite porta personalizada.

Ethernet usa NAT/libslirp, inicialmente com uma regra local TCP para
10.0.2.15:80. Abrir `http://127.0.0.1:8080/` usa a pilha do firmware, desde que ele
configure esse IP e esse serviço. UDP, IP/porta do firmware, porta local e tráfego
de saída são ajustes avançados do ambiente de rede e precisam coincidir com o
firmware. Essas regras não alteram os registradores nem a pilha da MCU.
Acesso externo permanece sujeito ao consentimento. Pause mantém interfaces e
buffers; Stop fecha recursos e revoga permissões. I/O continua assíncrono e
centralizado; nenhum componente abre sockets por conta própria.

## Adaptadores para testes específicos

`Host UART`, UART por TCP/UDP, `Host USB`, `Host Ethernet`, módulos UART genéricos,
FT232RL UART-side e Wi-Fi AT são alternativas explícitas para testes. Seus
READMEs e descrições indicam o nível de abstração. FT232RL não emula a enumeração
USB, e Wi-Fi AT não executa firmware ESP nem cria rede na placa Wi-Fi do PC.
Esses perfis não devem ser associados automaticamente a um chip físico que exija
emulação completa. Os exemplos USB CDC usam agora conectores físicos; os exemplos
UART e Wi-Fi AT ficam identificados como abstrações avançadas.

As placas Arduino AVR suportadas conservam sua integração de upload/Serial Monitor
por padrão e após consentimento. Essa integração é funcional: não executa o chip
USB–UART da placa. Chips AVR avulsos continuam sem USB quando o hardware não o
possui. Um controlador USB AVR, ARM ou ESP futuro só participa quando implementar
seu próprio periférico e anunciar um contrato compatível; um socket não substitui
esse trabalho. Os [backends ESP](ESP_SIMULATION.md) já executam firmware Xtensa com GPIO, serial e rede virtual, dentro dos limites documentados; USB ESP não está integrado.

## Contrato extensível para modelos

Os backends pertencem a `HOST_BRIDGE`, e o codec/roteamento compartilhado a
`HOST_INTERFACE_RUNTIME`. `HostControllerAttachment` é o único resolvedor usado
pelo planejamento de autorização e pelo runtime. Não compara nomes de CPU.

- Controlador USB: `runtime.options.usb = {"dp":"PIN_ID", "dm":"PIN_ID"}`.
- MAC Ethernet: `runtime.options.ethernet` mapeia cada função RMII/MDIO para uma
  lista de pinos alternativos; somente uma alternativa por função pode estar ligada.
- Componente de conexão: runtime nativo `host_usb` ou `host_ethernet`, com
  `attachment = "usb-device"` ou `"ethernet-rmii"`, `hostConnected` e os bindings
  físicos. Sem `attachment`, permanece o comportamento de adaptador explícito.
- O snapshot fornece `interfaceNodes`, preservando os nós elétricos reais, para
  atravessar resistores de terminação. O controlador continua recebendo seus
  sinais elétricos originais.
- O plano de consentimento inclui controlador, pinos, destino e opções efetivas.
  Trocar qualquer alvo exige nova autorização. Arquivos de modelo não concedem acesso.
- `parameters[].advanced = true` oculta opções de ambiente até o usuário habilitar
  a exibição avançada. Não altera os valores salvos nem as permissões.

Um novo motor de CPU precisa implementar as transações USB ou os frames Ethernet
na fronteira temporal aceita pelo solver, incluindo registradores, interrupções
e filas próprias do periférico. Declarar o contrato de pinos não implementa o chip.
Novos módulos SPI, como W5500/ENC28J60, precisam dos respectivos modelos e drivers;
não são substituídos por esta associação. Interfaces futuras devem ampliar o
resolvedor e o backend comum, mantendo as propriedades físicas no `.casim`.

## English

Physical components can own external connectivity. USB-B/Micro-B/Mini-B connectors
and LAN8742A resolve their wired controllers automatically, without CPU-family
checks or an extra Host test symbol. Firmware owns device behavior. A disconnected
cable or an unmatched component requests no OS access. Enabled connections require
explicit consent; Pause retains resources and bounded queues, Stop closes them.
Manufacturing properties are preserved. Advanced host routing is hidden by default.

This is functional transaction emulation, not a complete analog or universal MCU
implementation. USB still requires an installed USB/IP host controller and explicit
OS attachment. LAN8742A uses the existing RMII PHY/NAT engine, requires proper
power/reset and supports REFCLKO routing; analog MDI, magnetics and full hardware
PHY reset are not modeled. UART/TCP, AT Wi-Fi and UART-side FT232RL remain explicitly
documented test abstractions. ESP CPU and virtual Wi-Fi backends are integrated;
full RF/Bluetooth and complete USB–UART chips remain outside the current coverage. The common attachment contracts are ready for new controller
engines, but each engine must implement its actual peripheral transactions.
