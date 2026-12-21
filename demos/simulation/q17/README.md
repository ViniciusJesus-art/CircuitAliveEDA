# Q17 — simulação interativa / interactive simulation

Play usa os modelos `.casim` do catálogo, incluindo perfis compartilhados de
MOSFETs, BJTs, diodos e OPA1641. Não importa as bibliotecas `.lib` deste projeto.
Os arquivos originais dos fabricantes, com suas licenças, ficam disponíveis
para a análise SPICE tradicional.

As fontes Vp1/Vp2 sobem de zero a ±50 V em 1 ms. A análise inicia com `uic`,
passo máximo de 3 µs e duração de 400 ms; a carga muda de 8 Ω para 7 Ω em
300 ms. Os valores de limiar MOSFET em `CA.Parameters` selecionam uma
polarização dentro das faixas dos datasheets. `abstol=1n` e `chgtol=1e-14`
aumentam a precisão numérica para conservar a convergência nessa configuração.
São modelos compactos nominais: não reproduzem temperatura, ruído ou SOA.

Play uses catalog `.casim` models, with shared MOSFET, BJT, diode and OPA1641
profiles. Original manufacturer libraries and licenses remain available for
traditional SPICE analysis. Supplies ramp to ±50 V in 1 ms; the 400 ms transient
starts with `uic`, uses a 3 µs maximum step, and changes the load at 300 ms.
Per-instance thresholds select the bias point within datasheet ranges. Tighter
current/charge tolerances preserve convergence. Thermal behavior, noise and
safe operating area are outside these compact nominal models.

Veja / see `docs/circuitalive/SIMULATION_DEMO_MODELS.md` e
`docs/circuitalive/DEMO_VALIDATION.md` no repositório / in the repository.
