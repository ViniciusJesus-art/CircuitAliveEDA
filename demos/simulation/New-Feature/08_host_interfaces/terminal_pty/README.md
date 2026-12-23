# Teste avançado: Terminal UART STM32 (PTY Linux) / Advanced test: STM32 UART terminal (Linux PTY)

**Adaptador de teste / Test abstraction.** Este exemplo simplifica o transporte; não emula um controlador Ethernet, conversor USB–UART completo ou CPU/rádio ESP. Para a ligação correspondente ao hardware, veja os exemplos com conector USB ou PHY LAN8742A.

Eco UART bidirecional executado pelo firmware STM32 real.

Abra `terminal_pty.kicad_pro`, abra o esquemático e pressione Play. Os arquivos necessários estão nesta pasta; firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada. O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.

Play pede autorização antes de abrir recursos externos. Negar cancela a simulação. Os destinos padrão são locais; Pause mantém conexões e Stop fecha e revoga a permissão.

Linux: Play → autorizar → Host Interfaces mostra /dev/pts/N. Abra em um terminal serial 115200/8N1. No Windows selecione serial/virtual-com e um par COM previamente instalado.

Linux: open the PTY shown in Host Interfaces with a 115200/8N1 serial terminal. Windows requires an installed virtual COM pair selected in Simulation model.

## English

Bidirectional UART echo from real STM32 firmware.

Open `terminal_pty.kicad_pro`, open the schematic and press Play. All required firmware and memory images are included and use relative paths. No compiler or download is needed. Examples open directly. Use Save as to keep a separate working version.

Play requests authorization before opening external resources. Deny cancels the simulation. Defaults use localhost; Pause retains connections, Stop closes them and revokes access.

Cobertura STM32 experimental. / STM32 coverage is experimental.
