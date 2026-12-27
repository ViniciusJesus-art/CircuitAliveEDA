# Arduino IDE integration

Linux and Windows support for `MCU_Module:Arduino_UNO_R3`, `Arduino_UNO_R2`,
`Arduino_Nano_v3.x` and `Arduino_Nano_v2.x`. The boards share the existing AVR
CPU/peripheral engine, with separate connector maps and programmer profiles. Bare AVR chips retain file-based firmware loading.
Other Arduino modules require their own CPU, board pin map and upload protocol;
Leonardo, Nano Every, ESP32 and RP2040 remain unsupported; they require their own
CPU/peripheral and upload implementation.

1. Press Play with a supported Arduino board. IDE upload is enabled by default;
   turn it off in the component properties for an entirely offline simulation.
2. Review and authorize the Host Bridge connections and firmware save location.
   On the first run, a progress dialog detects the Arduino IDE 2 sketchbook,
   installs board discovery, the upload adapter and Serial Monitor support.
   If detection fails, select **Sketchbook location** from Arduino IDE Preferences
   (not the circuit project or firmware directory). This choice is saved in
   `~/.circuitalive/arduino-integration.json`, outside the schematic. Later runs
   reuse the installation; updates and incomplete installations are repaired.
   Native and Flatpak IDE configuration locations are checked on Linux.
3. Arduino AVR Boards must be installed through Arduino Boards Manager. Restart
   the IDE after the first integration installation. This dependency is reused,
   not duplicated or automatically downloaded.
4. Select the matching **CircuitAlive … (simulation)** board and its **CircuitAlive** port in
   Arduino IDE 2. Upload normally; no manual HEX/BIN export is needed. The board
   must be powered. Serial Monitor uses the same port through the bundled adapter.

The integration is installed per OS user, independently of the project. Restarting
CircuitAlive or Arduino IDE does not require choosing its folder again. The virtual
port exists while the authorized simulation is running, so Stop or exiting
CircuitAlive removes it. Play creates a new discovered port. Connection authorization
is still required for each run; no imported schematic can mark itself trusted.

The optional firmware file initializes Play. Without a file, the board waits for
its first upload. Successful uploads replace application flash and reset the
target at a confirmed simulation boundary. Each complete, verified upload is saved
atomically as `firmware/circuitalive/<board-instance-identity>.bin` in the circuit's
project directory. The per-instance identity survives reference renumbering. The
last uploaded image supersedes the initial file on the next Play, including after
restarting the applications or moving the project with its firmware folder. Source
firmware files are never overwritten. Delete the saved board image to return to the
initial file, or disable IDE upload to use that initial file directly. Unsaved or
headless circuits with no project directory remain session-only, as disclosed by
consent. A failed save is reported as a failed upload and does not program the MCU.
Stop closes both endpoints and removes the discovery record, retaining saved firmware. An interrupted upload discards its
staged image and resets into the previous application. Multiple Uno modules have
independent serial ports, upload sockets, queues, state and discovery identities.

Pause retains the serial port and bounded receive queues, but refuses upload
connections and aborts an active programming connection when execution resumes.
Resume before uploading. External I/O uses the existing real-time playback pacing;
wall-clock upload timeouts cannot be met by arbitrarily slow simulation.

This is a **functional STK500v1 application programmer plus an electrical UART**.
The real Arduino `avrdude` performs upload and verification. The adapter stages
flash until LEAVE_PROGMODE, reserves the board-specific bootloader area, and only programs the
selected simulated AVR. Uno R2/R3 use 32 KiB Flash (31.5 KiB application); Nano 3.x
uses 32 KiB Flash (30 KiB application); Nano 2.x uses 16 KiB Flash (14 KiB
application) and the ATmega168 programmer signature. The Nano models include
A6/A7 as analog-only inputs and both reset contacts. It does not emulate the ATmega16U2 USB controller, USB VID/PID
enumeration, Optiboot instructions, DTR/RTS reset, fuse/lock programming, EEPROM
upload or Burn Bootloader. UART defaults to 8N1. No physical serial/programmer
device is opened, no system driver is installed, and the listener binds only to
OS-assigned `127.0.0.1` ports after consent. Windows exposes a CircuitAlive port
through Arduino's pluggable discovery and monitor APIs; no COM driver is required.
It is visible inside Arduino IDE/CLI, rather than as a system COM device. The
Windows monitor uses a bounded framed loopback link for UART bytes and baud-rate
changes; Linux retains its PTY. Upload uses the same STK500v1 programmer on both.

