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
$skill = Join-Path $env:USERPROFILE '.agents/skills/freej'
$entry = Join-Path $skill 'SKILL.md'
$registry = 'HKCU:\Software\Dyne\FreeJ'
$prefix = 'share/doc/freej/skills/freej/'

function Get-RawUserPath {
    (Get-Item 'HKCU:\Environment').GetValue('Path', '', 'DoNotExpandEnvironmentNames')
}

$originalPath = Get-RawUserPath
$bin = [IO.Path]::GetFullPath((Join-Path $destination 'bin'))
$installedPath = if ($originalPath) { "$originalPath;$bin" } else { $bin }

function Invoke-SetupProcess($Executable, $Arguments) {
    $process = Start-Process -FilePath $Executable -ArgumentList $Arguments -Wait -PassThru
    if ($process.ExitCode -ne 0) { throw "$Executable exited with $($process.ExitCode)." }
}

$digest = (Get-FileHash -LiteralPath $setupPath).Hash.ToLowerInvariant()
if ($digest -cne $ExpectedSha256) { throw 'Downloaded Setup differs from the producer output.' }
if ((Test-Path -LiteralPath $skill) -or (Test-Path -LiteralPath $registry)) {
    throw 'The Setup smoke test needs a fresh profile without FreeJ.'
}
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
    if ((Get-RawUserPath) -cne $installedPath) {
        throw 'Setup must append the installed bin directory without rewriting existing PATH entries.'
    }
    if ((Get-FileHash -LiteralPath $binary).Hash -ne $deliveryInfo.executable_sha256) {
        throw 'Setup installed a different executable from the full Windows CTest suite.'
    }
    if ((Get-ItemPropertyValue -LiteralPath $registry -Name Executable) -ne $binary) {
        throw 'Agents cannot locate the tested executable in the custom installation directory.'
    }
    $files = @($manifest.files.Keys | Where-Object { $_.StartsWith($prefix) })
    foreach ($required in 'SKILL.md','guide/windows.md','guide/editor-demo/keynote/project.json',
                          'scripts/freej_edit.py','references/scripting.md','examples/beat-sync/sequence.yaml') {
        if ($files -cnotcontains ($prefix + $required)) { throw "Missing packaged skill file $required." }
    }
    if ((Get-Content -Raw -LiteralPath $entry) -cnotmatch '(?m)^name: freej\r?$') {
        throw 'Setup did not install a discoverable freej skill.'
    }
    foreach ($file in $files) {
        $copy = Join-Path $skill $file.Substring($prefix.Length)
        if ((Get-FileHash -LiteralPath $copy).Hash -ne $manifest.files[$file]) {
            throw "Skill copy differs from the tested ZIP for $file."
        }
    }
    python (Join-Path $PSScriptRoot 'portable-smoke.py') test-installed `
        --freej $binary --fixtures $fixturesPath --logs $logs
} finally {
    Invoke-SetupProcess $uninstaller[0].FullName "$silent /LOG=`"$logs/uninstall.log`""
}
foreach ($file in $manifest.files.Keys) {
    if (Test-Path -LiteralPath (Join-Path $destination $file)) { throw "Uninstall left $file behind." }
}
if (Test-Path -LiteralPath $registration[0].PSPath) { throw 'Uninstall left the Installed Apps entry behind.' }
if ((Get-RawUserPath) -cne $originalPath) { throw 'Uninstall changed the original user PATH.' }
if ((Test-Path -LiteralPath $skill) -or (Test-Path -LiteralPath $registry)) {
    throw 'Uninstall left an unmodified skill or executable registration behind.'
}

# Verify repair, conflict handling and uninstall without touching other skills.
$installArgs = "/SP- $silent /DIR=`"$destination`""
Invoke-SetupProcess $setupPath "$installArgs /LOG=`"$logs/second-install.log`""
try {
    Remove-Item -LiteralPath $entry
    Invoke-SetupProcess $setupPath "$installArgs /LOG=`"$logs/repair.log`""
    if ((Get-RawUserPath) -cne $installedPath) { throw 'Repair changed the installed user PATH.' }
    if ((Get-FileHash -LiteralPath $entry).Hash -ne $manifest.files[$prefix + 'SKILL.md']) {
        throw 'Reinstallation did not restore the skill.'
    }
    Add-Content -LiteralPath $entry -Value 'Local changes'
    $edited = (Get-FileHash -LiteralPath $entry).Hash
    $conflict = Start-Process -FilePath $setupPath -Wait -PassThru -ArgumentList "$installArgs /LOG=`"$logs/conflict.log`""
    if ($conflict.ExitCode -eq 0 -or (Get-FileHash -LiteralPath $entry).Hash -ne $edited) {
        throw 'Setup did not protect an edited skill.'
    }
    Set-Content -LiteralPath "$skill/local.txt" -Value 'Local notes'
} finally {
    Invoke-SetupProcess $uninstaller[0].FullName "$silent /LOG=`"$logs/second-uninstall.log`""
}
if ((Get-FileHash -LiteralPath $entry).Hash -ne $edited -or
    (Get-Content -LiteralPath "$skill/local.txt") -ne 'Local notes' -or
    (Test-Path -LiteralPath "$skill/guide/windows.md")) {
    throw 'Uninstall must keep only local edits and additions.'
}
Remove-Item -LiteralPath $entry, "$skill/local.txt"
[IO.Directory]::Delete($skill)
[ordered]@{
    skill_files = $files.Count
    sha256 = $digest
    executable_sha256 = $deliveryInfo.executable_sha256
    version = $deliveryInfo.version
    source_sha = $deliveryInfo.source_sha
    signature = (Get-AuthenticodeSignature -LiteralPath $setupPath).Status.ToString()
} | ConvertTo-Json | Set-Content -LiteralPath "$logs/setup-result.json"
