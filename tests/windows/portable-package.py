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
import tempfile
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


def pe_imports(objdump, path):
    # Use a wide working directory with ASCII PE basenames. GNU objdump's
    # narrow filename argument cannot represent every Windows install path.
    result = subprocess.run([str(objdump), '-p', path.name], cwd=path.parent,
                            capture_output=True, check=True, text=True, errors='replace')
    if 'pei-x86-64' not in result.stdout:
        raise RuntimeError(f'Expected x86-64 PE: {path}')
    return re.findall(r'^\s+DLL Name:\s*(\S+)', result.stdout, re.M)


def prepare(a):
    """Use one upstream release for headers, registry tests and distribution."""
    api = a.build / 'frei0r-api'
    plugins = a.build / 'src/frei0r-1'
    api.mkdir(parents=True, exist_ok=True)
    plugins.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(a.archive) as z:
        prefix = a.archive.stem + '/'
        inventory = json.loads(z.read(prefix + 'plugin-inventory.json'))
        catalog = json.loads(z.read(prefix + 'plugins.json'))
        paths = {p['path']: p['id'] for p in inventory['plugins']}
        if (len(paths) != len(inventory['plugins']) or len(set(paths.values())) != len(paths)
                or set(paths) != {n.removeprefix(prefix) for n in z.namelist() if n.lower().endswith('.dll')}):
            raise ValueError('Windows frei0r inventory differs from the release DLLs')
        if {p.relative_to(plugins).as_posix() for p in plugins.rglob('*.dll')} - paths.keys():
            raise ValueError('Use a clean build directory after changing frei0r releases')
        for path, identity in paths.items():
            if (not re.fullmatch(r'(filter|generator|mixer2|mixer3)/[A-Za-z0-9._-]+\.dll', path)
                    or Path(path).stem != identity):
                raise ValueError(f'Unexpected frei0r release path: {path}')
            target = plugins / path
            target.parent.mkdir(exist_ok=True)
            target.write_bytes(z.read(prefix + path))
        (api / 'frei0r.h').write_bytes(z.read(prefix + 'frei0r.h'))
        # The catalog also describes plugins omitted from the Windows build.
        ids = set(paths.values())
        catalog['plugins'] = [p for p in catalog['plugins'] if p['id'] in ids]
        if {p['id'] for p in catalog['plugins']} != ids:
            raise ValueError('Missing frei0r plugin metadata')
        write_json(api / 'plugins.json', catalog)
        write_json(api / 'release.json', dict(archive_sha256=sha(a.archive), plugins=paths))


def release_plugins(archive, objdump, temporary):
    version_match = re.fullmatch(r'frei0r-([0-9]+\.[0-9]+\.[0-9]+)_win64\.zip', archive.name)
    if not version_match:
        raise ValueError(f'Expected a stable frei0r Windows x64 release ZIP: {archive.name}')
    version = version_match[1]
    source = f'https://github.com/dyne/frei0r/releases/tag/v{version}'
    plugins = {}
    seen = set()
    with zipfile.ZipFile(archive) as release:
        root = archive.stem + '/'
        if release.read(root + 'VERSION.txt').decode('utf-8-sig').strip() != version:
            raise ValueError(f'Frei0r release version differs from {archive.name}')
        for name in ('LICENSE.txt', 'AUTHORS.txt'):
            (temporary / name).write_bytes(release.read(root + name))
        for entry in release.infolist():
            if entry.is_dir() or not entry.filename.lower().endswith('.dll'):
                continue
            relative = entry.filename.removeprefix(root)
            if (not entry.filename.startswith(root) or
                    not re.fullmatch(r'(filter|generator|mixer2|mixer3)/[A-Za-z0-9._-]+\.dll', relative)):
                raise ValueError(f'Unexpected frei0r DLL archive path: {entry.filename}')
            if relative.lower() in seen:
                raise ValueError(f'Duplicate Windows DLL path in frei0r archive: {entry.filename}')
            seen.add(relative.lower())
            module = temporary / relative
            module.parent.mkdir(exist_ok=True)
            module.write_bytes(release.read(entry))
            names = pe_imports(objdump, module)
            for name in names:
                if re.fullmatch(r'ucrtbased\.dll|(?:msvcr|msvcp|vcruntime)[0-9]+(?:_[0-9]+)?d\.dll', name, re.I):
                    raise ValueError(f'{source}: {relative} imports debug CRT {name}. A Release build is required.')
            digest = sha(module)
            plugins[relative] = dict(sha256=digest, imports=names)
    if 'filter/brightness.dll' not in plugins:
        raise ValueError(f'{archive.name} is missing the reference brightness filter')
    return dict(version=version, release=source,
                source_archive=f'https://github.com/dyne/frei0r/archive/refs/tags/v{version}.tar.gz',
                archive=archive.name, archive_sha256=sha(archive), plugins=plugins)


