<#
.SYNOPSIS
    Builds the release zip: x3Console.dll, to drag into the runner's mods folder, and the licences.
    Nothing else at the zip's top: AmericasLauncher installs a zip by itself only when every file
    there is a mod DLL or a licence or readme (the console writes x3console.ini when a setting changes).
#>
[CmdletBinding()]
param(
    [string]$Version = "dev",
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $root "dist"
$stage = Join-Path $dist "stage"
$zip = Join-Path $dist "x3Console-$Version.zip"

if (-not $SkipBuild) {
    cmake -S $root -B "$root\build" -A x64
    if ($LASTEXITCODE -ne 0) { throw "cmake configure failed" }
    cmake --build "$root\build" --config Release
    if ($LASTEXITCODE -ne 0) { throw "cmake build failed" }
    ctest --test-dir "$root\build" -C Release -R console --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw "the tests failed" }
}

Remove-Item $stage, $zip -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Path $stage -Force | Out-Null
Copy-Item "$root\build\Release\x3Console.dll" $stage
Copy-Item "$root\LICENSE" "$stage\LICENSE.txt"
Copy-Item "$root\assets\fonts\OFL-JetBrainsMono.txt" "$stage\LICENSE-font.txt"
if ((Get-Item "$stage\x3Console.dll").Length -lt 100KB) { throw "x3Console.dll is missing or lacks its font" }

Compress-Archive -Path "$stage\*" -DestinationPath $zip -Force
Remove-Item $stage -Recurse -Force
Write-Host "wrote $zip"
