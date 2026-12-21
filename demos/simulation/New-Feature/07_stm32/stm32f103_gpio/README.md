# STM32F103: GPIO e interrupções / STM32F103 GPIO and interrupts

Firmware ST HAL real: PC13, entrada PA0, EXTI e TIM2.

Abra `stm32f103_gpio.kicad_pro`, abra o esquemático e pressione Play. Os arquivos necessários estão nesta pasta; firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada. O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.

Este exemplo não usa a Host Bridge e não pede autorização de conexão externa.

SW1 controla PA0. PB5 espelha a entrada; PB6 muda por EXTI; PB7 muda por TIM2.

SW1 controls PA0. PB5 mirrors it; PB6 toggles on EXTI; PB7 toggles on TIM2.

## English

Real ST HAL firmware: PC13, PA0 input, EXTI and TIM2.

Open `stm32f103_gpio.kicad_pro`, open the schematic and press Play. All required firmware and memory images are included and use relative paths. No compiler or download is needed. Examples open directly. Use Save as to keep a separate working version.

This example does not use Host Bridge and requires no external connection authorization.

Cobertura STM32 experimental. / STM32 coverage is experimental.
