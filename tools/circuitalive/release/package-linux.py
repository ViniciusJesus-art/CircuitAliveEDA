#!/usr/bin/env python3
"""Bundle the Fedora 44 x86_64 build, component libraries, Python and runtime dependencies."""
import argparse,hashlib,importlib.util,json,os,re,shutil,subprocess,sys
from pathlib import Path
from release_version import parse_version
from release_metadata import PACKAGE_NAMES, record_package
from programmable_assets import validate_programmable_assets
from release_inputs import copy_project_licenses
from host_elf import runtime_elf_files
from component_libraries import LIBRARIES, validate_component_libraries, validate_installed_assets, verify_first_start, install_custom_component_libraries
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--prefix',type=Path,required=True);p.add_argument('--libraries',type=Path,required=True)
p.add_argument('--version',default='10.0.7-alpha.1');p.add_argument('--commit',required=True)
p.add_argument('--output',type=Path,required=True);p.add_argument('--reuse',action='store_true')
p.add_argument('--skip-tar',action='store_true',help='Omit the additional tar.zst portable archive')
p.add_argument('--skip-rpm',action='store_true',help='Generate the bundle/AppImage without building an RPM')
p.add_argument('--appimagetool',type=Path,help='Also generate and smoke-test an AppImage')
p.add_argument('--appimage-runtime',type=Path,help='Pinned x86_64 type-2 AppImage runtime')
args=p.parse_args()
if bool(args.appimagetool) != bool(args.appimage_runtime):p.error('AppImage creation requires both tool and runtime')
release_version=parse_version(args.version)
root=Path(__file__).resolve().parents[3];out=args.output.resolve();out.mkdir(parents=True,exist_ok=True)
work=out/'work';app=work/'CircuitAliveEDA';app.mkdir(parents=True,exist_ok=True)
ignore=shutil.ignore_patterns('.git','.history','*-backups','*.kicad_prl','~*.lck','__pycache__','*.pyc','*.pyo')
python_version=f'python{sys.version_info.major}.{sys.version_info.minor}'
if args.reuse:
    copied=set(json.loads((app/'PACKAGE-INFO.json').read_text())['bundled_shared_libraries'])
    for binary in (args.prefix/'bin').iterdir():
        if binary.is_file():shutil.copy2(binary,app/'bin'/binary.name)
    # dlopen dependencies do not appear in the executable's ELF dependency tree.
    # Refresh the optional frame NAT backend along with the updated worker.
    slirp=args.prefix/'lib64/libslirp.so.0'
    if slirp.is_file():
        shutil.copy2(slirp,app/'lib64/libslirp.so.0');copied.add('libslirp.so.0')
    shutil.copytree(args.prefix/'lib/circuitalive/esp32',app/'lib/circuitalive/esp32',dirs_exist_ok=True)
    shutil.copytree(args.prefix/'share/circuitalive',app/'share/circuitalive',dirs_exist_ok=True)
    shutil.copytree(args.prefix/'share/kicad/demos/simulation',
                    app/'share/kicad/demos/simulation',dirs_exist_ok=True,ignore=ignore)
