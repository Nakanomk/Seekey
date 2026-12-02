#!/usr/bin/env bash
# Prepare sources only. Never install a compositor or alter a running session.
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
pinned_rev=8ed0da44d974c32c6877d2f4630c314da0717ecb
pinned_sha=b065863db54ee44ea64c5019d70655b02f04a252966779f325600e7f953906d0
if [[ ${1:-} == --pin ]]; then printf '%s %s\n' "$pinned_rev" "$pinned_sha"; exit; fi
if (( $# == 3 || $# > 4 )); then echo 'Usage: prepare.sh [NEW_DEST [ARCHIVE|- [FULL_REVISION SHA256]]]' >&2; exit 2; fi
rev=${3:-$pinned_rev}
sha=${4:-$pinned_sha}
[[ $rev =~ ^[a-f0-9]{40}$ && $sha =~ ^[a-f0-9]{64}$ ]] || { echo 'Expected full lowercase revision and SHA-256' >&2; exit 2; }
if [[ $rev == "$pinned_rev" && $sha != "$pinned_sha" ]]; then echo 'Digest conflicts with the checked-in pin' >&2; exit 2; fi
dest=${1:-"$root/build/niri-stacklife-26.04"}
if [[ -e $dest || -L $dest ]]; then printf 'Choose a new directory, not %s\n' "$dest" >&2; exit 2; fi
mkdir -p -- "$(dirname -- "$dest")"
stage=$(mktemp -d -- "$(dirname -- "$dest")/.niri-stacklife.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
scratch=$stage/src; mkdir "$scratch"
archive=${2:--}
cache=${SEEKEY_NIRI_ARCHIVE_CACHE:-}
if [[ $archive == - && -n $cache && -f $cache/$sha.tar.gz ]]; then archive=$cache/$sha.tar.gz; fi
if [[ $archive == - ]]; then
    archive=$stage/download.tar.gz
    curl --fail --location --silent --show-error "https://codeload.github.com/YaLTeR/niri/tar.gz/$rev" -o "$archive"
fi
if [[ $(sha256sum < "$archive") != "$sha  -" ]]; then echo "Invalid archive SHA-256: $archive" >&2; exit 1; fi
# Both codeload and git archive record the actual Git commit in a pax header.
# Require one enclosing directory; never extract special files or links.
python3 - "$archive" "$scratch" "$rev" <<'PY'
import os, pathlib, sys, tarfile, tomllib
archive, dest, rev = sys.argv[1:]
with tarfile.open(archive, 'r:gz') as t:
    members = t.getmembers()
    if t.pax_headers.get('comment') != rev:
        sys.exit('Archive Git commit does not match the specified revision')
    roots = set()
    for m in members:
        p = pathlib.PurePosixPath(m.name)
        if not p.parts or p.is_absolute() or '..' in p.parts or not (m.isdir() or m.isfile()):
            sys.exit('Unsafe or unsupported archive member: ' + m.name)
        roots.add(p.parts[0])
    if len(roots) != 1:
        sys.exit('Expected one upstream source directory')
    for m in members:
        parts = pathlib.PurePosixPath(m.name).parts[1:]
        if parts:
            m.name = '/'.join(parts)
            t.extract(m, dest, filter='data')
expected = os.environ.get('SEEKEY_NIRI_STOCK_VERSION')
if expected:
    manifest = tomllib.loads((pathlib.Path(dest) / 'Cargo.toml').read_text())
    version = manifest['package']['version']
    if version == {'workspace': True}:
        version = manifest['workspace']['package']['version']
    if manifest['package']['name'] != 'niri' or version != expected:
        sys.exit(f'Archive {manifest["package"]["name"]} {version} does not match stock niri {expected}')
PY
if [[ -n $cache && ! -e $cache/$sha.tar.gz ]]; then
    mkdir -p -- "$cache"
    saved=$(mktemp -- "$cache/.archive.XXXXXXXX")
    trap 'rm -rf -- "$stage"; rm -f -- "$saved"' EXIT
    cp -- "$archive" "$saved"
    ln -T -- "$saved" "$cache/$sha.tar.gz" || [[ -f $cache/$sha.tar.gz ]]
fi
port=$root/contrib/niri/stacklife-material.patch
if [[ $rev == "$pinned_rev" ]]; then
    patch -d "$scratch" -p1 --batch --forward --fuzz=0 < "$port"
else
    # Keep the updated distro release's lockfile as Cargo's starting point.
    # Only the pinned release should get the old textual Cargo.lock hunks.
    awk '/^--- a\// {skip = ($0 == "--- a/Cargo.lock")} !skip' "$port" |
        patch -d "$scratch" -p1 --batch --forward --fuzz=0
    (cd -- "$scratch" && cargo metadata --format-version 1 >/dev/null)
fi
while IFS= read -r -d '' file; do
    [[ ! -e "$scratch/src/${file#./}" ]] || { echo "Overlay would overwrite upstream src/${file#./}" >&2; exit 1; }
done < <(cd -- "$root/contrib/niri/src" && find . -type f -print0)
[[ ! -e "$scratch/resources/seekey-stacklife-v1.xml" && ! -e "$scratch/stacklife-licenses" ]] || { echo 'Port resources conflict with upstream' >&2; exit 1; }
cp -R -- "$root/contrib/niri/src/." "$scratch/src/"
cp -- "$root/protocols/seekey-stacklife-v1.xml" "$scratch/resources/"
cp -R -- "$root/contrib/niri/licenses" "$scratch/stacklife-licenses"
mv -T -- "$scratch" "$dest"
printf 'Prepared %s; no build, installation or session restart performed.\n' "$dest"
