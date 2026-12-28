# Simulação STM32 — cobertura experimental

O STM32 usa a mesma seleção de modelo, recursos por instância, worker QuickJS e
ponte elétrica dos ATmega. O interpretador ARM fica em `cortex-m.js`; os mapas
e capacidades dos chips ficam em `stm32-devices.js`. Os módulos `stm32-serial.js`,
`stm32-analog-dma.js`, `stm32-timers.js`, `stm32-system.js`, `stm32-usb.js` e
`stm32-ethernet.js`, `stm32-can.js`, `stm32-storage.js`, `stm32-media.js` e
`stm32-protection.js` implementam periféricos e proteção;
`stm32.js` integra registradores, interrupções, tempo e pinos físicos. O aplicativo
instalado não precisa de Node, Python, compilador ARM, STM32CubeIDE ou emulador externo.

## Modelos iniciais

| Símbolos KiCad associados | Flash | SRAM | Encapsulamento |
|---|---:|---:|---|
| STM32F103C8Tx / CBTx | 64 / 128 KiB | 20 KiB | LQFP48 |
| STM32F103R8Tx / RBTx | 64 / 128 KiB | 20 KiB | LQFP64 |
| STM32F427VGTx / VITx | 1 / 2 MiB | 192 KiB + 64 KiB CCM | LQFP100 |
| STM32F427ZGTx / ZITx | 1 / 2 MiB | 192 KiB + 64 KiB CCM | LQFP144 |

São alvos exatos. O nome genérico `stm32f103` não escolhe uma capacidade nem
assume compatibilidade com versões de alta densidade. As pinagens vêm dos
símbolos correspondentes das bibliotecas distribuídas. Os perfis não alteram
a biblioteca de componentes nem o firmware original.

## Usar firmware do STM32CubeIDE

1. Escolher o símbolo correspondente ao chip e seu modelo de simulação STM32.
2. Em **Component data files**, selecionar o `.elf` produzido pelo build do
   CubeIDE, ou um `.hex`/`.bin` do mesmo build. Usar endereço de carga zero no
   diálogo para uma imagem normal ligada em `0x08000000`.
3. Conectar VDD/VSS e VDDA/VSSA, VREF+ quando disponível e VBAT para retenção
   do RTC. Manter BOOT0 em LOW e NRST em HIGH. O modelo tem pull-up de
   reset. Os VDD e VSS repetidos representam os mesmos trilhos internos.
4. Configurar `clock_hz` com a frequência do oscilador **HSE**, normalmente
   8 MHz no exemplo. O firmware configura PLL, HCLK e APB pelo RCC. O reset usa
   HSI de 8 MHz no F103 e 16 MHz no F427.
5. Iniciar a simulação. O firmware deve usar somente a cobertura abaixo.

Para conectar o depurador do CubeIDE diretamente à CPU simulada, habilitar
`gdb_enabled=1` e configurar `gdb_port` no modelo. O servidor GDB da Host Bridge
oferece breakpoints, passos, registradores, memória e download de Flash em
localhost no Linux/Windows. Veja [STM32_GDB.md](STM32_GDB.md) para configuração,
validação e limites de sincronização.

O ELF deve ser ARM ELF32, little-endian e executável. O carregador usa os
segmentos `PT_LOAD` e seus endereços físicos, preservando o conteúdo `.data`
guardado em Flash para a cópia de inicialização para SRAM. BSS fica a cargo
do startup. Seções de depuração não são carregadas. HEX usa endereços absolutos;
BIN começa no início da Flash, com offset opcional. Endereços fora da capacidade,
conflitos, ELF de outra arquitetura e registros HEX corrompidos geram erro sem
substituir parcialmente a imagem. Imagens ligadas para bootloaders com vetores
fora do início da Flash precisam incluir o bootloader e a tabela inicial.

Isso reconhece o **formato de arquivo**, sem deduzir o chip a partir dele. Um ELF
ARM não identifica de modo confiável a variante STM32 nem prova que todos os
periféricos usados estão implementados.

## Cobertura implementada e limites por modo

