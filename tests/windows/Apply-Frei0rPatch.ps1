function Apply-FreejFrei0rPatch {
    param(
        [Parameter(Mandatory)][string] $Source,
        [Parameter(Mandatory)][string] $Patch,
        [Parameter(Mandatory)][string] $Git
    )
    # Official archives are LF; Windows git-archive transports can be CRLF.
    # Remove only CR bytes immediately before LF, preserving every other byte.
    foreach ($relative in @('src/filter/autothresh0ld/autothresh0ld.c',
            'src/filter/colorenhance/colorenhance.c', 'src/filter/pixs0r/pixs0r.cc')) {
        $path = [IO.Path]::Combine($Source, $relative)
        $bytes = [IO.File]::ReadAllBytes($path)
        $normalized = [Collections.Generic.List[byte]]::new($bytes.Length)
        for ($index = 0; $index -lt $bytes.Length; $index++) {
            if ($bytes[$index] -eq 13 -and $index + 1 -lt $bytes.Length -and $bytes[$index + 1] -eq 10) {
                continue
            }
            $normalized.Add($bytes[$index])
        }
        [IO.File]::WriteAllBytes($path, $normalized.ToArray())
    }
    & $Git -c core.autocrlf=false -C $Source apply --check $Patch
    if ($LASTEXITCODE -ne 0) { throw 'Locked frei0r initializer patch check failed.' }
    & $Git -c core.autocrlf=false -C $Source apply $Patch
    if ($LASTEXITCODE -ne 0) { throw 'Locked frei0r initializer patch application failed.' }
}
