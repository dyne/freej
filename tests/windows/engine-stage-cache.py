"""Record and verify the complete Windows dependency stages before reuse."""
import argparse
import hashlib
import json
from pathlib import Path


def manifest(work, key):
    stages = {}
    for name in ('mozjs', 'frei0r'):
        stage = work / name
        if not stage.is_dir() or stage.is_symlink() or stage.is_junction():
            raise ValueError(f'Expected a regular stage directory: {stage}')
        files = {}
        for path in sorted(stage.rglob('*')):
            if path.is_symlink() or path.is_junction():
                raise ValueError(f'Unexpected link in the engine stage: {path}')
            if path.is_file():
                with path.open('rb') as handle:
                    files[path.relative_to(stage).as_posix()] = hashlib.file_digest(handle, 'sha256').hexdigest()
        if not files:
            raise ValueError(f'Empty engine stage: {stage}')
        stages[name] = files
    return dict(key=key, stages=stages)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=['record', 'verify'])
    parser.add_argument('--work', type=Path, required=True)
    parser.add_argument('--key', required=True)
    args = parser.parse_args()
    receipt = args.work / 'engine-stage-manifest.json'
    expected = manifest(args.work, args.key)
    if args.mode == 'record':
        receipt.write_text(json.dumps(expected, indent=2) + '\n', encoding='utf-8')
    elif json.loads(receipt.read_text(encoding='utf-8')) != expected:
        raise ValueError('Windows engine cache key or staged files differ from the manifest')
    print(f'Windows engine stage manifest {args.mode}: {args.key}')


if __name__ == '__main__':
    main()
