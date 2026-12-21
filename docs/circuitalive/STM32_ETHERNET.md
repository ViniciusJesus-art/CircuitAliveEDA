# STM32F427 Ethernet e Host Bridge

O F427 executa o firmware Ethernet pelo MAC/DMA real do mapa de registradores
RM0090. A interface com o computador usa frames Ethernet, sem converter a
aplicação em comandos UART ou substituir a pilha TCP/IP do firmware.
O F103 de média densidade não possui esse MAC e não recebe essa capacidade.

## Exemplo pronto

Abra **Arquivo → Exemplos New Feature → Host Interfaces → STM32F427: Ethernet
lwIP HTTP / UDP**. O projeto está em
`demos/simulation/New-Feature/08_host_interfaces/stm32f427_ethernet_http/`.
O ELF/HEX/BIN, fontes, linker e licenças acompanham o projeto. O firmware usa
HAL ETH oficial da ST e lwIP 2.2.1, com `10.0.2.15/24`, gateway `10.0.2.2`,
HTTP TCP/80, eco UDP/7 e ICMP.

1. Pressione Play e revise a autorização de TCP `127.0.0.1:8080 → 10.0.2.15:80`.
2. Aguarde o firmware iniciar; abra `http://127.0.0.1:8080/` no navegador.
3. A resposta contém `CircuitAlive STM32F427 lwIP HTTP`.
4. Para eco UDP, pare, altere o protocolo de HST1 para `udp` e a porta do firmware
   para `7`, reinicie e autorize o novo escopo; envie datagramas a localhost:8080.

O backend NAT requer **libslirp >= 4.9 e < 5**, carregada pela ABI pública. Não
executa QEMU, comandos, scripts ou processos auxiliares. O instalador Linux inclui
a biblioteca quando encontrada na configuração da compilação. Sem ela, o monitor
mostra o motivo e os outros transportes continuam disponíveis. O código Windows
usa Winsock e a mesma ABI, exigindo `libslirp-0.dll` e suas dependências na pasta
do aplicativo; compilação, distribuição e teste Windows ainda estão pendentes.

## Símbolo e conexão

Insira **Host Ethernet RMII / virtual PHY** em Host Interfaces. Alimente VCC/GND
com 3,3 V e ligue diretamente os nove sinais ao controlador:

| PHY virtual | F427, rota do exemplo |
|---|---|
| REF_CLK | PA1 |
| MDIO | PA2 |
| MDC | PC1 |
| CRS_DV | PA7 |
| RXD0 / RXD1 | PC4 / PC5 |
| TX_EN | PB11 (alternativa PG11) |
| TXD0 / TXD1 | PB12 / PB13 (alternativas PG13 / PG14) |

O firmware deve configurar GPIO AF11, RMII no SYSCFG e os clocks MAC/TX/RX no
RCC. A implementação verifica as rotas realmente conectadas/configuradas.
O PHY funcional responde como LAN8742A, endereço MDIO configurável 0..31,
100BASE-TX full duplex. Não se simulam ondas, magnetismo nem clock de 50 MHz.
O símbolo é exclusivo de simulação: sem footprint, excluído de BOM/PCB/posição.
Ainda não há um modelo físico completo do encapsulamento LAN8742A.

Propriedades: transporte `nat`/`tap`, interface TAP, porta local, IP/porta do
firmware, protocolo TCP/UDP, autorização de saída e endereço MDIO. NAT usa a rede
fixa `10.0.2.0/24`; endereços de dispositivo aceitos são `10.0.2.4..254`.
Alterar a propriedade IP configura o encaminhamento; o firmware deve usar o
mesmo endereço, configurado estaticamente ou via DHCP. Uma interface exporta uma
porta por vez; interfaces independentes podem usar outras portas/MCUs.

## Autorização e ciclo de vida

A presença de um MCU Ethernet não pede permissão. Somente um componente Host
solicita acesso. Abrir o projeto não abre interfaces. O primeiro ponto aceito
de Play ativa apenas o plano autorizado. Negar cancela o início. O escopo inclui
portas, protocolo, IP, interface, PHY e todas as opções efetivas. Stop fecha os
sockets e revoga a permissão; reconfigurar exige nova autorização.

