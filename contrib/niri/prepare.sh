#!/usr/bin/env bash
# Prepare sources only. Never install a compositor or alter a running session.
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
pinned_rev=8ed0da44d974c32c6877d2f4630c314da0717ecb
pinned_sha=b065863db54ee44ea64c5019d70655b02f04a252966779f325600e7f953906d0
if [[ ${1:-} == --pin ]]; then printf '%s %s\n' "$pinned_rev" "$pinned_sha"; exit; fi
with_archive=false
if [[ ${1:-} == --with-archive ]]; then with_archive=true; shift; fi
if (( $# == 3 || $# > 4 )); then echo 'Usage: prepare.sh [--with-archive] [NEW_DEST [ARCHIVE|- [FULL_REVISION SHA256]]]' >&2; exit 2; fi
rev=${3:-$pinned_rev}
sha=${4:-$pinned_sha}
[[ $rev =~ ^[a-f0-9]{40}$ && $sha =~ ^[a-f0-9]{64}$ ]] || { echo 'Expected full lowercase revision and SHA-256' >&2; exit 2; }
if [[ $rev == "$pinned_rev" && $sha != "$pinned_sha" ]]; then echo 'Digest conflicts with the checked-in pin' >&2; exit 2; fi
dest=${1:-"$root/build/niri-stacklife-26.04"}
if [[ -e $dest || -L $dest ]]; then printf 'Choose a new directory, not %s\n' "$dest" >&2; exit 2; fi
python3 -I -S "$root/contrib/niri/trust.py" "$(dirname -- "$dest")"
stage=$(mktemp -d -- "$(dirname -- "$dest")/.niri-stacklife.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
scratch=$(realpath -- "$stage")/src; mkdir "$scratch"
python3 -I -S "$root/contrib/niri/unpack.py" "$stage" "${2:--}" "$rev" "$sha"
port=$root/contrib/niri/stacklife-material.patch
if [[ $rev == "$pinned_rev" ]]; then
    patch -d "$scratch" -p1 --batch --forward --fuzz=0 < "$port"
else
    # Keep the updated distro release's lockfile as Cargo's starting point.
    # Only the pinned release should get the old textual Cargo.lock hunks.
    awk '/^--- a\// {skip = ($0 == "--- a/Cargo.lock")} !skip' "$port" |
        patch -d "$scratch" -p1 --batch --forward --fuzz=0
    # Cargo searches *cwd* and its ancestors for executable configuration.
    # Use the verified manifest, not configuration from staging ancestors.
    (cd / && cargo metadata --manifest-path "$scratch/Cargo.toml" --format-version 1 >/dev/null)
fi
while IFS= read -r -d '' file; do
    [[ ! -e "$scratch/src/${file#./}" ]] || { echo "Overlay would overwrite upstream src/${file#./}" >&2; exit 1; }
done < <(cd -- "$root/contrib/niri/src" && find . -type f -print0)
[[ ! -e "$scratch/resources/seekey-stacklife-v1.xml" && ! -e "$scratch/stacklife-licenses" ]] || { echo 'Port resources conflict with upstream' >&2; exit 1; }
cp -R -- "$root/contrib/niri/src/." "$scratch/src/"
cp -- "$root/protocols/seekey-stacklife-v1.xml" "$scratch/resources/"
cp -R -- "$root/contrib/niri/licenses" "$scratch/stacklife-licenses"
if $with_archive; then
    mv -T -- "$stage" "$dest"
else
    mv -T -- "$scratch" "$dest"
fi
printf 'Prepared %s; no build, installation or session restart performed.\n' "$dest"
