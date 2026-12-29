[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $Work,
    [Parameter(Mandatory)][string] $Ucrt64,
    [Parameter(Mandatory)][string] $LlvmBin,
    [string] $HostPython,
    [switch] $StageToolchainHash,
    [string] $StageCacheKey,
    [switch] $UseStagedEngines,
    [ValidateRange(1, 64)][int] $Jobs = 4
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$repo = (Resolve-Path "$PSScriptRoot/../..").Path
$workPath = [IO.Path]::GetFullPath($Work).Replace('\', '/')
$ucrt = (Resolve-Path $Ucrt64).Path.Replace('\', '/')
$llvm = (Resolve-Path $LlvmBin).Path.Replace('\', '/')
$msysBin = (Split-Path -Parent $ucrt) + '/usr/bin'
$python = if ($HostPython) { (Resolve-Path -LiteralPath $HostPython).Path } else { "$ucrt/bin/python.exe" }
$git = Get-Command git.exe -CommandType Application | Select-Object -First 1 -ExpandProperty Source
$curl = "$env:SystemRoot/System32/curl.exe"
$tar = "$env:SystemRoot/System32/tar.exe"
$nativePath = "$ucrt/bin;$env:SystemRoot/System32;$env:SystemRoot"

function Save-LockedArchive {
    param([string] $Url, [string] $Sha256, [string] $Destination)
    $download = @('--fail', '--silent', '--show-error', '--location', '--retry', '3',
        '--proto', '=https', '--proto-redir', '=https', '--output', $Destination, $Url)
    & $curl @download
    if ((Get-FileHash -LiteralPath $Destination).Hash -ne $Sha256) {
        throw "SHA256 mismatch for $Destination"
    }
}

function Get-EngineInput {
    param([string] $Pattern)
    $line = Select-String -Path "$repo/tests/mozjs-probe/engine.lock" -Pattern $Pattern
    $digest, $url = $line.Line -split ' ', 2
    $path = "$workPath/$($url.Split('/')[-1])"
    Save-LockedArchive $url $digest $path
    Get-Item -LiteralPath $path
}

$vswhere = "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.ATLMFC -property installationPath
if (!$vs) { throw 'Visual Studio with x64 ATL/MFC is required.' }
$vc = Get-ChildItem "$vs/VC/Tools/MSVC" -Directory |
    Where-Object { (Test-Path "$($_.FullName)/atlmfc/include") -and (Test-Path "$($_.FullName)/lib/x64") } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (!$vc) { throw 'No x64 MSVC toolset includes ATL/MFC headers.' }
$sdk = "${env:ProgramFiles(x86)}/Windows Kits/10"
$sdkVersion = Get-ChildItem "$sdk/Include" -Directory |
    Where-Object { (Test-Path "$($_.FullName)/cppwinrt") -and
        (Test-Path "$sdk/Lib/$($_.Name)/ucrt/x64") -and (Test-Path "$sdk/Lib/$($_.Name)/um/x64") } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1 -ExpandProperty Name
if (!$sdkVersion) { throw 'No complete x64 Windows SDK found.' }
$vcPath = $vc.FullName
$include = "$sdk/Include/$sdkVersion"
$library = "$sdk/Lib/$sdkVersion"

if ($StageToolchainHash) {
    if ($env:FREEJ_UCRT_PACKAGES_SHA -notmatch '^[0-9a-f]{64}$') {
        throw 'An exact MSYS2 package inventory SHA256 is required.'
    }
    $identity = [ordered]@{
        runner_image = $env:ImageOS
        runner_version = $env:ImageVersion
        runner_arch = $env:RUNNER_ARCH
        ucrt_prefix = $ucrt
        ucrt_packages = $env:FREEJ_UCRT_PACKAGES_SHA
        vc_version = $vc.Name
        windows_sdk = $sdkVersion
        llvm = (& "$llvm/clang.exe" --version) -join "`n"
        rust = (& rustc -Vv) -join "`n"
        python = (& $python -VV) -join "`n"
    } | ConvertTo-Json -Compress
    [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData(
        [Text.Encoding]::UTF8.GetBytes($identity))).ToLowerInvariant()
    return
}

$source = "$workPath/fx"
$obj = "$workPath/obj"
if ($source.Length -gt 62 -or $workPath -match '\s' -or $ucrt -match '\s') {
    throw 'Use short source and SDK paths without spaces for the Mozilla build.'
}
$firefoxPattern = '^[a-f0-9]+ https://.*/source/firefox-(?<major>\d+)[\d.]+\.source\.tar\.xz$'
$firefoxLock = Select-String -Path "$repo/tests/mozjs-probe/engine.lock" -Pattern $firefoxPattern
$jsName = "mozjs-$($firefoxLock.Matches[0].Groups['major'].Value)"
$jsArchive = "lib/lib$jsName-static.a"
$js = "$workPath/mozjs"
$frei0r = "$workPath/frei0r"
$bundle = 'lib/libfrei0r-bundle-static.a'

if ($UseStagedEngines) {
    if (!$StageCacheKey) { throw 'A cache key is required when restoring engine stages.' }
    & $python "$PSScriptRoot/engine-stage-cache.py" verify --work $workPath --key $StageCacheKey
} else {
    New-Item -ItemType Directory -Path $workPath | Out-Null
    $firefox = Get-EngineInput $firefoxPattern
    New-Item -ItemType Directory -Path $source, $obj | Out-Null
    & $tar -xf $firefox.FullName -C $source --strip-components=1
    $patches = @("$PSScriptRoot/spidermonkey-ucrt64.patch", "$repo/tests/mozjs-probe/no-wasm.patch")
    $oldCeiling = $env:GIT_CEILING_DIRECTORIES
    $env:GIT_CEILING_DIRECTORIES = $workPath
    try {
        & $git -c core.autocrlf=false -C $source apply --unidiff-zero --check @patches
        & $git -c core.autocrlf=false -C $source apply --unidiff-zero @patches
    } finally {
        $env:GIT_CEILING_DIRECTORIES = $oldCeiling
    }

    $env:PATH = "$llvm;$ucrt/bin;$msysBin;$vcPath/bin/Hostx64/x64;$sdk/bin/$sdkVersion/x64;$env:PATH"
    $env:INCLUDE = "$vcPath/include;$vcPath/atlmfc/include;$include/ucrt;$include/um;$include/shared;$include/winrt;$include/cppwinrt"
    $env:LIB = "$vcPath/lib/x64;$vcPath/atlmfc/lib/x64;$library/ucrt/x64;$library/um/x64"
    $env:VC_PATH = $vcPath
    $env:HOST_CC = 'clang-cl'
    $env:HOST_CXX = 'clang-cl'
    $env:CC = "clang --target=x86_64-w64-mingw32 --sysroot=$ucrt"
    $env:CXX = "clang++ --target=x86_64-w64-mingw32 --sysroot=$ucrt"
    $env:LDFLAGS = '-fuse-ld=lld'
    $env:GMAKE = "$ucrt/bin/mingw32-make.exe"
    $env:MOZBUILD_STATE_PATH = "$workPath/mozbuild-state"
    $env:MACH_BUILD_PYTHON_NATIVE_PACKAGE_SOURCE = 'none'
    $env:MOZ_JS_CONFIGURE = '1'
    rustc -Vv
    $cbindgen = Get-EngineInput '^[a-f0-9]+ https://.*/cbindgen-[\d.]+\.crate$'
    & $tar -xf $cbindgen.FullName -C $workPath
    cargo install --locked --path "$workPath/$($cbindgen.BaseName)" --root "$workPath/cbindgen"
    $env:CBINDGEN = "$workPath/cbindgen/bin/cbindgen.exe"

    $configure = @('--enable-project=js', '--host=x86_64-w64-windows-msvc',
        '--target=x86_64-w64-windows-gnu', '--disable-bootstrap', '--disable-tests',
        '--disable-jemalloc', '--build-backends=RecursiveMake')
    $configure += Get-Content -LiteralPath "$repo/tests/mozjs-probe/lean.options"
    Push-Location $obj
    try {
        & $python "$source/configure.py" @configure
        & $env:GMAKE -j $Jobs
    } finally {
        Pop-Location
    }

    $jsMeta = "$js/share/$jsName"
    $jsInclude = "$js/include/$jsName"
    New-Item -ItemType Directory -Path "$js/lib", $jsMeta, $jsInclude -Force | Out-Null
    Copy-Item "$obj/dist/include/*" -Destination $jsInclude -Recurse
    Copy-Item -LiteralPath "$obj/config.status.json", "$source/sourcestamp.txt" -Destination $jsMeta
    @"
CREATE $js/$jsArchive
ADDLIB $obj/dist/lib/libjs_static.a
ADDLIB $obj/x86_64-pc-windows-gnullvm/release/libjsrust.a
ADDLIB $obj/dist/lib/libpure_virtual.a
SAVE
END
"@ | & "$llvm/llvm-ar.exe" -M
    @{
        verified_downloads = @{ $firefox.Name = (Get-FileHash $firefox.FullName).Hash.ToLowerInvariant() }
        config_sha256 = (Get-FileHash "$jsMeta/config.status.json").Hash.ToLowerInvariant()
        archive_sha256 = (Get-FileHash "$js/$jsArchive").Hash.ToLowerInvariant()
    } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath "$jsMeta/provenance.json"
    & $python "$PSScriptRoot/stage-notices.py" --kind mozjs --source $source --object $obj --output "$jsMeta/notices"

    # Keep the MSYS and Visual Studio paths out of the native probe build and run.
    $env:PATH = $nativePath
    $env:PKG_CONFIG_LIBDIR = "$ucrt/lib/pkgconfig;$ucrt/share/pkgconfig"
    Remove-Item Env:CC, Env:CXX, Env:LDFLAGS
    $pin = (Get-Content -Raw "$repo/tests/musl-inputs.lock" | ConvertFrom-Json).frei0r
    $frei0rArchive = "$workPath/frei0r.tar.gz"
    Save-LockedArchive $pin.url $pin.sha256 $frei0rArchive
    $frei0rSource = "$workPath/frei0r-src"
    $frei0rBuild = "$workPath/frei0r-build"
    New-Item -ItemType Directory -Path $frei0rSource | Out-Null
    & $tar -xf $frei0rArchive -C $frei0rSource --strip-components=1
    $frei0rPatch = "$PSScriptRoot/frei0r-init.patch"
    $oldCeiling = $env:GIT_CEILING_DIRECTORIES
    $env:GIT_CEILING_DIRECTORIES = $workPath
    try {
        . "$PSScriptRoot/Apply-Frei0rPatch.ps1"
        Apply-FreejFrei0rPatch -Source $frei0rSource -Patch $frei0rPatch -Git $git
    } finally {
        $env:GIT_CEILING_DIRECTORIES = $oldCeiling
    }
    $bundleOptions = @("-DFREI0R_VERSION=$($pin.version)", '-DFREI0R_BUILD_BUNDLE=ON',
        '-DFREI0R_BUNDLE_PROFILE=all', '-DWITHOUT_OPENCV=ON', '-DWITHOUT_CAIRO=ON',
        '-DWITHOUT_GAVL=ON', '-DWITHOUT_OPENGL=ON', '-DBUILD_TESTING=OFF',
        '-DCMAKE_BUILD_TYPE=Release')
    if (Get-Command ccache.exe -ErrorAction SilentlyContinue) {
        $bundleOptions += @('-DCMAKE_C_COMPILER_LAUNCHER=ccache', '-DCMAKE_CXX_COMPILER_LAUNCHER=ccache')
    }
    cmake -S $frei0rSource -B $frei0rBuild -G Ninja @bundleOptions
    cmake --build $frei0rBuild --target frei0r-bundle --parallel $Jobs
    New-Item -ItemType Directory -Path "$frei0r/include/frei0r", "$frei0r/lib" -Force | Out-Null
    Copy-Item -LiteralPath "$frei0rSource/include/frei0r.h" -Destination "$frei0r/include"
    Copy-Item -LiteralPath "$frei0rSource/include/frei0r/bundle.h" -Destination "$frei0r/include/frei0r"
    Copy-Item -LiteralPath "$frei0rBuild/libfrei0r-bundle-static.a" -Destination "$frei0r/$bundle"
    . "$PSScriptRoot/Write-Frei0rMetadata.ps1"
    Write-FreejFrei0rMetadata -Source $frei0rSource -Build $frei0rBuild -Stage $frei0r -SourceIdentity $pin -Ucrt64 $ucrt -Patch $frei0rPatch
    & $python "$PSScriptRoot/stage-notices.py" --kind frei0r --source $frei0rSource --output "$frei0r/notices"

    if ($StageCacheKey) {
        & $python "$PSScriptRoot/engine-stage-cache.py" record --work $workPath --key $StageCacheKey
    }
}

$probe = "$workPath/probe"
$env:PATH = $nativePath
$env:PKG_CONFIG_LIBDIR = "$ucrt/lib/pkgconfig;$ucrt/share/pkgconfig"
$probeOptions = @('-DFREEJ_NATIVE_PROFILE=windows-lite', "-DFREEJ_MOZJS_STAGE=$js",
    "-DPython3_EXECUTABLE=$python",
    "-DFREEJ_WINDOWS_MOZJS_LIBRARIES=$jsArchive",
    "-DFREEJ_FREI0R_BUNDLE=$frei0r", "-DFREEJ_WINDOWS_FREI0R_LIBRARIES=$bundle",
    "-DFREEJ_WINDOWS_LLVM_BIN=$llvm", '-DFREEJ_WINDOWS_ENGINE_FILTER_ID=brightness')
if ($env:FREEJ_BUILD_VERSION) { $probeOptions += "-DFREEJ_BUILD_VERSION=$env:FREEJ_BUILD_VERSION" }
cmake -S $repo -B $probe -G Ninja @probeOptions
cmake --build $probe --parallel $Jobs --verbose
ctest --test-dir $probe -N
ctest --test-dir $probe --output-on-failure --no-tests=error --output-junit "$probe/windows-engine.xml"
ctest --test-dir $probe -N -R '^mixer-portable$'
ctest --test-dir $probe -V -R '^mixer-portable$' --output-on-failure --no-tests=error --output-junit "$probe/mixer-portable.xml"
Get-Content -LiteralPath "$probe/tests/mixer/mixer-link-provenance.txt"
& "$ucrt/bin/ninja.exe" -C $probe -t commands mixer-portable-driver | Tee-Object -FilePath "$probe/mixer-link-commands.txt"
$capture = "$probe/tests/mixer/mixer-portable-evidence/capture.json"
Get-FileHash -Algorithm SHA256 -LiteralPath $capture, "$probe/tests/mixer/mixer-portable-evidence/capture-1.txt"
Write-Output 'FREEJ_MIXER_PORTABLE_JSON_BEGIN'
Get-Content -Raw -LiteralPath $capture
Write-Output 'FREEJ_MIXER_PORTABLE_JSON_END'
