# STM32F427: USB CDC por USB/IP / STM32F427: USB CDC over USB/IP

Firmware ST HAL PCD real fornece os descritores USB e ecoa os dados CDC. Requer driver cliente USB/IP instalado.

Abra `stm32f427_usb_cdc.kicad_pro`, abra o esquemático e pressione Play. Os arquivos necessários estão nesta pasta; firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada. O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.

Play pede autorização antes de abrir recursos externos. Negar cancela a simulação. Os destinos padrão são locais; Pause mantém conexões e Stop fecha e revoga a permissão.

Play → autorizar a escuta local 127.0.0.1:3240 → aguarde listening. Com USB/IP e vhci_hcd já preparados no Linux, liste com `usbip list -r 127.0.0.1` e anexe com `usbip attach -r 127.0.0.1 -b 1-1`. A anexação pode exigir privilégios do sistema. Abra a porta CDC criada pelo sistema. Stop desconecta o dispositivo. Execute um exemplo por vez na porta padrão. O CircuitAlive não instala drivers nem carrega módulos de kernel. Windows requer cliente/controlador USB/IP compatível; não validado aqui. Sem driver, use o cliente de teste Python fornecido. Ele valida descritores e eco USB/IP, sem criar uma porta CDC no sistema.

Start Play, authorize localhost:3240, wait for listening, then explicitly attach with an installed USB/IP virtual host controller. Alternatively run `python3 usbip_probe.py` for a user-space protocol check. This check does not create an OS serial device.

## English

Real ST HAL PCD firmware owns USB descriptors and echoes CDC endpoint data. Requires an installed USB/IP client driver.

Open `stm32f427_usb_cdc.kicad_pro`, open the schematic and press Play. All required firmware and memory images are included and use relative paths. No compiler or download is needed. Examples open directly. Use Save as to keep a separate working version.

Play requests authorization before opening external resources. Deny cancels the simulation. Defaults use localhost; Pause retains connections, Stop closes them and revokes access.

Cobertura STM32 experimental. / STM32 coverage is experimental.