else:
    shutil.copytree(args.prefix,app,dirs_exist_ok=True,symlinks=False,ignore=ignore)
    validate_component_libraries(args.libraries)
    for folder in LIBRARIES:
     source=args.libraries/folder
     shutil.copytree(source,app/'share/kicad'/folder,dirs_exist_ok=True,symlinks=False,ignore=ignore)
    python_version=f'python{sys.version_info.major}.{sys.version_info.minor}'
    for directory in (Path('/usr/lib')/python_version,Path('/usr/lib64')/python_version):
     if directory.exists():shutil.copytree(directory,app/'lib'/python_version,dirs_exist_ok=True,ignore=shutil.ignore_patterns('site-packages','test','__pycache__','*.pyc'))
    site=app/'lib'/python_version/'site-packages';site.mkdir(parents=True,exist_ok=True)
    wx=root/'.circuitalive/deps/usr/lib64'/python_version/'site-packages/wx'
    if not wx.exists():
     wx_spec=importlib.util.find_spec('wx')
     if wx_spec and wx_spec.origin:wx=Path(wx_spec.origin).parent
    if not wx.exists():raise SystemExit('Missing wxPython runtime')
    shutil.copytree(wx,site/'wx',dirs_exist_ok=True,ignore=ignore)
    for module in ('six.py','typing_extensions.py'):
     for directory in (Path('/usr/lib')/python_version/'site-packages',Path('/usr/lib64')/python_version/'site-packages'):
      if (directory/module).exists():shutil.copy2(directory/module,site/module);break
    component_licenses=args.libraries.parent/'licenses'
    if component_licenses.exists():shutil.copytree(component_licenses,app/'share/licenses/component-libraries',dirs_exist_ok=True)
    local_licenses=root/'.circuitalive/deps/usr/share/licenses'
    if local_licenses.exists():shutil.copytree(local_licenses,app/'share/licenses/local-dependencies',dirs_exist_ok=True)
    copy_project_licenses(root,app)
    # Resolve complete ELF dependency trees while the checkout's matching wx/ngspice runtime is selected.
    exclude=('ld-linux','libc.so','libm.so','libdl.so','libpthread.so','librt.so','libresolv.so','libGL.','libGLX','libEGL.','libOpenGL.','libGLdispatch.','libgbm.','libdrm','libLLVM')
    packages=set();copied=set();env=dict(os.environ)
    env['LD_LIBRARY_PATH']=str(args.prefix/'lib64')+':'+env.get('LD_LIBRARY_PATH','')
    for file in runtime_elf_files(app):
     result=subprocess.run(['ldd',str(file)],text=True,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,env=env)
     for line in result.stdout.splitlines():
      if '=> not found' in line:raise SystemExit(f'Missing dependency for {file}: {line}')
      match=re.match(r'\s*(\S+) => (/\S+) \(',line)
      if not match:continue
      name,path=match.groups()
      if name.startswith(exclude) or name in copied:continue
      copied.add(name);dest=app/'lib64'/name;dest.parent.mkdir(exist_ok=True)
      if not dest.exists():shutil.copy2(path,dest)
      owner=subprocess.run(['rpm','-qf','--qf','%{NAME}\n',path],text=True,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL)
      if owner.returncode==0:packages.update(owner.stdout.splitlines())
    for package in sorted(packages):
     for base in ('licenses','doc'):
      directory=Path('/usr/share')/base/package
      if directory.exists():shutil.copytree(directory,app/'share'/base/package,dirs_exist_ok=True,ignore=ignore)
    (app/'DEPENDENCIES.txt').write_text(subprocess.check_output(['rpm','-q','--qf','%{NAME} %{VERSION}-%{RELEASE} source=%{SOURCERPM}\n',*sorted(packages)],text=True))
ngspice_licenses=args.prefix/'share/licenses/ngspice47'
if ngspice_licenses.exists():shutil.copytree(ngspice_licenses,app/'share/licenses/ngspice47',dirs_exist_ok=True)
validate_programmable_assets(app)
install_custom_component_libraries(app/'share/kicad')
validate_installed_assets(app)
# The upstream APPDIR integration expects usr/bin and the Debian plugin layout.
for alias,target in ((app/'usr/bin',app/'bin'),(app/'usr/share',app/'share'),
                     (app/'usr/lib64',app/'lib64'),(app/'usr/lib/x86_64-linux-gnu',app/'lib64')):
    alias.parent.mkdir(parents=True,exist_ok=True)
    if not alias.exists():alias.symlink_to(os.path.relpath(target,alias.parent),target_is_directory=True)
native_python=app/'lib64'/python_version
combined_python=app/'lib'/python_version
if native_python.is_dir() and not native_python.is_symlink():
    shutil.copytree(native_python,combined_python,dirs_exist_ok=True)
    shutil.rmtree(native_python)
