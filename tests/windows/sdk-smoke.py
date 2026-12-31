"""Build an MSVC consumer against only the extracted SDK, then run with system PATH."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import zipfile


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def extract(package, expected, scratch):
    delivery = json.loads((package / 'delivery.json').read_text())
    name = f"freej-{delivery['version']}-windows-x86_64-sdk.zip"
    archive = package / name
    if (delivery['sdk'] != name or delivery['sdk_sha256'] != expected or sha(archive) != expected or
            (package / (name + '.sha256')).read_bytes() != f'{expected}  {name}\n'.encode('ascii')):
        raise ValueError('SDK ZIP differs from the producer digest')
    scratch.mkdir(parents=True, exist_ok=False)
    with zipfile.ZipFile(archive) as bundle:
        bundle.extractall(scratch)
    root = scratch / archive.stem
    manifest = json.loads((root / 'manifest.json').read_text())
    actual = {p.relative_to(root).as_posix(): sha(p) for p in root.rglob('*') if p.is_file()}
    del actual['manifest.json']
    if actual != manifest['files'] or actual['bin/freej.dll'] != delivery['dll_sha256']:
        raise ValueError('SDK contents differ from the tested build')
    for path in ['COPYING', 'AUTHORS', 'licenses/mozjs', 'provenance/runtime.json',
                 'licenses/frei0r-release/LICENSE.txt', 'windows.md',
                 'include/freej.h', 'lib/libfreej.dll.a', 'lib/freej.lib', 'README.md', 'show.js', 'live.yaml', 'example.c']:
        if not (root / path).exists():
            raise ValueError('Missing SDK file: ' + path)
    return root


def smoke(root):
    finder = Path(os.environ['ProgramFiles(x86)']) / 'Microsoft Visual Studio/Installer/vswhere.exe'
    install = subprocess.check_output([finder, '-latest', '-products', '*', '-requires',
                                       'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
                                       '-property', 'installationPath'], text=True).strip()
    setup = Path(install) / 'VC/Auxiliary/Build/vcvars64.bat'
    shutil.copyfile(Path(__file__).with_name('embed.c'), root / 'test.c')
    subprocess.run(['cmd.exe', '/d', '/c', 'call', str(setup), '&&', 'cl', '/nologo', '/Iinclude',
                    'example.c', 'lib/freej.lib', '/Fe:bin/example.exe', '&&', 'cl', '/nologo', '/Iinclude',
                    'test.c', 'lib/freej.lib', '/Fe:bin/test.exe'], cwd=root, check=True, timeout=120)
    system = Path(os.environ['SystemRoot'])
    env = dict(os.environ, PATH=f"{system / 'System32'};{system}", FREI0R_PATH='',
               SDL_VIDEO_DRIVER='dummy', SDL_AUDIO_DRIVER='dummy')
    subprocess.run([root / 'bin/test.exe'], cwd=root, env=env, check=True, timeout=60)
    subprocess.run([root / 'bin/example.exe', 'sample.mkv'], cwd=root, env=env, check=True, timeout=60)
    if not (root / 'sample.mkv').stat().st_size:
        raise ValueError('Empty sample output')
    subprocess.run([root / 'bin/example.exe', '--allow-scripts', 'live.yaml', 'timeline.mkv'],
                   cwd=root, env=env, check=True, timeout=60)
    if not (root / 'timeline.mkv').stat().st_size:
        raise ValueError('Empty timeline output')
    # Resolve media from the working directory and plugins beside the EXE.
    scene = root / 'second show'
    scene.mkdir()
    (scene / 'show.js').write_text('const movie = new MovieLayer("../sample.mkv");\n'
                                   'movie.add_filter(new Filter("dll:brightness"));\n'
                                   'add_layer(movie); movie.start(); run(4);\n')
    subprocess.run([root / 'bin/example.exe', 'filtered.mkv'], cwd=scene, env=env, check=True, timeout=60)
    if not (scene / 'filtered.mkv').stat().st_size:
        raise ValueError('Empty filtered output')
    print('PASS extracted SDK with MSVC and system PATH')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--package', required=True, type=Path)
    parser.add_argument('--scratch', required=True, type=Path)
    parser.add_argument('--sha256', required=True)
    args = parser.parse_args()
    smoke(extract(args.package, args.sha256, args.scratch.resolve()))
