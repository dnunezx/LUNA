# Original LUNA code: Danny Nunez (dnunezx) 2026
# The hardware launcher, OPL builder and FMCB packager share one file list.
$coreRuntime = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'core-runtime.json') -Raw | ConvertFrom-Json
if (($coreRuntime.PSObject.Properties.Name | Sort-Object) -join ',' -cne 'NEUTRINO,OPL,PSXCORE') {
    throw 'Unexpected LUNA core list.'
}
if (-not $coreRuntime.NEUTRINO.modules -or -not $coreRuntime.NEUTRINO.configs -or -not $coreRuntime.OPL.modules) {
    throw 'Missing LUNA modules or configuration list.'
}
$coreRuntimeFiles = [ordered]@{}
foreach ($core in 'NEUTRINO', 'OPL', 'PSXCORE') {
    $definition = $coreRuntime.$core
    if ($definition.entry -cnotmatch '^[A-Za-z0-9_-]+\.elf$') { throw "Invalid $core entry." }
    $files = @($definition.entry)
    if ($core -ne 'PSXCORE') { $files += $definition.modules }
    if ($core -eq 'NEUTRINO') { $files += $definition.configs }
    foreach ($name in $files) {
        if ($name -cnotmatch '^(?:modules/|config/)?[A-Za-z0-9_-]+\.(?:elf|irx|img|toml)$') {
            throw "Invalid $core runtime file: $name"
        }
    }
    if (($files | Sort-Object -Unique).Count -ne $files.Count) { throw "Duplicate $core file." }
    $coreRuntimeFiles[$core] = $files
}
$oplRuntimeFiles = $coreRuntimeFiles.OPL