if not native_python.exists():native_python.symlink_to(Path('../lib')/python_version,target_is_directory=True)
component_licenses=args.libraries.parent/'licenses'
if component_licenses.exists():shutil.copytree(component_licenses,app/'share/licenses/component-libraries',dirs_exist_ok=True)
(app/'PACKAGE-INFO.json').write_text(json.dumps({'product':'CircuitAliveEDA','version':args.version,'commit':args.commit,'platform':'linux-x86_64','minimum_distribution':'Fedora 44 (glibc 2.43)','bundled_shared_libraries':sorted(copied)},indent=2))
launcher=app/'CircuitAliveEDA'
launcher.write_text('''#!/usr/bin/env bash
set -Eeuo pipefail
bundle_file="$(readlink -f -- "${BASH_SOURCE[0]}")"
bundle_root="$(cd -- "$(dirname -- "$bundle_file")" && pwd -P)"
export LD_LIBRARY_PATH="$bundle_root/lib64${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export PYTHONHOME="$bundle_root"
export PYTHONPATH="$bundle_root/lib/'''+python_version+'''/site-packages${PYTHONPATH:+:$PYTHONPATH}"
export APPDIR="$bundle_root"
export KICAD_STOCK_DATA_HOME="$bundle_root/share/kicad"
export KICAD10_SYMBOL_DIR="$bundle_root/share/kicad/symbols"
export KICAD10_FOOTPRINT_DIR="$bundle_root/share/kicad/footprints"
export KICAD10_3DMODEL_DIR="$bundle_root/share/kicad/3dmodels"
export KICAD10_TEMPLATE_DIR="$bundle_root/share/kicad/template"
export CIRCUITALIVE_MODEL_DIR="$bundle_root/share/circuitalive/models"
export CIRCUITALIVE_BLOCK_DIR="$bundle_root/share/circuitalive/blocks"
export SPICE_SCRIPTS="${XDG_CACHE_HOME:-$HOME/.cache}/circuitaliveeda/ngspice"
mkdir -p "$SPICE_SCRIPTS"
{
 printf '* CircuitAliveEDA bundled runtime\\nunset osdi_enabled\\nset num_threads=2\\n'
 for model in "$bundle_root"/bin/ngspice/*.cm; do printf "codemodel '%s'\\n" "$model"; done
} > "$SPICE_SCRIPTS/spinit"
app=kicad
case "${1:-}" in
 cli) app=kicad-cli;shift ;;
 eeschema|pcbnew|gerbview|bitmap2component|pcb_calculator|pl_editor|cvpcb) app="$1";shift ;;
esac
exec "$bundle_root/bin/$app" "$@"
''');launcher.chmod(0o755)
install=app/'install.sh'
install.write_text('''#!/usr/bin/env bash
set -Eeuo pipefail
source_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
destination="${1:-$HOME/.local/opt/circuitaliveeda-'''+args.version+'''}"
mkdir -p "$destination" "$HOME/.local/bin" "$HOME/.local/share/applications"
cp -a "$source_root/." "$destination/"
ln -sfn "$destination/CircuitAliveEDA" "$HOME/.local/bin/circuitalive-eda"
cat > "$HOME/.local/share/applications/circuitaliveeda.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=CircuitAliveEDA
GenericName=Electronics Design and Interactive Simulation
GenericName[pt_BR]=Projeto Eletrônico e Simulação Interativa
Comment=Electronic schematics, interactive simulation and PCB design
Comment[pt_BR]=Esquemáticos eletrônicos, simulação interativa e projeto de PCB
Keywords=EDA;PCB;Schematic;Simulation;CircuitAliveEDA;
Exec="$destination/CircuitAliveEDA" %F
Icon=$destination/share/icons/hicolor/128x128/apps/circuitaliveeda.png
Categories=Development;Electronics;
Terminal=false
EOF
printf 'CircuitAliveEDA installed in %s\\n' "$destination"
''');install.chmod(0o755)
# Strip only packaged ELF copies; retain dynamic exports used by plugins/Python.

for binary in runtime_elf_files(app):
    if os.access(binary,os.W_OK):subprocess.run(['strip','--strip-unneeded',str(binary)],check=True)
# Smoke-test relocated compiled binaries with the same launcher shipped to users.


smoke_env=dict(os.environ)
for name in ('LD_LIBRARY_PATH','PYTHONPATH','PYTHONHOME','KICAD_RUN_FROM_BUILD_DIR'):smoke_env.pop(name,None)
smoke_env.update(XDG_CACHE_HOME=str(work/'smoke/cache'),XDG_DATA_HOME=str(work/'smoke/data'),KICAD_CONFIG_HOME=str(work/'smoke/config'),KICAD_CACHE_HOME=str(work/'smoke/cache'),KICAD_DOCUMENTS_HOME=str(work/'smoke/documents'),PATH='/usr/bin:/bin')
subprocess.run([str(launcher),'cli','version'],check=True,timeout=60,env=smoke_env)
verify_first_start(work/'smoke/config')
subprocess.run([str(launcher),'cli','sym','export','svg','--symbol','R',
               '--output',str(work/'smoke/symbols'),str(app/'share/kicad/symbols/Device.kicad_sym')],
               check=True,timeout=60,env=smoke_env)
smoke_env['LD_LIBRARY_PATH']=str(app/'lib64')
subprocess.run([sys.executable,str(root/'tools/circuitalive/release/smoke-worker.py'),
               str(app/'bin/circuitalive-sim-worker'),'--scripts',str(work/'smoke/cache/circuitaliveeda/ngspice')],
               check=True,timeout=150,env=smoke_env)
