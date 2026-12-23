# STM32F427: Ethernet lwIP HTTP / UDP / STM32F427: Ethernet lwIP HTTP / UDP

LAN8742A físico associa automaticamente o MAC RMII do firmware. ST HAL ETH e lwIP executam TCP/HTTP e UDP; libslirp conecta o cabo virtual ao computador.

Abra `stm32f427_ethernet_http.kicad_pro`, abra o esquemático e pressione Play. Os arquivos necessários estão nesta pasta; firmwares e imagens de memória já estão associados por caminhos relativos. Não é necessário compilar nem baixar nada. O exemplo abre diretamente, sem cópia automática. Use Salvar como para preservar suas alterações separadamente.

Play pede autorização antes de abrir recursos externos. Negar cancela a simulação. Os destinos padrão são locais; Pause mantém conexões e Stop fecha e revoga a permissão.

Play → revise e autorize TCP 127.0.0.1:8080 → 10.0.2.15:80. Aguarde o firmware iniciar e abra `http://127.0.0.1:8080/` em um navegador. A resposta deve conter `CircuitAlive STM32F427 lwIP HTTP`. É necessário libslirp 4.9 ou superior da série 4; o pacote Linux o inclui quando disponível na compilação. Não requer root, TAP, driver ou scripts. O firmware possui a pilha TCP/IP; não é o adaptador TCP por UART. Conexões de saída e encaminhamento DNS ficam bloqueados por padrão. Windows requer libslirp-0.dll compatível e ainda não foi validado. A execução pode ser lenta e aplicações externas podem atingir seus timeouts; ajuste-os quando possível. Para eco UDP: pare, altere as opções avançadas de U2 para protocolo udp e porta do firmware 7, Play e autorize novamente; envie um datagrama UDP para 127.0.0.1:8080. Para TAP, prepare a interface e a rede separadamente; não há configuração automática.

Start Play and authorize TCP localhost:8080 to 10.0.2.15:80, wait for firmware startup, then open `http://127.0.0.1:8080/`. Requires libslirp >=4.9 and <5; no driver/root is needed. Outbound traffic is blocked by default. For UDP binary echo, Stop, select udp / guest port 7, then Play and authorize again. This model uses real firmware networking, not UART sockets or Wi-Fi peripheral emulation.

## English

Physical LAN8742A automatically attaches the firmware RMII MAC. ST HAL ETH and lwIP run TCP/HTTP and UDP; libslirp connects the virtual cable to localhost.

Open `stm32f427_ethernet_http.kicad_pro`, open the schematic and press Play. All required firmware and memory images are included and use relative paths. No compiler or download is needed. Examples open directly. Use Save as to keep a separate working version.

Play requests authorization before opening external resources. Deny cancels the simulation. Defaults use localhost; Pause retains connections, Stop closes them and revokes access.

Cobertura STM32 experimental. / STM32 coverage is experimental.
