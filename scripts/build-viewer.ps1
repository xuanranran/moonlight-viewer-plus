# Windows x64, Qt 6.12.x MSVC kit. Start in an x64 developer shell.
# Uses the dependencies from setup-deps.ps1. Never builds over an installed client.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$QtDir,
    [string]$BuildDir,
    [string]$OutputDir,
    [ValidateRange(1,64)][int]$Jobs=4
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (!$BuildDir) { $BuildDir = Join-Path $root 'build\viewer-x64' }
if (!$OutputDir) { $OutputDir = Join-Path $root 'build\portable-viewer-x64' }
if (Test-Path -LiteralPath $OutputDir) {
    if (Get-ChildItem -LiteralPath $OutputDir -Force | Select-Object -First 1) {
        throw 'Choose a new, empty output directory. Existing pairings and executables are not overwritten.'
    }
}
if (!(Test-Path -LiteralPath "$root\libs\windows\lib\x64\SDL2.lib")) {
    throw 'Run setup-deps.ps1 -Architecture x64 before building.'
}
$qt = (Resolve-Path -LiteralPath $QtDir).Path
$qmake = Join-Path $qt 'bin\qmake.exe'
$jom = Join-Path $root 'scripts\jom.exe'
$deploy = Join-Path $qt 'bin\windeployqt.exe'
Get-Command cl.exe,link.exe,nmake.exe,rc.exe,python.exe -ErrorAction Stop | Out-Null
foreach ($entry in $BuildDir,$OutputDir) {
    if (!(Test-Path -LiteralPath $entry)) { New-Item -ItemType Directory -Path $entry -Force | Out-Null }
}
$build = (Resolve-Path -LiteralPath $BuildDir).Path
$out = (Resolve-Path -LiteralPath $OutputDir).Path
$oldPath = $env:Path
$env:Path = "$qt\bin;$oldPath"
Push-Location -LiteralPath $build
try {
    & $qmake "$root\moonlight-qt.pro"
    if ($LASTEXITCODE) { throw 'qmake failed' }
    & $jom "-j$Jobs" release
    if ($LASTEXITCODE) { throw 'Compilation failed' }
    $exe = Join-Path $out 'MoonlightViewerPlus.exe'
    Copy-Item -LiteralPath "$build\app\release\Moonlight.exe" -Destination $exe
    Copy-Item "$root\libs\windows\lib\x64\*.dll" -Destination $out
    Copy-Item -LiteralPath "$build\AntiHooking\release\AntiHooking.dll",
        "$build\clipboard-helper\release\moonlight-clipboard-helper.exe",
        "$root\app\SDL_GameControllerDB\gamecontrollerdb.txt","$root\LICENSE" -Destination $out
    & $deploy --dir $out --release --qmldir "$root\app\gui" --no-opengl-sw --no-compiler-runtime --no-sql --no-system-d3d-compiler --no-system-dxc-compiler --skip-plugin-types qmltooling,generic --no-ffmpeg --force-openssl --no-quickcontrols2imagine --no-quickcontrols2universal --no-quickcontrols2imaginestyleimpl --no-quickcontrols2universalstyleimpl --no-quickcontrols2windowsstyleimpl $exe
    if ($LASTEXITCODE) { throw 'Qt runtime staging failed' }
    if ($env:VCToolsRedistDir) {
        Get-ChildItem "$env:VCToolsRedistDir\x64\Microsoft.VC*.CRT\*.dll" | Copy-Item -Destination $out -Force
    }
    & "$PSScriptRoot\stage-easytier.ps1" -Destination "$out\EasyTier-Strict"
    New-Item -ItemType File -Path "$out\portable.dat" -Force | Out-Null
    Write-Output "Portable client ready at $exe"
} finally {
    Pop-Location
    $env:Path = $oldPath
}
