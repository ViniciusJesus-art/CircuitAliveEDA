# STM32F103: resposta HTTP do firmware através da Host Bridge

`stm32f103-http.hex` e `.bin` contêm firmware Cortex-M3 real, montado pelo
`build.py` deste diretório. Licença GPL-3.0-or-later. Não utiliza bibliotecas de
terceiros, HAL, compilador ARM ou serviços HTTP do simulador. O programa configura
USART1 em PA9/PA10 com HSI de 8 MHz, espera `CR LF CR LF` e transmite a resposta
HTTP e o corpo `Hello from simulated STM32F103!`.

Este exemplo testa HTTP sobre uma UART ligada a socket. O sistema operacional
executa TCP/IP; o firmware interpreta o fim do cabeçalho e gera a resposta. Não
testa Ethernet, Wi-Fi, TLS ou a criação de sockets pelo firmware. O parser é
propositalmente mínimo, sem validar método, URL ou cabeçalhos.

1. Inserir `MCU_ST_STM32F1:STM32F103C8Tx` e selecionar o modelo STM32 correspondente.
2. Carregar este `.hex` em **Component data files** como firmware, formato automático.
3. Alimentar VDD e VDDA com 3,3 V; VSS/VSSA e BOOT0 em GND. Manter NRST em HIGH
   ou usar o pull-up do modelo. O firmware não usa HSE.
4. Na aba **Host Interfaces**, inserir **Host TCP / UDP**.
5. Conectar VIO a 3,3 V, GND ao circuito, TX da Host a PA10 e PA9 a RX da Host.
6. Nas propriedades do modelo Host, usar `tcp-server`, endereço `127.0.0.1`, porta
   `7777`, `115200`, 8 bits, sem paridade, um stop bit, fluxo `none` e framing `stream`.
7. Usar passo máximo de 0,5 µs para observar a UART e iniciar Play. O monitor mostra
   `listening`, depois `connected`. Abrir `http://127.0.0.1:7777/` no navegador ou:

```sh
curl --max-time 60 http://127.0.0.1:7777/
```

O corpo é retornado após o firmware receber o cabeçalho e serializar sua resposta.
A duração real depende do desempenho do solver. O header Content-Length permite
ao cliente concluir a leitura; a UART não fornece ao firmware controle do
fechamento TCP. Após o cliente fechar, a Host tenta reabrir a escuta em um segundo.
Cada componente adicional deve usar uma porta diferente.

Para regenerar as imagens sem compilador externo:

```sh
python3 qa/data/simulation/host_bridge/build.py
```

O teste `HostBridgeHttpResponseIsProducedByStm32FirmwareAndReadByARealTcpClient`
monta esse circuito no worker, envia um GET por socket do sistema e verifica a
resposta completa e ausência de descartes/erros de enquadramento.
