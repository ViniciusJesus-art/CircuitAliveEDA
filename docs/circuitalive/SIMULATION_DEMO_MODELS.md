# Modelos reutilizáveis dos demos de simulação

## Amplificadores OPA164x

OPA1641, OPA1642 e OPA1644 usam os núcleos já existentes de amplificadores
com um, dois e quatro canais. Nenhuma equação do amplificador foi duplicada.
Os aliases `opamp_opa1641`, `opamp_opa1642` e `opamp_opa1644` selecionam perfis
elétricos desses núcleos; a associação automática usa o símbolo correspondente.

| Propriedade nominal a 25 °C | Perfil OPA164x |
| --- | --- |
| Alimentação total | 4,5–36 V |
| GBW / slew rate | 11 MHz / 20 V/µs |
| Ganho de malha aberta adotado, carga leve | 5 milhões, aproximadamente 134 dB |
| Limite típico source / sink por canal | 36 / 30 mA |
| Corrente quiescente do encapsulamento | 1,8 / 3,6 / 7,2 mA |
| Offset / corrente de polarização adotados | +1 mV / +2 pA |
| Margem da saída antes da queda sob carga | 0,2 V por trilho |

A referência é o [datasheet TI SBOS484D](https://www.ti.com/lit/ds/symlink/opa1641.pdf),
seções 5 e 6. Pinos NC ficam abertos. Os modelos preservam os números físicos
SOIC/VSSOP de oito pinos e SOIC/TSSOP de 14 pinos. Isso não associa automaticamente
outro footprint nem altera o projeto para fabricação.

As entradas devem permanecer entre V− − 0,1 V e V+ − 3,5 V. O núcleo não reproduz
inversão de fase fora dessa faixa, ruído, distorção de áudio, PSRR, diafonia,
polos secundários, estabilidade exata com cargas capacitivas, temperatura ou dano.
Os 10 Ω e 20 pF da saída são aproximações do modelo compacto, não constantes
especificadas pelo fabricante. Há 6 pF de cada entrada para V− e resistência
diferencial de 10¹³ Ω; a capacitância diferencial e a resistência de modo comum
separadas do datasheet não são representadas.

A biblioteca padrão disponível contém OPA1641. OPA1642/OPA1644 também podem ser
selecionados explicitamente pelos aliases em símbolos com a pinagem correta.
O Q17 conserva seu macromodelo de fabricante `OPA1641.LIB`: uma associação
nova no catálogo não deve substituir silenciosamente uma biblioteca SPICE
explicitamente escolhida pelo projeto.

## Transformador com um primário e um secundário

`transformer_1p_1s.casim` associa `Device:Transformer_1P_1S` a duas indutâncias
acopladas com resistência em série em cada enrolamento. Os parâmetros são:

- `primary_inductance`: indutância do primário, em henries;
- `turns_ratio`: relação de espiras primário/secundário, sempre positiva;
- `coupling`: coeficiente de acoplamento, maior que zero e até um;
- `primary_resistance` e `secondary_resistance`: resistências dos enrolamentos.

A indutância secundária é `Lp / turns_ratio²`. Os terminais de mesma polaridade
são **1 e 3**. No símbolo KiCad, o pino 3 do secundário fica abaixo do pino 4;
inverta as conexões para inverter a fase. Outras pinagens, como SO8, precisam de
um mapeamento explícito e não recebem essa associação automaticamente.

Os enrolamentos possuem grupos elétricos separados. Uma referência numérica
para uma ilha flutuante não cria um caminho físico de corrente entre eles.
A carga, as resistências e o coeficiente influenciam o ganho; a relação ideal
de tensão só se aproxima da relação de espiras com carga leve e acoplamento
próximo de um.

Os valores padrão reproduzem o `xformer.lib` da fonte LM317: 50 H no primário,
0,5 H no secundário, relação 10:1, resistências de 0,1 Ω e 1 Ω e acoplamento 1.
O demo seleciona explicitamente esse modelo por `CA.Model`, com os parâmetros
armazenados em `CA.Parameters`. A biblioteca original continua disponível para
a análise SPICE tradicional. O modelo é genérico e linear: saturação, histerese,
perdas de núcleo, capacitâncias parasitas, temperatura e isolamento dielétrico
não são reproduzidos.

## Multiplicador analógico

`analog_multiplier.casim` associa `XSPICE_BasicAnalog:MULTIPLIER` à função de dois
sinais do operador `mult` do ngspice. Ela é expressa por uma fonte comportamental
para permitir avaliação pelo motor de expressões compiladas e redes sem estado,
sem eventos XSPICE desnecessários. Aceita sinais positivos e negativos nas duas
entradas e tem ganhos e offsets independentes:

```
Vout = output_offset + output_gain
       × input1_gain × (Vin1 + input1_offset)
       × input2_gain × (Vin2 + input2_offset)
```

Os valores padrão produzem `Vout = Vin1 × Vin2`, como o `mult.lib` fornecido
com o demo `analog-multiplier`. O demo usa agora o modelo do catálogo através
de `CA.Model`, preservando sua biblioteca original para o simulador SPICE
tradicional. Cada instância tem seus próprios parâmetros e identificadores.

Trata-se de um operador matemático ideal, não de um CI multiplicador específico.
Não há alimentação, limite de corrente, banda, clipping ou ruído. Entradas e
saída são referidas ao terra da simulação. A análise transiente permite as duas
entradas variáveis; a interpretação usual da análise AC requer apenas uma
entrada com excitação AC. Transformador e multiplicador seguem as seções
3.3.12 e 8.2.3 do [manual do ngspice](https://ngspice.sourceforge.io/docs/ngspice-manual.pdf).

## Componentes adicionais do catálogo

Os demos usam `.casim` no caminho de Play do editor. As bibliotecas `.lib` dos
projetos permanecem disponíveis para a análise SPICE tradicional, mas não são
importadas pela simulação interativa desses exemplos. O backend analógico dos
`.casim` continua sendo o solver integrado; não é necessário abrir o simulador
SPICE para executar os esquemáticos.

| Grupo | Implementação |
| --- | --- |
| Fontes V/I | DC, seno, pulso, EXP, SFFM, AM, PWL de oito pontos, ruído branco e aleatório uniforme |
| Amplificadores | AD8051 usa o núcleo de realimentação de tensão existente; AD8009 possui entrada de realimentação de corrente de 8 Ω |
| Ganho variável | VCA810, controle de ganho, desabilitação, banda, slew, limites de saída e consumo |
| Transistores | Perfis FZT1049A, 2SC2240, 2SA970, FQA46N15/FQA36P15, FQP3N30/FQP3P20, IRF610/IRF9610 e BS250 |
| GaN | GS-065-018-2-L com condução reversa pelo canal, sem diodo de corpo de silício |
| Diodos | Perfis STPSC5H12 e Zener 1N5245B/1N5248B |
| Blocos funcionais | PWM, driver PWM complementar com tempo morto, contador crescente/decrescente de três bits e carga resistiva com degrau |
| Fixture IBIS | Curvas e modos do dispositivo fictício Virtual do demo, incluindo PRBS7 |

Os semicondutores compatíveis selecionam parâmetros de núcleos compartilhados.
Uma pinagem distinta recebe um mapa explícito. Os desenhos de amplificador com
cinco terminais omitem apenas os pads NC/NULL não usados pelo núcleo de oito
pinos. Não se associam esses desenhos automaticamente a um footprint físico.

As referências e as hipóteses de cada perfil ficam em `sources` e `model_notes`.
São aproximações próprias a 25 °C, parametrizadas a partir de pontos publicados;
não são cópias dos macromodelos dos fabricantes. Resistências internas, tempos
de transporte e capacitâncias intermediárias são ajustes do modelo compacto.
Não se promete reproduzir todas as curvas, tolerâncias de fabricação, ruído,
SOA, temperatura, autoaquecimento ou dano.

Para os novos amplificadores, foram usados os datasheets
[AD8051](https://www.analog.com/media/en/technical-documentation/data-sheets/ad8051_8052_8054.pdf),
[AD8009](https://www.analog.com/media/en/technical-documentation/data-sheets/AD8009.pdf)
e [VCA810](https://www.ti.com/lit/ds/symlink/vca810.pdf).
O AD8009 conserva a entrada inversora de baixa impedância e uma compensação por
transimpedância: não recebe um modelo de GBW constante de amplificador VFB.
Sua entrada, limite de corrente e slew são aproximações funcionais; polos
secundários e estabilidade RF exata não são reproduzidos.

Os MOSFETs usam perfis VDMOS com resistências e capacitâncias de entrada, Miller
e junção. As capacitâncias de junção foram ajustadas para o ponto de tensão do
datasheet, distinguindo Cjo de Coss. Consulte, por exemplo,
[FQA46N15](https://www.onsemi.com/download/data-sheet/pdf/fqa46n15-d.pdf),
[FQA36P15](https://www.onsemi.com/download/data-sheet/pdf/fqa36p15-d.pdf),
[FQP3N30](https://www.onsemi.com/download/data-sheet/pdf/fqp3n30-d.pdf),
[FQP3P20](https://www.onsemi.com/download/data-sheet/pdf/fqp3p20-d.pdf),
[IRF610](https://www.vishay.com/docs/91023/irf610.pdf) e
[IRF9610](https://www.vishay.com/docs/91080/91080.pdf).
Os parâmetros de limiar são magnitudes positivas; o núcleo define a polaridade.

O [GS-065-018-2-L](https://www.infineon.com/assets/row/public/documents/24/49/infineon-gs-065-018-2-l-datasheet-en.pdf)
usa um canal bidirecional de enriquecimento e capacitância efetiva de carga.
O desenho simplificado de três terminais une source-sense ao source; não é o
mapa de pads do encapsulamento DFN. Não inclui dinâmica RF nem uma rede térmica.

Fontes e blocos sem CI identificado seguem uma especificação matemática
configurável, documentada no próprio arquivo e no
[manual do ngspice](https://ngspice.sourceforge.io/docs/ngspice-manual.pdf).
AM usa os oito argumentos do ngspice 47, com offset DC, offset e amplitude de
modulação separados. PWL expõe pares numéricos de tempo/nível, sem executar
texto livre do projeto. Os parâmetros dos demos foram preservados nesses
campos, incluindo a frequência de 100 MHz das fontes de teste.

O dispositivo Virtual IBIS é uma fixture fictícia fornecida com o exemplo.
Seu `.casim` contém suas curvas de entrada/saída e clamps; não é um leitor IBIS
genérico nem um substituto para outros arquivos `.ibs`. O PRBS7 usa o polinômio
x⁷+x⁶+1 e semente não nula; a sequência não replica necessariamente o gerador
anterior. O diodo laser não identifica uma peça de fabricante: representa
somente uma junção elétrica configurável, sem potência óptica ou dinâmica de
laser. PWM, contador e carga com degrau também não representam CIs específicos.

## Ajustes dos circuitos

Os demos Sallen-Key/AD8051 e laser/AD8009 usavam ±10 V. A alimentação passou a
±5 V para respeitar as faixas dos componentes. O filtro recebe um seno de
1 kHz no modo interativo. O laser inicia com `uic`, conservando pulsos de 1 ns
e passo máximo de 10 ps; suas verificações consideram a alimentação corrigida.

O Q17 mantém partida de ±50 V em 1 ms, passo máximo de 3 µs, carga alterada em
300 ms e duração de 400 ms. Os limiares selecionados nas instâncias MOSFET ficam
dentro das faixas dos datasheets e definem sua polarização. Tolerâncias de
corrente/carga mais rigorosas (`abstol=1n`, `chgtol=1e-14`) evitam aceitar erros
locais que depois causavam perda de convergência. Os perfis gerais do catálogo
continuam disponíveis com seus valores nominais.

O Class-D declara sua análise transiente de 10 ms com passo máximo de 1 µs e
partida pelo ponto de operação DC. Isso inicializa as cargas dos capacitores
antes do chaveamento, evitando o estado incompatível de todas as capacitâncias
zeradas com as fontes ideais de ±103 V já aplicadas.

No contador, a direção termina sua transição antes da primeira borda de clock,
respeitando o tempo de estabelecimento. O núcleo conserva estados indefinidos
quando sinais lógicos são indeterminados; não escolhe silenciosamente um valor.

## Validação e desempenho

`qa/tests/spice/test_demo_catalog_models.cpp` verifica fontes por equações,
ruído limitado, contagem nos dois sentidos, ganho/desabilitação do VCA810,
entrada de baixa impedância do AD8009, condução direta/reversa do GaN, pinagens,
resistência de condução, tensão Zener e não sobreposição do PWM complementar.
A regressão também exercita o catálogo existente, as expressões compiladas e
pausa/retomada, incluindo os novos perfis de encapsulamento.

A auditoria de `demos/simulation` registra cada vínculo em `models`, com
referência, símbolo, núcleo, perfil e caminho. Qualquer importação local faz o
teste falhar. Os oito demos de interfaces externas exigem autorização e não
abrem recursos durante essa auditoria. Consulte o procedimento e os relatórios
em `docs/circuitalive/DEMO_VALIDATION.md`.

Ter todos os componentes vinculados ao catálogo não garante velocidade ≥1×.
Os exemplos com chaveamento de potência e resolução de nanossegundos ainda
exigem muitos passos do solver. As medições devem separar compilação, partida
e execução estabilizada, com o mesmo circuito e os mesmos parâmetros. A
otimização não aumenta atrasos dos componentes nem reduz frequências de teste.

## Resultado da validação Linux

Os 42 projetos (44 folhas, contando subfolhas) têm 532 vínculos de componentes
resolvidos para 71 núcleos do catálogo e 88 combinações de núcleo/perfil.
Nenhum vínculo importa biblioteca SPICE local. São 34 projetos executados sem
acesso externo e oito preparados que exigem autorização Host Bridge. Os 18
legados percorrem suas janelas de validação, com 23 verificações funcionais.

A regressão do catálogo, expressões e sessões passou em 46 casos, com 28.348
verificações. A verificação final do worker passou em 17 casos, com 25.742
verificações; há sobreposição entre esses conjuntos. Os cinco testes de captura,
firmware, memória e peers locais passaram em 941 verificações. O worker instalado
passou pelo smoke de analógico, XSPICE, memória, AVR, PIC e STM32 e pela recusa de
autorização de rede forjada no próprio componente.

Os 16 demos locais de New-Feature ficaram acima de 1× na janela estabilizada de
500 ms, após 21 ms de partida, no computador de desenvolvimento:

| Demo | Velocidade medida |
| --- | ---: |
| STM32F103 GPIO | 3,85× |
| STM32F427 GPIO | 3,18× |
| STM32F427 DAC | 1,31× |
| Dois STM32 | 1,05× |

Os oito demos Host Bridge não abrem conexões no benchmark. Estes números não
se aplicam aos legados de chaveamento rápido: Class-D, conversores e fixtures
de nanossegundos ainda executam abaixo de 1×. A margem do exemplo com dois
STM32 é pequena e depende da máquina e da carga do sistema.

Relatórios locais: `.circuitalive/reports/simulation-demos-catalog-complete.json`,
`simulation-demos-catalog-performance.json` e `catalog-installation-validation.json`.
O pacote local contém os mesmos 694 arquivos `.casim` e 44 esquemáticos conferidos
no workspace. Alterações de arquivos no workspace chegam à instalação ao gerar
e instalar novamente o pacote; não existe sincronização automática com uma
instalação já distribuída.
