# Validação dos demos de simulação

No Linux, execute `bash tools/circuitalive/validate-simulation-demos.sh` após
configurar o build local. O teste começa por `demos/simulation/New-Feature` e
depois percorre os demais projetos de `demos/simulation`. Subfolhas sem projeto
próprio são carregadas pela folha principal. Não se incluem cópias de histórico.

Os pacotes Linux incluem ngspice 47 com a correção de vetores descrita em
`thirdparty/ngspice-xspice/sharedspice-callback-vectors.patch`. Para um build de
desenvolvimento novo, `bash tools/circuitalive/build-ngspice.sh` produz o runtime
em `.circuitalive/ngspice-runtime`; configure o CMake com `NGSPICE_LIBRARY`
apontando para `lib/libngspice.so` e `NGSPICE_INCLUDE_DIR` para `include` desse
prefixo. O teste de retomada do Q17 depende dessa correção, além de CIDER/PREDICTOR
compatíveis com os headers do módulo nativo.

O relatório padrão fica em `.circuitalive/reports/simulation-demos.json`, com os
decks gerados na subpasta `decks`. Um argumento opcional escolhe outro relatório.
`CIRCUITALIVE_DEMO_FILTER` limita o caminho a uma substring. O teste falha quando
algum projeto não prepara ou não executa; o relatório conserva todos os erros.
O teste também recusa importações de modelos SPICE locais: os componentes
habilitados devem resolver para o catálogo `.casim`. A lista `models` registra
referência, símbolo, núcleo, perfil, caminho e procedência; `imported_models`
deve ser zero em todos os projetos.

Cada circuito percorre captura do editor, resolução dos modelos, netlist e
`ANALOG_SIM_SESSION`, incluindo as mesmas partições usadas pelo editor. São
verificadas tensões finitas em duas janelas sucessivas. `speed` mede a primeira
janela; `steady_speed`, a seguinte, em segundos simulados por segundo decorrido.
As janelas padrão são de 1 ms; transientes menores são divididos em duas partes.
`partitions` informa o número de workers analógicos do circuito.

Para medir execução após a inicialização, use, por exemplo:

```sh
CIRCUITALIVE_DEMO_FILTER=New-Feature \
CIRCUITALIVE_DEMO_WARMUP_SECONDS=.021 \
CIRCUITALIVE_DEMO_WINDOW_SECONDS=.5 \
bash tools/circuitalive/validate-simulation-demos.sh \
  .circuitalive/reports/simulation-demos-new-feature-performance.json
```

Cada duração deve estar em `(0, 1]` e é limitada pelo horizonte do circuito.
`CIRCUITALIVE_DEMO_SNAPSHOTS=/caminho/absoluto` também exporta as configurações
completas dos workers e, em `partitions/`, as de cada ilha analógica. Não execute
compilações ou testes pesados simultaneamente às medições de desempenho.
As medidas dependem do computador, da carga e do circuito; não há um limite de
velocidade usado como critério automático de aprovação.

Para verificar funcionamento além da partida, execute:

```sh
CIRCUITALIVE_DEMO_EXTENDED=1 \
bash tools/circuitalive/validate-simulation-demos.sh \
  .circuitalive/reports/simulation-demos-extended.json
```

Os 18 projetos legados têm durações e verificações de sinais em
`qa/data/simulation/demo_validation.json`. Esse modo percorre 32 retomadas,
verifica amostras finitas e atividade/faixas nos pinos indicados. Executa os
transientes declarados completos do laser, fontes V/I, multiplicador,
retificador, subfolhas, LM317, conversor de alta tensão e Q17; para os demais,
usa uma janela definida pelo circuito. Os checkpoints são sincronizados para
observar também os exemplos de nanossegundos. Em circuitos puramente analógicos,
um resto numérico muito curto não força o solver a um passo artificial quase
zero: o checkpoint pode ultrapassar o alvo em até 0,01% do passo máximo.
Os limites de eventos de firmware/periféricos permanecem independentes.
As análises AC continuam sendo
análises do simulador SPICE tradicional: Play executa o circuito no tempo, com
o valor DC dos geradores configurados apenas para AC. O Sallen-Key tem um
estímulo senoidal `.casim` explícito para a demonstração transiente.

