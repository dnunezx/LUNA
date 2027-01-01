# Original LUNA code: Danny Nunez (dnunezx) 2026
[CmdletBinding()]
param(
    [string]$Version = '',
    [string]$LocalTest = '',
    [string]$PsxcoreBuildDirectory = ''
)

$ErrorActionPreference = 'Stop'
if (-not $PsxcoreBuildDirectory) {
    throw 'Specify -PsxcoreBuildDirectory with a full LUNA hardware build.'
}
$PsxcoreBuildDirectory = (Resolve-Path -LiteralPath $PsxcoreBuildDirectory).Path
if ($LocalTest -and ($Version -or $LocalTest -notmatch '^[0-9]{8}-[0-9a-f]{7,12}(?:-dirty)?$')) {
    throw 'LocalTest must be YYYYMMDD-commit[-dirty], and cannot be combined with Version.'
}
if ($Version -and $Version -notmatch '^v[0-9]+\.[0-9]+\.[0-9]+(?:-rc\.[0-9]+|-beta(?:\.[0-9]+)?)?$') {
    throw "Invalid version: $Version (expected vMAJOR.MINOR.PATCH, -rc.N, or -beta[.N])."
}

$workspace = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $workspace 'dist'
$packageName = if ($LocalTest) { "LUNA-local-test-$LocalTest-FMCB-mc0" } elseif ($Version) { "LUNA-$Version-FMCB-mc0" } else { 'LUNA-FMCB-mc0' }
$launcherName = if ($LocalTest) { "LUNA-local-test-$LocalTest.elf" } elseif ($Version) { "LUNA-$Version.elf" } else { 'LUNA-Release-Candidate.elf' }
$archiveName = "$packageName.zip"
$package = Join-Path $dist $packageName
$app = Join-Path $package 'APP_LUNA'
$archive = Join-Path $dist $archiveName

$launcher = Join-Path $dist $launcherName
$launcherConfig = Join-Path $workspace 'luna/examples/luna.yaml'
$ambientAsset = Join-Path $workspace 'luna/assets/ambient.adp'
$ambientInstructions = Join-Path $PSScriptRoot 'ambient-music-addon.txt'
$neutrinoRoot = Join-Path $workspace 'neutrino/ee/loader'
$oplPayloadRoot = Join-Path $workspace 'build-opl-core'
. (Join-Path $PSScriptRoot 'opl-runtime-files.ps1')
. (Join-Path $PSScriptRoot 'assert-production-package.ps1')
$packageReadme = Join-Path $workspace 'README.md'
$coreRoots = @{
    NEUTRINO = $neutrinoRoot
    OPL = $oplPayloadRoot
    PSXCORE = $PsxcoreBuildDirectory
}
# Keys are case-sensitive on the PS2 and match the generator's receipt format.
$appFiles = [ordered]@{
    'luna.elf' = $launcher
    'luna.yaml' = $launcherConfig
    'AUDIO/ambient.adp' = $ambientAsset
    'PSBBN-Nexus/space_layer1.tm2' = (Join-Path $workspace 'luna/assets/nexus-wallpaper/space_layer1.tm2')
    'PSBBN-Nexus/space_layer3.tm2' = (Join-Path $workspace 'luna/assets/nexus-wallpaper/space_layer3.tm2')
    'PSBBN-Nexus/cloud_pattern_0000.raw' = (Join-Path $workspace 'luna/assets/nexus-wallpaper/cloud_pattern_0000.raw')
}
foreach ($core in $coreRuntimeFiles.Keys) {
    foreach ($name in $coreRuntimeFiles[$core]) {
        $appFiles.Add("CORES/$core/$name", (Join-Path $coreRoots[$core] $name))
    }
}
$required = @($packageReadme, $ambientInstructions) + @($appFiles.Values)
$required += @('luna.elf', 'psxcore-build.txt', 'psxcore-build.sha256', 'luna_core_layout.h',
    'luna-core-layout.sha256', 'CMakeCache.txt' | ForEach-Object { Join-Path $PsxcoreBuildDirectory $_ })

foreach ($path in $required) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required FMCB package input is missing: $path"
    }
}