| Bloco | Cobertura funcional |
|---|---|
| Ethernet (F427) | MAC/DMA RMII, MDIO/PHY virtual, descritores normais/enhanced, interrupções e checksums; firmware HAL/lwIP validado com HTTP/UDP real via Host Bridge NAT. MII/PTP/PMT e modos avançados pendentes. |
| CPU | Thumb/Thumb-2 usado por CMSIS/HAL, IT, pilhas, acessos de memória, operações inteiras, divisão, exclusivas e bit-band. Instruções adicionais ainda podem gerar erro. |
| F427 Cortex-M4F | FP32: aritmética, divisão, raiz, FMA, comparação, conversão inteiro/float, FP16 e ponto fixo, transferências e FPSCR; modos de arredondamento, NaN e flush-to-zero. DSP inclui saturação, SIMD/GE/SEL e multiplicações selecionadas. |
| Exceções | MSP/PSP, alinhamento, prioridades NVIC de quatro bits, agrupamento AIRCR, máscaras, SVC/PendSV e SysTick. Contexto FP estendido com salvamento imediato ou tardio (FPCCR.LSPEN/LSPACT/FPCAR). Falhas de permissão/XN, instrução indefinida, alinhamento e divisão por zero usam MemManage/UsageFault ou escalonamento para HardFault. |
| Memórias | Flash e alias de boot, SRAM e CCM do F427. Backup SRAM F427 de 4 KiB com clock RCC, retenção em reset e perda quando VDD/VBAT faltam. Programação e erase de Flash com unlock, busy/EOP/erros, setores/páginas e espera da CPU no banco ocupado. Option bytes persistem em reset: unlock/programação, WRP por setor/grupo de páginas e bloqueio de acesso à Flash pelo depurador com RDP; retorno RDP 1→0 apaga a Flash. O comportamento de proteção ainda não é completo. O arquivo original não é modificado. |
| RCC/GPIO | HSI/HSE/PLL, divisores HCLK/APB, clock gating, mapas F1/F4, IDR elétrico, ODR/BSRR/BRR, push-pull/open-drain, pulls de aproximadamente 30 kΩ, AFIO remap, AFR e sequência LCKR para trava de configuração. Osciladores/regulador ficam prontos idealmente. |
| EXTI | Seleção AFIO/SYSCFG, bordas, flags e interrupções; eventos EMR despertam WFE e também acionam os triggers ADC/DAC implementados. |
| Timers | TIM1–4 no F103; TIM1–14 no F427. Contagem ascendente/descendente/central, PSC/ARR/CCR e preload, update/compare/capture, PWM, interrupções e DMA. Timers avançados têm saída complementar, dead-time e break. Há suporte funcional a encoder e fontes externas/escravas, ainda sem validação de todas as combinações de filtros/triggers. |
| USART/UART | USART1–3 no F103; mais UART4/5/7/8 e USART6 no F427. TX/RX assíncronos, 8/9 bits, paridade, stop bits, baud rate, buffer TX, framing/paridade/overrun, IDLE, interrupções e DMA. RTS/CTS ativo em LOW nos USART com esses pinos, remaps/AF e interrupção por mudança de CTS. Há clock síncrono CK, break LIN e recepção half-duplex no pino TX, com validação parcial desses modos. |
| SPI | SPI1/2 no F103; SPI1–6 no F427. Controlador e alvo, quatro modos, duas ordens de bits, 8/16 bits, NSS/SSM, CRC, bidirecional, receive-only, flags, interrupções e DMA. I²S Philips/MSB/LSB possui engine de bits; MCLK, PCM e I2Sext pendentes. |
| I²C | I2C1/2 no F103; mais I2C3 no F427. Controlador/alvo de 7/10 bits, START/repeated START/STOP, escrita/leitura, ACK/NACK, clock stretching e arbitragem pelas linhas resolvidas. Combinações RX com POS/LAST e DMA ainda exigem validação específica no adaptador STM32. |
| ADC | ADC1/2 no F103; ADC1/2/3 no F427. Sequências regulares/injetadas, scan, contínuo/descontínuo, sample time, alinhamento/resolução, calibração F1, watchdog analógico, triggers, interrupções e DMA. Conversões dual/triple simultâneas e intercaladas reutilizam os ADCs; combinações de triggers e todos os formatos DMA multimodo ainda precisam de validação. Temperatura/Vref internos usam valores nominais. |
| DMA | Sete canais DMA1 no F103; oito streams por DMA1/2 no F427, CHSEL, tamanhos/incrementos, HT/TC/erro, circular, double buffer e memória para memória. CCM é inacessível ao DMA. FIFO/bursts não reproduzem contenção e temporização do barramento. |
| DAC F427 | Dois canais em PA4/PA5, dados de 8/12 bits, saída analógica, triggers software/timer/EXTI, DMA/underrun e geradores funcionais de ruído/triângulo. |
| USB FS device | F103: PMA/BTABLE, oito endpoints e USB LP IRQ. F427: OTG_FS, quatro endpoints, RX/TX FIFO e OTG_FS IRQ. Controle, bulk/interrupt e SOF; [cobertura e limites](STM32_USB.md). |
| bxCAN | CAN1 no F103; CAN1/2 no F427. Três mailboxes TX, dois FIFOs RX, filtros de 16/32 bits compartilhados, IDs padrão/estendidos, RTR, CRC/stuffing, loopback, interrupções e comunicação por pinos RX/TX. ACK depende de outro controlador. Sinalização de erros e recuperação de bus-off ainda não têm conformidade completa. |
| SDIO/FMC (F427) | SDIO com cartão SDHC virtual explicitamente conectado: comandos de inicialização, leitura/gravação de blocos, FIFO, DMA, timeout e IRQ. FMC usa bancos explícitos de SRAM/SDRAM, com inicialização SDRAM, write-protect e self-refresh/power-down funcionais. Não representa os barramentos elétricos de memória nem um cartão SD físico. |
| DMA2D/DCMI (F427) | DMA2D assíncrono com fill/copy/PFC/blend, CLUT, stride, interrupções e erros. DCMI amostra dados/clock/sincronismos nos pinos, empacota pixels, recorta, captura snapshot e solicita DMA/IRQ. Sincronismo embutido/JPEG ainda incompleto. |
| SAI (F427) | Blocos A/B, master/slave TX/RX, bits, slots, frame sync, FIFO, DMA e IRQ; transmissão elétrica master→slave testada. MCLK, sincronização entre blocos e protocolos especiais pendentes. |
| MPU (F427) | Oito regiões ARMv7-M, prioridade, sub-regiões, permissões privilegiadas, XN e mapa de fundo. Verifica acessos da CPU; DMA/depurador têm caminhos separados. |
| Sistema | CRC32, watchdog independente e de janela, causas de reset; RTC contador F1/calendário BCD F4, alarmes, wake-up e registradores de backup. RTC mantém estado em reset elétrico, com relógio ideal. |
| Alimentação/reset | NRST e faixa de alimentação controlam execução/liberação dos pinos; RAM é retida no reset elétrico. Reset da sessão restaura imagens e memórias. STOP congela CPU/SysTick/APB e desperta por EXTI; STANDBY libera pinos, perde SRAM e reinicia por WKUP/RTC. SLEEPONEXIT, flags de alimentação e watchdog independente são funcionais. Transições analógicas e consumo usam aproximações. |