`validated_until`, `functional_checks` e os extremos de `waveform_*` registram
essa cobertura. `pin_signals` permite identificar cada observação pelo símbolo
e pelo número físico do pino. A duração de validação não é uma certificação
do componente nem substitui comparação com medidas físicas.

Interfaces externas ficam como `requires_authorization` nesta auditoria: nada
é aberto automaticamente. Os testes `HostBridge*`, `HostUsb*`, `HostEthernet*`,
`Stm32Ethernet*`, `BundledWifiAtExample*` e `BundledUartTerminalExample*` validam
separadamente consentimento e intercâmbios com peers locais isolados. O exemplo
USB diagnóstico espera descritores e não promete enumeração de um firmware
que não implementa USB.

## Otimizações e verificações de correção

O STM32 usa um interpretador Thumb nativo com orçamento de ciclos para as
instruções suportadas. MMIO, instruções restantes e exceções continuam no
runtime funcional. Laços repetidos só saltam iterações sem novas escritas e com
estado completo de registradores/flags idêntico, até o próximo evento conhecido.
Leituras repetidas de status USART/SPI usam snapshots somente depois dos efeitos
da leitura real, invalidados por configuração, entradas e eventos do hardware.

Timers avançam nos eventos e acessos necessários; ler o contador, mudar seu
clock ou configuração termina o intervalo anterior antes de aplicar a mudança.
As listas de prazos excluem unidades inativas e invalidam seu mínimo ao
reagendar ou resetar. Eventos do contador só republicam canais cuja referência
mudou; configuração, polaridade, RCC e break continuam forçando a publicação.
Escritas no DAC/ADC não atualizam todos os blocos seriais; a atualização de
pedidos DMA pendentes continua nas escritas dos controladores DMA.
Snapshots elétricos imutáveis reutilizam os pinos inalterados. Em circuitos sem
estado elétrico nem fontes temporizadas, o coordenador pode agrupar intervalos
quietos e executar um único peer ativo até o primeiro despertar dos demais.
Bordas de saída ainda encerram a janela para resolver o circuito. Host UART só
usa prazos de bits/frames quando sua alimentação e rede resistiva são provadas
pelo compilador; redes desconhecidas ou com armazenamento mantêm a amostragem.

As ilhas analógicas conservam os limites locais de passo e o limite global
escolhido pelo usuário. Os canais de áudio permanecem juntos para preservar a
mistura. No exemplo IR, a portadora usa PULSE com breakpoints explícitos; seu
passo de 1 µs não limita a ilha independente de áudio. A SRAM do exemplo de
memória teve seu pino de GND conectado, corrigindo falha de convergência em
execuções superiores a 100 ms.

No Host Bridge, TCP usa TCP_NODELAY e a thread de I/O esvazia rajadas limitadas
por conexão, em vez de transmitir somente um bloco por ciclo de serviço.
O teste UART verifica dados binários, incluindo uma rajada com os 256 valores
de byte. USB pendente publica prazos mesmo com SOF mascarado/CPU em WFI.
Ethernet suspende TX quando falta OWN e retoma por poll demand, conforme RM0090;
não recalcula continuamente uma fila RX vazia.
O arredondamento do SysTick acompanha a precisão do timestamp, evitando que um
despertar em WFI fique preso no mesmo instante após um segundo a 168 MHz. Um
teste USB prolongado verifica nova requisição depois de 1,2 s simulados.

A matriz nativa compara as 65.536 codificações iniciais de instruções com o
decodificador de referência. Os testes de agendamento comparam 40.000 janelas
F103/F427, incluindo firmware HAL e DAC, nos caminhos Node e QuickJS nativo.
Também se verificam UART/SPI entre dois MCUs, ADC/DMA, FPU, mudança de alimentação,
reset, áudio, partições, autorização, Pause/Stop e encerramento dos recursos.
Retornos de interrupção com frames em memória local podem permanecer na mesma
janela de CPU; acessos a GPIO continuam respeitando a barreira elétrica.
Escritas SRAM/CCM de frames usam diretamente os buffers existentes. O helper
Thumb informa quando já encontrou uma instrução de fallback, evitando uma
segunda chamada para decodificá-la novamente. Expressões compiladas removem
nós descartados por dobramento de constantes, conservando índices de entrada,
ordem das operações restantes e derivadas.

