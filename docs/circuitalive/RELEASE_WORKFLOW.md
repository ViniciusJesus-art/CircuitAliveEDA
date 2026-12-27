# Compilação e releases por plataforma

A interface central é `python scripts/release.py` (Python 3.11+). Ela reutiliza
os mesmos empacotadores e configurações do GitHub Actions. Compilar, empacotar e
publicar são operações separadas; nenhuma exige reconstruir as outras plataformas.
Os diretórios de build, os caches e os arquivos de instalação são preservados.

## Menu no terminal

No Fedora, execute:

```bash
python3 scripts/release.py
```

No Windows (PowerShell):

```powershell
python scripts/release.py
```

Sem argumentos, em um terminal interativo, o script abre um menu numerado. Também
é possível abri-lo explicitamente com `--menu`. Escolha as etapas (compilar,
empacotar e/ou publicar). Para publicação, o menu consulta o GitHub e lista as
releases existentes, incluindo pré-releases e rascunhos, além da opção de criar
uma nova. Uma release existente é selecionada pelo número e usa sua tag exata;
somente uma nova release exige digitar a versão. É necessário `gh auth login`
para consultar essa lista; uma falha na consulta interrompe a operação.

O menu usa RPM + AppImage no Fedora, EXE no Windows e DEB no Ubuntu. Antes de
iniciar, mostra o resumo e permite executar, simular ou cancelar. A simulação
do menu consulta a lista de releases, mas não compila nem publica. A opção `0`
cancela em qualquer lista. Sem publicação, nenhuma consulta ao GitHub é feita.
Uma release existente continua exigindo a mesma versão e commit. Arquivos
diferentes não são substituídos sem passar `--replace` explicitamente.

Os comandos com opções continuam funcionando sem menu, inclusive no CI.

## Nomes e versões

| Formato | Arquivo final em `dist/` | Ambiente de compilação |
| --- | --- | --- |
| EXE | `CircuitAliveEDA-x86_64.exe` | Windows x64, MSVC 2022 |
| AppImage | `CircuitAliveEDA-x86_64.AppImage` | Fedora 44 x86_64 |
| RPM | `CircuitAliveEDA-x86_64.rpm` | Fedora 44 x86_64 |
| DEB | `CircuitAliveEDA-amd64.deb` | Ubuntu 24.04 amd64 |

Somente o nome externo é fixo. A versão completa `KiCad-CircuitAlive`, por
exemplo `10.0.7-alpha.4.3.0`, continua no aplicativo, na janela Sobre, nos recursos
Windows, no instalador, nos metadados RPM/DEB e na tag `v10.0.7-alpha.4.3.0`.

Sem `--tag`/`--version`, a versão é obtida das tags CircuitAlive alcançáveis pelo
`HEAD`, ordenadas por versão. Git já é a fonte usada pelo CMake; não há um novo
arquivo de versão. Busque as tags com `git fetch --tags`. Para uma versão nova,
use `--tag v<versão>` em todos os passos: isso define a versão interna sem criar
uma tag até a publicação. `RELEASE_VERSION`, quando definido pelo CI, deve concordar
com os argumentos. Uma versão antiga cuja tag aponta a outro commit não pode ser
reutilizada para publicar o checkout atual: escolha uma nova versão.

Cada pacote tem `.sha256` e `.metadata.json` locais, contendo versão, commit,
formato, hash do conteúdo e indicação de origem com alterações locais. O envio
exige os dois arquivos. Renomear um pacote antigo ou informar um SHA na linha de
comando não o torna publicável. Builds anteriores sem esses registros precisam
ser reempacotados a partir de uma instalação verificada; não há importação cega.

## Dependências e configuração inicial

Todos os ambientes precisam de Git e Python 3.11+. A publicação exige GitHub CLI
(`gh`) e acesso de escrita ao repositório; a compilação não exige autenticação.
No Ubuntu 24.04, o Python nativo é 3.12. A arquitetura dos perfis é x86_64/amd64.

### Fedora 44

Instale as ferramentas e os headers com os auxiliares já existentes:

```bash
bash tools/circuitalive/release/build-linux.sh tools
sudo dnf install gh podman
```

O primeiro comando instala as dependências de
`tools/circuitalive/dependencies-fedora.sh`, além de `rpm-build`, ferramentas
Autotools, XSPICE, FFTW e SuiteSparse. Para verificar os pacotes de desenvolvimento:

