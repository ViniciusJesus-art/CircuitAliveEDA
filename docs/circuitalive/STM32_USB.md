# USB STM32 e Host Bridge

O caminho USB funcional liga o controlador USB do firmware à Host Bridge por
transações, sem reproduzir cada bit da forma de onda diferencial de 12 Mbit/s e sem substituir USB por uma UART.
D+/D− do Host USB devem estar diretamente nas redes PA12/PA11 de um único STM32
compatível. O MCU usa sua alimentação de 3,3 V; VBUS do Host fornece 5 V separado.

O roteamento é independente do nome do chip: o modelo declara em
`runtime.options.usb` os IDs de seus pinos `dp`/`dm`, e o runtime fornece o método
`usbExchange`. A infraestrutura central resolve a conexão pelas redes do
esquemático; novos modelos podem reutilizar esse contrato sem inserir chamadas
a sockets ou ao sistema operacional no código de cada MCU.

## Cobertura atual

| Bloco | Implementação |
|---|---|
| STM32F103 | USB FS device, oito endpoints bidirecionais, PMA de 512 bytes, BTABLE, STAT/DTOG/CTR, reset, SOF e interrupção USB LP |
| STM32F427 | OTG_FS em modo device/full-speed e PHY interno, quatro endpoints, RX/TX FIFO, máscaras/flags, reset, enumeração, SOF e interrupção OTG_FS |
| Transferências | SETUP, estágios de dados/status de controle, IN/OUT bulk e interrupt, múltiplos pacotes, NAK funcional, STALL, cancelamento e reset |
| Descritores | Device, Configuration, String e demais respostas vêm do firmware; VID/PID não são inventados pelo componente |
| Backend | Servidor USB/IP v1.1.1 não bloqueante em IPv4 localhost; descoberta, importação, SUBMIT/UNLINK e respostas |
| Segurança | Autorização por execução com endereço/porta exatos; não permite expor USB/IP fora de 127.0.0.1; não executa comandos do sistema |

O backend descobre os descritores consultando o firmware antes de abrir a porta
TCP. Mostra `awaiting-firmware-descriptors` enquanto o firmware não responde,
`listening` quando exportável e `connected` quando um cliente importa o dispositivo.
Um símbolo sem controlador compatível nas duas redes informa indisponibilidade.
Projetos antigos podem manter os campos preparatórios `vid`/`pid`; eles são
aceitos por compatibilidade e não substituem os descritores do firmware.
A desconexão de um cliente não encerra a simulação; outra importação faz reset USB.
Filas são limitadas. Pause mantém a conexão e acumula solicitações sem avançar o
firmware; Stop fecha sockets e revoga o acesso. Respostas podem exceder os timeouts
do cliente quando a simulação roda muito abaixo do tempo real.
Transferências pendentes publicam um prazo próprio de processamento no motor,
inclusive com interrupções SOF mascaradas e a CPU em WFI. Assim, a conclusão
de endpoints não depende de recalcular USB a cada instrução do interpretador.

Ainda faltam: host/OTG, OTG_HS/ULPI, DMA USB, endpoints isócronos, buffers duplos
F103 e fidelidade de todos os detalhes do silício. Bits auxiliares não constituem
cobertura completa de todos os modos. O backend inicial exige EP0 de 64 bytes,
uma configuração exportada e endpoints de até 64 bytes. Após reset elétrico/firmware, pode ser necessário refazer o attach USB/IP.
A topologia inicial reconhece conexão direta por redes; não segue resistores em série nem chaves USB.

CDC é validado com firmware real ST HAL PCD nos dois chips. O transporte não fixa
uma classe USB, mas HID, MIDI, Mass Storage e protocolos personalizados precisam
de firmware e testes adicionais antes de serem anunciados como validados.
O adaptador UART do FT232RL continua sendo uma abstração do lado UART: este
trabalho não emula seu controlador USB, EEPROM ou D2XX.

## Reconhecimento pelo sistema operacional

USB/IP permite que um controlador host virtual importe o dispositivo e que o
sistema carregue seus drivers USB normais. **Esse controlador precisa estar
instalado e a importação é explícita.** Play sozinho não carrega módulos de kernel,
não instala drivers e não cria automaticamente uma porta CDC.

No Linux, com USB/IP e `vhci_hcd` previamente preparados pelo administrador:

```sh
usbip list -r 127.0.0.1
usbip attach -r 127.0.0.1 -b 1-1
```

A anexação pode exigir privilégios. Depois dela, o driver CDC do sistema pode
criar sua porta serial. No Windows é necessário um cliente e controlador host
virtual USB/IP compatível, instalado separadamente. Compilação/execução no
Windows e anexação real ao kernel Linux ainda não foram validadas neste ambiente.
Não é fornecido um driver UDE, Raw Gadget ou Dummy HCD nesta etapa. Esses backends
continuam possíveis através da mesma fronteira de transações.

O exemplo inclui `usbip_probe.py`, que importa o dispositivo em espaço de usuário,
lê descritores e testa eco binário. Ele não cria dispositivos no sistema e não
substitui um teste do driver CDC ou do controlador virtual.

## Validação e recursos

Os firmwares e fontes estão em `qa/data/simulation/stm32_usb`. Usam os drivers
PCD/LL oficiais da ST e um manipulador CDC em C, sem hooks do simulador. As imagens
ELF/HEX/BIN são distribuídas prontas; suas licenças ST/CMSIS estão preservadas.
Há exemplos F103 e F427 em `demos/simulation/New-Feature/08_host_interfaces`.

```sh
node qa/tests/cli/test_stm32_usb.cjs
build/circuitalive/qa/tests/spice/qa_interactive_sim --run_test=HostUsb*
```

O teste C++ usa sockets reais e o worker/ngspice: negação sem aprovação, consulta
USB/IP, descritores produzidos pelo firmware, CDC binário com múltiplos pacotes,
cancelamento, Pause/Resume e fechamento. Não comprova enumeração pelo kernel.

Referências primárias: [protocolo USB/IP do kernel Linux](https://docs.kernel.org/usb/usbip_protocol.html),
[ST RM0008](https://www.st.com/resource/en/reference_manual/rm0008-stm32f101xx-stm32f102xx-stm32f103xx-advanced-arm-based-32-bit-mcus-stmicroelectronics.pdf),
[ST RM0090](https://www.st.com/resource/en/reference_manual/dm00031020-stm32f405415xx-stm32f407417xx-stm32f427437xx-and-stm32f429439xx-advanced-armbased-32bit-mcus-stmicroelectronics.pdf)
e [driver PCD oficial ST F4](https://github.com/STMicroelectronics/stm32f4xx-hal-driver/blob/v1.8.3/Src/stm32f4xx_hal_pcd.c).