if not args.skip_rpm:
 rpm_alias=Path('/tmp')/('circuitalive-rpm-'+str(os.getuid())+'-'+hashlib.sha256(str(work).encode()).hexdigest()[:12])
 if not rpm_alias.exists():rpm_alias.symlink_to(work,target_is_directory=True)
 if rpm_alias.resolve()!=work.resolve():raise SystemExit('RPM build alias is occupied')
 rpmdir=rpm_alias/'rpmbuild'
 for directory in ('BUILD','BUILDROOT','RPMS','SOURCES','SPECS','SRPMS'):(rpmdir/directory).mkdir(parents=True,exist_ok=True)
 spec=rpmdir/'SPECS/circuitaliveeda.spec'
 spec.write_text(f'''%global debug_package %{{nil}}
%global __os_install_post %{{nil}}
%global _binary_payload w9T2.zstdio
Name: circuitaliveeda
Version: {release_version.base}
Release: {release_version.rpm_release}
Summary: CircuitAliveEDA with interactive circuit simulation
License: GPL-3.0-or-later AND BSD-3-Clause AND LGPL-2.1-or-later
URL: https://github.com/ViniciusJesus-art/CircuitAliveEDA
BuildArch: x86_64
AutoReqProv: no
Requires: glibc >= 2.43, gtk3, fontconfig, libglvnd-glx, libglvnd-egl, libglvnd-opengl, shared-mime-info
%description
CircuitAliveEDA {args.version}, based on KiCad {release_version.base}, with bundled models,
component libraries, translations and simulation runtime.
%prep
%build
%install
mkdir -p %{{buildroot}}/opt/circuitaliveeda %{{buildroot}}/usr/bin %{{buildroot}}/usr/share/applications %{{buildroot}}/usr/share/icons/hicolor/128x128/apps
cp -a "{app}/." %{{buildroot}}/opt/circuitaliveeda/
ln -s /opt/circuitaliveeda/CircuitAliveEDA %{{buildroot}}/usr/bin/circuitalive-eda
cat > %{{buildroot}}/usr/share/applications/circuitaliveeda.desktop <<'EOF'
[Desktop Entry]
Type=Application
Name=CircuitAliveEDA
GenericName=Electronics Design and Interactive Simulation
GenericName[pt_BR]=Projeto Eletrônico e Simulação Interativa
Comment=Electronic schematics, interactive simulation and PCB design
Comment[pt_BR]=Esquemáticos eletrônicos, simulação interativa e projeto de PCB
Keywords=EDA;PCB;Schematic;Simulation;CircuitAliveEDA;
Exec=/opt/circuitaliveeda/CircuitAliveEDA %F
Icon=circuitaliveeda
Categories=Development;Electronics;
Terminal=false
EOF
cp "{app}/share/icons/hicolor/128x128/apps/circuitaliveeda.png" %{{buildroot}}/usr/share/icons/hicolor/128x128/apps/
%files
/opt/circuitaliveeda
/usr/bin/circuitalive-eda
/usr/share/applications/circuitaliveeda.desktop
/usr/share/icons/hicolor/128x128/apps/circuitaliveeda.png
 ''')
 temporary=rpm_alias/'tmp';temporary.mkdir(exist_ok=True)
 subprocess.run(['rpmbuild','-bb','--define',f'_topdir {rpmdir}','--define',f'_tmppath {temporary}',str(spec)],check=True)
 for file in (rpmdir/'RPMS').rglob('*.rpm'):shutil.copy2(file,out/PACKAGE_NAMES['rpm'])
if args.appimagetool:
 subprocess.run([sys.executable,str(root/'tools/circuitalive/release/create-appimage.py'),
                 '--appdir',str(app),'--output',str(out/PACKAGE_NAMES['appimage']),
                 '--version',args.version,'--tool',str(args.appimagetool.resolve()),
                 '--runtime',str(args.appimage_runtime.resolve())],check=True)
if not args.skip_tar:
 subprocess.run(['tar','--zstd','-cf',str(out/f'CircuitAliveEDA-{args.version}-linux-x86_64.tar.zst'),'-C',str(work),app.name],check=True)
for kind in ('rpm', 'appimage'):
 if (kind == 'rpm' and not args.skip_rpm) or (kind == 'appimage' and args.appimagetool):
  record_package(out/PACKAGE_NAMES[kind], args.version, args.commit, kind, root)
print('Release packages:',out)