```bash
bash tools/circuitalive/dependencies-fedora.sh --check
```

`--prepare` instala esses requisitos antes de um build nativo. Sem essa opção,
a interface informa os requisitos ausentes, sem instalar pacotes no sistema.
O build nativo utiliza `build/circuitalive` e `stage/linux`. Prefixos locais já
extraídos pelo auxiliar `--local` também são reconhecidos pelo manifesto de RPMs,
sem exigir reinstalar os mesmos headers no sistema.

### Ubuntu 24.04 e DEB a partir do Fedora

No Ubuntu, instale as ferramentas com:

```bash
bash tools/circuitalive/release/build-deb.sh tools
sudo apt install gh
```

A lista de dependências fica no próprio script: GCC, CMake/Ninja, wxGTK, wxPython,
Boost, OpenCascade, Protobuf, ferramentas de empacotamento e headers de sistema.
ngspice 47 e NNG 1.9.0 são preparados no prefixo privado `.circuitalive/deb-deps`,
com verificação de ABI, conteúdo e licenças antes da reutilização.

No Fedora, escolher `--formats deb` usa automaticamente um contêiner Ubuntu 24.04.
Instale Podman ou Docker e confirme que o mecanismo está funcionando. A imagem
`circuitalive-release-ubuntu2404` é construída com cache; suas ferramentas não são
reinstaladas em cada fase. Não são reutilizados binários Fedora dentro do DEB.

### Windows x64

Instale Git, Python 3.11+, PowerShell 7 e Visual Studio 2022/Build Tools com a carga
**Desktop development with C++** e Windows SDK. Instale o GitHub CLI para publicar:

```powershell
winget install --id GitHub.cli --exact
```

Execute em PowerShell nativo, fora do MSYS2/MinGW. Os auxiliares existentes
preparam o vcpkg fixado, os ports do projeto, SWIG e Inno Setup x64. Pacotes vcpkg
compatíveis e ferramentas já presentes são reutilizados. Os detalhes estão em
[BUILD_WINDOWS.md](BUILD_WINDOWS.md). O build fica em `build/windows-msvc` e a
instalação reutilizável em `stage/windows-msvc`.

### Autenticação do GitHub CLI

```bash
gh auth login
gh auth status
```

Selecione GitHub.com e uma credencial com acesso de escrita ao repositório. Não
adicione tokens a arquivos do projeto. O Actions usa `github.token` com
`contents: write` somente no job de publicação. `--repository dono/repositorio`
permite escolher outro destino. O commit precisa já existir nesse repositório:
faça o push do commit antes de publicar. O script nunca envia seu código ou
altera tags existentes para contornar essa verificação.

## Comandos locais

Os exemplos abaixo usam uma versão ilustrativa; substitua-a pela versão nova.
No Windows use `python` em vez de `python3`.

```bash
# Exibir todas as opções, ou apenas o plano (sem downloads nem alterações).
python3 scripts/release.py --help
python3 scripts/release.py --build --publish --tag v10.0.7-alpha.4.3.0 --dry-run

# Fedora: compilar/testar e preservar a instalação, sem empacotar/publicar.
python3 scripts/release.py --build --tag v10.0.7-alpha.4.3.0

# Empacotar essa instalação sem compilar C++ novamente.
python3 scripts/release.py --package --formats rpm,appimage --tag v10.0.7-alpha.4.3.0

# Selecionar somente um formato.
python3 scripts/release.py --package --formats appimage --tag v10.0.7-alpha.4.3.0

# Fedora: build + DEB nativo Ubuntu dentro de um contêiner.
python3 scripts/release.py --build --package --formats deb --engine podman --tag v10.0.7-alpha.4.3.0

# Ubuntu: build + DEB nativos (detecção automática).
python3 scripts/release.py --build --package --tag v10.0.7-alpha.4.3.0

# Windows: build + EXE, usando os mesmos scripts MSVC do Actions.
python scripts/release.py --build --package --tag v10.0.7-alpha.4.3.0

# Publicar somente os pacotes já disponíveis; não compila nem empacota.
python3 scripts/release.py --publish --formats rpm,appimage --tag v10.0.7-alpha.4.3.0

# Build + publicação inclui automaticamente o empacotamento necessário.
python3 scripts/release.py --build --publish --formats rpm --tag v10.0.7-alpha.4.3.0

# Autorizar explicitamente substituir arquivos diferentes dos formatos selecionados.
python3 scripts/release.py --publish --formats exe --tag v10.0.7-alpha.4.3.0 --replace
```