**Ainda não cobre todas as funções nem todos os modos do F103/F427.** Continuam
pendentes USB host/OTG/HS, isócrono/DMA/buffers duplos; Ethernet MII/PTP/PMT;
conformidade completa de erros/arbitragem/recuperação CAN; FMC NAND/NOR/PC-card;
barramentos elétricos SDIO/FMC; DCMI embedded-sync/JPEG completo; SAI síncrono,
MCLK/SPDIF/AC97 e extensões I²S; SWD/JTAG/watchpoints/trace; Flash OTP/PCROP,
boot dual-bank/DB1M e todos os efeitos de RDP; ADC injetado alternado e todos os
empacotamentos DMA multimodo; USART IrDA/smartcard, SPI TI e SMBus/PEC.
Outras instruções ARM/DSP e casos de falhas aninhadas ainda exigem cobertura.
Registradores auxiliares armazenados não garantem todos os efeitos do silício.
Os testes descritos abaixo são a referência da validação realizada.

O DAC usa um equivalente elétrico de Thévenin de **1 kΩ** entre os trilhos VCC/GND,
com tensão definida pelo código e VREF. A carga externa altera a tensão resolvida;
não há modelo detalhado de buffer, impedância por modo, ruído térmico, settling ou
limites de corrente do datasheet. O ADC amostra tensões mantidas na janela elétrica,
sem capacitor interno de sample-and-hold. Clocks LSE/LSI e Flash usam constantes
funcionais; tolerâncias, calibração física e consumo por instrução não são previstos.

