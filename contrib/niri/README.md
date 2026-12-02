# StackLife optics for niri

This is an optional compositor source port, not a plugin. Stock niri displays Seekey's flat theme even with `liquid-glass=true`. The ordinary Seekey installer does not install niri.

Start with the user guide: [StackLife on niri](https://github.com/Nakanomk/Seekey/wiki/StackLife-on-niri) · [niri 上的 StackLife 光学材质](https://github.com/Nakanomk/Seekey/wiki/StackLife-on-niri.zh-CN).

## Install, update, or go back to stock

Run as your desktop user. Install the [upstream niri build dependencies](https://github.com/niri-wm/niri/wiki/Getting-Started) and [Seekey build dependencies](../../README.md) first. The helper requires Git, Bash, GNU patch/coreutils, curl (only for archive downloads), Python 3.11.4+ with `tomllib` and `tarfile` extraction filters, Rust/Cargo, GNU make, gettext, and the working distribution niri session. Allow space for a release build. It never uses sudo, changes the package database, opens input devices, starts a compositor, or restarts or reloads a service.

```sh
port=./contrib/niri/install.sh
bash "$port" status
bash "$port" install                   # add --adopt-legacy ONLY for the previous local layout
bash "$port" status
bash "$port" update                    # after a distro upgrade, or to pick up newer Seekey sources
bash "$port" stock                     # rollback to distro launch paths; also spelled "rollback"
```

Both `install` and `update` build from source. They probe **`/usr/bin/niri --version`**, never `niri` from `PATH`. Use `--stock-bin /absolute/distro/path/niri` if the package installs elsewhere. The 26.04 baseline uses the SHA-256 and full Git commit recorded in `prepare.sh` (`8ed0da44d974c32c6877d2f4630c314da0717ecb`). `--archive /path/to/niri.tar.gz` supplies the archive for an existing or explicit pin instead of downloading. Subsequent builds of the same upstream use the generation's saved archive and verify it again. Archive and Cargo caches live under `${XDG_CACHE_HOME:-$HOME/.cache}/seekey-stacklife/{archives,target}`. An explicit `CARGO_TARGET_DIR`, Cargo environment/config and rust-skia build settings are respected. Upstream's **default features** are retained (including systemd, D-Bus and screencasting on 26.04); if your distribution uses different flags, specify `--no-default-features` and/or `--features comma,separated`. These choices are recorded for subsequent updates; `--default-features --features ''` restores upstream defaults.

If rust-skia's release download is unavailable, supply a trusted, compatible native archive on the first build: `SKIA_BINARIES_URL="file:///absolute/path/to/skia-cpu.tar.gz" bash "$port" install`. The helper retains that specific file under the private release store's `skia-inputs/<SHA256>/<filename>` and verifies it on reuse. Later `update` needs neither the variable nor the original file. Supply another local file to change it, or use `SKIA_BINARIES_URL= bash "$port" update` to return to rust-skia defaults. The installer never saves remote URL credentials or the build environment.

### After the distro moves to a different release or commit

Try **`bash "$port" update`** without source arguments. The starting pin is the recorded revision and digest, or the 26.04 baseline on first install. Only when **neither `--revision` nor `--archive` was supplied** and the stock executable reports a commit that does **not** match that pin does the helper resolve a tag. This applies to both `install` and `update`. It shallow-fetches only the exact release tag (e.g. `refs/tags/v27.01` for `niri 27.01`) from [official upstream](https://github.com/niri-wm/niri), checks Git objects and requires the peeled commit to match the stock hash (at least seven hex digits). It exports that commit, calculates the archive digest and checks the manifest release; there is no `main`, `HEAD` or “latest” fallback. Supply `--upstream-git /path/to/trusted/local/niri/repository` for offline tag lookup. A downgrade from the selected version needs an explicit pin.

Without an embedded commit, first install or a change of stock version **or binary identity** requires a manual pin; only the unchanged, previously recorded distribution binary can reuse it without a hash. If the exact tag cannot be verified or the package uses a different snapshot, do not reinstall a guessed or stale pin. Identify the exact upstream commit in the installed package's trusted build recipe and obtain its matching archive and checksum:

```sh
bash "$port" update --revision "$full_upstream_commit" --sha256 "$trusted_archive_sha256" \
    --archive /path/to/verified-upstream.tar.gz
```

Without `--archive`, the helper fetches GitHub's codeload tarball for the specified commit and **still requires its independently trusted SHA-256**. Alternatively, with a trusted local niri Git repository, export the verified package commit yourself: `git -C /path/to/niri archive --format=tar --prefix=niri/ "$full_upstream_commit" | gzip -n > niri.tar.gz` (use `set -o pipefail`), then use `sha256sum niri.tar.gz` and `--archive`. Archives must be ordinary single-root `git archive`/codeload tar.gz files with a Git commit pax header, not arbitrary repacks. A checksum of an untrusted download isn't proof of origin.

Before building, the helper checks the digest, archive commit, manifest release and, when reported, the distro commit. A package reporting no commit requires you to verify its source in the recipe. This is an upstream port; distro-specific source changes are **not** automatically reproduced. The helper patches a new temporary tree with **zero fuzz**, installs the port sources, then builds `cargo build --release --locked --bin niri`. On a new revision only the code/manifest patch hunks are replayed: Cargo resolves the pinned Skia dependency starting from **that revision's own `Cargo.lock`**, not the 26.04 lockfile. The resolved lockfile is saved in the generation. Changed source context, dependency/build failures, a mismatched resulting executable or failure to validate the upstream sample config aborts activation. No runtime optical test or user config migration is implied. If the upstream change requires a new port, use `stock` until the patch is updated.

### What activation changes

- Each successful build has an independent directory under `${XDG_DATA_HOME:-$HOME/.local/share}/seekey-stacklife-releases/`, including both binaries, desktop entry, translations, licences, build information, lockfile and a copy of the build inputs. The `current` symlink is switched by rename **after validation**. Repeated updates leave older generations intact; active binaries, data files and the old legacy bundle are never moved out from under a running process.
- Four public user links select `current`: `~/.local/bin/{niri,seekey}`, `$XDG_DATA_HOME/applications/dev.seekey.desktop` and `$XDG_CONFIG_HOME/systemd/user/niri.service.d/80-seekey-stacklife.conf` (standard XDG defaults apply). The drop-in overrides only `ExecStart` and runs the selected niri with `--session`; the menu uses the selected Seekey by absolute path. Put `~/.local/bin` before `/usr/bin` on your shell PATH if you want CLI invocations to use it. No shell initialization, niri configuration, Seekey settings, autostart or device permission is edited.
- A regular file or foreign symlink at a managed path (including `~/.local/bin/seekey` from an ordinary user install) is **not** replaced. Use `status` to see conflicts and resolve them yourself before opting in. `install --adopt-legacy` recognizes only the previous `$XDG_DATA_HOME/seekey-stacklife/{bin/niri,bin/seekey,niri-session.conf,share/applications/dev.seekey.desktop}` links and matching rollback helper; it preserves the bundle without executing it.
- `stock` (alias `rollback`) removes only owned public activation links; `stock --adopt-legacy` also recognizes the old layout. It keeps the release store, its `current` selector and the generations. It does **not** roll `current` back to an earlier local build.
- Neither command changes the active compositor. To have a persistent systemd user manager reread changed drop-ins, run `systemctl --user daemon-reload` **without restarting niri**; use the changed launch path at your next normal login. An already-running Seekey also stays unchanged. `status` reports what is selected for *future launches*, not what is running.

After first install, no checkout is needed to run, rebuild, check or disable the port:

```sh
port="${XDG_DATA_HOME:-$HOME/.local/share}/seekey-stacklife-releases/current/source/contrib/niri/install.sh"
bash "$port" status
```

Use that copy for rebuilding the same Seekey/patch against a new niri, or invoke the script from an updated Seekey checkout when you want its newer sources. To reclaim disk space, remove only **old, unselected** generation directories once you know no running applications need them. Do not remove the original legacy bundle while it is still in use.

### Source preparation only

`bash contrib/niri/prepare.sh` prepares the pinned release at the new path `build/niri-stacklife-26.04` without installing anything. For offline preparation pass a new destination and the pinned archive as arguments. For another verified release pass `NEW_DEST ARCHIVE FULL_REVISION SHA256`. Build the resulting tree with `cargo build --release --locked --manifest-path NEW_DEST/Cargo.toml --bin niri`.

The rounded shadow uses the same Skia mask operation as Compose. Cargo pins `skia-safe` to 0.93.1; if its prebuilt native archive is unavailable, the [rust-skia source build](https://github.com/rust-skia/rust-skia/tree/0.93.1#building) also needs Clang, Python and Ninja.

## What is rendered

- Unmodified neutral themes use StackLife's untinted floating capsule. An explicit accent uses its tinted `ACTION` surface. Swapping colours changes the tint input, **not** the two optical light sources. Matugen supplies `surface` plus `surface_container_high` (dark) or `surface_container_lowest` (light); otherwise the neutral wash comes from StackLife's default seed `#435D92` and MaterialKolor 6.0.0, spec 2025.
- The donor is the already-composed desktop **below the `seekey` layer**, not the wallpaper, a test texture, or Seekey's own glyphs. The resting `DockLens` uses no dispersion or central depth displacement. The rim uses `EdgePeak.Dual` and the original no-sensor light direction. Seekey is click-through, so it does not synthesize touch or device motion.
- [`seekey-stacklife-v1.xml`](../../protocols/seekey-stacklife-v1.xml) carries only geometry, palette and opacity, committed with the surface. It has no events or readback request. High contrast, power saver, `--no-liquid-glass`, or absence of the compositor capability keeps GTK's ordinary surface. No portal, screen capture or background polling is needed.

The resting optical path comes from [StackLife](https://github.com/Nakanomk/StackLife)'s `StackLifeSurface.kt`, `DockLens.kt` and `GlassLight.kt`, not its Android UI. The port includes optics from Miuix and BiliPai/Kyant0 and shadow work from AndroidX, rust-skia and Skia. See the [source notices and Apache/MIT/BSD licenses](licenses/); the separately built niri retains its upstream GPL license.

For the isolated pixel test, first build Seekey with working `gtk4-layer-shell`, and make that library available at runtime. Put the **tested patched niri** on `PATH` as `niri` for the IPC commands, then run `bash contrib/niri/test-nested.sh /absolute/path/to/patched/niri` from the checkout. Use only this wrapper. It starts its own Xvfb, D-Bus session, Wayland compositor and disposable donor window in a device namespace without input nodes. It checks, among other things, that a window marked `block-out-from "screen-capture"` does not leak through the refraction **in a screenshot**; this is not a claim about what is visible on a physical display.

The optional second argument is an output directory for the three private test images. The wrapper needs `Xvfb`, `xauth`, `dbus-run-session`, `bubblewrap`, `grim`, Python with PyGObject/GTK 4, PyCairo and Pillow.
