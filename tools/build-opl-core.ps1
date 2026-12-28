# Original LUNA code: Danny Nunez (dnunezx) 2026
[CmdletBinding()]
param([string]$Image = 'ps2max/dev:v20260228', [switch]$BuildNeutrino)
$ErrorActionPreference = 'Stop'
$workspace = Split-Path -Parent $PSScriptRoot
$oplRoot = Join-Path $workspace 'opl'
$outputRoot = Join-Path $workspace 'build-opl-core'
$pythonCommand = if ($env:OS -eq 'Windows_NT') { 'python' } else { 'python3' }
if ($BuildNeutrino) {
    # A hardware launcher needs both PS2 binaries before LUNA is linked.
    & $pythonCommand (Join-Path $PSScriptRoot 'fetch-dependencies.py') --root $workspace --components neutrino
    if ($LASTEXITCODE -ne 0) { throw 'Could not fetch the pinned Neutrino dependency.' }
    $build = 'git config --global --add safe.directory /workspace/neutrino
        make -C /workspace/neutrino -j2 all EESIO_DEBUG=0 IOPCORE_DEBUG=0
        make -C /workspace/neutrino copy copy_extra'
    if ($env:OS -eq 'Windows_NT') { $build = "git config --global core.autocrlf true`n$build" }
    & docker run --rm -v "${workspace}:/workspace" $Image sh -eu -c ($build.Replace("`r", ""))
    if ($LASTEXITCODE -ne 0) { throw 'Neutrino build failed.' }
}
& $pythonCommand (Join-Path $PSScriptRoot 'fetch-dependencies.py') --root $workspace --components opl
if ($LASTEXITCODE -ne 0) { throw 'Could not fetch the pinned OPL dependency.' }
if (-not (Test-Path -LiteralPath (Join-Path $oplRoot 'ee_core/Makefile'))) {
    throw 'The pinned OPL dependency is missing ee_core/Makefile.'
}
. (Join-Path $PSScriptRoot 'opl-runtime-files.ps1')
$mount = '{0}:/src' -f $oplRoot
$builds = @(
    @{ Directory = 'ee_core'; Options = @() },
    @{ Directory = 'modules/mcemu'; Options = @('USE_LUNA=1') },
    @{ Directory = 'modules/iopcore/cdvdman'; Options = @('USE_BDM_ATA=1') },
    @{ Directory = 'modules/iopcore/cdvdman'; Options = @('USE_BDM=1', 'USE_DEV9=1') },
    @{ Directory = 'modules/iopcore/cdvdman'; Options = @('USE_FHI=1') },
    @{ Directory = 'modules/iopcore/imgdrv'; Options = @() },
    @{ Directory = 'modules/iopcore/cdvdfsv'; Options = @() },
    @{ Directory = 'modules/iopcore/resetspu'; Options = @() }
)
foreach ($build in $builds) {
    & docker run --rm -v $mount $Image make -C "/src/$($build.Directory)" @($build.Options) DEBUG=0 EESIO_DEBUG=0 IOPCORE_DEBUG=0 LOAD_DEBUG_MODULES=0 DECI2_DEBUG=0 clean
    if ($LASTEXITCODE -ne 0) { throw "OPL clean failed: $($build.Directory)" }
    & docker run --rm -v $mount $Image make -C "/src/$($build.Directory)" @($build.Options) DEBUG=0 EESIO_DEBUG=0 IOPCORE_DEBUG=0 LOAD_DEBUG_MODULES=0 DECI2_DEBUG=0 all
    if ($LASTEXITCODE -ne 0) { throw "OPL build failed: $($build.Directory)" }
}
New-Item -ItemType Directory -Path $outputRoot -Force | Out-Null
$payloads = @(
    'ee_core/ee_core.elf',
    'modules/mcemu/luna_mcemu.irx',
    'modules/iopcore/cdvdman/bdm_ata_cdvdman.irx',
    'modules/iopcore/cdvdman/bdm_cdvdman.irx',
    'modules/iopcore/cdvdman/fhi_cdvdman.irx',
    'modules/iopcore/imgdrv/imgdrv.irx',
    'modules/iopcore/cdvdfsv/cdvdfsv.irx',
    'modules/iopcore/resetspu/resetspu.irx',
    'modules/iopcore/IOPRP.img'
)
foreach ($payload in $payloads) {
    Copy-Item -LiteralPath (Join-Path $oplRoot $payload) -Destination $outputRoot -Force
}
$outputMount = '{0}:/out' -f $outputRoot
& docker run --rm -v $outputMount $Image sh -c 'cp "$PS2SDK/iop/irx/udnl.irx" /out/udnl.irx && cp "$PS2SDK/iop/irx/eesync-nano.irx" /out/eesync-nano.irx'
if ($LASTEXITCODE -ne 0) { throw 'Could not stage PS2SDK handoff modules.' }
$shared = @('usbd_mini.irx', 'usbmass_bd_mini.irx', 'mx4sio_bd_mini.irx',
    'iLinkman.irx', 'IEEE1394_bd_mini.irx', 'mmcefhi.irx', 'smap.irx',
    'ministack.irx', 'udpfs_fhi.irx')
foreach ($name in $shared) {
    $source = Join-Path $workspace "neutrino/ee/loader/modules/$name"
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "Build Neutrino first: missing shared device driver $name"
    }
    Copy-Item -LiteralPath $source -Destination $outputRoot -Force
}
$emulatorRoot = Join-Path $workspace 'luna/build-emulator/opl'
New-Item -ItemType Directory -Path $emulatorRoot -Force | Out-Null
foreach ($name in $oplRuntimeFiles) {
    Copy-Item -LiteralPath (Join-Path $outputRoot $name) -Destination $emulatorRoot -Force
}
$oplRuntimeFiles | ForEach-Object { Get-Item -LiteralPath (Join-Path $outputRoot $_) } |
    Sort-Object Name | Select-Object Name, Length
