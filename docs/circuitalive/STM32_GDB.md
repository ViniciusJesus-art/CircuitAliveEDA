# STM32: depuração remota pelo CubeIDE / GDB

Os modelos STM32F103 e STM32F427 podem expor a CPU simulada como um alvo GDB
remoto em TCP localhost. O servidor integra a Host Bridge e funciona sem
ST-Link, OpenOCD ou driver de dispositivo virtual. O transporte usa sockets
POSIX no Linux e Winsock no Windows. A validação automatizada foi executada
no Linux; Windows e a interface gráfica do CubeIDE ainda precisam de validação.

## Configurar o circuito

1. Selecionar o modelo STM32 correspondente ao chip, conectar alimentação e
   reset conforme [STM32_SIMULATION.md](STM32_SIMULATION.md) e carregar um
   firmware inicial válido em **Component data files**.
2. Nos parâmetros do modelo, definir **Enable CubeIDE / GDB remote debugging
   (0/1)** (`gdb_enabled`) como `1`. O valor padrão `0` mantém o fluxo habitual.
3. Definir **GDB localhost TCP port** (`gdb_port`), por padrão `3333`.
   Cada STM32 depurado precisa de uma porta diferente, inclusive em outras
   instâncias do aplicativo. O bind reporta conflito de porta no monitor Host.
4. Iniciar **Play** e permitir a conexão na janela existente de autorização
   da Host Bridge. O pedido identifica o MCU, a porta local e o acesso de
   depuração. O monitor apresenta uma conexão como `U1:gdb`, em estado
   `listening`, com endpoint `127.0.0.1:3333`.

O alvo começa parado no vetor de reset, aguardando o depurador. A simulação
precisa permanecer em Play para executar `continue` ou passos. A pausa manual
do CircuitAlive mantém o servidor e permite inspeção; Play libera novamente a
execução pedida pelo GDB. **Stop** fecha a porta e encerra a sessão de depuração.

## Configurar o STM32CubeIDE

Compilar para a variante exata de F103/F427, preferencialmente com `-g3 -Og`.
Usar o mesmo ELF na configuração de depuração para disponibilizar símbolos,
linhas de código e variáveis. A cobertura de periféricos continua sendo a do
modelo de simulação, mesmo quando o ELF carrega corretamente.

Em **Run → Debug Configurations → STM32 C/C++ Application**:

1. Selecionar o projeto e seu ELF.
2. Na aba **Debugger**, usar o fluxo GDB de **ST-LINK (OpenOCD)** e selecionar
   **Connect to remote GDB server**. O servidor já é fornecido pelo CircuitAlive;
   não habilitar a inicialização automática de um servidor local.
3. Informar host `127.0.0.1` e porta `3333`, ou a porta escolhida no modelo.
4. Na aba **Startup**, usar `monitor reset halt` quando for necessário um reset.
   **Load image** pode ficar habilitado: o servidor aceita download para a
   Flash simulada. **Load symbols** deve usar o ELF do projeto. Um breakpoint
   em `main` e a retomada da execução são suportados.
5. Remover comandos adicionais específicos de probes, option bytes, proteção
   de Flash ou inicialização OpenOCD. Comandos monitor desconhecidos retornam
   erro; eles não são tratados como operações bem-sucedidas.

