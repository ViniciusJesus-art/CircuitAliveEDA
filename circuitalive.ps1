# Native Windows launcher. The Linux launcher remains ./circuitalive.
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$installed = Join-Path $env:LOCALAPPDATA 'Programs/CircuitAliveEDA'
$runtime = @(
    (Join-Path $root 'stage/windows-msvc'),
    (Join-Path $root '.circuitalive/perf-runtime'),
    $installed
) | Where-Object { Test-Path (Join-Path $_ 'bin/kicad.exe') } | Select-Object -First 1
if (!$runtime) { throw 'Build the Windows runtime or install CircuitAliveEDA first.' }
if ($runtime -eq $installed) {
    Start-Process -FilePath (Join-Path $installed 'bin/CircuitAliveEDA.exe') `
        -WorkingDirectory (Join-Path $installed 'bin')
    return
}

$data = @(
    (Join-Path $runtime 'share/kicad'),
    (Join-Path $root '.circuitalive/libraries/share/kicad'),
    (Join-Path $installed 'share/kicad')
) | Where-Object { Test-Path (Join-Path $_ 'symbols') } | Select-Object -First 1
if (!$data) { throw 'Component libraries were not found. Prepare or install them first.' }

$env:KICAD10_SYMBOL_DIR = Join-Path $data 'symbols'
$env:KICAD10_FOOTPRINT_DIR = Join-Path $data 'footprints'
$env:KICAD10_3DMODEL_DIR = Join-Path $data '3dmodels'
$env:KICAD10_TEMPLATE_DIR = Join-Path $data 'template'
$env:CIRCUITALIVE_MODEL_DIR = Join-Path $runtime 'share/circuitalive/models'
$env:CIRCUITALIVE_BLOCK_DIR = Join-Path $runtime 'share/circuitalive/blocks'
$env:PYTHONHOME = Join-Path $runtime 'bin'
& (Join-Path $runtime 'bin/python.exe') "$root/tools/circuitalive/release/prepare-runtime.py" `
    (Join-Path $runtime 'bin') (Join-Path $runtime 'lib/ngspice')
if ($LASTEXITCODE -ne 0) { throw 'Could not prepare the simulation runtime.' }
$env:SPICE_SCRIPTS = Join-Path $runtime 'bin/ngspice/scripts'

# Start the project manager without a project or schematic argument.
Start-Process -FilePath (Join-Path $runtime 'bin/kicad.exe') `
    -WorkingDirectory (Join-Path $runtime 'bin') -PassThru |
    Select-Object Id, ProcessName
