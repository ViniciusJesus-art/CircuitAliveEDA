# STM32 USB FS / USB CDC HAL firmware

Firmware real para STM32F103xB e STM32F427xx, sem chamadas específicas do simulador.
Usa os drivers ST HAL PCD/LL USB e um pequeno manipulador de requisições USB CDC:
Device/Configuration/String descriptors, SET_ADDRESS, SET_CONFIGURATION, status,
GET/SET_LINE_CODING, SET_CONTROL_LINE_STATE e eco binário nos endpoints 0x01/0x81.
EP0 tem 64 bytes; o descritor de configuração tem dois pacotes. EP0x82 é a
interface de notificação CDC, sem notificações espontâneas neste firmware.

As imagens ELF/HEX/BIN já estão compiladas. Os testes não requerem ferramentas.
Para reconstruir, use `build.py --gcc CAMINHO/arm-none-eabi-gcc --dependencies PASTA`,
com as pastas de desenvolvimento `hal-f1`, `hal-f4`, `device-f1`, `device-f4` e
`cmsis` (CMSIS_5). Versões: Arm GNU 14.3.rel1; ST HAL F1 v1.1.10; ST HAL F4
v1.8.3; CMSIS Core 5.9.0; cmsis-device-f1
c8e9a4a4f16b6d2cb2a2083cbe5161025280fb22; cmsis-device-f4
8c79dcf2f1d866d139a5d66240083ae6194b6dd1.

HAL e CMSIS preservam suas licenças BSD/Apache nos arquivos anexos. O código
`main.c` é GPL-3.0-or-later. Nenhum driver USB/IP, emulador externo ou toolchain
é distribuído com a aplicação por causa deste exemplo.

USB/IP exporta o dispositivo em localhost. Reconhecimento pelo sistema operacional
requer um controlador host virtual USB/IP já instalado e anexação explícita.
O teste Python usa o protocolo diretamente e não valida a enumeração pelo kernel.

English: real ST HAL PCD firmware, firmware-owned CDC descriptors and binary echo.
The HAL_Delay override uses WFI with SysTick on hardware as well as in simulation.
No simulator hooks. Standard USB/IP attachment requires a separately installed
virtual host-controller driver. Python probing alone does not enumerate an OS device.
