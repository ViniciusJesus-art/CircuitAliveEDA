# Arduino IDE: upload e Monitor Serial / Arduino IDE upload and Serial Monitor

Grave um sketch real pela Arduino IDE diretamente no Uno R3 simulado.

Abra `arduino_ide.kicad_pro`, abra o esquemático e pressione Play. Os arquivos necessários estão nesta pasta; firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada. O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.

Play pede autorização antes de abrir recursos externos. Negar cancela a simulação. Os destinos padrão são locais; Pause mantém conexões e Stop fecha e revoga a permissão.

Linux. Play configura a integração automaticamente na primeira execução; instale Arduino AVR Boards e reinicie a IDE. Selecione CircuitAlive Uno R3 (simulation) e a porta CircuitAlive. O sketch de teste está em UnoUpload/. Play inicial carrega initial.hex (LED ligado); uploads ficam salvos em firmware/circuitalive e são retomados. Monitor Serial: 9600 baud. Pause recusa gravações; retome antes de Upload.

Linux. Play sets up the integration automatically on the first run; install Arduino AVR Boards and restart the IDE. Select CircuitAlive Uno R3 (simulation) and its CircuitAlive port. Upload UnoUpload/; Serial Monitor: 9600 baud. Uploads are saved in firmware/circuitalive and restored on subsequent runs. Resume before uploading.

## English

Upload a real sketch from Arduino IDE to the simulated Uno R3.

Open `arduino_ide.kicad_pro`, open the schematic and press Play. All required firmware and memory images are included and use relative paths. No compiler or download is needed. Examples open directly. Use Save as to keep a separate working version.

Play requests authorization before opening external resources. Deny cancels the simulation. Defaults use localhost; Pause retains connections, Stop closes them and revokes access.


Uploads pela IDE ficam salvos em `firmware/circuitalive/` por placa e são retomados
na próxima simulação, inclusive após reiniciar os programas. A primeira execução
configura a integração automaticamente com progresso; se necessário, selecione a
pasta Sketchbook indicada nas preferências da Arduino IDE. A autorização das
conexões continua sendo solicitada a cada execução. Desative o upload pela IDE
nas propriedades para simular sem conexão externa.
