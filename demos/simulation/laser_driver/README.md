# Driver de laser / laser driver

Play usa os modelos `.casim` AD8009, FZT1049A e uma junção de diodo configurável.
O AD8009 conserva uma entrada inversora de baixa impedância, própria de um
amplificador com realimentação de corrente. A alimentação foi corrigida para
±5 V; ±10 V excedia a faixa do componente. O transiente inicia com `uic`, usa
passo máximo de 10 ps e conserva os pulsos de entrada com transições de 1 ns.

O diodo não identifica uma peça comercial. Seu modelo é apenas elétrico: não
calcula potência óptica, limiar de laser, comprimento de onda ou temperatura.
Bibliotecas SPICE originais permanecem disponíveis para a análise tradicional.
Esse exemplo de nanossegundos ainda pode executar abaixo de 1×.

Play uses catalog `.casim` models. Supply rails were corrected to ±5 V, within
the AD8009 operating range. Its low-impedance current-feedback input is retained.
The 10 ps maximum step and 1 ns input transitions are preserved. The unidentified
laser diode is a configurable electrical junction, without an optical or thermal
laser model. This nanosecond fixture may run below real-time speed.