if ($Version) {
    $builtVersion = [IO.File]::ReadAllText((Join-Path $PsxcoreBuildDirectory 'luna-version')).Trim()
    if ($builtVersion -cne $Version) {
        throw "Requested version $Version does not match the built LUNA version $builtVersion."
    }
}
$cache = [IO.File]::ReadAllText((Join-Path $PsxcoreBuildDirectory 'CMakeCache.txt'))
foreach ($setting in @{
    CMAKE_BUILD_TYPE = 'Release'; ENABLE_PRINTF = 'OFF';
    LUNA_EMULATOR_BUILD = 'OFF'; LUNA_PSXCORE_DEVELOPMENT = 'OFF'
}.GetEnumerator()) {
    $pattern = '(?m)^' + [regex]::Escape($setting.Key) + ':[^=]+=' + $setting.Value + '\r?$'
    if ($cache -notmatch $pattern) { throw "Unsafe package build setting: $($setting.Key)" }
}
# Require the same manifest and generated layout that were linked into this launcher.
$manifestHash = (Get-FileHash -LiteralPath (Join-Path $PSScriptRoot 'core-runtime.json')).Hash
$buildInfo = Get-Content -LiteralPath (Join-Path $PsxcoreBuildDirectory 'psxcore-build.txt')
if ($buildInfo -notcontains "core_manifest_sha256=$manifestHash") {
    throw 'The core file list changed. Rebuild the hardware launcher.'
}
$hashes = Get-Content -LiteralPath (Join-Path $PsxcoreBuildDirectory 'psxcore-build.sha256')
foreach ($name in 'luna.elf', 'psxcore/libpsxcore.a', 'psxcore-runtime-bootstrap.elf', 'luna-core-layout.sha256', 'luna_core_layout.h') {
    $hash = (Get-FileHash -LiteralPath (Join-Path $PsxcoreBuildDirectory $name) -Algorithm SHA256).Hash
    if ($hashes -notcontains "$hash  $name") { throw "PSXCore build checksum mismatch: $name" }
}
$coreHashes = @(Get-Content -LiteralPath (Join-Path $PsxcoreBuildDirectory 'luna-core-layout.sha256'))
$expectedApp = @()
$expectedCores = @()
foreach ($item in $appFiles.GetEnumerator()) {
    $hash = (Get-FileHash -LiteralPath $item.Value -Algorithm SHA256).Hash.ToLowerInvariant()
    $line = "$hash  $($item.Key)"
    if ($item.Key -ceq 'luna.elf' -and $hashes -cnotcontains $line) {
        throw 'The launcher does not match the supplied hardware build.'
    }
    if ($item.Key.StartsWith('CORES/')) { $expectedCores += $line }
    $expectedApp += "$hash  APP_LUNA/$($item.Key)"
}
if (Compare-Object $expectedCores $coreHashes -CaseSensitive) {
    throw 'Core files changed or the runtime list is incomplete. Rebuild the hardware launcher.'
}

if ($Version -and (-not $env:LUNA_RELEASE_PRIVATE_KEY -or -not $env:LUNA_RELEASE_PUBLIC_KEY)) {
    throw 'Set LUNA_RELEASE_PRIVATE_KEY and LUNA_RELEASE_PUBLIC_KEY to the release signing PEM paths.'
}
if (Test-Path -LiteralPath $package) {
    $resolvedPackage = (Resolve-Path -LiteralPath $package).Path
    $resolvedDist = (Resolve-Path -LiteralPath $dist).Path
    if ((Split-Path -Parent $resolvedPackage) -ne $resolvedDist -or
        (Split-Path -Leaf $resolvedPackage) -ne $packageName) {
        throw "Refusing to replace unexpected package path: $resolvedPackage"
    }
    Remove-Item -LiteralPath $resolvedPackage -Recurse -Force
}

foreach ($item in $appFiles.GetEnumerator()) {
    $destination = Join-Path $app $item.Key
    [IO.Directory]::CreateDirectory((Split-Path -Parent $destination)) | Out-Null
    Copy-Item -LiteralPath $item.Value -Destination $destination
}
# Keep the library guide and credits in the packaged README.
$packageReadmeText = [IO.File]::ReadAllText($packageReadme)
$title = if ($Version) { "LUNA $Version" } elseif ($LocalTest) { "LUNA local test $LocalTest" } else { 'LUNA' }
$packageReadmeText = $packageReadmeText.Replace('<img src="assets/luna-poster.png" alt="LUNA logo" width="700">', "<strong>$title</strong>")
$packageInstallation = @'
## Installation