The native discovery tool follows Arduino's pluggable discovery protocol. Records
are private to the OS user, expire after a crash, and are not read from schematics.
On Linux they live in `~/.circuitalive-arduino` (mode 0700), so an Arduino IDE
Flatpak with its usual home, device and network permissions can see the same
boards without sharing the entire host runtime directory. Sandbox discovery
uses heartbeat expiry because the worker's host PID is outside its PID namespace.
Windows records live in `%LOCALAPPDATA%/CircuitAliveEDA/arduino`, with a private
user ACL, process liveness checks and the same heartbeat expiry. Native helper
and avrdude recipes use `.exe` on Windows and preserve quoted paths with spaces.
The installer copies only trusted application recipes and the native helper into
`<sketchbook>/hardware/circuitalive/avr`, with no Python dependency. This development
package uses recipe-based discovery; a future Boards Manager distribution should
declare packaged discovery dependencies. Arduino IDE 1.x is not supported.

Developer end-to-end check: `qa/tests/cli/test_arduino_ide.py --help`. Use an isolated
Arduino CLI JSON config with Arduino AVR Boards installed. It compiles real sketches,
checks board discovery, uploads with the platform's avrdude, checks live GPIO and
uses Arduino CLI's monitor frontend with the bundled monitor for bidirectional
firmware echo. Linux PTYs do not implement modem-control ioctls required by the
built-in physical serial monitor, so this adapter deliberately uses raw 8N1 and
does not claim to emulate DTR/RTS.

References: [Arduino platform specification](https://docs.arduino.cc/arduino-cli/platform-specification/),
[pluggable discovery](https://docs.arduino.cc/arduino-cli/pluggable-discovery-specification/).
The [pluggable monitor protocol](https://docs.arduino.cc/arduino-cli/pluggable-monitor-specification/)
connects the IDE's existing Monitor Serial window to the PTY without modem ioctls.

## Português

Ao iniciar Play com uma placa Arduino compatível, o upload pela IDE vem habilitado.
Depois da autorização do Host Bridge, a primeira execução detecta a pasta de sketches
e instala a integração, mostrando o progresso. Se a detecção falhar, selecione a pasta
indicada em **Preferências → Localização do Sketchbook**, na Arduino IDE. A escolha
fica salva nas configurações do usuário; reiniciar a IDE ou o CircuitAlive não exige
configurá-la novamente. A instalação também pode ser feita pelo botão **Configurar
Arduino IDE…** nas propriedades do componente.

Instale **Arduino AVR Boards** pelo gerenciador de placas e reinicie a IDE após a
primeira instalação da integração. Selecione **CircuitAlive … (simulation)** correspondente à placa e
a porta CircuitAlive. Upload grava e reinicia apenas o Uno simulado. O circuito
precisa estar alimentado. O Monitor Serial permite transmitir e receber dados.

Cada upload concluído fica salvo em `firmware/circuitalive/<identidade-da-placa>.bin`
dentro do projeto e é carregado nas próximas simulações, inclusive após reiniciar os
programas. Arquivos de firmware originais permanecem intactos. Para retornar ao firmware
inicial, remova a imagem salva da placa ou desative o upload pela IDE. Circuitos sem
pasta de projeto mantêm o upload apenas na sessão. Falhas ao salvar são reportadas e
impedem a gravação da MCU. Uploads interrompidos não substituem o firmware anterior.

Durante Pause, a serial permanece aberta, mas é necessário retomar antes de gravar.
Stop fecha as conexões; Play volta a criar uma porta detectável. A autorização de
conexões continua sendo solicitada a cada execução por segurança. Desative o upload
nas propriedades se quiser simular a placa sem integração externa.

Esta versão atende Uno R2/R3 e Nano clássicos 2.x/3.x no Linux e no Windows.
No Windows, a porta CircuitAlive aparece na Arduino IDE/CLI sem instalar driver COM;
upload e Monitor Serial usam conexões locais. No Linux, a serial continua usando PTY.
O padrão habilitado aplica-se às placas que
implementarem esse contrato de upload; os demais módulos ainda precisam de seus
próprios modelos de CPU, mapeamento e protocolo. Chips avulsos continuam recebendo
firmware por arquivo. O gravador usa STK500v1 funcional; não emula o chip USB, o
bootloader completo, fuses ou reset por DTR. STM32 terá uma integração específica.

Board mapping references: [Arduino Nano](https://store.arduino.cc/products/arduino-nano),
[Uno revisions](https://support.arduino.cc/hc/en-us/articles/7901453165724-An-overview-of-different-UNO-boards).

The classic Nano revisions share `mcu_arduino_nano.casim`; board profiles select
CPU, Flash, EEPROM and SRAM sizes without duplicating the connector model or
CPU implementation. Legacy Nano filenames are explicit redirects.