O tempo é simulado e determinístico. Os custos por instrução são aproximações;
não se garante exatidão de ciclos ou velocidade de execução em tempo real.
Uma instrução é atômica e pode ultrapassar a janela elétrica por seu custo;
eventos futuros ficam retidos até a próxima janela. O período de entrada limita
a resolução de observação de bordas externas. Instruções Thumb comuns e acessos
a Flash/SRAM/CCM usam um interpretador nativo com orçamento de ciclos limitado.
As demais instruções e os periféricos continuam no runtime JavaScript. Laços
sem efeitos podem saltar repetições somente quando registradores, flags e a
geração de escritas na memória se repetem, até o próximo evento de hardware.
`options.nativeCPU=false` desativa esse caminho para comparação. A sincronização
preserva as barreiras de entrada e saída; circuitos estáticos podem agrupar CPUs
adormecidas até a primeira interrupção ou borda pendente. Não se reduz o clock
do firmware para melhorar a velocidade mostrada.

## Extensão e validação

Os controladores são compartilhados entre chips. Um novo encapsulamento com
uma das duas arquiteturas já implementadas pode fornecer no próprio `.casim`
`runtime.options.deviceProfile`, sem editar a CPU ou copiar os periféricos:

```json
{
  "deviceProfile": {
    "family": "stm32f427",
    "flash": 1048576,
    "sram": 196608,
    "ccm": 65536
  }
}
```

Esse objeto fica dentro de `runtime.options`; `runtime.device` deve ter um nome
exato e distinto. O descritor também precisa declarar os quatorze módulos,
memórias/capacidades de firmware, associação do símbolo e pinagem corretas.
Para F103 medium-density, o perfil aceita Flash de 64/128 KiB, SRAM de 20 KiB e
CCM zero; F427 aceita Flash de 1/2 MiB, SRAM de 192 KiB e CCM de 64 KiB.
A validação rejeita perfis incompatíveis. Cada novo chip precisa de conferência
do manual e testes de pinagem/firmware; outro mapa de registradores, outra CPU
ou outro periférico requer uma extensão compartilhada da família.
**Isso ainda não significa que qualquer STM32 possa ser acrescentado somente
com um arquivo de chip.** `CircuitAliveSTM32.capabilities` expõe a cobertura.

### Meios e memórias externos explícitos

No F427, `runtime.options.sdioCard` conecta um cartão virtual, por exemplo
`{"blocks": 4096, "readOnly": false}` (2 MiB). Sem essa opção, comandos com
resposta expiram por timeout. `initial` pode fornecer entradas
`{"block": 0, "data": [512 bytes]}`; blocos não gravados contêm `0xFF`.
A gravação fica na sessão e não altera arquivos do usuário.

`runtime.options.externalMemory` aceita uma lista como
`[{"type":"sram","bank":1,"bytes":65536},
{"type":"sdram","bank":1,"bytes":8388608}]`. Os bancos SRAM 1–4 começam em
`0x60000000` com passo de 64 MiB; os bancos SDRAM 1/2 em `0xC0000000` e
`0xD0000000`. O firmware precisa habilitar RCC/FMC e inicializar SDRAM.
As páginas são alocadas sob demanda; não há memória externa implícita.

