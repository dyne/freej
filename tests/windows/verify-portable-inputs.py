"""Verify producer outputs independently of the Actions outer archive digest."""
import argparse
import hashlib
import json
from pathlib import Path
import re


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify(package, fixtures, archive, digest, fixture_digest, expected_source_sha=None):
    assert re.fullmatch(r'[a-f0-9]{64}', digest) and re.fullmatch(r'[a-f0-9]{64}', fixture_digest), 'Missing producer digests'
    assert Path(archive).name == archive and '/' not in archive and '\\' not in archive, 'Expected a single archive filename'
    assert sha(package / archive) == digest, 'Downloaded ZIP differs from producer job output'
    assert (package / (archive + '.sha256')).read_text().split() == [digest, archive], 'ZIP checksum sidecar differs'
    delivery = json.loads((package / 'delivery.json').read_text())
    assert delivery['archive'] == archive and delivery['archive_sha256'] == digest
    if expected_source_sha is not None:
        assert delivery['source_sha'] == expected_source_sha, 'Package source revision differs from consumer checkout'
    assert delivery['fixture_manifest_sha256'] == fixture_digest
    assert sha(fixtures / 'fixture-delivery.json') == fixture_digest, 'Fixture manifest differs from producer job output'
    manifest = json.loads((fixtures / 'fixture-delivery.json').read_text())
    actual = {}
    for path in fixtures.rglob('*'):
        if path.is_file() and path != fixtures / 'fixture-delivery.json':
            assert not path.is_symlink()
            actual[path.relative_to(fixtures).as_posix()] = sha(path)
    assert manifest['files'] == actual, 'Separate fixture files differ from producer manifest'
    return dict(archive=archive, archive_sha256=digest, fixture_manifest_sha256=fixture_digest,
                fixture_files=len(actual), source_sha=delivery['source_sha'])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--package', type=Path, required=True)
    parser.add_argument('--fixtures', type=Path, required=True)
    parser.add_argument('--archive', required=True)
    parser.add_argument('--sha256', required=True)
    parser.add_argument('--fixture-sha256', required=True)
    parser.add_argument('--expected-source-sha', help='Current consumer checkout revision')
    args = parser.parse_args()
    print(json.dumps(verify(args.package, args.fixtures, args.archive, args.sha256, args.fixture_sha256, args.expected_source_sha)))


if __name__ == '__main__':
    main()
