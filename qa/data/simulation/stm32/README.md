# STM32 HAL firmware fixtures

`main.c` is compiled as Cortex-M3/F103 and Cortex-M4/F427 soft-float firmware.
It uses unmodified ST HAL GPIO, RCC and Cortex routines, CMSIS startup system
initialization, an initialized SRAM marker, SysTick, EXTI0 and TIM2 interrupts.
PC13 toggles after `HAL_Delay(1)`, PB5 mirrors physical PA0, PB6 toggles on PA0
edges and PB7 toggles on TIM2 update. PA0 has the internal pull-down enabled.
The external oscillator is 8 MHz; PLL yields 72 MHz / 168 MHz respectively.

`io.c` adds UART/SPI peer exchange, ADC scan with DMA/interrupt and TIM1 PWM.
The GPIO configuration is locked with HAL_GPIO_LockPin; attempts to change it
must leave the output pins usable. PB8/PB9/PB10 report successful UART/SPI/ADC results; PA8 is 1 kHz PWM. The F427
IO fixture uses hard-float (`fpv4-sp-d16`) and verifies FP32 state across SysTick
interrupts, reporting its arithmetic result on PB11. `dac.c` adds a hard-float
F427 HAL DAC fixture: PA4 switches between codes 1024 and 3072 after HAL delays,
so worker tests can verify output voltage with a physical resistive load.

`expanded.c` uses ST HAL CAN loopback, DMA2D RGB565 fill, MPU read-only
permissions with a real MemManage handler, STOP/EXTI wake and STANDBY/WKUP.
SRAM words at 0x20001000 record the results; PA0 drives both wake-up phases.
It is tested in Node and the production QuickJS runtime. Use `--family f4 --variant expanded` to regenerate only this fixture.

The checked-in ELF and HEX files make testing independent of compilers/network.
`build.py --help` describes the external source layout and pinned revisions.
Build with Arm GNU Toolchain 14.3.Rel1 (`arm-none-eabi-gcc` 14.3.1). All includes
and sources for CMSIS should be placed in a single `--cmsis` directory; pass
the two HAL repository roots with `--hal-f1` and `--hal-f4`. Only development
regeneration requires those dependencies. The linker uses 64 KiB Flash / 20 KiB
RAM for both small fixtures, which fit inside both target devices.

Sources: [CMSIS Core 5.9.0](https://github.com/ARM-software/CMSIS_5/tree/5.9.0/CMSIS/Core/Include),
[ST F1 CMSIS](https://github.com/STMicroelectronics/cmsis-device-f1/tree/c8e9a4a4f16b6d2cb2a2083cbe5161025280fb22),
[ST F4 CMSIS](https://github.com/STMicroelectronics/cmsis-device-f4/tree/8c79dcf2f1d866d139a5d66240083ae6194b6dd1),
[F1 HAL v1.1.10](https://github.com/STMicroelectronics/stm32f1xx-hal-driver/tree/v1.1.10),
[F4 HAL v1.8.3](https://github.com/STMicroelectronics/stm32f4xx-hal-driver/tree/v1.8.3).

The local test source is GPL-3.0-or-later. ST code retains its BSD license
(`ST-LICENSE.txt`). CMSIS Core headers retain Apache-2.0 (`CMSIS-LICENSE.txt`),
copyright Arm Limited. Toolchain support routines, if linked, use the GCC
Runtime Library Exception. These fixtures are test data and are not installed
as part of the application runtime.
