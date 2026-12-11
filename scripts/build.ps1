<#
.SYNOPSIS
  Configures, builds and tests GWR SAK, then stages dist\GWR-SAK (and a zip) and copies
  GWR-SAK.exe into the repo root.
.EXAMPLE
  .\scripts\build.ps1
  .\scripts\build.ps1 -Config Debug -NoTests
#>
param(
    [ValidateSet('Release', 'Debug', 'RelWithDebInfo')] [string]$Config = 'Release',
    [switch]$NoTests,
    [switch]$NoPackage
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

# Mirrors $Source into $Target. Files that are in use (the launcher running from dist, gwr_core.dll or a
# plugin loaded in Guild Wars) cannot be overwritten or deleted, but Windows lets them be renamed, so they
# are moved aside as *.old and the new file is put in place. Leftover *.old files are cleaned up next run.
# Returns the relative paths that were in use.
function Sync-Package([string]$Source, [string]$Target) {
    New-Item -ItemType Directory -Force $Target | Out-Null
    $Source = (Resolve-Path $Source).Path.TrimEnd('\')
    $Target = (Resolve-Path $Target).Path.TrimEnd('\')
    $locked = [System.Collections.Generic.List[string]]::new()

    Get-ChildItem $Target -Recurse -File -Filter '*.old' | ForEach-Object {
        try { Remove-Item -LiteralPath $_.FullName -Force } catch { }
    }

    function Move-Aside([string]$path) {
        $aside = "$path.$([DateTime]::Now.Ticks).old"
        Rename-Item -LiteralPath $path -NewName (Split-Path $aside -Leaf)
    }

    $wanted = @{}
    foreach ($file in Get-ChildItem $Source -Recurse -File) {
        $rel = $file.FullName.Substring($Source.Length + 1)
        $wanted[$rel] = $true
        $dest = Join-Path $Target $rel
        New-Item -ItemType Directory -Force (Split-Path $dest) | Out-Null
        try {
            Copy-Item -LiteralPath $file.FullName $dest -Force
        }
        catch {
            Move-Aside $dest
            Copy-Item -LiteralPath $file.FullName $dest -Force
            $locked.Add($rel)
        }
    }

    foreach ($file in Get-ChildItem $Target -Recurse -File | Where-Object { $_.Extension -ne '.old' }) {
        $rel = $file.FullName.Substring($Target.Length + 1)
        if ($wanted.ContainsKey($rel)) { continue }
        try { Remove-Item -LiteralPath $file.FullName -Force }
        catch { Move-Aside $file.FullName; $locked.Add($rel) }
    }
    Get-ChildItem $Target -Recurse -Directory | Sort-Object { $_.FullName.Length } -Descending | ForEach-Object {
        if (-not (Get-ChildItem -LiteralPath $_.FullName -Force)) { Remove-Item -LiteralPath $_.FullName -Force }
    }
    return $locked
}

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake -and (Test-Path $vswhere)) {
    $cmake = & $vswhere -latest -products * -find 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe' | Select-Object -First 1
}
if (-not $cmake) { throw 'CMake not found. Install Visual Studio 2022/2026 (or the Build Tools) with "Desktop development with C++".' }

$vsVersion = if (Test-Path $vswhere) { & $vswhere -latest -products * -property catalog_productLineVersion } else { '' }
$preset = if ($vsVersion -eq '2022') { 'vs2022' } else { 'vs2026' }

Push-Location $root
try {
    & $cmake --preset $preset
    if ($LASTEXITCODE) { throw 'configure failed' }
    & $cmake --build "build/$preset" --config $Config --parallel
    if ($LASTEXITCODE) { throw 'build failed' }

    if (-not $NoTests) {
        & "build/$preset/tests/gwr_tests.exe"
        if ($LASTEXITCODE) { throw 'tests failed' }
    }

    if (-not $NoPackage) {
        # Stage a clean copy first (nothing ever runs from here), zip it, then sync it into dist.
        $stage = Join-Path $root "build\$preset\package\GWR-SAK"
        if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
        New-Item -ItemType Directory -Force $stage | Out-Null
        $bin = "build/$preset/bin"
        Copy-Item "$bin/GWR-SAK.exe", "$bin/gwr_core.dll", "$bin/gwca.dll" $stage
        Copy-Item -Recurse "$bin/game-plugins" $stage
        Copy-Item 'third_party/gwca/LICENSE' (Join-Path $stage 'LICENSE-GWCA.txt')

        $zip = Join-Path $root 'dist\GWR-SAK.zip'
        New-Item -ItemType Directory -Force (Split-Path $zip) | Out-Null
        if (Test-Path $zip) { Remove-Item $zip }
        Compress-Archive -Path "$stage\*" -DestinationPath $zip

        $dist = Join-Path $root 'dist\GWR-SAK'
        $locked = Sync-Package $stage $dist
        Write-Host "Packaged: $zip"
        Write-Host "Updated:  $dist"
        if ($locked) {
            Write-Warning ("In use, replaced side by side (restart the launcher / Guild Wars to pick them up): " + ($locked -join ', '))
        }
    }

    # Finally put a copy of the launcher into the repo root. If it is running from there it cannot be
    # overwritten, so it is renamed aside (*.old, removed on the next run) like in Sync-Package.
    $rootExe = Join-Path $root 'GWR-SAK.exe'
    Get-ChildItem $root -File -Filter 'GWR-SAK.exe.*.old' | ForEach-Object {
        try { Remove-Item -LiteralPath $_.FullName -Force } catch { }
    }
    try {
        Copy-Item "build/$preset/bin/GWR-SAK.exe" $rootExe -Force
    }
    catch {
        Rename-Item -LiteralPath $rootExe -NewName "GWR-SAK.exe.$([DateTime]::Now.Ticks).old"
        Copy-Item "build/$preset/bin/GWR-SAK.exe" $rootExe -Force
        Write-Warning 'GWR-SAK.exe in the repo root was running; restart it to use the new build.'
    }
    Write-Host "Copied:   $rootExe"
}
finally {
    Pop-Location
}
