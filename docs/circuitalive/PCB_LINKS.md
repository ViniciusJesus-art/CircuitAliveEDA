# Vínculos entre esquemático e PCB

As páginas principais e hierárquicas de um projeto fazem parte de um único
circuito e alimentam o arquivo `.kicad_pcb` com o nome do projeto. Salve o projeto
para persistir a lista de páginas. Abrir uma página declarada no projeto mantém
essa associação, mesmo que exista um arquivo de projeto antigo com o nome da
página. O editor de PCB também pode abrir as páginas declaradas quando não existe
um esquemático com o nome do projeto.

## Vínculo por Reference

A opção **Re-link footprints ... based on their reference designators** fica
marcada por padrão na janela **Tools > Update PCB from Schematic**. A associação
é resolvida para a placa inteira antes de aplicar mudanças:

1. A **Reference** tem prioridade: o U1 do esquema usa o U1 já existente na PCB.
2. Se a nova referência ainda não tiver um footprint associado, o caminho da
   instância e o UUID do símbolo recuperam a posição anterior após uma renomeação.
3. Um UUID de símbolo único também permite recuperar movimentos entre páginas.

Assim, renomear U1/U2 para U12/U13 atualiza as peças existentes quando U12/U13
não estão na placa. Ao permutar referências que já existem na PCB, prevalece o
vínculo por Reference. Desmarque a opção de revincular por referência para usar
somente a identidade do símbolo, inclusive ao permutar referências.

Símbolos com várias unidades continuam sendo um único encapsulamento, inclusive
quando suas unidades estão em páginas diferentes. Instâncias repetidas de uma
folha compartilhada mantêm seus vínculos individuais. Referências duplicadas e
múltiplos footprints indistinguíveis impedem a atualização e aparecem no relatório.
Variantes explicitamente configuradas podem ter footprints diferentes com a mesma
referência.

## Atualização ao retornar à PCB

Abra a PCB pelo projeto para usar a comunicação entre os editores. Trazer o
editor de PCB para o foco sincroniza automaticamente os componentes já
posicionados: conexões, referências, valores, campos e footprints atribuídos.
O primeiro clique ou foco no canvas, nas barras ou nos painéis da PCB solicita
uma nova sincronização. São recalculadas as conexões de todas as páginas usando
as edições atuais do esquema, mesmo antes de salvar. Adicionar, renomear, remover,
desfazer ou refazer labels não exige mover o componente para atualizar seus pads.
Prévias ainda não colocadas das ferramentas são canceladas para obter um estado
estável; as edições já confirmadas são mantidas. Diálogos abertos continuam
adiando a sincronização. Símbolos novos precisam estar anotados com referências válidas.

A sincronização automática usa somente um esquemático já aberto. Abrir a PCB
ou fechar o esquemático não abre nem reabre a janela do esquema. Para retomar a
sincronização e a lista de componentes pendentes, abra o esquema pelo projeto.
Uma comparação sem mudanças não marca a placa como modificada nem exige salvar.

Essa atualização mantém a posição e a orientação das peças, usa a substituição
normal quando a atribuição de footprint muda e não insere componentes novos.
As mudanças entram no histórico de desfazer da PCB. A placa continua precisando
ser salva normalmente. A janela **Update PCB from Schematic** permanece disponível
para revisar o relatório, escolher opções e adicionar componentes em lote.

Se um símbolo desaparecer do esquema ou for excluído da placa, a próxima atualização
mantém seu footprint, acrescenta o campo visível `CA.LinkStatus` com o texto
**Missing schematic symbol** na camada `Cmts.User` e limpa as redes, funções e tipos
dos pads. O relatório também avisa sobre o componente. O caminho histórico do símbolo
é mantido para permitir recuperar a mesma posição após desfazer a exclusão e atualizar
novamente. O aviso desaparece quando o vínculo é recuperado.

No canvas da PCB, o footprint e seus pads ficam escurecidos, sem selo adicional,
mesmo sem seleção e com a camada de comentários oculta.
Ao sincronizar, os trechos fisicamente conectados de trilhas, arcos e vias são
comparados com os pinos do esquema. Se um símbolo/pino desaparecer ou uma ligação
antiga perder seu vínculo após separar redes no esquema, o cobre recebe o mesmo escurecimento e trilhas
e arcos exibem **MISS** na própria linha do cobre, com a orientação e o tamanho
do texto de rede, sem caixa ou etiqueta flutuante. Apenas renomear uma rede, mantendo a ligação entre os
mesmos pinos, não causa esse aviso. Os avisos permanecem ao salvar e reabrir,
participam do desfazer/refazer e são retirados na sincronização após restaurar
as ligações. São indicadores de tela; não acrescentam desenho aos Gerbers nem
às impressões. Um trecho marcado pode conter um curto físico: o cobre continua
na placa e precisa ser revisado.

