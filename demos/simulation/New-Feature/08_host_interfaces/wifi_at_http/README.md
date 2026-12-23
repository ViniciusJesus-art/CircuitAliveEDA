# Teste avançado: Wi-Fi AT virtual: servidor HTTP STM32 / Advanced test: Virtual Wi-Fi AT: STM32 HTTP server

**Adaptador de teste / Test abstraction.** Este exemplo simplifica o transporte; não emula um controlador Ethernet, conversor USB–UART completo ou CPU/rádio ESP. Para a ligação correspondente ao hardware, veja os exemplos com conector USB ou PHY LAN8742A.

Firmware STM32 comanda o módulo AT virtual e atende um navegador pela pilha TCP/IP do computador.

Abra `wifi_at_http.kicad_pro`, abra o esquemático e pressione Play. Os arquivos necessários estão nesta pasta; firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada. O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.

Play pede autorização antes de abrir recursos externos. Negar cancela a simulação. Os destinos padrão são locais; Pause mantém conexões e Stop fecha e revoga a permissão.

Play → autorizar 127.0.0.1:7777 → aguarde o monitor indicar SSID CircuitAlive associado e listening. Abra http://127.0.0.1:7777/. Firmware envia CWJAP, CIPSERVER, CIPSEND e CIPCLOSE. SSID é virtual; não altera o Wi-Fi físico e não executa firmware ESP.

After Play authorize localhost:7777 and wait for virtual association/listening, then open the browser URL. This is an AT protocol abstraction; it does not execute ESP firmware or change physical Wi-Fi.

## English

STM32 firmware commands a virtual AT module and serves a browser through the host TCP/IP stack.

Open `wifi_at_http.kicad_pro`, open the schematic and press Play. All required firmware and memory images are included and use relative paths. No compiler or download is needed. Examples open directly. Use Save as to keep a separate working version.

Play requests authorization before opening external resources. Deny cancels the simulation. Defaults use localhost; Pause retains connections, Stop closes them and revokes access.

Cobertura STM32 experimental. / STM32 coverage is experimental.
