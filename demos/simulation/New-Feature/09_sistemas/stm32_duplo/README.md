# Dois STM32: UART, SPI, ADC/DMA e PWM / Two STM32s: UART, SPI, ADC/DMA and PWM

F103 mestre e F427 escravo trocam UART/SPI; LEDs indicam ADC DMA e cálculo com FPU.

Abra `stm32_duplo.kicad_pro`, abra o esquemático e pressione Play. Os arquivos necessários estão nesta pasta; firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada. O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.

Este exemplo não usa a Host Bridge e não pede autorização de conexão externa.

PB8=UART, PB9=SPI, PB10=ADC/DMA; PB11 no F427=FPU. PA8=PWM 1 kHz/25%. V2=1,65 V; V3=0,825 V. A simulação interpretada pode executar abaixo do tempo real.

PB8=UART, PB9=SPI, PB10=ADC/DMA; F427 PB11=FPU. PA8=1 kHz/25% PWM. Interpreted execution may be slower than real time.

## English

F103 master and F427 slave exchange UART/SPI data; ADC DMA and hard-float result LEDs show completion.

Open `stm32_duplo.kicad_pro`, open the schematic and press Play. All required firmware and memory images are included and use relative paths. No compiler or download is needed. Examples open directly. Use Save as to keep a separate working version.

This example does not use Host Bridge and requires no external connection authorization.

Cobertura STM32 experimental. / STM32 coverage is experimental.