As trilhas de cobre existentes permanecem: limpar a atribuição lógica de um pad
não remove uma ligação física de cobre. Revise o roteamento e execute o DRC após
alterar conexões ou remover componentes. A opção **Delete footprints with no symbols**
remove os footprints sem símbolo; os bloqueios continuam sendo respeitados.
Footprints com o atributo **Board only** conservam seus campos e suas conexões.

Ao concluir uma edição de roteamento, o editor reavalia o cobre usando as posições
atuais, sem depender de contatos antigos no cache. Reconectar uma trilha marcada
**MISS** a pads que pertencem à mesma rede do esquema retira o aviso de todo o
trecho fisicamente conectado, incluindo vias e ligações entre camadas por pads
de passagem. Não é necessário alternar entre os editores para atualizar o aviso.
O ajuste acompanha a edição no mesmo passo de desfazer/refazer. Cobre que continua
isolado, toca um pino ausente ou conserva uma rede antiga incompatível com os
pinos atuais permanece marcado.

Uma trilha atribuída a uma rede atual e conectada a um pino dessa rede recupera
seu estado normal mesmo quando encosta fisicamente em outra rede válida. Esse
contato é um curto apontado pelo DRC; não apaga o vínculo da trilha com o esquema
nem transmite **MISS** às outras redes que tocam o mesmo cobre. A revalidação
não muda nomes de redes nem remove os contatos físicos para esconder o curto.

No painel **Selection Filter**, **Missing** (**Ausentes** em português) controla a seleção dos footprints
marcados por ausência do símbolo no esquema. Desmarque essa opção para impedir
selecionar esses footprints e seus itens internos. Os footprints vinculados e os
definidos como **Board only** continuam sob o filtro **Footprints**.
Clique com o botão direito em **Ausentes** e escolha **Apenas ausentes** para
isolar essa categoria; **Ctrl+A** seleciona todos os footprints missing visíveis
permitidos pelos filtros de camadas e bloqueios. O estado é salvo no projeto.
Esse filtro não inclui componentes pendentes de posicionamento nem trilhas
marcadas **MISS**.

## Labels ligadas ao GND

O símbolo global de alimentação `GND` tem prioridade sobre labels de sinal para
nomear a rede. Ao ligar `/CARD_DETECT` ao GND, os pontos alcançados por essa label
passam a pertencer à rede `GND`; as outras conexões de terra mantêm esse nome.
O texto `/CARD_DETECT` permanece na label como alias, sem renomear as labels do
esquema. Ao desfazer essa ligação, `/CARD_DETECT` volta a ser uma rede independente.

## Painel Pending Footprints

O painel reúne os componentes de todas as páginas que vão para a PCB e ainda
não estão posicionados. Cada linha mostra **Reference** e **Value**, com uma prévia
do footprint selecionado. Componentes excluídos da placa não entram na lista.
Uma atribuição ausente aparece como **(no footprint)**; atribua o footprint no
esquemático antes de tentar posicioná-lo.

1. Selecione uma linha no painel.
2. Clique em uma área vazia da PCB para trazer o footprint ao ponteiro.
3. Mova a prévia e clique novamente para posicionar. Rotação e troca de lado
   também funcionam durante a prévia.
4. O item sai da lista, e o próximo clique vazio traz o componente seguinte,
   sem precisar voltar ao painel.

Clicar sobre um footprint, trilha, texto ou outro objeto existente mantém a
seleção normal do editor. **Esc** cancela a prévia sem inserir o componente;
um segundo **Esc** encerra a escolha. Trocar de janela também cancela a prévia,
permitindo atualizar o esquema antes de continuar. Desfazer um posicionamento
devolve o componente à lista, e refazer o remove novamente.

A lista se atualiza junto com a PCB ao retornar ao editor, incluindo componentes
adicionados ou excluídos no esquema e mudanças em referência, valor e footprint.
Ela também acompanha alterações locais e posicionamentos na placa. O botão
**Float / dock** alterna entre painel acoplado e janela flutuante; a disposição
é salva. **View > Panels > Pending Footprints** mostra ou oculta o painel.

Criar uma página encerra ferramentas e prévias na folha original antes da troca.
Os comandos do menu **Pages** aguardam o fechamento do menu antes de abrir diálogos
ou trocar a folha, e a nova página devolve o foco à ferramenta de seleção.