Os modelos SPICE dos fabricantes fornecidos com os projetos são reutilizados
pelo adaptador central, preservando arquivos e licenças. As opções numéricas
`abstol`, `chgtol`, `reltol` e `method=gear|trap` dos textos legados são aceitas
por uma lista restrita; scripts de controle não são executados. No Q17, as fontes
±50 V usam subida de 1 ms para inicializar os macromodelos; veja seu README.
Modelos de famílias compatíveis conservam perfis elétricos por símbolo. Não foi
necessário adicionar outro modelo de componente na rodada de otimização de STM32.

A expansão seguinte acrescenta os perfis OPA1641/1642/1644 aos núcleos de
operacionais existentes e os modelos configuráveis de transformador e
multiplicador analógico. Os demos da fonte LM317 e do multiplicador selecionam
esses modelos por `CA.Model`, preservando as bibliotecas SPICE tradicionais.
Os detalhes, parâmetros e limites estão em
[Modelos dos demos](SIMULATION_DEMO_MODELS.md). O Q17 conserva seu macromodelo
de fabricante explicitamente escolhido. A comparação do multiplicador com a
biblioteca original verificou 128 instantes, com diferença máxima de 2,3 × 10⁻¹⁶ V;
isso verifica essa função e esse circuito, sem representar precisão de um CI físico.

O Royer precisava também das seis declarações K anotadas na folha: ignorá-las
produzia um circuito sem acoplamento magnético e sem oscilação. O adaptador
aceita declarações numéricas de dois indutores, vincula suas referências aos
modelos já selecionados e valida coeficiente, existência e duplicatas. Blocos
de controle e caudas de comandos não entram no deck. O teste verifica a tensão
retificada e rejeita vínculos inválidos. Isso reutiliza os indutores existentes.

## Resultado — Linux, 20/12/2026

A auditoria percorreu 42 projetos: 34 executaram e oito exigiram autorização.
Os 18 legados completaram suas janelas estendidas e 21 verificações de atividade
ou faixa de tensão, com 32 retomadas por projeto. Isso inclui 120 ms do conversor
de alta tensão, 400 ms do Q17 e 500 ms da fonte LM317. Os oito exemplos Host
executaram separadamente com PTYs ou portas de loopback isoladas; não se usaram
portas físicas nem conexão USB/IP ao kernel.

Em New-Feature, os 16 exemplos sem Host executaram até 521 ms simulados. Medição
de 500 ms após 21 ms de inicialização, usando o caminho de partições do editor:

| Exemplo | Velocidade medida |
| --- | ---: |
| STM32F103 GPIO | 3,91× |
| STM32F427 GPIO | 3,19× |
| STM32F427 DAC | 1,30× |
| Dois STM32 | 1,06× |
| ATmega328P ADC | 2,37× |
| Infravermelho, display e áudio | 16,07× |
| EPROM/SRAM | 2,38× |
| Pipeline NE555/74HC74 | 1,22× |

Duplo, DAC e pipeline usam a mediana de três medições adicionais. Os demais
usam uma rodada completa isolada. O duplo variou de 1,04× a 1,07×; o DAC, de
1,29× a 1,35×. Na rodada anterior, mediram respectivamente 0,97× e 1,12×.
Os 16 exemplos superaram 1× após a partida. Duplo e pipeline ainda têm margem
estreita; não se confirmou ganho de velocidade no pipeline nesta rodada.
A inicialização dos firmwares ainda pode reduzir a indicação logo após Play.

Os exemplos Host têm sincronização com o relógio real e podem recuperar atraso
de inicialização. Os oito completaram uma janela de 1 s após 221 ms de
inicialização a aproximadamente 1,00×, com portas locais isoladas e sem clientes
externos gerando carga contínua. Essas medições não garantem a mesma
velocidade com carga contínua. HTTP/UDP/eco binário são verificados funcionalmente
em testes separados; Wi-Fi AT continua sendo abstração de módulo, sem emular
periféricos Wi-Fi ESP ou radiofrequência.

A meta de manter todos os legados acima de 1× continua aberta. Classe D,
conversores chaveados, Royer, Q17 e exemplos de nanossegundos exigem trabalho
específico. O Royer agora calcula a oscilação e a retificação; sua velocidade
anterior sem acoplamento não representa o circuito funcionando. A validação
confirma execução e os sinais observados, sem prometer conformidade de todo
firmware STM32, análise AC pelo Play ou equivalência física integral. Windows
não faz parte desta rodada.
