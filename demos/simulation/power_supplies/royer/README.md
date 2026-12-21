# Royer converter — interactive simulation

Open `royer1.kicad_pro` and press Play. The six numeric K declarations on the
schematic couple the four transformer windings, including the feedback winding.
CircuitAliveEDA maps their references to the existing inductor models. The
small L1 models the feedback connection; L2, L3 and L4 are the other windings.
Do not remove the coupling annotation: the uncoupled circuit does not oscillate.

The Linux regression runs 20 ms and checks switching at L2 and rectified output
at R2. Detailed switching simulation can run below real time. The converter
reuses the transistor and diode SPICE models supplied with this project.

## Português

Abra `royer1.kicad_pro` e pressione Play. As seis linhas K numéricas anotadas
na folha vinculam os enrolamentos aos modelos de indutores existentes. Sem
esse acoplamento, o circuito não oscila. O teste no Linux percorre 20 ms,
verifica a oscilação em L2 e a saída retificada em R2. A simulação detalhada
do chaveamento ainda pode executar abaixo do tempo real.
