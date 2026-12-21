# Diagnóstico USB: firmware sem pilha USB / USB diagnostic: firmware without a USB stack

Pinagem USB preparada e inspeção do estado do backend. Este firmware não implementa USB; use os exemplos USB CDC para testar a ponte.

Abra `usb_diagnostico.kicad_pro`, abra o esquemático e pressione Play. Os arquivos necessários estão nesta pasta; firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada. O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.

Play pede autorização antes de abrir recursos externos. Negar cancela a simulação. Os destinos padrão são locais; Pause mantém conexões e Stop fecha e revoga a permissão.

**Diagnóstico, não dispositivo USB funcional.** Host Interfaces deve mostrar aguardando descritores do firmware. VBUS=5 V; STM32 separado em 3,3 V. D+/D− ligam PA12/PA11. Firmware HAL pisca PC13, não implementa USB. Nenhum CDC/HID aparecerá no sistema.

**Diagnostic only.** Host Interfaces waits for firmware USB descriptors. No CDC/HID device will enumerate.

## English

Prepared USB pin wiring and backend status inspection. This firmware does not implement USB; use the USB CDC examples to test the bridge.

Open `usb_diagnostico.kicad_pro`, open the schematic and press Play. All required firmware and memory images are included and use relative paths. No compiler or download is needed. Examples open directly. Use Save as to keep a separate working version.

Play requests authorization before opening external resources. Deny cancels the simulation. Defaults use localhost; Pause retains connections, Stop closes them and revokes access.

Cobertura STM32 experimental. / STM32 coverage is experimental.
