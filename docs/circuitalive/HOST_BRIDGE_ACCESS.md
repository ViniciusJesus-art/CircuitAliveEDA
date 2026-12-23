# Autorização de conexões externas

Play apresenta uma janela antes de iniciar qualquer circuito que use a Host
Bridge. Ela lista todos os componentes, transportes, operações, dispositivos,
endereços e portas, além de formato serial e política de reconexão. Uma escuta
em `0.0.0.0` informa que aceita conexões da rede local em todas as interfaces IPv4.
Portas locais automáticas são identificadas como atribuídas pelo sistema.

O plano vem somente dos componentes ativos do snapshot da simulação. Ter modelos
Host instalados no catálogo não solicita acesso. Projetos com LEDs, resistores,
MCUs ou periféricos internos, sem um modelo Host ativo, seguem sem essa janela.
Interfaces marcadas como excluídas da simulação também não entram no plano.

**Negar é a opção padrão.** Esc e fechar a janela também negam e cancelam o início
da simulação. Circuitos sem Host Bridge não exibem a janela. Transportes
desconhecidos não podem ser autorizados pela interface: a integração precisa
primeiro descrever as operações que realizará.

A aprovação vale somente para as configurações exatas e a execução corrente.
Pause/Resume preservam a permissão do snapshot congelado. Stop, alterações do
circuito e uma nova execução exigem nova revisão. O editor cancela o início se
o esquema mudar enquanto a janela estiver aberta. A autorização não é gravada
em esquemáticos, modelos, projetos ou listas de arquivos confiáveis. Receber um
esquema de outra fonte não traz consigo uma aprovação válida.

O serviço `HOST_BRIDGE` bloqueia por padrão antes de iniciar a thread de I/O ou
construir um backend. Todo o plano precisa estar autorizado, impedindo aberturas
parciais. O particionador verifica o plano global antes de iniciar seus workers.
Campos como `authorized` dentro de opções de um modelo não concedem acesso.
Valores não confiáveis são apresentados com escapes para impedir que controles
ou caracteres de direcionamento de texto falsifiquem a descrição da solicitação.

Os escopos incluem identidade do componente, transporte, dispositivo, endereço,
portas, formato serial, reconexão, abertura automática, filas e opções efetivas do
modelo. Mudar qualquer um desses campos invalida a aprovação anterior. Reconexões
e comandos de módulos não podem ampliar o destino autorizado. Os módulos AT
recebem um único endpoint fixo e recusam comandos para outros endereços/portas.

Clientes C++ sem GUI também começam sem autorização. O controlador confiável pode
revisar `HostConnectionRequests` e emitir `HostAccessGrantsFor` após sua decisão
explícita. Os escopos são passados em `SIM_SESSION_CONFIG::hostAccessGrants`.
São descrições de permissões, não segredos/certificados: não devem ser importados
de arquivos de projeto. O worker prepara canais bloqueados quando não há escopo
correspondente e recusa sua ativação. Stop remove a autorização inclusive da
configuração usada para reiniciar o worker.

O protocolo IPC é versão **7**, para impedir mistura com workers antigos que
não aplicavam essa política. Atualizar e reiniciar aplicativo e worker juntos.

Esse controle protege o acesso realizado pela Host Bridge. Não representa um
sandbox completo do KiCad, de plugins/bibliotecas nativas ou dos drivers do
sistema operacional. Só autorizar os recursos solicitados por esquemas e
firmwares em que se confia.

## Verificação

`qa_host_access_gui` exercita a janela com wxWidgets: padrão Negar, fechamento,
aprovação explícita, destinos exibidos e caracteres não confiáveis escapados.
Os casos `HostBridge*` verificam a recusa antes de construir um backend, planos
parcialmente aprovados, mudanças de configuração, revogação por Stop e comunicação
por UART elétrica, PTY e TCP com firmware STM32.

`qa_host_bridge_access` envia solicitações diretamente ao worker, sem as guardas
da API/GUI. Para UART, USB e Wi-Fi, opções forjadas não concedem acesso; a porta
continua disponível enquanto o worker está vivo, antes de Stop. O teste também
pode ser executado com `python3 qa/tests/cli/test_host_bridge_access.py --worker
<caminho-do-worker>`; a coleta geral por pytest o ignora quando não é informado
`CIRCUITALIVE_TEST_WORKER`.

## Componentes físicos / Physical components

Veja [Componentes e conexões externas](COMPONENT_HOST_INTERFACES.md) para associação automática de conectores USB e PHY LAN8742A, contratos independentes da MCU e limites dos adaptadores de teste.
