"""Retain raw same-show evidence in a workspace ZIP, including failed runs."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import zipfile

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--capture',action='append',default=[],metavar='LABEL=PATH')
    args=parser.parse_args()
    output=args.output.resolve();capture_root=output/'captures'
    capture_root.mkdir(parents=True,exist_ok=True)
    entries=[]
    for argument in args.capture:
        label,value=argument.split('=',1)
        if not re.fullmatch(r'[A-Za-z0-9_-]+',label):
            parser.error('capture labels must contain only letters, digits, hyphens and underscores')
        source=Path(value).resolve()
        if output==source or output.is_relative_to(source):
            parser.error('evidence output must be outside captured input paths')
        entry=dict(label=label,source=str(source),status='missing',files=[])
        if source.exists():
            destination=capture_root/label
            if source.is_dir():
                shutil.copytree(source,destination,dirs_exist_ok=True)
            else:
                destination.mkdir(exist_ok=True)
                shutil.copyfile(source,destination/source.name)
            entry['status']='staged'
            entry['files']=[dict(path=str(file.relative_to(capture_root)).replace('\\','/'),
                bytes=file.stat().st_size,sha256=hashlib.sha256(file.read_bytes()).hexdigest())
                for file in sorted(destination.rglob('*')) if file.is_file()]
        entries.append(entry)
    manifest=dict(captures=entries)
    (capture_root/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n',encoding='utf-8')
    archive=Path(shutil.make_archive(str(output/'show-evidence'),'zip',capture_root))
    with zipfile.ZipFile(archive) as zipped:
        if zipped.testzip() is not None:
            raise RuntimeError('same-show evidence ZIP failed its CRC check')
        for entry in entries:
            for file in entry['files']:
                if hashlib.sha256(zipped.read(file['path'])).hexdigest()!=file['sha256']:
                    raise RuntimeError('same-show evidence ZIP differs from staged input: '+file['path'])
    manifest['archive']=dict(path=archive.name,bytes=archive.stat().st_size,
        sha256=hashlib.sha256(archive.read_bytes()).hexdigest())
    (output/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n',encoding='utf-8')
    print(json.dumps(dict(archive=manifest['archive'],captures=[dict(label=e['label'],status=e['status'],files=len(e['files']))
        for e in entries])))

if __name__=='__main__':
    main()
