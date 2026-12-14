[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Setup,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{64}$')][string]$ExpectedSha256,
    [Parameter(Mandatory)][string]$Delivery,
    [Parameter(Mandatory)][string]$Fixtures,
    [Parameter(Mandatory)][string]$Work
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$setupPath = (Resolve-Path -LiteralPath $Setup).Path
$deliveryInfo = Get-Content -Raw -LiteralPath $Delivery | ConvertFrom-Json
$fixturesPath = (Resolve-Path -LiteralPath $Fixtures).Path
$logs = (New-Item -ItemType Directory -Path "$Work/logs" -Force).FullName
$destination = Join-Path $Work 'Installed FreeJ é 日本 spaces'
$silent = '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART'

function Invoke-SetupProcess($Executable, $Arguments) {
    $process = Start-Process -FilePath $Executable -ArgumentList $Arguments -Wait -PassThru
    if ($process.ExitCode -ne 0) { throw "$Executable exited with $($process.ExitCode)." }
}

$digest = (Get-FileHash -LiteralPath $setupPath).Hash.ToLowerInvariant()
if ($digest -cne $ExpectedSha256) { throw 'Downloaded Setup differs from the producer output.' }
Invoke-SetupProcess $setupPath "/SP- $silent /DIR=`"$destination`" /LOG=`"$logs/install.log`""
$uninstaller = @(Get-ChildItem -LiteralPath $destination -Filter 'unins*.exe')
if ($uninstaller.Count -ne 1) { throw 'Expected exactly one registered uninstaller.' }

try {
    $registration = @(Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*' |
        Where-Object { $_.UninstallString -and $_.UninstallString.Trim('"') -eq $uninstaller[0].FullName })
    $setupInfo = (Get-Item -LiteralPath $setupPath).VersionInfo
    # Installed Apps uses the literal values from [Setup], without the PE slot padding.
    $appName = ([string]$setupInfo.ProductName).TrimEnd(' ')
    $publisher = ([string]$setupInfo.CompanyName).TrimEnd(' ')
    if ($registration.Count -ne 1 -or $registration[0].DisplayName -cne $appName -or
        $registration[0].DisplayVersion -cne $deliveryInfo.version -or $registration[0].Publisher -cne $publisher) {
        throw 'Expected a single current-user Installed Apps entry with the Setup identity and release version.'
    }
    $manifestPath = Join-Path $destination 'manifest.json'
    if ((Get-FileHash -LiteralPath $manifestPath).Hash -ne $deliveryInfo.package_manifest_sha256) {
        throw 'Setup installed a different manifest from the tested ZIP.'
    }
    $manifest = Get-Content -Raw -LiteralPath $manifestPath | ConvertFrom-Json -AsHashtable
    foreach ($file in $manifest.files.GetEnumerator()) {
        if ((Get-FileHash -LiteralPath (Join-Path $destination $file.Key)).Hash -ne $file.Value) {
            throw "Setup installed different bytes for $($file.Key)."
        }
    }
    $binary = Join-Path $destination $manifest.executable
    if ((Get-FileHash -LiteralPath $binary).Hash -ne $deliveryInfo.executable_sha256) {
        throw 'Setup installed a different executable from the full Windows CTest suite.'
    }
    $originalPath = $env:PATH
    try {
        $env:PATH = "$env:SystemRoot/System32;$env:SystemRoot"
        $env:SDL_VIDEO_DRIVER = 'dummy'
        $env:SDL_AUDIO_DRIVER = 'dummy'
        Push-Location -LiteralPath $fixturesPath
        try {
            & $binary -h *> "$logs/help.log"
            if (-not (Select-String -Quiet -Pattern 'usage' -LiteralPath "$logs/help.log")) {
                throw 'Expected the installed FreeJ executable to print usage.'
            }
            & $binary 'base é.mkv' 'second 日本.mkv' 'overlay é.png' *> "$logs/playback.log"
            if (-not (Select-String -Quiet -SimpleMatch 'normal eof; primary sound drained' -LiteralPath "$logs/playback.log")) {
                throw 'Installed FreeJ did not finish playback and drain the primary audio.'
            }
        } finally {
            Pop-Location
        }
    } finally {
        $env:PATH = $originalPath
    }
} finally {
    Invoke-SetupProcess $uninstaller[0].FullName "$silent /LOG=`"$logs/uninstall.log`""
}
foreach ($file in $manifest.files.Keys) {
    if (Test-Path -LiteralPath (Join-Path $destination $file)) { throw "Uninstall left $file behind." }
}
if (Test-Path -LiteralPath $registration[0].PSPath) { throw 'Uninstall left the Installed Apps entry behind.' }
[ordered]@{
    sha256 = $digest
    executable_sha256 = $deliveryInfo.executable_sha256
    version = $deliveryInfo.version
    source_sha = $deliveryInfo.source_sha
    signature = (Get-AuthenticodeSignature -LiteralPath $setupPath).Status.ToString()
} | ConvertTo-Json | Set-Content -LiteralPath "$logs/setup-result.json"