BOOT0 é amostrado no reset: LOW seleciona Flash; HIGH com PB2/BOOT1 HIGH
seleciona SRAM. HIGH com PB2 LOW exige uma imagem explícita em
`runtime.options.systemFirmware` (lista de bytes da ROM fornecida pelo usuário,
até 2 KiB no F103 ou 30 KiB no F427). O runtime não contém uma cópia do
bootloader de fábrica. No F427, SYSCFG.MEMRMP também remapeia o alias de zero.

A [Host Bridge](HOST_BRIDGE.md) conecta os pinos UART desses modelos a PTY,
serial/COM e TCP/UDP. Há validação de firmware HAL por PTY e de uma resposta HTTP
gerada pelo próprio F103 por uma UART ligada a socket. O caminho USB FS device usa transações do firmware por USB/IP; o MAC/DMA Ethernet RMII do F427 conecta a pilha do firmware a NAT/TAP. Veja [STM32_USB.md](STM32_USB.md) e [STM32_ETHERNET.md](STM32_ETHERNET.md).

Os fixtures em `qa/data/simulation/stm32` são compilados com GCC ARM 14.3.1,
CMSIS e HAL oficiais da ST. Incluem PLL 72/168 MHz, SysTick/HAL_Delay, GPIO,
pull-down, trava GPIO por HAL, EXTI0, TIM2, UART/SPI entre dois micros, ADC scan com DMA/interrupção,
PWM e firmware hard-float com contexto FP em interrupção. Um fixture HAL DAC
valida tensão e carga no worker ngspice. `f427-expanded` usa os drivers HAL CAN,
DMA2D, MPU e PWR sem alteração: testa loopback, RGB565, um handler MemManage,
STOP/EXTI e STANDBY/WKUP com perda de SRAM tanto em Node quanto em QuickJS. ELF/HEX ficam versionados: executar os
testes não requer downloads nem compiladores ARM.

Testes JavaScript cobrem instruções/FP32/DSP, periféricos e comunicação por pinos;
os testes C++ usam QuickJS, carregador de firmware e o worker real, incluindo
níveis analógicos distintos e pull-down no cache elétrico. Não constituem prova
de conformidade completa com todos os modos descritos nos manuais.

```sh
node qa/tests/cli/test_stm32.cjs
node qa/tests/cli/test_stm32_peripherals.cjs
node qa/tests/cli/test_stm32_extended.cjs
node qa/tests/cli/test_stm32_debug.cjs
node qa/tests/cli/test_stm32_io.cjs
node qa/tests/cli/test_cortex_m_fpu.cjs
python3 qa/tests/cli/test_programmable_assets.py
cmake --build build/circuitalive --target qa_interactive_sim
build/circuitalive/qa/tests/spice/qa_interactive_sim --run_test=Stm32*,ProgrammableAnalogLevels*
```

Os quatorze módulos declarados nos `.casim` devem ser instalados na mesma ordem.
O protocolo IPC é versão **9** e a ponte nativa de pinos é versão **2**: atualizar
aplicativo, worker e módulo ngspice juntos e reiniciar o aplicativo.
O transporte omite somente o padding final `0xFF` e restaura o tamanho original
das imagens no worker; dois F427 com Flash de 2 MiB são testados juntos. O limite
de 8 MiB por mensagem IPC continua valendo para configurações muito grandes.

Referências dos mapas: [ST RM0008, STM32F1](https://www.st.com/resource/en/reference_manual/cd00171190-stm32f101xx-stm32f102xx-stm32f103xx-stm32f105xx-and-stm32f107xx-advanced-armbased-32bit-mcus-stmicroelectronics.pdf),
[ST RM0090, STM32F4](https://www.st.com/resource/en/reference_manual/dm00031020-stm32f405415xx-stm32f407417xx-stm32f427437xx-and-stm32f429439xx-advanced-armbased-32bit-mcus-stmicroelectronics.pdf)
e [Arm Cortex-M3 TRM](https://documentation-service.arm.com/static/6036810d5319e554d4ba108e).
