# AUR Packaging

This directory contains templates for two independent AUR packages:

- `seekey`: stable releases from immutable GitHub tags
- `seekey-git`: the latest commit from the `main` branch

The upstream stable release is [v0.3.3](https://github.com/Nakanomk/Seekey/releases/tag/v0.3.3). Check the version in the AUR before installing: package publication is separate from the GitHub release. Neither package installs the optional niri port.

Each subdirectory becomes its own AUR Git repository. Do not push the whole
upstream Seekey repository to AUR.

## Prerequisites

1. Create an account at <https://aur.archlinux.org>.
2. Add your SSH public key under **My Account > SSH Public Key**.
3. Use an unprivileged packaging environment with `base-devel`, `git`, `namcap`, `pacman-contrib` and the package dependencies available.

## Publish the stable `seekey` package

For a new upstream tag, set `pkgver` to that release and reset `pkgrel=1`
once the archive and its SHA-256 are available. For packaging-only changes
to an existing release, keep the tag and checksum and increment `pkgrel`.
Build in a clean staging directory containing only `PKGBUILD`, `.SRCINFO`
and `seekey.install` copied from `packaging/aur/seekey`:

```sh
makepkg --verifysource
makepkg --cleanbuild
namcap PKGBUILD seekey-*.pkg.tar.zst
makepkg --printsrcinfo > .SRCINFO
```

For publication, copy only these three files and remove the retired **tracked
packaging input** from the AUR clone (not a file on the installed system):

```sh
git clone ssh://aur@aur.archlinux.org/seekey.git /tmp/seekey-aur
cp PKGBUILD .SRCINFO seekey.install /tmp/seekey-aur/
cd /tmp/seekey-aur
git rm --ignore-unmatch -- 70-seekey-input.rules
git add PKGBUILD .SRCINFO seekey.install
git commit -m "Stop granting raw input access in seekey packaging"
git push
```

Never publish the stable PKGBUILD while its GitHub archive checksum is `SKIP`.
The checked-in stable PKGBUILD remains on the last published tag until the
new tag archive exists and `updpkgsums` can record its real SHA-256.

## Publish the rolling `seekey-git` package

The VCS source intentionally and correctly uses `SKIP`; a moving Git checkout
has no fixed archive checksum. In a separate clean staging directory containing
only `PKGBUILD`, `.SRCINFO` and `seekey.install` from `packaging/aur/seekey-git`,
build once so `pkgver()` writes the current generated version, then regenerate
`.SRCINFO`:

```sh
makepkg --cleanbuild
namcap PKGBUILD seekey-git-*.pkg.tar.zst
makepkg --printsrcinfo > .SRCINFO
```

Push it to a separate AUR repository:

```sh
git clone ssh://aur@aur.archlinux.org/seekey-git.git /tmp/seekey-git-aur
cp PKGBUILD .SRCINFO seekey.install /tmp/seekey-git-aur/
cd /tmp/seekey-git-aur
git rm --ignore-unmatch -- 70-seekey-input.rules
git add PKGBUILD .SRCINFO seekey.install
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
5. Copy `PKGBUILD`, `.SRCINFO` and `seekey.install` into the existing AUR repo, review, commit, and push.

Increment `pkgrel` only for packaging-only changes to the same upstream
version.

## Input permissions on Arch

Neither package installs a udev rule, changes device ACLs, or adds users to
groups. Live input needs **both** independently authorized read access to
input event devices and a local, active, unlocked login1 session belonging to
the same user on the device's seat. A lock must be reported to login1.
These checks constrain Seekey, not other processes running as that user.
If the OS has not granted access, installation does not enable live input;
the settings editor and its synthetic preview do not need raw devices.

### Upgrading from the old rule

- Pacman automatically removes the old package-owned
  `/usr/lib/udev/rules.d/70-seekey-input.rules` when upgrading to a package
  without it. Upgrading the package does not retroactively change what an
  installer from a v0.3.2 or earlier source archive does.
- Pacman does not remove local rules. If a source installer was also used,
  review `/etc/udev/rules.d/70-seekey-input.rules` and the older
  `/etc/udev/rules.d/99-seekey.rules`. Remove a local rule only after
  confirming it is the unmodified obsolete Seekey rule; a filename alone
  does not establish ownership. Leave administrator policy in place.
- Removing a rule prevents future grants **by that rule**. It need not clear
  ACLs on existing device nodes; even removing an ACL does not revoke input
  handles already open in other processes. A udev reload or restarting Seekey
  does not close those handles. After obsolete rules are gone, reboot to close
  them and recreate the devices using current policy. Independent OS rules,
  group memberships and other administrator grants still apply.

See [Installation](https://github.com/Nakanomk/Seekey/wiki/Installation) and
[Configuration](https://github.com/Nakanomk/Seekey/wiki/Configuration) for
session checks and display privacy.
