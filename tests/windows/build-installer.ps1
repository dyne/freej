[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Script,
    [Parameter(Mandatory)][string]$Stage,
    [Parameter(Mandatory)][string]$Output,
    [string]$Compiler = $env:ISCC
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
if (-not $Compiler) {
    $Compiler = (Get-Command ISCC.exe -CommandType Application -ErrorAction SilentlyContinue).Source
    if (-not $Compiler) {
        $Compiler = Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6/ISCC.exe'
    }
}
if (-not (Get-Command $Compiler -CommandType Application -ErrorAction SilentlyContinue)) {
    throw 'Install Inno Setup 6.4.3 or set ISCC to the full path to ISCC.exe.'
}

$stagePath = (Resolve-Path -LiteralPath $Stage).Path
$manifest = Get-Content -Raw -LiteralPath "$stagePath/manifest.json" | ConvertFrom-Json
$binary = Get-Item -LiteralPath (Join-Path $stagePath $manifest.executable)
if ($binary.VersionInfo.ProductVersion -ne $manifest.version) {
    throw 'The staged executable version differs from the runtime manifest.'
}
$outputPath = (New-Item -ItemType Directory -Force -Path $Output).FullName
$installer = Join-Path $outputPath "freej-$($manifest.version)-windows-x86_64-setup.exe"
& $Compiler "/DStageDir=$stagePath" "/O$outputPath" (Resolve-Path -LiteralPath $Script).Path
# Inno fills fixed-width slots in its loader's version resource with spaces.
$setupVersion = [string](Get-Item -LiteralPath $installer).VersionInfo.ProductVersion
if ($setupVersion.TrimEnd(' ') -cne $manifest.version) {
    throw "Expected Setup version '$($manifest.version)', got '$setupVersion'."
}