Os nomes e a organização dessas opções variam entre versões. A ST documenta a
conexão a um servidor remoto por host e porta no
[manual do STM32CubeIDE, seção de configuração do depurador](https://www.st.com/resource/en/user_manual/dm00629856-stm32cubeide-user-guide-stmicroelectronics.pdf).
O caminho foi validado com GDB ARM real; não se afirma validação da interface
ou de todas as sequências automáticas de inicialização do CubeIDE.

## Verificação pelo terminal

No Linux, usar um GDB com suporte ARM (`arm-none-eabi-gdb` ou `gdb-multiarch`).
No Windows, pode ser usado o `arm-none-eabi-gdb.exe` da instalação do CubeIDE.
Não é necessário instalar uma porta COM virtual ou driver USB/IP.

```gdb
file caminho/Debug/projeto.elf
target extended-remote 127.0.0.1:3333
monitor reset halt
load
monitor reset halt
break main
continue
info registers
stepi
x/16wx 0x20000000
detach
```

O ELF continua no computador do cliente; o GDB transmite ao servidor as seções
carregáveis. Símbolos e informações DWARF são interpretados pelo GDB. O servidor
não precisa abrir os arquivos do projeto nem receber suas seções de depuração.

## Operações e limites

- Leitura/escrita dos registradores gerais, PC, xPSR, MSP, PSP, PRIMASK, BASEPRI,
  FAULTMASK e CONTROL. No F427, D0–D15/FPSCR representam o banco FP32; o GDB
  deriva S0–S31 dessas metades, conforme seu contrato ARM.
- Leitura de Flash, SRAM, CCM e registradores de periféricos implementados.
  Leituras de periféricos usam o barramento funcional e podem limpar flags
  ou consumir dados, assim como uma leitura feita pelo firmware.
- Escrita direta em Flash/SRAM/CCM. Escritas do depurador em MMIO, watchpoints,
  trace/SWO, RTOS awareness, SWD/JTAG e protocolos proprietários ST-Link não
  estão implementados. Há um único thread GDB por alvo, sem inventário de tasks.
- Breakpoints `Z0`/`Z1` são comparações de PC, sem substituir instruções na Flash,
  com limite de 256 endereços. A CPU verifica cada instrução no modo debug;
  a aceleração nativa fica desativada para o alvo. Instruções `BKPT` geram parada.
- `continue`, passo de instrução, interrupção por Ctrl+C, detach e os comandos
  `monitor halt`, `reset`, `reset halt`, `reset init`, `reset run` e `resume`.
  Passos por linha, variáveis e pilha são construídos pelo GDB a partir do ELF.
- Download `vFlashErase`/`vFlashWrite`/`vFlashDone` com imagem temporária por alvo.
  `vFlashDone` valida os vetores, aplica a imagem e reinicia o MCU parado.
  Desconexão ou detach descarta um download incompleto. O download só altera
  a sessão; **Stop** e uma nova simulação restauram o firmware do recurso original.
- Uma desconexão inesperada mantém o alvo parado; reconectar inicia uma nova
  sessão RSP e descarta breakpoints antigos. Um `detach` explícito libera a CPU.

As operações do depurador são atendidas no worker, em fronteiras elétricas
confirmadas, sem acessar QuickJS ou a CPU pela thread de sockets. O modo debug
desativa prefetch dos MCUs e particionamento analógico do circuito. Entre lotes
de execução, qualquer alvo parado segura o tempo de todo o circuito, mantendo
a interface e o GDB responsivos. No fluxo AdvanceTo do editor, cada lote debug
tem no máximo 128 períodos de amostragem após o ponto inicial; uma parada pode
reter a CPU dentro desse lote antes que o solver termine seu avanço elétrico.
Nesse restante do lote, periféricos e outros MCUs ainda podem avançar. Não é
um congelamento elétrico no ciclo exato da instrução. Em circuitos com vários
alvos depurados, todos precisam estar liberados para avançar o tempo.

## Validação automatizada

```sh
node qa/tests/cli/test_stm32_debug.cjs
cmake --build build/circuitalive --target qa_interactive_sim
build/circuitalive/qa/tests/spice/qa_interactive_sim --run_test=Stm32Gdb*
python3 qa/tests/cli/test_stm32_gdb.py \
  --worker build/circuitalive/eeschema/sim/circuitalive-sim-worker \
  --gdb arm-none-eabi-gdb
```

O CTest registra `qa_stm32_gdb` quando encontra um GDB com suporte ARM.
O teste abre TCP real, verifica espera/parada de tempo, reconecta após download
interrompido, executa passos e breakpoints, altera memória/MSP, faz `load` de
ELFs HAL F103/F427, chega ao `main`, verifica FP no F427 e confirma que Stop
fechou a porta. O F103 usa a rede estática acelerada; o F427 usa o solver
transiente. Os testes de codec cobrem checksum, fragmentação, NACK, no-ack,
escape binário, limites de memória e rejeição de operações não suportadas.

Referências do protocolo: [pacotes RSP do GDB](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Packets.html)
e [descrição dos registradores ARM](https://sourceware.org/gdb/current/onlinedocs/gdb.html/ARM-Features.html).