Sem `--formats`, build/empacotamento selecionam RPM/AppImage no Fedora, DEB no
Ubuntu e EXE no Windows. Publicação isolada detecta os pacotes presentes em
`dist/`; use uma seleção explícita se o diretório contiver versões antigas de
outras plataformas. `--formats linux` seleciona RPM, AppImage e DEB; `all` exige os
quatro pacotes e é útil para publicar arquivos já reunidos. Não há compilação
cruzada de EXE no Linux. `--platform` escolhe os padrões de formato; `--container`
força um ambiente Linux isolado, e `--engine docker|podman` escolhe seu mecanismo.
`--jobs 1|2` mantém os limites de recursos dos perfis de release.

Os contêineres locais usam `build/fedora-container` ou `build/ubuntu-container` e
as instalações correspondentes em `stage/`, separados dos builds nativos. Os
volumes preservam builds, dependências e caches entre execuções. Headers e runtimes
da imagem não são misturados com o prefixo opcional de desenvolvimento do host. O primeiro uso
precisa baixar a imagem, ferramentas e fontes; os seguintes reutilizam o cache.
O runtime Fedora também é reutilizado se receita, patch, compilador e verificações
de ABI continuarem compatíveis.

O build registra hashes da instalação fora do pacote, em
`.circuitalive/release-builds/`. `--package` exige a mesma versão, commit, estado
das fontes e arquivos instalados. Se qualquer um mudar, execute `--build` novamente;
é incremental, sem apagar o diretório de compilação. A etapa de build executa os
testes existentes do perfil. Bibliotecas de componentes, traduções e runtimes
continuam sendo tratados pelos empacotadores originais.

## Publicação incremental e retomada

1. No Fedora, use `--build --package --formats rpm,appimage --tag v<versão>`.
2. Com o checkout limpo e o commit enviado ao GitHub, execute `--publish` para esses formatos.
3. A primeira publicação cria a tag **exatamente no commit dos pacotes**, cria uma
   release temporariamente em rascunho, envia os arquivos e publica a release.
4. No Windows, faça checkout do **mesmo commit**, use a mesma versão e gere o EXE.
5. Execute `--publish --formats exe --tag v<versão>`: o EXE é acrescentado sem
   recriar a release, mudar sua tag ou alterar os pacotes Linux.

A ordem inversa e a combinação com Actions usam a mesma lógica. Se apenas parte
do upload terminar, repita **somente `--publish`**: os arquivos já idênticos são
pulados, e os ausentes são enviados. Nenhuma recompilação é necessária. Releases
existentes mantêm título, descrição, condição de pré-release e demais configurações;
um rascunho retomado é publicado somente depois de todos os uploads selecionados.

