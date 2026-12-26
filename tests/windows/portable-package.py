"""Stage only the PE runtime closure and auditable user-facing metadata.

No DLL is selected from PATH. Windows API sets resolve in Windows; other imports
must exist in the selected UCRT64 prefix or System32. PNG is an explicit seed
because SDL_image loads it with LoadLibrary instead of a PE import.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import zipfile


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2, ensure_ascii=True) + '\n', encoding='utf-8')


def inventory(root):
    return {p.relative_to(root).as_posix(): sha(p) for p in sorted(root.rglob('*')) if p.is_file()}


def fields(path):
    return {m[1]: m[2].strip().splitlines() for m in
            re.finditer(r'%([^%]+)%\n(.*?)(?=\n%|\Z)', path.read_text(encoding='utf-8'), re.S)}


def stage(a):
    root = a.stage.resolve()
    binary = root / a.bindir / 'freej.exe'
    if not binary.resolve().is_relative_to(root):
        raise RuntimeError('The portable bindir must stay inside the install prefix')
    if not binary.is_file():
        raise RuntimeError('Install the production freej.exe before runtime staging')
    prefix = a.prefix.resolve()
    sdk_bin = prefix / 'bin'
    available = {p.name.lower(): p for p in sdk_bin.glob('*.dll')}
    system = Path(os.environ['SystemRoot']) / 'System32'
    system_files = {p.name.lower() for p in system.glob('*.dll')}
    dlls = {}
    imports = {}
    os_imports = set()
    pending = [binary, sdk_bin / 'libpng16-16.dll']
    while pending:
        path = pending.pop()
        key = path.name.lower()
        if key in imports:
            continue
        # UCRT objdump's narrow filename argument cannot represent every Unicode
        # install prefix. Windows accepts the working directory through its wide
        # process API; all selected PE basenames are ASCII runtime filenames.
        result = subprocess.run([str(a.objdump), '-p', path.name], cwd=path.parent,
                                capture_output=True, check=True, text=True)
        if 'pei-x86-64' not in result.stdout:
            raise RuntimeError(f'Expected x86-64 PE: {path}')
        names = re.findall(r'DLL Name:\s*(\S+)', result.stdout)
        imports[key] = names
        if path != binary:
            dlls[key] = path
        for name in names:
            lower = name.lower()
            if lower.startswith(('api-ms-win-', 'ext-ms-win-')):
                os_imports.add(lower)
            elif lower in available:
                pending.append(available[lower])
            elif lower in system_files:
                os_imports.add(lower)
            else:
                raise RuntimeError(f'Unresolved import {name} from {path}; selected prefix {prefix}')
    # A reused install must not silently preserve a DLL from an earlier closure.
    extra = {p.name.lower() for p in binary.parent.glob('*.dll')} - dlls.keys()
    if extra:
        raise RuntimeError(f'Stage contains stale runtime DLLs; use a fresh install prefix: {sorted(extra)}')
    for path in dlls.values():
        shutil.copyfile(path, binary.parent / path.name)

    docs = root / 'share/doc/freej'
    docs.mkdir(parents=True, exist_ok=True)
    for source, target in [('doc/windows.md', 'windows.md'), ('doc/windows-portable.md', 'README.md'),
                           ('COPYING', 'COPYING'), ('AUTHORS', 'AUTHORS')]:
        shutil.copyfile(a.repo / source, docs / target)
    examples = root / 'share/freej'
    examples.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(a.repo / 'tests/windows/show.js', examples / 'show.js')
    if (docs / 'lunasvg' / 'LunaSVG-LICENSE').is_file():
        svg = examples / 'svg'
        svg.mkdir(exist_ok=True)
        for source in ['doc/editor-demo/svg/bolt-washer.js', 'website/live/examples/bolt-washer.svg']:
            shutil.copyfile(a.repo / source, svg / Path(source).name)
    provenance = docs / 'provenance'
    provenance.mkdir(exist_ok=True)
    for filename in ['manifest.json', 'plugins.json', 'omissions.json', 'provenance.json']:
        shutil.copyfile(a.frei0r / filename, provenance / ('frei0r-' + filename))
    mozmeta = next((a.mozjs / 'share').glob('mozjs-*'))
    for filename in ['provenance.json', 'sourcestamp.txt']:
        shutil.copyfile(mozmeta / filename, provenance / ('mozjs-' + filename))
    # Keep the large build configuration out of the runtime; bind it by digest.
    static_inputs = {'mozjs-config.status.json': sha(mozmeta / 'config.status.json')}
    for relative in ['tests/mozjs-probe/engine.lock', 'tests/musl-inputs.lock',
                     'tests/windows/spidermonkey-ucrt64.patch', 'tests/windows/frei0r-init.patch']:
        source = a.repo / relative
        shutil.copyfile(source, provenance / source.name)
        static_inputs[relative] = sha(source)
    for name, directory in [('mozjs', a.mozjs_notices), ('frei0r', a.frei0r_notices)]:
        if not directory.is_dir() or not any(directory.rglob('*')):
            raise RuntimeError(f'Missing {name} source notices: {directory}')
        shutil.copytree(directory, docs / 'licenses' / name, dirs_exist_ok=True)

    # Pacman's installed file lists bind each shipped DLL to its exact package
    # and license files. Do not ship package executables, headers or SDK archives.
    database = prefix.parent / 'var/lib/pacman/local'
    owners = {}
    packages = {}
    wanted = {f'{prefix.name}/bin/{p.name}'.lower(): p for p in dlls.values()}
    for directory in sorted(database.iterdir()):
        if not (directory / 'files').is_file():
            continue
        entries = fields(directory / 'files').get('FILES', [])
        matched = [entry for entry in entries if entry.lower() in wanted]
        if not matched:
            continue
        desc = fields(directory / 'desc')
        name = desc['NAME'][0]
        licenses = [entry for entry in entries if '/share/licenses/' in entry and not entry.endswith('/')]
        # GCC runtime's texts are owned by the matching compiler package.
        if name.endswith('-gcc-libs'):
            licenses += [p.relative_to(prefix.parent).as_posix() for p in (prefix / 'share/licenses/gcc').glob('*') if p.is_file()]
        for entry in sorted(set(licenses)):
            source = prefix.parent / entry
            dest = docs / 'licenses' / name / Path(entry).relative_to(prefix.name + '/share/licenses')
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, dest)
        packages[name] = {key.lower(): desc.get(key, []) for key in ['VERSION', 'URL', 'LICENSE', 'PACKAGER']}
        packages[name]['msys2_recipe'] = 'https://github.com/msys2/MINGW-packages/tree/master/' + desc['BASE'][0]
        packages[name]['packaged_license_files'] = sorted(set(licenses))
        packages[name]['license_text_status'] = 'packaged' if licenses else 'No license text supplied by this installed MSYS2 package; see exact license identifiers and official source recipe'
        for entry in matched:
            owners[Path(entry).name.lower()] = name
    if dlls.keys() - owners.keys():
        raise RuntimeError(f'DLL package ownership missing: {sorted(dlls.keys() - owners.keys())}')
    write_json(provenance / 'runtime.json', dict(schema=1, version=a.version, architecture='x86_64',
        dynamic_seeds=['libpng16-16.dll'], imports=imports, windows_imports=sorted(os_imports),
        dll_owners=owners, packages=packages, static_inputs=static_inputs,
        source_prefix=str(prefix), executable_sha256=sha(binary)))
    manifest = root / 'manifest.json'
    if manifest.exists():
        manifest.unlink()
    write_json(manifest, dict(schema=1, version=a.version, architecture='x86_64',
                             executable=binary.relative_to(root).as_posix(), files=inventory(root)))
    print(f'Staged {len(dlls)} runtime DLLs from {len(packages)} packages; manifest {sha(manifest)}')


def archive(a):
    manifest = json.loads((a.stage / 'manifest.json').read_text())
    actual = inventory(a.stage)
    del actual['manifest.json']
    if actual != manifest['files']:
        raise RuntimeError('Stage differs from its manifest; reinstall before archiving')
    a.output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(a.output, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as output:
        for path in sorted(a.stage.rglob('*')):
            if path.is_file():
                info = zipfile.ZipInfo(a.stage.name + '/' + path.relative_to(a.stage).as_posix(), (2026, 1, 1, 0, 0, 0))
                info.compress_type = zipfile.ZIP_DEFLATED
                info.external_attr = 0o644 << 16
                output.writestr(info, path.read_bytes(), compresslevel=9)
    digest = sha(a.output)
    a.output.with_suffix('.zip.sha256').write_text(f'{digest}  {a.output.name}\n', encoding='ascii')
    print(f'{a.output}: SHA256 {digest}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    install = commands.add_parser('stage')
    for name in ['stage', 'repo', 'prefix', 'objdump', 'mozjs', 'frei0r', 'mozjs-notices', 'frei0r-notices']:
        install.add_argument('--' + name, type=Path, required=True)
    install.add_argument('--version', required=True)
    install.add_argument('--bindir', default='bin')
    pack = commands.add_parser('archive')
    pack.add_argument('--stage', type=Path, required=True)
    pack.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    (stage if args.command == 'stage' else archive)(args)


if __name__ == '__main__':
    main()
