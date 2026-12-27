"""Build, package and publish one or more native CircuitAliveEDA formats."""
import argparse
import os
from pathlib import Path
import platform
import re
import shlex
import shutil
import sys
from release_metadata import PACKAGE_NAMES, source_identity, record_build, verify_build
from release_version import parse_version
import release

ROOT = Path(__file__).resolve().parents[3]


def version_from_tag(tag):
    version = tag.removeprefix('v')
    parse_version(version)
    return version


def detect_version(explicit=None, tag=None):
    candidates = [value for value in (explicit, version_from_tag(tag) if tag else None,
                                     os.environ.get('RELEASE_VERSION')) if value]
    if candidates:
        if len(set(candidates)) != 1:
            raise ValueError('--tag, --version and RELEASE_VERSION must identify the same version')
        parse_version(candidates[0])
        return candidates[0]
    # CMake already uses Git tags as its version source. Do not introduce another version file.
    tags = release.output('git', 'tag', '--merged', 'HEAD', '--sort=-version:refname').splitlines()
    for value in tags:
        try:
            return version_from_tag(value)
        except ValueError:
            continue
    raise ValueError('No CircuitAlive version tag in this checkout. Fetch tags or specify --tag v10.0.7-alpha.4.3.0')


def host_platform():
    if platform.machine().lower() not in ('amd64', 'x86_64'):
        raise ValueError('Release builds require x86_64/amd64')
    if platform.system() == 'Windows':
        return 'windows'
    if platform.system() == 'Linux':
        info = platform.freedesktop_os_release()
        return {'fedora': 'fedora', 'ubuntu': 'ubuntu', 'debian': 'ubuntu'}.get(info.get('ID'), 'linux')
    raise ValueError('Use native Windows or Linux')


def select_formats(value, host, publishing=False, directory=None):
    aliases = {'fedora': 'rpm,appimage', 'ubuntu': 'deb', 'windows': 'exe'}
    if value:
        return release.packages.selected_formats(aliases.get(value, value))
    if publishing:
        found = tuple(kind for kind, name in PACKAGE_NAMES.items() if (directory / name).is_file())
        if not found:
            raise ValueError('No packages found; use --package or select --formats explicitly')
        return found
    if host not in aliases:
        raise ValueError('Select --platform fedora or ubuntu (container required on this distribution)')
    return release.packages.selected_formats(aliases[host])


def require_tools(names, hint):
    missing = [name for name in names if not shutil.which(name)]
    if missing:
        raise ValueError('Missing tools: ' + ', '.join(missing) + '. ' + hint)


def execute(command, dry_run=False, env=None):
    print(('[dry-run] ' if dry_run else '') + shlex.join(str(value) for value in command), flush=True)
    if not dry_run:
        release.run(*map(str, command), env=env)


def container_context(profile, dry_run):
    context = ROOT / '.circuitalive/release-containers' / profile
    if not dry_run:
        scripts = ['tools/circuitalive/release/build-deb.sh'] if profile == 'ubuntu' else [
            'tools/circuitalive/release/build-linux.sh', 'tools/circuitalive/dependencies-fedora.sh',
            'tools/circuitalive/env.sh']
        for relative in scripts:
            destination = context / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / relative, destination)
        shutil.copyfile(ROOT / 'tools/circuitalive/release/containers' / (profile + '.Dockerfile'), context / 'Dockerfile')
    return context


def linux_phases(profile, formats, args, version, commit, host):
    script = 'tools/circuitalive/release/' + ('build-linux.sh' if profile == 'fedora' else 'build-deb.sh')
    info = platform.freedesktop_os_release() if platform.system() == 'Linux' else {}
    native = (host == profile and info.get('VERSION_ID') == ('44' if profile == 'fedora' else '24.04')
              and not args.container and not args.engine)
    env = dict(os.environ, RELEASE_VERSION=version, RELEASE_COMMIT=commit,
               RELEASE_FORMATS=','.join(formats), CIRCUITALIVE_JOBS=str(args.jobs))
    phases = (['dependencies', 'build'] if args.build else []) + (['package'] if args.package else [])
    if args.package and not args.build and not args.dry_run:
        stage = ('stage/linux' if profile == 'fedora' else 'stage/deb') if native else 'stage/' + profile + '-container'
        verify_build(ROOT / stage, version, commit, ROOT)
    if native:
        if not args.dry_run:
            require_tools(['bash', 'git', 'python3'] + ([] if args.prepare else ['pkg-config']),
                          'Use --prepare to install platform prerequisites after installing Git/Python.')
        if args.prepare:
            execute(['bash', script, 'tools'], args.dry_run, env)
        if args.build:
            check = (['bash', 'tools/circuitalive/dependencies-fedora.sh', '--check'] if profile == 'fedora'
                     else ['bash', script, 'check'])
            execute(check, args.dry_run, env)
        for phase in phases:
            execute(['bash', script, phase], args.dry_run, env)
    else:
        engine = args.engine or ('podman' if shutil.which('podman') else 'docker')
        if not args.dry_run:
            require_tools([engine], 'Install Podman (sudo dnf install podman) or Docker; verify the engine is running.')
        context = container_context(profile, args.dry_run)
        image = 'circuitalive-release-' + ('fedora44' if profile == 'fedora' else 'ubuntu2404')
        execute([engine, 'build', '-t', image, str(context)], args.dry_run)
        # Dedicated container build trees preserve native developer build directories.
        env['CA_RELEASE_BUILD_DIR'] = 'build/' + profile + '-container'
        env['CA_RELEASE_STAGE_DIR'] = 'stage/' + profile + '-container'
        environment = []
        for key in ('RELEASE_VERSION', 'RELEASE_COMMIT', 'RELEASE_FORMATS', 'CIRCUITALIVE_JOBS',
                    'CA_RELEASE_BUILD_DIR', 'CA_RELEASE_STAGE_DIR'):
            environment += ['-e', key]
        # Host development RPMs can hardcode host paths/ABIs. The image already
        # contains its own native headers and runtimes; hide that optional prefix.
        isolation = ['--tmpfs', '/work/.circuitalive/deps'] if (ROOT / '.circuitalive/deps').is_dir() else []
        user = str(os.getuid()) + ':' + str(os.getgid())
        namespace = ['--userns=keep-id'] if engine == 'podman' else []
        for phase in phases:
            execute([engine, 'run', '--rm', *namespace, '--user', user, *isolation, *environment,
                     '-v', f'{ROOT}:/work:Z', '-w', '/work', image, 'bash', script, phase], args.dry_run, env)


