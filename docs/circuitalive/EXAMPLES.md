# Coleção de exemplos

**Arquivo → Exemplos New Feature** existe no gerenciador de projetos e no editor de
esquemáticos. Os 24 projetos de `demos/simulation/New-Feature/` estão organizados em nove áreas:
básico, analógico/fontes, lógica digital, memória, infravermelho/áudio,
ATmega/Arduino, STM32, interfaces com o computador e sistemas integrados.

O gerenciador abre o `.kicad_pro` selecionado pelo fluxo normal de abertura de
projetos. O editor abre o esquemático em outra janela, mantendo o projeto atual.
A seleção abre o original diretamente, conforme solicitado; não cria cópias,
não pressiona Play e não executa scripts externos. Cada pasta pode ser aberta
normalmente sem usar o menu. Salvar como permite criar uma versão separada.

Cada projeto inclui README em português/inglês, símbolos embutidos e os recursos
necessários por caminhos relativos: HEX/BIN/ELF de firmware, imagens de memória
e modelos locais específicos. Não é necessário baixar fontes ou compilar para
executar os exemplos. As fontes e licenças acompanham os firmwares; regenerar
firmware ST HAL exige a cadeia ARM e as dependências descritas em seu README.

## Interfaces externas

Só os cinco projetos marcados com `host_access` usam a Host Bridge. Abrir o
projeto não concede autorização: Play continua exigindo a revisão dos recursos.
Exemplos locais e interfaces excluídas da simulação não solicitam conexões.

- Terminal TCP: STM32 com firmware de eco e módulo UART físico; escuta em
  `127.0.0.1:7778`. `terminal.py` é um cliente externo opcional, executado
  manualmente, usando somente a biblioteca padrão do Python.
- Terminal PTY: firmware de eco com Host UART; o monitor mostra `/dev/pts/N`
  no Linux. Windows exige selecionar uma porta serial ou par COM virtual
  previamente instalado. O sistema não instala drivers automaticamente.
- HTTP por UART: o STM32 interpreta o pedido HTTP e gera a resposta; o socket
  e TCP/IP pertencem ao sistema operacional.
- Wi-Fi AT virtual: firmware STM32 envia comandos de associação virtual,
  escuta TCP, comprimento/envio de resposta e fechamento ao módulo AT. Um
  navegador real recebe sua resposta em `http://127.0.0.1:7777/`. Não é emulação
  de CPU/firmware ESP, rádio ou pilha Wi-Fi física.
- USB CDC F103/F427: descritores e eco binário executados pelo firmware HAL PCD,
  exportados em localhost:3240 por USB/IP. Exige controlador virtual instalado
  separadamente e attach explícito para criar um dispositivo no sistema.
  `usbip_probe.py` faz um teste de protocolo sem anexação ao sistema operacional.
- Ethernet F427: HAL ETH e lwIP no firmware, HTTP em localhost:8080 e eco UDP;
  PHY RMII virtual e NAT libslirp. Saída para rede bloqueada por padrão. Veja [STM32_ETHERNET.md](STM32_ETHERNET.md).
- USB diagnóstico: mantém firmware HAL somente GPIO para demonstrar a espera por
  descritores quando o firmware escolhido não implementa USB. Não enumera CDC/HID.

Os exemplos HTTP compartilham a porta 7777: executar um por vez ou ajustar
porta e firmware. Pause preserva conexões; Stop fecha os recursos e revoga a
autorização. O tempo de execução de firmware interpretado pode exceder o tempo
simulado.

## Organização e manutenção

`demos/simulation/New-Feature/catalog.json` define áreas, nomes/descrições em português e inglês,
projeto, esquemático, README, uso de Host Bridge e estado `ready`/`diagnostic`.
`common/circuitalive/examples.cpp` valida o catálogo e monta o menu compartilhado;
os dois editores mantêm apenas os pontos de integração de abertura.

A descoberta prioriza `CIRCUITALIVE_EXAMPLES_DIR`, quando definida. Em seguida,
busca a coleção instalada em `share/kicad/demos/simulation/New-Feature`, junto dos recursos da
aplicação, e usa `demos/simulation/New-Feature/` no checkout como alternativa para desenvolvimento.
A instalação via CMake inclui a coleção mesmo se os demos originais do KiCad
estiverem desativados. Os empacotadores Linux/Windows já preservam essa árvore.

O menu lista exclusivamente as entradas de `New-Feature/catalog.json`; os demais
projetos de `demos/simulation` continuam acessíveis por **Abrir projetos de
demonstração**. Para acrescentar um exemplo, coloque o projeto e seus recursos
dentro de `New-Feature`, crie seu README e registre a entrada no catálogo,
usando caminhos relativos à coleção. A próxima instalação inclui esses arquivos.

Os caminhos do catálogo precisam apontar para arquivos dentro da coleção.
Caminhos absolutos, travessia por `..` e links que escapem da pasta são recusados.
O catálogo não contém comandos executáveis, aprovações ou permissões persistidas.

Regeneração determinística dos projetos novos e do catálogo (os esquemáticos
básicos, IR e AVR são mantidos diretamente na coleção):

```sh
python3 tools/circuitalive/examples/generate.py
python3 qa/tests/cli/test_example_projects.py
```

O gerador precisa das bibliotecas KiCad locais apenas para reconstruir os
símbolos embutidos. A coleção pronta não depende delas para a simulação.
Ele recria o catálogo e os projetos gerados; incorpore alterações permanentes
desses arquivos ao gerador antes de executá-lo novamente.

Os testes C++ carregam todos os esquemáticos, verificam recursos e o plano de
acesso, executam os projetos locais e recusam os Host sem aprovação. Outro teste
executa o firmware incluído no exemplo Wi-Fi e verifica uma resposta HTTP por
socket real, com porta isolada para não interferir em serviços do usuário.
Testes gráficos verificam localização, seleção explícita e abertura sem cópia.

```sh
build/circuitalive/qa/tests/spice/qa_spice \
  --run_test=BundledExampleProjects*,BundledWifiAtExample*,HostModuleUnmodeledPins*
build/circuitalive/qa/tests/spice/qa_host_access_gui --run_test=Examples*
```
