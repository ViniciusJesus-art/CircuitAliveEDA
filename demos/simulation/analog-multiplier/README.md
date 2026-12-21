# Multiplicador analógico / Analog multiplier

No Play interativo, A1 seleciona `builtin:analog_multiplier`. O modelo do catálogo
reproduz a função `mult` do ngspice com os mesmos valores padrão do `mult.lib` deste
projeto: saída igual ao produto das duas tensões de entrada. Ganhos e offsets
podem ser alterados nas propriedades de simulação. É um operador ideal, sem
banda, alimentação ou limitação de corrente de um CI físico.

A biblioteca e os campos SPICE originais foram preservados para a análise
tradicional. Este exemplo não abre interfaces externas nem exige autorização
Host Bridge.

Interactive Play uses the shared `builtin:analog_multiplier` catalog model for
A1. Its defaults reproduce the supplied `mult.lib`: output voltage equals the
product of both input voltages. Gains and offsets are configurable in simulation
properties. This is an ideal operator, without physical IC bandwidth, supplies
or current limits. Original SPICE fields and library remain available for
traditional analysis. No external connections are opened.