def windows_phases(args, version, commit):
    if not args.dry_run:
        require_tools(['pwsh', 'git'], 'Install PowerShell 7 and Visual Studio 2022 with Desktop development with C++.')
        vswhere = Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')) / 'Microsoft Visual Studio/Installer/vswhere.exe'
        if not vswhere.is_file():
            raise ValueError('Install Visual Studio 2022 Build Tools with the Desktop development with C++ workload.')
    script = ROOT / 'tools/circuitalive/dev-windows.ps1'
    command = ['pwsh', '-NoProfile', '-File', script, '-Version', version, '-Jobs', str(args.jobs)]
    if args.build:
        for phase in ('prepare', 'build'):
            execute([*command, '-Phase', phase], args.dry_run)
        if not args.dry_run:
            record_build(ROOT / 'stage/windows-msvc', version, commit, ROOT)
    if args.package:
        if not args.dry_run:
            verify_build(ROOT / 'stage/windows-msvc', version, commit, ROOT)
        for phase in ('libraries', 'package'):
            execute([*command, '-Phase', phase], args.dry_run)


def menu_choice(title, options):
    print('\n' + title)
    print('  0. Cancelar')
    for number, label in enumerate(options, 1):
        print(f'  {number}. {label}')
    while True:
        value = input('Escolha: ').strip()
        if value == '0':
            return None
        if value.isascii() and value.isdigit() and 1 <= int(value) <= len(options):
            return int(value) - 1
        print('Digite um dos números da lista.')


