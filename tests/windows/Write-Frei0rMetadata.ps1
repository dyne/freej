# The caller supplies source identity only after verifying its locked source bytes.
function Write-FreejFrei0rMetadata {
    param(
        [Parameter(Mandatory)][string] $Source,
        [Parameter(Mandatory)][string] $Build,
        [Parameter(Mandatory)][string] $Stage,
        [Parameter(Mandatory)][object] $SourceIdentity,
        [Parameter(Mandatory)][string] $Ucrt64,
        [Parameter(Mandatory)][string] $Patch,
        [switch] $NoCompilerCache
    )
    $bundle = 'lib/libfrei0r-bundle-static.a'
    New-Item -ItemType Directory -Path "$Stage/source" -Force | Out-Null
    Copy-Item -LiteralPath $Patch -Destination "$Stage/source/frei0r-init.patch"
    $normalizedFiles = @('src/filter/autothresh0ld/autothresh0ld.c',
        'src/filter/colorenhance/colorenhance.c', 'src/filter/pixs0r/pixs0r.cc')
    $patchedSource = @{}
    foreach ($relative in $normalizedFiles) {
        $patchedSource[$relative] = (Get-FileHash -LiteralPath "$Source/$relative").Hash.ToLowerInvariant()
    }
    $patches = @(@{ path = 'source/frei0r-init.patch'
        sha256 = (Get-FileHash -LiteralPath $Patch).Hash.ToLowerInvariant()
        source_normalization = @{ kind = 'crlf-to-lf'; paths = $normalizedFiles }
        patched_source_sha256 = $patchedSource
        reason = 'Normalize three no-op initializers to the FreeJ nonzero success convention' })
    $metadataObject = "$Build/windows-bundle-metadata.o"
    $metadataExecutable = "$Build/windows-bundle-metadata.exe"
    $compiler = "$Ucrt64/bin/gcc.exe"
    $cache = if (!$NoCompilerCache) { Get-Command ccache.exe -ErrorAction SilentlyContinue } else { $null }
    $compile = @("-I$Stage/include", '-c', "$Source/cmake/linux-portable-metadata.c", '-o', $metadataObject)
    if ($cache) { & $cache.Source $compiler @compile } else { & $compiler @compile }
    & "$Ucrt64/bin/g++.exe" $metadataObject "$Stage/$bundle" -o $metadataExecutable
    # The native metadata tool emits UTF-8 names regardless of the console code page.
    $previousEncoding = [Console]::OutputEncoding
    try {
        [Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
        $catalog = (& $metadataExecutable | Out-String) | ConvertFrom-Json
    } finally {
        [Console]::OutputEncoding = $previousEncoding
    }
    $ids = @($catalog.plugins.id | Sort-Object -Unique)
    $buildCache = Get-Content -Raw "$Build/CMakeCache.txt"
    $selected = [regex]::Match($buildCache, '(?m)^FREI0R_BUNDLE_RESOLVED_TARGETS:INTERNAL=(.+)$')
    if (!$selected.Success) { throw 'Missing configured frei0r bundle target inventory.' }
    $targets = @($selected.Groups[1].Value.Trim().Split(';') | Sort-Object -Unique)
    if ($catalog.schema_version -ne 1 -or !$ids.Count -or
        $ids.Count -ne $catalog.plugins.Count -or (Compare-Object $ids $targets)) {
        throw 'Native frei0r catalog differs from the configured bundle target inventory.'
    }
    if (!($catalog.plugins | Where-Object { $_.id -eq 'brightness' -and $_.num_params -gt 0 })) {
        throw 'The Windows qualification bundle requires parameterized brightness.'
    }
    $omissions = @{}
    $classified = [regex]::Match($buildCache, '(?m)^FREI0R_BUNDLE_CLASSIFICATIONS:INTERNAL=(.+)$')
    foreach ($entry in $classified.Groups[1].Value.Trim().Split(';', [StringSplitOptions]::RemoveEmptyEntries)) {
        $id, $profile, $reason = $entry.Split('|', 3)
        if ($id -notin $targets) { $omissions[$id] = @{ profile = $profile; reason = $reason } }
    }
    $project = Get-Content -Raw "$Source/CMakeLists.txt"
    foreach ($group in @('OPENCV', 'CAIRO', 'GAVL', 'OPENGL')) {
        $groupTargets = [regex]::Match($project, "set\(FREI0R_BUNDLE_${group}_TARGETS ([^)]+)\)")
        if (!$groupTargets.Success) { throw "Missing frei0r optional group: $group" }
        foreach ($id in ($groupTargets.Groups[1].Value.Trim() -split '\s+')) {
            if ($id -in $targets) { throw "Disabled Windows frei0r group still contains $id" }
            $omissions[$id] = @{ profile = "optional-$($group.ToLowerInvariant())"
                reason = "Explicitly disabled by WITHOUT_$group in this Windows build" }
        }
    }
    $target = (& $compiler -dumpmachine).Trim()
    $version = (& $compiler -dumpfullversion).Trim()
    if ($target -ne 'x86_64-w64-mingw32') { throw "Unexpected Windows frei0r target: $target" }
    $catalog | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath "$Stage/plugins.json"
    $omissions | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath "$Stage/omissions.json"
    @{ schema_version = 1; version = $SourceIdentity.version; target = $target
       library = $bundle; plugin_count = $ids.Count; catalog = 'plugins.json'
       bundle_profile = 'all'; without = @('OpenCV', 'Cairo', 'GAVL', 'OpenGL') } |
        ConvertTo-Json -Depth 5 | Set-Content -LiteralPath "$Stage/manifest.json"
    $files = @{}
    foreach ($file in (Get-ChildItem -LiteralPath $Stage -File -Recurse)) {
        $relative = [IO.Path]::GetRelativePath($Stage, $file.FullName).Replace('\', '/')
        if ($relative -ne 'provenance.json') {
            $files[$relative] = (Get-FileHash -LiteralPath $file.FullName).Hash.ToLowerInvariant()
        }
    }
    @{ schema_version = 1; source = $SourceIdentity; files = $files; patches = $patches
       compiler = @{ prefix = $Ucrt64; target = $target; version = $version }
       bundle_profile = 'all'; without = @('OpenCV', 'Cairo', 'GAVL', 'OpenGL') } |
        ConvertTo-Json -Depth 10 | Set-Content -LiteralPath "$Stage/provenance.json"
    Write-Output "Windows frei0r metadata: $($ids.Count) plugins, $($omissions.Count) explicit omissions; target=$target"
}