def stage_release_plugins(a, destination, licenses, available, system_files):
    with tempfile.TemporaryDirectory(prefix='freej-frei0r-') as scratch:
        temporary = Path(scratch)
        release = release_plugins(a.frei0r_release, a.objdump, temporary)
        for relative, module in release['plugins'].items():
            for name in module['imports']:
                lower = name.lower()
                if not (lower in available or lower in system_files or lower.startswith(('api-ms-win-', 'ext-ms-win-'))):
                    raise RuntimeError(f'Unresolved frei0r DLL import {name} from {relative}')
        extra = {path.relative_to(destination).as_posix() for path in destination.rglob('*.dll')} - release['plugins'].keys()
        if extra:
            raise RuntimeError(f'Stage contains stale frei0r DLLs; use a fresh install prefix: {sorted(extra)}')
        for relative in release['plugins']:
            path = destination / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(temporary / relative, path)
        licenses.mkdir(parents=True, exist_ok=True)
        for name in ('LICENSE.txt', 'AUTHORS.txt'):
            shutil.copyfile(temporary / name, licenses / name)
        return release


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
    docs = root / 'share/doc/freej'
    release = stage_release_plugins(a, binary.parent / 'frei0r-1', docs / 'licenses/frei0r-release',
                                    available, system_files)
    plugin_imports = {name.lower() for module in release['plugins'].values() for name in module['imports']}
    pending = [binary, sdk_bin / 'libpng16-16.dll', *(available[name] for name in sorted(plugin_imports & available.keys()))]
    os_imports.update(plugin_imports - available.keys())
    while pending:
        path = pending.pop()
        key = path.name.lower()
        if key in imports:
            continue
        names = pe_imports(a.objdump, path)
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
    write_json(provenance / 'frei0r-release.json', release)
    mozmeta = next((a.mozjs / 'share').glob('mozjs-*'))
    for filename in ['provenance.json', 'sourcestamp.txt']:
        shutil.copyfile(mozmeta / filename, provenance / ('mozjs-' + filename))
    # Keep the large build configuration out of the runtime; bind it by digest.
    static_inputs = {'mozjs-config.status.json': sha(mozmeta / 'config.status.json')}
    for relative in ['tests/mozjs-probe/engine.lock',
                     'tests/mozjs-probe/lean.options', 'tests/mozjs-probe/no-wasm.patch',
                     'tests/windows/spidermonkey-ucrt64.patch']:
        source = a.repo / relative
        shutil.copyfile(source, provenance / source.name)
        static_inputs[relative] = sha(source)
    if not a.mozjs_notices.is_dir() or not any(a.mozjs_notices.rglob('*')):
        raise RuntimeError(f'Missing mozjs source notices: {a.mozjs_notices}')
    shutil.copytree(a.mozjs_notices, docs / 'licenses/mozjs', dirs_exist_ok=True)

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


