"""Retain source notices from the verified engine/plugin build inputs."""
import argparse
import hashlib
import html
import json
from pathlib import Path
import re
import shutil


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--kind', choices=['mozjs', 'frei0r'], required=True)
    p.add_argument('--source', type=Path, required=True)
    p.add_argument('--object', type=Path)
    p.add_argument('--output', type=Path, required=True)
    a = p.parse_args()
    a.output.mkdir(parents=True, exist_ok=False)
    if a.kind == 'mozjs':
        shutil.copyfile(a.source / 'LICENSE', a.output / 'LICENSE')
        licenses = a.object / 'licenses.json'
        shutil.copyfile(licenses, a.output / 'licenses.json')
        data = json.loads(licenses.read_text())
        # Preserve upstream text/HTML verbatim and show coverage from this exact
        # configuration, without a Mako build dependency in the runtime package.
        blocks = ['<!doctype html><meta charset="utf-8"><title>SpiderMonkey licenses</title>',
                  '<h1>SpiderMonkey source licenses</h1>',
                  (a.source / 'toolkit/content/licenses/mpl.html').read_text(encoding='utf-8'),
                  '<h1>Configured additional source licenses</h1>']
        for item in data['licenses']:
            blocks += ['<h2>' + html.escape(item['title']) + '</h2>',
                       item.get('notice') or '', '<p>Covered paths: ' + html.escape(', '.join(item['paths'])) + '</p>',
                       item['text'] if item['html'] else '<pre>' + html.escape(item['text']) + '</pre>']
        (a.output / 'license.html').write_text('\n'.join(blocks), encoding='utf-8')
        shutil.copytree(a.source / 'toolkit/content/licenses', a.output / 'source-license-texts')
        (a.output / 'README.txt').write_text('The root LICENSE cross-reference to toolkit/content/license.html is fulfilled by license.html here.\n'
            'licenses.json retains upstream configured coverage and exact notice texts. source-license-texts retains the source license catalog.\n', encoding='utf-8')
    else:
        shutil.copyfile(a.source / 'COPYING', a.output / 'COPYING')
        blocks = []
        for source in sorted((a.source / 'src').rglob('*')):
            if source.suffix.lower() not in ['.c', '.cc', '.cpp', '.h', '.hpp']:
                continue
            text = source.read_text(encoding='utf-8', errors='replace')
            # Retain complete source comment blocks carrying copyright/license
            # conditions, including comments beyond a leading banner.
            notices = [m[0] for m in re.finditer(r'/\*.*?\*/|(?://[^\n]*\n)+', text, re.S)
                       if re.search(r'copyright|license|licence|redistribut|permission', m[0], re.I)]
            if notices:
                blocks += ['\n=== ' + source.relative_to(a.source).as_posix() + ' ===\n', *notices]
        (a.output / 'source-notices.txt').write_text('\n'.join(blocks), encoding='utf-8')
    files = {p.relative_to(a.output).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
             for p in sorted(a.output.rglob('*')) if p.is_file()}
    (a.output / 'notice-manifest.json').write_text(json.dumps(files, indent=2) + '\n', encoding='utf-8')
    print(f'{a.kind}: retained {len(files)} notice files')


if __name__ == '__main__':
    main()