def interactive_menu(args):
    actions = [
        ('Compilar, gerar instaladores e publicar', (True, True, True)),
        ('Compilar e gerar instaladores', (True, True, False)),
        ('Gerar instaladores da compilação existente', (False, True, False)),
        ('Publicar instaladores já existentes em dist/', (False, False, True)),
        ('Compilar incrementalmente', (True, False, False)),
        ('Gerar instaladores e publicar', (False, True, True)),
    ]
    action = menu_choice('CircuitAliveEDA — o que deseja fazer?', [label for label, _ in actions])
    if action is None:
        return False
    args.build, args.package, args.publish = actions[action][1]
    # The menu follows the native platform, including publication-only runs.
    if not args.formats:
        host = host_platform() if args.platform == 'auto' else args.platform
        args.formats = ','.join(select_formats(None, host))
    if args.publish:
        print(f'Consultando releases de {args.repository}...')
        releases = release.list_releases(args.repository)
        labels = ['Criar uma nova release']
        for item in releases:
            status = 'rascunho' if item.get('draft') else 'pré-release' if item.get('prerelease') else 'release'
            labels.append(f"{item['tag_name']} — {item.get('name') or item['tag_name']} ({status})")
        choice = menu_choice('Destino da publicação', labels)
        if choice is None:
            return False
        if choice:
            args.tag = releases[choice - 1]['tag_name']
            version = version_from_tag(args.tag)
            if args.tag != 'v' + version:
                raise ValueError('Esta tag não usa o formato v<versão> aceito pelo publicador.')
        else:
            args.tag = 'v' + version_from_tag(input('Versão da nova release (ex.: v10.0.7-alpha.4.3.1): ').strip())
            if any(item['tag_name'] == args.tag for item in releases):
                raise ValueError('Esta release já existe. Selecione-a na lista para publicar nela.')
    elif not args.tag and not args.version:
        try:
            default = 'v' + detect_version()
        except ValueError:
            default = ''
        value = input(f'Versão/tag{f" [{default}]" if default else ""}: ').strip()
        args.tag = value or default
        version_from_tag(args.tag)
    print(f'\nOperação: {actions[action][0]}\nTag: {args.tag or args.version}\nFormatos: {args.formats}')
    if args.publish:
        print('A publicação exige a mesma versão e commit da release escolhida.')
        print('Substituição de arquivos diferentes: ' + ('permitida (--replace)' if args.replace else 'desativada'))
    mode = menu_choice('Como continuar?', ['Simular (sem compilar ou publicar)'] if args.dry_run else
                       ['Executar', 'Simular (sem compilar ou publicar)'])
    if mode is None:
        return False
    args.dry_run = args.dry_run or mode == 1
    return True


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--menu', action='store_true', help='Choose actions and an existing/new release in the terminal')
    parser.add_argument('legacy_version', nargs='?', help=argparse.SUPPRESS)
    parser.add_argument('--build', action='store_true', help='Configure, compile, test and stage incrementally')
    parser.add_argument('--package', action='store_true', help='Package a matching preserved build without compiling')
    parser.add_argument('--publish', action='store_true', help='Publish verified packages already in dist/')
    parser.add_argument('--tag', help='Destination release tag; also supplies the internal version')
    parser.add_argument('--version', help='Override the Git-tag version (must agree with --tag)')
    parser.add_argument('--formats', '--format', help='rpm,appimage,deb,exe; all/linux/fedora/windows/ubuntu aliases')
    parser.add_argument('--platform', choices=('auto', 'fedora', 'ubuntu', 'windows'), default='auto')
    parser.add_argument('--dry-run', action='store_true', help='Print the plan without builds, downloads, uploads or file writes')
    parser.add_argument('--replace', action='store_true', help='Allow replacement of differing selected release assets')
    parser.add_argument('--prepare', action='store_true', help='Install missing native Linux tools before building')
    parser.add_argument('--container', action='store_true', help='Use a cached Linux build image even on the matching host')
    parser.add_argument('--engine', choices=('docker', 'podman'))
    parser.add_argument('--jobs', type=int, choices=(1, 2), default=2)
    parser.add_argument('--repository', default='ViniciusJesus-art/CircuitAliveEDA')
    parser.add_argument('--directory', type=Path, default=ROOT / 'dist', help='Existing package directory for publication')
    parser.add_argument('--upload-only', action='store_true', help=argparse.SUPPRESS)
    parser.add_argument('--from-artifacts', action='store_true', help=argparse.SUPPRESS)
    arguments = list(sys.argv[1:] if argv is None else argv)
    args = parser.parse_args(arguments)
    if not re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', args.repository):
        parser.error('Repository must be owner/name')
    if args.menu or (not arguments and sys.stdin.isatty()):
        if not interactive_menu(args):
            print('Operação cancelada.')
            return
    if args.legacy_version:
        if args.version and args.version != args.legacy_version:
            parser.error('Conflicting version arguments')
        args.version = args.legacy_version
        if not any((args.build, args.package, args.publish, args.upload_only, args.from_artifacts)):
            args.build = args.package = args.publish = True
    if args.upload_only or args.from_artifacts:
        args.publish = True
    if not any((args.build, args.package, args.publish)):
        parser.error('Select --build, --package and/or --publish')
    if args.build and args.publish:
        args.package = True
    if (args.build or args.package) and args.directory.resolve() != (ROOT / 'dist').resolve():
        parser.error('--directory selects existing packages for publication; packagers write to dist/')
    version = detect_version(args.version, args.tag)
    state = source_identity(ROOT)
    commit = state['commit']
    host = host_platform()
    selection_host = host if args.platform == 'auto' else args.platform
    formats = select_formats(args.formats, selection_host,
                             publishing=args.publish and not (args.build or args.package), directory=args.directory)
    print(f'Version: {version}; tag: v{version}; commit: {commit}; formats: {",".join(formats)}', flush=True)
    if args.publish and not args.dry_run:
        release.clean_checkout(commit)
        # Check the destination before spending time on a build.
        release.publication_target(args.repository, version, commit)
    if args.build or args.package:
        if host == 'windows':
            if formats != ('exe',):
                raise ValueError('Windows builds produce EXE; build Linux formats on Linux')
            windows_phases(args, version, commit)
        else:
            if 'exe' in formats:
                raise ValueError('EXE requires native Windows/MSVC; select Linux formats on this host')
            fedora = tuple(kind for kind in formats if kind in ('rpm', 'appimage'))
            if fedora:
                linux_phases('fedora', fedora, args, version, commit, host)
            if 'deb' in formats:
                linux_phases('ubuntu', ('deb',), args, version, commit, host)
        if not args.dry_run and source_identity(ROOT) != state:
            raise ValueError('Checkout changed during the build/package operation; nothing was uploaded')
    if args.publish:
        if args.dry_run:
            print('[dry-run] Check clean checkout, provenance, remote commit/tag, immutability and asset digests; '
                  'create the exact tag/release if missing; upload selected new/identical assets safely' +
                  (' (replace differing selected assets authorized)' if args.replace else ' (replacement forbidden)'))
        else:
            release.upload(args.directory, version, commit, args.repository, formats, replace=args.replace)


if __name__ == '__main__':
    main()
