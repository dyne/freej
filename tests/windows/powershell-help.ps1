param([Parameter(Mandatory)][string] $FreeJ)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
foreach ($flag in '--help', '-h') {
    $out = & $FreeJ $flag
    if ($LASTEXITCODE -ne 0 -or ($out -join "`n") -notmatch 'usage: freej' -or
        ($out -join "`n") -notmatch 'VectorLayer' -or ($out -join "`n") -notmatch 'edit render --show' -or
        ($out -join "`n") -notmatch 'pacing=deadline\|legacy') {
        throw "$flag did not write the Windows help text to PowerShell stdout."
    }
}
& $FreeJ --unexpected 2>$null
if ($LASTEXITCODE -ne 1) {
    throw 'PowerShell did not receive the invalid invocation exit code.'
}
