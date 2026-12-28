# STM32 alternate function data

The F427 routes embedded in `simulation/runtime/stm32-devices.js` are derived
from STMicroelectronics' BSD-3-Clause `STM32_open_pin_data` repository:

https://github.com/STMicroelectronics/STM32_open_pin_data/blob/master/mcu/IP/GPIO-STM32F427_gpio_v1_0_Modes.xml

Source SHA-256: `7f324a063f74f138a0448332d7103fc5dde57af6c36bec9d39935ae06d59cc85`.
Source copyright: 2021 STMicroelectronics. The repository's license is retained
here and installed with the application. USART/UART (including CK), SPI, I2C, TIM,
CAN, DCMI and SAI
signal mappings for ports A through I are included. Package descriptors limit
the available physical pins independently of this alternate function table.
