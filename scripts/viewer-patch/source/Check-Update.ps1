# Optional, user-initiated check. Never checks out, builds or runs downloaded code.
[CmdletBinding()]
param(
    [string]$Stock=(Join-Path $env:ProgramFiles 'Moonlight Game Streaming\Moonlight.exe'),
    [string]$LocalRepo,
    [string]$LocalRef,
    [string]$ReportDirectory=(Join-Path $env:LOCALAPPDATA 'Moonlight Viewer Plus\PatchReports')
)
$ErrorActionPreference='Stop'
if (!(Test-Path -LiteralPath $Stock -PathType Leaf)) { throw 'Select a Moonlight.exe using -Stock.' }
$null=Get-Command git.exe,python.exe -ErrorAction Stop
$program=Get-Item -LiteralPath $Stock
$v=$program.VersionInfo
if ($v.ProductName -ne 'Moonlight V+ for PC') { throw 'Please choose the original Moonlight V+ application.' }
$tag='v{0}.{1}.{2}' -f $v.FileMajorPart,$v.FileMinorPart,$v.FileBuildPart
$stamp=Get-Date -Format 'yyyyMMdd-HHmmss-fff'
$null=New-Item -ItemType Directory -Path $ReportDirectory -Force
$report=Join-Path $ReportDirectory "ViewerPlus-$tag-$stamp.json"
$originalGitPrompt=$env:GIT_TERMINAL_PROMPT
try {
    $env:GIT_TERMINAL_PROMPT='0'
    if ($LocalRepo) {
        $repo=(Resolve-Path -LiteralPath $LocalRepo).Path
        $ref=if($LocalRef){$LocalRef}else{$tag}
    } else {
        $repo=Join-Path $env:LOCALAPPDATA ('Moonlight Viewer Plus\SourceChecks\'+$tag+'-'+$stamp)
        $ref='HEAD'
        Write-Output "Downloading the public $tag release from GitHub for a source-only compatibility check."
        $null=New-Item -ItemType Directory -Path $repo
        & git.exe -c http.version=HTTP/1.1 -c core.hooksPath=NUL clone --bare --quiet --depth=1 --single-branch --branch $tag 'https://github.com/qiin2333/moonlight-qt.git' $repo
        if ($LASTEXITCODE) { throw "GitHub release $tag could not be fetched. Check the tag and connection." }
    }
    & python.exe -I (Join-Path $PSScriptRoot 'adapt.py') --repo $repo --ref $ref --report $report
    $result=$LASTEXITCODE
    if (!(Test-Path -LiteralPath $report)) { throw "No report produced. Source tool exited with $result." }
    $summary=Get-Content -Raw -Encoding UTF8 -LiteralPath $report | ConvertFrom-Json
    $summary | Add-Member -MemberType NoteProperty -Name installedTag -Value $tag
    $summary | Add-Member -MemberType NoteProperty -Name installedSha256 -Value ((Get-FileHash -LiteralPath $Stock -Algorithm SHA256).Hash.ToLowerInvariant())
    $summary | ConvertTo-Json -Depth 8 | Set-Content -Encoding UTF8 -LiteralPath $report
    Write-Output "Source check report saved to $report"
    Write-Output 'No program was installed or replaced. A successful check still needs a build and runtime tests.'
    if ($result -ne 0) { exit $result }
} finally {
    $env:GIT_TERMINAL_PROMPT=$originalGitPrompt
}
