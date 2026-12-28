# Arduino Uno e display 16×2 / Arduino Uno and 16x2 LCD

Projeto do usuário com Uno, LCD paralelo e firmware Arduino já gravado.

Abra `Uno_Display_16x2.kicad_pro`, abra o esquemático e pressione Play. Os arquivos necessários estão nesta pasta; firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada. O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.

Play pede autorização antes de abrir recursos externos. Negar cancela a simulação. Os destinos padrão são locais; Pause mantém conexões e Stop fecha e revoga a permissão.

O firmware fornecido exibe `CircuitAliveEDA!` e uma indicação `Running`. Ajuste RV1 para o contraste. Este projeto mantém a integração Arduino IDE habilitada: Play pede autorização para a porta da placa. O binário enviado pelo usuário está em firmware/circuitalive/; não há sketch-fonte incluído neste projeto. A associação inicial também aponta para esse binário por caminho relativo, permitindo abrir uma cópia.

The supplied firmware displays CircuitAliveEDA! and a Running indicator. RV1 adjusts contrast. Arduino IDE integration is enabled; Play requests board port authorization. The user-uploaded binary is included; the sketch source was not supplied.

## English

User-created Uno project with a parallel LCD and preloaded Arduino firmware.

Open `Uno_Display_16x2.kicad_pro`, open the schematic and press Play. All required firmware and memory images are included and use relative paths. No compiler or download is needed. Examples open directly. Use Save as to keep a separate working version.

Play requests authorization before opening external resources. Deny cancels the simulation. Defaults use localhost; Pause retains connections, Stop closes them and revokes access.

