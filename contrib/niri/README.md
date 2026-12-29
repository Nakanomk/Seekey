# StackLife optics for niri

Want to see a window bend through the edge of a Seekey bubble? This port brings
[StackLife](https://github.com/Nakanomk/StackLife)'s resting glass effect to niri.
It's a **source patch**, not a plugin: the compositor draws the glass, while
Seekey draws the key labels. Stock niri keeps flat bubbles, even with `liquid-glass=true`.

> Just want bubbles or Bongo Cat? Use the [ordinary Seekey installer](../../README.md).
> You don't need this patch, and installing Seekey doesn't install niri.

## Install, update, or go back to stock

Start from a working distribution niri session and a Seekey source checkout.
You'll need the [niri build dependencies](https://github.com/niri-wm/niri/wiki/Getting-Started),
the [Seekey build dependencies](https://github.com/Nakanomk/Seekey/wiki/Build-from-Source)
and space for a release build. Run the helper **as your desktop user** from
the root of the Seekey checkout. Check the proposed launch paths first:

```sh
port=./contrib/niri/install.sh
bash "$port" status
```

If `status` reports a conflict (for example an existing `~/.local/bin/seekey`),
the helper won't replace it. See [what activation changes](#what-activation-changes).
Once the paths are clear, build and select the port:

```sh
bash "$port" install
bash "$port" status
```

**Nothing is restarted.** `status` describes future launches, not the current
compositor. If you use a persistent systemd user manager, run
`systemctl --user daemon-reload` to reread its drop-in; use the new selection
at your next normal login. There's no need to restart niri now.

| Later, if you want to… | Run |
|---|---|
| Rebuild after a distro update or from a newer Seekey checkout | `bash "$port" update` |
| Use distro launch paths again | `bash "$port" stock` (`rollback` is another spelling). Keeps `current` and all generations; it does **not** select an older build. |

The helper never uses sudo, changes the package database, opens an input device
or starts a compositor. It needs Git, Bash, GNU patch/coreutils, curl (archive
downloads only), Python 3.11.4+ with `tomllib` and `tarfile` extraction filters,
Rust/Cargo, GNU make and gettext.

**Guide:** [StackLife on niri](https://github.com/Nakanomk/Seekey/wiki/StackLife-on-niri) ·
[niri 上的 StackLife 光学材质](https://github.com/Nakanomk/Seekey/wiki/StackLife-on-niri.zh-CN)

**Reference:** [Build inputs](#build-inputs) · [Distro upgrades](#after-the-distro-moves-to-a-different-release-or-commit) ·
[Launch paths](#what-activation-changes) · [Source preparation](#source-preparation-only) ·
[Rendering and budgets](#what-is-rendered) · [Isolated pixel test](#isolated-pixel-test)

---

## Build inputs

- **Distro identity:** `install` and `update` both build from source. They probe
  `/usr/bin/niri --version`, never `niri` from `PATH`. To use another distro
  binary, pass `--stock-bin /absolute/distro/path/niri`.
- **Source archive:** the 26.04 baseline uses the SHA-256 and commit in
  [`prepare.sh`](prepare.sh) (`8ed0da44d974c32c6877d2f4630c314da0717ecb`).
  Use `--archive /path/to/niri.tar.gz` instead of downloading. On the same
  upstream revision the helper verifies the saved generation archive again.
- **Cargo features:** upstream defaults are retained. Use `--no-default-features`
  or `--features comma,separated` to match different distro flags. Updates retain
  those choices; `--default-features --features ''` restores upstream defaults.

### Build caches and local Skia archives

Use a user-owned release store and cache with no group/other writers or symlink
components. The installer refuses unsafe paths rather than changing permissions.
Archives and Cargo artifacts are cached under
`${XDG_CACHE_HOME:-$HOME/.cache}/seekey-stacklife/{archives,target}`.
An absolute `CARGO_TARGET_DIR` can select another protected cache; builds reuse
only its owner-only `seekey-private-v1` subdirectory, not existing general-purpose
artifacts. Staging directories and their ancestors cannot supply Cargo configuration.
Your Cargo home, toolchain and rust-skia settings remain available.

If rust-skia's release download is unavailable, provide a **trusted, compatible**
local native archive:

```sh
SKIA_BINARIES_URL="file:///absolute/path/to/skia-cpu.tar.gz" bash "$port" install
```

The helper retains it under `skia-inputs/<SHA256>/<filename>` in the release
store, rejecting unsafe or symlinked cache paths. Each build uses a private,
SHA-256-checked snapshot, not the cache file itself. Later updates need neither
the variable nor the original file. Supply another local file to change it,
or use `SKIA_BINARIES_URL= bash "$port" update` to return to rust-skia defaults.
The installer does not save remote URL credentials or the build environment.

### After the distro moves to a different release or commit

Try `bash "$port" update` first. `install` and `update` use the same rules:

1. Start with the recorded revision and digest, or the 26.04 baseline on first
   install. A downgrade from the selected version requires an explicit pin.
2. Look up a tag **only if** neither `--revision` nor `--archive` was supplied
   **and** the distro binary reports a commit that doesn't match that pin.
   Shallow-fetch just the exact release tag from [official upstream](https://github.com/niri-wm/niri)
   (e.g. `refs/tags/v27.01` for `niri 27.01`). Check Git objects, match the
   peeled commit against the stock hash (at least seven hex digits), then export
   that commit, calculate the archive digest and check the manifest release.
   `--upstream-git /path/to/trusted/local/niri/repository` allows offline tag
   lookup. There is no `main`, `HEAD` or “latest” fallback.
3. If the distro binary reports **no commit**, a first install or a change of
   stock version **or binary identity** requires a manual pin. Only the unchanged,
   previously recorded binary can reuse the pin without reporting a hash.

If the exact tag can't be verified or your package uses a different snapshot,
don't guess a pin. Look up the full upstream commit in the installed package's
trusted build recipe and obtain the matching archive and checksum:

```sh
bash "$port" update --revision "$full_upstream_commit" --sha256 "$trusted_archive_sha256" \
    --archive /path/to/verified-upstream.tar.gz
```

Without `--archive`, the helper fetches GitHub's codeload tarball for that commit;
you **still need its independently trusted SHA-256**. Alternatively, export the
verified package commit from a trusted local niri Git repository:

```sh
set -o pipefail
git -C /path/to/niri archive --format=tar --prefix=niri/ "$full_upstream_commit" | gzip -n > niri.tar.gz
```

Only after a successful export, take `sha256sum niri.tar.gz` and use `--archive`
with that file. Archives must be single-root `git archive`/codeload tar.gz files
with a Git commit pax header, not repacks. Hashing an untrusted download doesn't
establish its origin.

### What gets verified before activation?

- **Input bytes.** The helper copies the archive (including a cache hit) into
  private staging, checks its digest, commit and manifest release against the pin
  and the reported distro identity, then unpacks and retains those same bytes.
  Installer and extractor run isolated Python without user sites or `PYTHONPATH`.
  For these protections on an existing install, update from a current Seekey
  checkout rather than an older generation's saved helper.
- **Build.** The patch applies in a new temporary tree with **zero fuzz** before
  `cargo build --release --locked --bin niri`. On a new revision only the code
  and manifest patch hunks are replayed: Cargo resolves the pinned Skia dependency
  from **that revision's own `Cargo.lock`**, not the 26.04 lockfile. The build
  stores the resolved lockfile with the generation. Distro-specific source
  changes are **not** automatically reproduced.
- **Result.** A changed patch context, dependency or build failure, mismatched
  executable or invalid upstream sample config aborts activation. These checks
  don't run an optical test or migrate your config. If the patch no longer
  fits upstream, use `stock` until the port is updated.

## What activation changes

Each successful build gets its own directory under
`${XDG_DATA_HOME:-$HOME/.local/share}/seekey-stacklife-releases/`. It contains
both binaries, the desktop entry, translations, licenses, build information,
lockfile and build inputs. The `current` symlink switches by rename **only after
validation**. Older generations, active files and the old legacy bundle stay put.

| User launch path | What it selects |
|---|---|
| `~/.local/bin/{niri,seekey}` | Binaries in `current`. Put `~/.local/bin` before `/usr/bin` if you want your shell to use them. |
| `$XDG_DATA_HOME/applications/dev.seekey.desktop` | The selected Seekey, by absolute path. |
| `$XDG_CONFIG_HOME/systemd/user/niri.service.d/80-seekey-stacklife.conf` | Overrides only `ExecStart`, running the selected niri with `--session`. |

Standard XDG defaults apply. The helper doesn't edit shell initialization, niri
configuration, Seekey settings, autostart or device permissions.

**Conflicts and old layouts.** Regular files and foreign symlinks at these paths
are not replaced, including `~/.local/bin/seekey` from an ordinary user install.
Use `status` to identify conflicts and resolve them yourself before opting in.
Only use `install --adopt-legacy` for the previous
`$XDG_DATA_HOME/seekey-stacklife/{bin/niri,bin/seekey,niri-session.conf,share/applications/dev.seekey.desktop}`
links and matching rollback helper. The installer recognizes them but doesn't run
the helper or remove the old bundle.

**Going back.** `stock` only removes owned public links. `stock --adopt-legacy`
also recognizes the old layout. Both leave the store and its `current` selection
intact; neither touches a running niri or Seekey.

After first install, no checkout is needed to run, rebuild, check or disable the port:

```sh
port="${XDG_DATA_HOME:-$HOME/.local/share}/seekey-stacklife-releases/current/source/contrib/niri/install.sh"
bash "$port" status
```

Use that copy for rebuilding the same Seekey/patch against a new niri, or invoke the script from an updated Seekey checkout when you want its newer sources. To reclaim disk space, remove only **old, unselected** generation directories once you know no running applications need them. Do not remove the original legacy bundle while it is still in use.

### Source preparation only

`bash contrib/niri/prepare.sh` prepares the pinned release at the new path `build/niri-stacklife-26.04` without installing anything. For offline preparation pass a new destination and the pinned archive as arguments. For another verified release pass `NEW_DEST ARCHIVE FULL_REVISION SHA256`. Build the resulting tree with `cargo build --release --locked --manifest-path NEW_DEST/Cargo.toml --bin niri`.

Use a destination parent you control. `--with-archive` publishes one directory containing the patched `src/` and the verified `upstream.tar.gz`; without it the destination is the source tree as before.

The rounded shadow uses the same Skia mask operation as Compose. Cargo pins `skia-safe` to 0.93.1; if its prebuilt native archive is unavailable, the [rust-skia source build](https://github.com/rust-skia/rust-skia/tree/0.93.1#building) also needs Clang, Python and Ninja.

## What is rendered

- Unmodified neutral themes use StackLife's untinted floating capsule. An explicit accent uses its tinted `ACTION` surface. Swapping colours changes the tint input, **not** the two optical light sources. Matugen supplies `surface` plus `surface_container_high` (dark) or `surface_container_lowest` (light); otherwise the neutral wash comes from StackLife's default seed `#435D92` and MaterialKolor 6.0.0, spec 2025.
- The donor is the already-composed desktop **below the `seekey` layer**, not the wallpaper, a test texture, or Seekey's own glyphs. The resting `DockLens` uses no dispersion or central depth displacement. The rim uses `EdgePeak.Dual` and the original no-sensor light direction. Seekey is click-through, so it does not synthesize touch or device motion.
- [`seekey-stacklife-v1.xml`](../../protocols/seekey-stacklife-v1.xml) carries only geometry, palette and opacity, committed with the surface. It has no events or readback request. High contrast, power saver, `--no-liquid-glass`, or absence of the compositor capability keeps GTK's ordinary surface. No portal, screen capture or background polling is needed.
- Optical work is shared across surfaces: each Wayland client can reserve 16 MiB and each render-target class (display, screencast, other capture) 48 MiB. Reservations cover donor, Gaussian scratch and shadow masks; the renderer also limits new pixel work over 16 ms. Over-budget captures or masks use flat fill. These are accounting limits, not measurements of driver memory. No donor pixels are shared across capture targets.

The resting optical path comes from [StackLife](https://github.com/Nakanomk/StackLife)'s `StackLifeSurface.kt`, `DockLens.kt` and `GlassLight.kt`, not its Android UI. The port includes optics from Miuix and BiliPai/Kyant0 and shadow work from AndroidX, rust-skia and Skia. See the [source notices and Apache/MIT/BSD licenses](licenses/); the separately built niri retains its upstream GPL license.

## Isolated pixel test

Build Seekey with working `gtk4-layer-shell` and make the library available at
runtime. The wrapper uses the same binary for the compositor and its IPC
commands, regardless of `PATH`. From the checkout, run:

```sh
bash contrib/niri/test-nested.sh /absolute/path/to/patched/niri
```

It starts a private Xvfb, D-Bus session, Wayland compositor and disposable donor
window in a device namespace without input nodes. Among other checks, it verifies
that a window marked `block-out-from "screen-capture"` doesn't leak through
refraction **in a screenshot**. That says nothing about what a physical display
shows.

Pass an output directory as the optional second argument to save the three
private test images. The wrapper needs `Xvfb`, `xauth`, `dbus-run-session`,
`bubblewrap`, `grim`, Python with PyGObject/GTK 4, PyCairo and Pillow.