def sdk(a):
    """Reuse the verified runtime, plugin tree and notices without shipping the CLI."""
    manifest = json.loads((a.stage / 'manifest.json').read_text())
    bindir = Path(manifest['executable']).parent
    docs = Path('share/doc/freej')
    with tempfile.TemporaryDirectory(dir=a.output.parent) as temp:
        root = Path(temp) / a.output.stem
        for name, digest in manifest['files'].items():
            path = Path(name)
            if path.is_relative_to(bindir) and name != manifest['executable']:
                target = root / 'bin' / path.relative_to(bindir)
            elif path.is_relative_to(docs / 'editor/layouts'):
                target = root / path  # Player resolves the bundled font relative to bin.
            elif any(path.is_relative_to(docs / part) for part in ('licenses', 'lunasvg', 'btrack', 'provenance')):
                target = root / path.relative_to(docs)
            elif path in (docs / 'COPYING', docs / 'AUTHORS', docs / 'windows.md'):
                target = root / path.name
            else:
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(a.stage / path, target)
            if sha(target) != digest:
                raise RuntimeError(f'Portable input changed while staging SDK: {name}')
        for required in ['COPYING', 'AUTHORS', 'provenance/runtime.json', 'licenses/mozjs', 'licenses/frei0r-release/LICENSE.txt']:
            if not (root / required).exists():
                raise RuntimeError(f'Missing SDK notice or metadata: {required}')
        imports = pe_imports(a.objdump, a.dll)
        definition = a.repo / 'src/windows/freej.def'
        expected = sorted(definition.read_text().split('EXPORTS')[1].split())
        report = subprocess.check_output([a.llvm / 'llvm-readobj.exe', '--coff-exports', a.dll], text=True)
        exports = sorted(re.findall(r'^\s*Name: (\S+)', report, re.M))
        if exports != expected:
            raise RuntimeError(f'Expected only {expected} in freej.dll, found {len(exports)} exports')
        shipped = {p.name.lower() for p in (root / 'bin').glob('*.dll')}
        system = {p.name.lower() for p in (Path(os.environ['SystemRoot']) / 'System32').glob('*.dll')}
        for name in imports:
            if name.lower() not in shipped | system and not name.lower().startswith(('api-ms-win-', 'ext-ms-win-')):
                raise RuntimeError(f'Unresolved SDK import: {name}')
        shutil.copyfile(a.dll, root / 'bin/freej.dll')
        (root / 'include').mkdir()
        (root / 'lib').mkdir()
        shutil.copyfile(a.repo / 'src/windows/freej.h', root / 'include/freej.h')
        shutil.copyfile(a.implib, root / 'lib/libfreej.dll.a')
        subprocess.run([a.llvm / 'llvm-dlltool.exe', '-m', 'i386:x86-64', '-d', definition,
                        '-l', root / 'lib/freej.lib'], check=True)
        for name in ['README.md', 'example.c', 'show.js', 'live.yaml']:
            shutil.copyfile(a.repo / 'doc/windows-sdk' / name, root / name)
        write_json(root / 'manifest.json', dict(schema=1, version=manifest['version'], architecture='x86_64',
                   library='bin/freej.dll', exports=exports, imports=imports, files=inventory(root)))
        archive(argparse.Namespace(stage=root, output=a.output))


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
    # The Linux release job compares this byte-for-byte with sha256sum.
    a.output.with_suffix('.zip.sha256').write_bytes(f'{digest}  {a.output.name}\n'.encode('ascii'))
    print(f'{a.output}: SHA256 {digest}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    prep = commands.add_parser('prepare')
    prep.add_argument('--archive', type=Path, required=True)
    prep.add_argument('--build', type=Path, required=True)
    install = commands.add_parser('stage')
    for name in ['stage', 'repo', 'prefix', 'objdump', 'mozjs', 'mozjs-notices']:
        install.add_argument('--' + name, type=Path, required=True)
    install.add_argument('--version', required=True)
    install.add_argument('--frei0r-release', type=Path, required=True)
    install.add_argument('--bindir', default='bin')
    pack = commands.add_parser('archive')
    pack.add_argument('--stage', type=Path, required=True)
    pack.add_argument('--output', type=Path, required=True)
    kit = commands.add_parser('sdk')
    for name in ['stage', 'repo', 'dll', 'implib', 'objdump', 'llvm', 'output']:
        kit.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    {'prepare': prepare, 'stage': stage, 'archive': archive, 'sdk': sdk}[args.command](args)


if __name__ == '__main__':
    main()