Arquivos diferentes com o mesmo nome causam erro antes de qualquer alteração
remota. `--replace` autoriza substituir somente os arquivos conflitantes da seleção.
Os formatos de outras plataformas permanecem intactos. O GitHub CLI implementa
`--clobber` apagando o asset anterior antes de enviar o novo: uma falha nesse upload
pode exigir nova tentativa. Veja o [manual oficial](https://cli.github.com/manual/gh_release_upload).
O resumo final informa os arquivos enviados, os já idênticos e os formatos pendentes.

O destino é verificado por tag e commit, incluindo tags anotadas. A versão e o
conteúdo de cada pacote precisam concordar com sua procedência. Checkouts com
alterações locais ou arquivos não rastreados não podem publicar. Builds de
desenvolvimento com alterações locais podem ser gerados, mas seus pacotes não
se tornam publicáveis apenas revertendo essas alterações depois.

Cada formato publicado tem um ZIP auxiliar independente, por exemplo
`CircuitAliveEDA-exe-auxiliares.zip`, contendo manifesto e checksum daquele pacote.
Isso evita que acrescentar uma plataforma exija substituir um ZIP compartilhado.
O ZIP global versionado continua disponível nos artefatos de conferência do Actions.

**Releases imutáveis são incompatíveis com acréscimos após a publicação.** O script
consulta a configuração do repositório e o estado da release e recusa o envio se a
imutabilidade estiver habilitada, sem mudar a configuração. Caso a API/credencial
não permita essa consulta, a publicação falha com o erro recebido. Veja a
[documentação do GitHub](https://docs.github.com/en/repositories/releasing-projects-on-github/managing-releases-in-a-repository).
Uma release antiga sem procedência verificável não deve ser usada para reunir
pacotes de commits diferentes; nesse caso, crie uma nova versão.

## GitHub Actions

Abra **Actions → Release packages (all or individual) → Run workflow** na `main`.
`version` pode ficar vazio para usar a fonte Git; preencher esse campo equivale a
`--version`. Escolha `target`: `windows`/`exe`, `fedora`, `rpm`, `appimage`, `deb`,
`linux` ou `all`. Apenas as plataformas selecionadas são compiladas. Desmarque
`publish_release` para baixar os artefatos sem publicação remota. `replace_assets`
é desmarcado por padrão e equivale ao `--replace`.

Os jobs conservam os caches e os empacotadores dos perfis existentes. Os pacotes
com nomes fixos e seus registros de procedência são reunidos, verificados e enviados
por `scripts/release.py --publish`. Não existe opção que dispense procedência de
artefatos do CI. Os pontos de entrada antigos continuam disponíveis, mas passam pela
mesma validação; prefira a interface central para novos comandos.

O workflow **Windows installer (MSVC)** preserva o runtime antes de empacotar.
`runtime_run_id` permite reempacotá-lo sem recompilar; sua versão, commit e hashes
continuam sujeitos à validação. **Re-run jobs** usa o commit da execução original;
para incorporar correções novas, inicie outra execução na `main` atualizada.
Pushes e tags não iniciam releases automaticamente.

## Downloads e pré-releases

Os botões dos READMEs abrem a página de releases, que também mostra pré-releases.
Para um download direto de uma versão conhecida, use:

```text
https://github.com/ViniciusJesus-art/CircuitAliveEDA/releases/download/<tag>/CircuitAliveEDA-x86_64.exe
https://github.com/ViniciusJesus-art/CircuitAliveEDA/releases/download/<tag>/CircuitAliveEDA-x86_64.AppImage
https://github.com/ViniciusJesus-art/CircuitAliveEDA/releases/download/<tag>/CircuitAliveEDA-x86_64.rpm
https://github.com/ViniciusJesus-art/CircuitAliveEDA/releases/download/<tag>/CircuitAliveEDA-amd64.deb
```

`/releases/latest/download/<arquivo>` só serve para a release estável marcada como
latest e somente se aquele formato já estiver disponível nela. Não resolve a
pré-release mais nova. Novas versões `alpha` são criadas como pré-releases;
releases existentes não são reclassificadas pelo script. O endpoint REST latest
[exclui rascunhos e pré-releases](https://docs.github.com/en/rest/releases/releases#get-the-latest-release).

## Validação sem publicar nem recompilar plataformas

```bash
python3 qa/tests/cli/test_release_metadata.py
python3 qa/tests/cli/test_release_cli.py
python3 qa/tests/cli/test_incremental_release.py
python3 qa/tests/cli/test_release_artifacts.py
python3 qa/tests/cli/test_release_versions.py
python3 qa/tests/cli/test_release_workflow.py
python3 qa/tests/cli/test_windows_installer.py
```

Os testes usam pacotes pequenos, repositórios Git temporários e mocks do GitHub.
Cobrem as duas ordens de publicação, uploads parciais, repetição idempotente,
conflitos com/sem autorização, tags divergentes, imutabilidade, versão/hash/commit
inválidos, arquivos locais alterados e planejamento das fases por plataforma.
Os testes reais de instalação Windows são pulados quando Inno Setup/Windows não
estão disponíveis. Esses testes não substituem os builds e smoke tests nativos.

A AppImage permanece limitada a Fedora 44/glibc 2.43 ou runtime compatível mais
novo. O DEB é compilado para Ubuntu 24.04; distribuições Debian precisam satisfazer
as dependências declaradas, sem garantia de compatibilidade universal. A mudança
não altera o conteúdo funcional dos instaladores nem os requisitos de runtime.