[https://github.com/dnunezx/LUNA/](https://github.com/dnunezx/LUNA/)

'@
$packageReadmeText = [regex]::Replace(
    $packageReadmeText,
    '(?ms)^## Installation\r?\n.*?(?=^## Preparing your library)',
    $packageInstallation + "`n" + [IO.File]::ReadAllText($ambientInstructions).TrimEnd() + "`n`n"
)
$packageReadmeText = $packageReadmeText.Replace(
    'Keep `psxcore-runtime-bootstrap.elf` beside `neutrino.elf` in `APP_LUNA`.',
    'Keep `psxcore-runtime-bootstrap.elf` in `APP_LUNA/CORES/PSXCORE/`.'
)
[IO.File]::WriteAllText(
    (Join-Path $package 'README.md'),
    $packageReadmeText,
    [Text.UTF8Encoding]::new($false)
)

$licenseSource = Join-Path $workspace 'LICENSES'
if (Test-Path -LiteralPath $licenseSource) {
    Copy-Item -LiteralPath $licenseSource -Destination $package -Recurse
}

Assert-LunaProductionPackage -PackageRoot $package

$packageRoot = (Resolve-Path -LiteralPath $package).Path
$checksumLines = Get-ChildItem -LiteralPath $package -File -Recurse -Force |
    Sort-Object FullName |
    ForEach-Object {
        $relative = $_.FullName.Substring($packageRoot.Length + 1).Replace('\', '/')
        $hash = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        "$hash  $relative"
    }
# Check the actual staged files, including every driver and default TOML.
$stagedApp = @($checksumLines | Where-Object { $_ -match '  APP_LUNA/' })
if (Compare-Object $expectedApp $stagedApp -CaseSensitive) {
    throw 'The staged APP_LUNA files do not match the verified package inputs.'
}
[IO.File]::WriteAllText(
    (Join-Path $package 'SHA256SUMS.txt'),
    (($checksumLines -join "`n") + "`n"),
    [Text.Encoding]::ASCII
)

# Windows PowerShell's Compress-Archive writes backslashes into ZIP entry names.
# Explicit forward slashes keep nested files intact with Linux ZIP extractors.
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$packageParent = Split-Path -Parent $packageRoot
$pending = "$archive.$([IO.Path]::GetRandomFileName()).partial"
function Write-LunaPackageArchive {
    $zip = [IO.Compression.ZipFile]::Open($pending, [IO.Compression.ZipArchiveMode]::Create)
    try {
        Get-ChildItem -LiteralPath $packageRoot -File -Recurse -Force |
            Sort-Object FullName |
            ForEach-Object {
                $entryName = $_.FullName.Substring($packageParent.Length + 1).Replace('\', '/')
                [IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                    $zip, $_.FullName, $entryName, [IO.Compression.CompressionLevel]::Optimal
                ) | Out-Null
            }
    } finally {
        $zip.Dispose()
    }
}

function Assert-LunaPackageArchive {
    $expected = @($checksumLines)
    $sums = [Text.Encoding]::ASCII.GetBytes(($checksumLines -join "`n") + "`n")
    $sha = [Security.Cryptography.SHA256]::Create()
    $zip = [IO.Compression.ZipFile]::OpenRead($pending)
    try {
        $expected += ([BitConverter]::ToString($sha.ComputeHash($sums)).Replace('-', '').ToLowerInvariant() + '  SHA256SUMS.txt')
        $actual = foreach ($entry in $zip.Entries) {
            if (-not $entry.FullName.StartsWith("$packageName/", [StringComparison]::Ordinal)) {
                throw "Unexpected ZIP entry: $($entry.FullName)"
            }
            $stream = $entry.Open()
            try {
                $digest = [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-', '').ToLowerInvariant()
                "$digest  $($entry.FullName.Substring($packageName.Length + 1))"
            } finally {
                $stream.Dispose()
            }
        }
        if (Compare-Object $expected @($actual) -CaseSensitive) {
            throw 'The completed ZIP does not match the staged files.'
        }
    } finally {
        $zip.Dispose()
        $sha.Dispose()
    }
}

# Publish the ZIP locally only once its detached signature has been verified.
# Untagged CI work artifacts retain their existing checksum-only format.
try {
    Write-LunaPackageArchive
    Assert-LunaPackageArchive
    if ($LocalTest -or $Version) {
        $python = if ($env:OS -eq 'Windows_NT') { 'python' } else { 'python3' }
        $signer = Join-Path $PSScriptRoot 'sign-package.py'
        if ($LocalTest) {
            & $python $signer sign-test $pending "$pending.sig" "$pending.pub.pem"
        } else {
            & $python $signer sign-release $pending "$pending.sig"
        }
        if ($LASTEXITCODE -ne 0) { throw 'Failed to sign the LUNA package.' }
        if ($LocalTest) {
            Move-Item -LiteralPath "$pending.pub.pem" -Destination "$archive.test.pub.pem" -Force
            Move-Item -LiteralPath "$pending.sig" -Destination "$archive.test.sig" -Force
        } else {
            Move-Item -LiteralPath "$pending.sig" -Destination "$archive.sig" -Force
        }
    }
    Move-Item -LiteralPath $pending -Destination $archive -Force
} finally {
    foreach ($temporary in @($pending, "$pending.sig", "$pending.pub.pem")) {
        if (Test-Path -LiteralPath $temporary) { Remove-Item -LiteralPath $temporary -Force }
    }
}

$distChecksums = Join-Path $dist 'SHA256SUMS.txt'
$archiveHash = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant()
$distChecksumLines = @()
if (Test-Path -LiteralPath $distChecksums) {
    $distChecksumLines = @(Get-Content -LiteralPath $distChecksums |
        Where-Object { $_ -notmatch ('  ' + [regex]::Escape($archiveName) + '$') })
}
$distChecksumLines += "$archiveHash  $archiveName"
[IO.File]::WriteAllText(
    $distChecksums,
    ((@($distChecksumLines | Sort-Object) -join "`n") + "`n"),
    [Text.Encoding]::ASCII
)

Write-Host "Created $package"
Write-Host "Created $archive"
Write-Host "Updated $distChecksums"
