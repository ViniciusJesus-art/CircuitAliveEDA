# Teste avançado: Terminal UART STM32 (TCP) / Advanced test: STM32 UART terminal (TCP)

**Adaptador de teste / Test abstraction.** Este exemplo simplifica o transporte; não emula um controlador Ethernet, conversor USB–UART completo ou CPU/rádio ESP. Para a ligação correspondente ao hardware, veja os exemplos com conector USB ou PHY LAN8742A.

Eco UART bidirecional executado pelo firmware STM32 real.

Abra `terminal_tcp.kicad_pro`, abra o esquemático e pressione Play. Os arquivos necessários estão nesta pasta; firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada. O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.

Play pede autorização antes de abrir recursos externos. Negar cancela a simulação. Os destinos padrão são locais; Pause mantém conexões e Stop fecha e revoga a permissão.

Após Play, execute `python3 terminal.py`. Destino: 127.0.0.1:7778; o programa é um terminal externo, não inicia automaticamente.

After Play run `python3 terminal.py`. Destination: 127.0.0.1:7778. The external terminal never runs automatically.

## English

Bidirectional UART echo from real STM32 firmware.

Open `terminal_tcp.kicad_pro`, open the schematic and press Play. All required firmware and memory images are included and use relative paths. No compiler or download is needed. Examples open directly. Use Save as to keep a separate working version.

Play requests authorization before opening external resources. Deny cancels the simulation. Defaults use localhost; Pause retains connections, Stop closes them and revokes access.

Cobertura STM32 experimental. / STM32 coverage is experimental.
