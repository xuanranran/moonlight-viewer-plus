[CmdletBinding()]
param()
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
Push-Location -LiteralPath $root
try {
    $compiler=Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
    if (!(Test-Path -LiteralPath $compiler)) { throw 'The .NET Framework 4.x compiler is required.' }
    $opts=@('/nologo','/optimize+','/platform:x64','/utf8output','/codepage:65001','/warn:4',
        '/r:System.dll','/r:System.Core.dll','/r:System.Windows.Forms.dll','/r:System.Drawing.dll',
        '/r:System.IO.Compression.dll','/r:Microsoft.CSharp.dll','/resource:build\payload.zip,payload',
        '/win32manifest:src\app.manifest','build\Release.cs','src\Engine.cs','src\SideBySide.cs','src\Program.cs')
    $opts+='src\PanelWindow.cs','/resource:lang\zh-CN.ini,zh-CN','/resource:lang\zh-TW.ini,zh-TW','/resource:lang\en.ini,en'
    $opts+='/win32icon:build\manager.ico','/target:winexe','/out:build\MoonlightPatchManager.exe'
    $flags=@($opts | Where-Object { $_.StartsWith('/') })
    $inputs=@($opts | Where-Object { !$_.StartsWith('/') })
    & $compiler @flags @inputs
    if($LASTEXITCODE){throw "Compilation failed $LASTEXITCODE"}
} finally { Pop-Location }
