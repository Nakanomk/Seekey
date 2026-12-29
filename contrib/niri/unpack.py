"""Verify and unpack the upstream archive inside prepare.sh's new private stage."""
import hashlib
import os
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import sys
import tarfile
import tempfile
import tomllib

# Direct execution uses isolated Python; load only the sibling path checks.
sys.path.append(str(Path(__file__).resolve().parent))
from trust import Refuse, trusted_dir, trusted_file


def extract(stream, dest, revision):
    with tarfile.open(fileobj=stream, mode='r:gz') as tar:
        if tar.pax_headers.get('comment') != revision:
            sys.exit('Archive Git commit does not match the specified revision')
        members = tar.getmembers()
        roots = set()
        for member in members:
            path = PurePosixPath(member.name)
            if (not path.parts or path.is_absolute() or '..' in path.parts
                    or not (member.isdir() or member.isfile())):
                sys.exit(f'Unsafe or unsupported archive member: {member.name}')
            roots.add(path.parts[0])
        if len(roots) != 1:
            sys.exit('Expected one upstream source directory')
        for member in members:
            parts = PurePosixPath(member.name).parts[1:]
            if parts:
                member.name = '/'.join(parts)
                tar.extract(member, dest, filter='data')
    expected = os.environ.get('SEEKEY_NIRI_STOCK_VERSION')
    if expected:
        manifest = tomllib.loads((dest/'Cargo.toml').read_text())
        version = manifest['package']['version']
        if version == {'workspace': True}:
            version = manifest['workspace']['package']['version']
        if manifest['package']['name'] != 'niri' or version != expected:
            sys.exit(f'Archive {manifest["package"]["name"]} {version} does not match stock niri {expected}')


def prepare(stage, source, revision, sha):
    cache = os.environ.get('SEEKEY_NIRI_ARCHIVE_CACHE')
    cached = Path(cache)/f'{sha}.tar.gz' if cache else None
    cache_hit = cached is not None and trusted_dir(cached.parent, owned=True) and trusted_file(cached)
    if source == '-':
        source = cached if cache_hit else None

    # A descriptor to the original would still allow an in-place writer. Copy it
    # once; hash, extract and keep only this independent, private file.
    fd = os.open(stage/'upstream.tar.gz', os.O_RDWR | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, 'w+b') as snapshot:
        if source is None:
            subprocess.run(['curl', '--fail', '--location', '--silent', '--show-error',
                            f'https://codeload.github.com/YaLTeR/niri/tar.gz/{revision}'],
                           stdout=snapshot, check=True)
        else:
            with open(source, 'rb') as original:
                shutil.copyfileobj(original, snapshot)
        snapshot.seek(0)
        if hashlib.file_digest(snapshot, 'sha256').hexdigest() != sha:
            sys.exit(f'Invalid archive SHA-256: expected {sha}')
        snapshot.seek(0)
        extract(snapshot, stage/'src', revision)

        if cached is not None and not cache_hit:
            trusted_dir(cached.parent, create=True, owned=True)
            # Publish a separate inode: the cache must never alias the build input.
            with tempfile.NamedTemporaryFile(dir=cached.parent, prefix='.archive.') as tmp:
                snapshot.seek(0)
                shutil.copyfileobj(snapshot, tmp)
                tmp.flush()
                try:
                    os.link(tmp.name, cached, follow_symlinks=False)
                except FileExistsError:
                    pass  # A concurrent publisher won; all readers recheck the digest.


if __name__ == '__main__':
    try:
        prepare(Path(sys.argv[1]), *sys.argv[2:])
    except Refuse as exc:
        sys.exit(f'seekey-stacklife: {exc}')