Por padrão, NAT permite apenas respostas à porta localhost listada; saídas para
rede/Internet e encaminhamento DNS ficam bloqueados. Para TCP, usa o modo restrito
da libslirp. Como esse modo também descarta UDP de hostfwd, o encaminhamento UDP
usa um filtro de frames: somente o caminho IPv4/UDP inverso de clientes observados
na porta aprovada é permitido, além de ARP e DHCP internos. São até 64 clientes,
com expiração de 30 s simulados; fragmentos, opções IPv4 e VLANs são descartados
nesse modo. Não há liberação implícita de outras conexões.

Ativar `Allow outbound network / Internet = 1` permite TCP/UDP/DNS de saída e
isso aparece expressamente na janela. Destinos de loopback do host continuam
bloqueados pela libslirp; o encaminhamento autorizado permanece disponível.
NAT não oferece acesso direto a arquivos, TFTP, comandos, guestfwd, drivers ou
configuração automática de rede do sistema. HTTPS/MQTT são protocolos a cargo
do firmware e dependem dos demais recursos/instruções que ele utilizar.

Pause mantém sockets e filas limitadas; entrada só chega ao MCU quando o tempo
simulado volta a avançar. O relógio de protocolos da libslirp recebe o tempo
simulado confirmado, inclusive para congelar retransmissões durante Pause.
Aplicações reais continuam contando tempo e podem expirar se a simulação estiver
lenta. O serviço limita a execução a no máximo 1× em relação ao relógio real;
não acelera o interpretador para alcançar tempo real.

`tap` envia frames para uma interface Linux preparada separadamente, com as
permissões, IP, rotas e eventual NAT escolhidos pelo usuário. Não cria interfaces
nem altera firewall/rotas. TAP Windows e interligação de MCUs de domínios
distintos por um switch virtual compartilhado ainda não estão implementados.

## Contrato e cobertura

O modelo declara `runtime.options.ethernet` com candidatos de pinos por papel.
`HOST_INTERFACE_RUNTIME` encontra as conexões pelos nets, sem testar o nome ou
família da MCU. O runtime implementa `networkExchange(frames, link)` e entrega
frames TX `{at, bytes}`. O C++ valida tamanho, conteúdo e timestamp antes de
qualquer I/O. Esse caminho só funciona na fronteira aceita, sem prefetch pendente.
O mesmo contrato permite futuros MACs/PHYs; não implementa periféricos Wi-Fi ESP.

Implementados: MAC enable/filtros de destino, endereços MAC, hash multicast,
MDIO, descritores normais/enhanced, listas encadeadas/ring e dois buffers,
OWN/FS/LS, polling, interrupção ETH, W1C, falhas de barramento DMA e checksums
IPv4/TCP/UDP/ICMP. DMA alcança somente SRAM acessível ao barramento, sem CCM/MMIO.
Uma lista TX sem descritor disponível suspende o DMA até um Transmit Poll Demand,
como especificado no RM0090; limpar TBU por W1C não retoma a transmissão. Uma
fila RX vazia também dispensa consultas periódicas. A chegada de frames e os
comandos do firmware publicam seus próprios prazos no agendador.
Frames têm 14..1518 bytes, sem FCS no transporte externo. Filas locais de frames
são limitadas, com descarte/erro quando não há espaço.

Ainda pendentes: MII, PTP/timestamps, wake-on-LAN/PMT, filtros de origem, jumbo,
FCS fornecido manualmente pelo firmware, temporização fiel de barramento,
colisões e flow-control Ethernet físico. MMC/estatísticas detalhadas são
parciais. Não há prova de conformidade integral com todos os firmwares CubeIDE.

Validação: firmware HAL/lwIP em Node e no worker QuickJS real; ARP, UDP binário,
ICMP, checksums, MDIO, gating/falhas DMA; cliente TCP HTTP e socket UDP reais,
Pause/Resume/Stop e rejeição de configuração sem autorização. Os testes de
NAT dependem da libslirp; o fixture não precisa de compilador para executar.

Fontes primárias: [ST RM0090](https://www.st.com/resource/en/reference_manual/dm00031020-stm32f405415xx-stm32f407417xx-stm32f427437xx-and-stm32f429439xx-advanced-armbased-32bit-mcus-stmicroelectronics.pdf),
[ST HAL ETH v1.8.3](https://github.com/STMicroelectronics/stm32f4xx-hal-driver/tree/v1.8.3),
[lwIP 2.2.1](https://github.com/lwip-tcpip/lwip/tree/STABLE-2_2_1_RELEASE),
[libslirp 4.9.1](https://gitlab.freedesktop.org/slirp/libslirp/-/tree/v4.9.1).
