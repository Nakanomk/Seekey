# AUR Packaging

This directory contains templates for two independent AUR packages:

- `seekey`: stable releases from immutable GitHub tags
- `seekey-git`: the latest commit from the `main` branch

The current release is [v0.3.1](https://github.com/Nakanomk/Seekey/releases/tag/v0.3.1). The upstream README and Wiki describe `main`, not a promise that the tagged `seekey` package includes those features. Neither package installs the optional niri port.

Each subdirectory becomes its own AUR Git repository. Do not push the whole
upstream Seekey repository to AUR.

## Prerequisites

1. Create an account at <https://aur.archlinux.org>.
2. Add your SSH public key under **My Account > SSH Public Key**.
3. Install the packaging tools:

   ```sh
   sudo pacman -S --needed base-devel git namcap pacman-contrib
   ```

## Publish the stable `seekey` package

For a stable release, commit and push the release code first, then create the
immutable tag (set `version` to the release you are publishing):

```sh
version=0.3.1
git tag -a "v$version" -m "Seekey $version"
git push origin main "v$version"
```

After GitHub exposes the tag archive, set `pkgver` to the version without `v`, reset `pkgrel=1`,
generate the archive checksum, build, test, and regenerate `.SRCINFO`:

```sh
cd packaging/aur/seekey
updpkgsums
makepkg --cleanbuild
namcap PKGBUILD seekey-*.pkg.tar.zst
makepkg --printsrcinfo > .SRCINFO
```

Create the AUR package repository on first push:

```sh
git clone ssh://aur@aur.archlinux.org/seekey.git /tmp/seekey-aur
cp PKGBUILD .SRCINFO seekey.install 70-seekey-input.rules /tmp/seekey-aur/
cd /tmp/seekey-aur
git add PKGBUILD .SRCINFO seekey.install 70-seekey-input.rules
git commit -m "Update seekey to $version"
git push
```

Never publish the stable PKGBUILD while its GitHub archive checksum is `SKIP`.
The checked-in stable PKGBUILD remains on the last published tag until the
new tag archive exists and `updpkgsums` can record its real SHA-256.

## Publish the rolling `seekey-git` package

The VCS source intentionally and correctly uses `SKIP`; a moving Git checkout
has no fixed archive checksum. Build once so `pkgver()` writes the current
generated version, then regenerate `.SRCINFO`:

```sh
cd packaging/aur/seekey-git
makepkg --cleanbuild
namcap PKGBUILD seekey-git-*.pkg.tar.zst
makepkg --printsrcinfo > .SRCINFO
```

Push it to a separate AUR repository:

```sh
git clone ssh://aur@aur.archlinux.org/seekey-git.git /tmp/seekey-git-aur
cp PKGBUILD .SRCINFO seekey.install 70-seekey-input.rules /tmp/seekey-git-aur/
cd /tmp/seekey-git-aur
git add PKGBUILD .SRCINFO seekey.install 70-seekey-input.rules
git commit -m "Update seekey-git packaging"
git push
```

You do not need to update the AUR repository for every upstream commit:
`seekey-git` users fetch `main` and run `pkgver()` locally. Update the AUR
package only when dependencies, build steps, install files, or packaging
metadata change.

## New stable releases

For each subsequent stable release:

1. Update `SEEKEY_VERSION` and other version metadata upstream.
2. Commit, push, and create the corresponding version tag.
3. Set the new `pkgver` and reset `pkgrel=1` in `seekey/PKGBUILD`.
4. Run `updpkgsums`, `makepkg --cleanbuild`, `namcap`, and regenerate
   `.SRCINFO`.
5. Copy all four packaging files into the existing AUR repo, commit, and push.

Increment `pkgrel` only for packaging-only changes to the same upstream
version.

## Input permissions on Arch

Both AUR packages install `70-seekey-input.rules` under
`/usr/lib/udev/rules.d`. The rule tags input event devices with `uaccess`, so
systemd-logind grants an ACL to the active local login session. It also keeps
group `input` with mode `0660` as a compatibility fallback.

Prefer the active-session ACL. Persistent `input` group membership can let **other processes** under that account read keyboards and mice outside the graphical session; it is not a routine installation step.

On current `main`, file access alone does not authorize Seekey to capture. systemd-logind or elogind must identify a local, active, unlocked session belonging to the same user, and the device must belong to its seat. The `input` group cannot override these checks. A lock must be reported to login1; Seekey cannot detect password fields. See [Installation](https://github.com/Nakanomk/Seekey/wiki/Installation) for permission options and [Configuration](https://github.com/Nakanomk/Seekey/wiki/Configuration) for display privacy.
