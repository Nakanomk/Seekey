<div align="center">

# ⌨️ Seekey

**A tiny Wayland keyboard visualizer.**

Shows your last keystrokes as floating bubbles or an animated Bongo Cat
anchored to the bottom of the screen — see keyboard activity at a glance
without breaking your flow.

![image-20260627131530605](https://img.nkns.cc/2026/06/0de85ce2c0f23714d6743a3e4696fbca.png)

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
![Language: C](https://img.shields.io/badge/Language-C-00599C.svg)
![Platform: Linux](https://img.shields.io/badge/Platform-Linux%20%2F%20Wayland-FCC624.svg)
![GTK4](https://img.shields.io/badge/GTK-4-7FE7FE.svg)
![Version](https://img.shields.io/badge/version-0.3.1-44cc11.svg)
<!-- ALL-CONTRIBUTORS-BADGE:START - Do not remove or modify this section -->
[![All Contributors](https://img.shields.io/badge/all_contributors-3-orange.svg?style=flat-square)](#contributors-)
<!-- ALL-CONTRIBUTORS-BADGE:END -->

**[English](README.md)** · **[简体中文](README.zh-CN.md)** · **[📖 Wiki](https://github.com/Nakanomk/Seekey/wiki)**

</div>

---

## What Seekey shows

Seekey puts recent shortcuts on screen without taking keyboard focus. Use it for a screencast or a live tutorial: show key bubbles, optionally include clicks and scrolling, or let a Bongo Cat play the keyboard instead.

**Version scope:** this README and the Wiki describe `main`. The latest tagged release is [v0.3.1](https://github.com/Nakanomk/Seekey/releases/tag/v0.3.1); installing the stable package does not give you every feature below.

## Install or build

**Ordinary installation.** On Arch, choose `seekey` (tagged release) or `seekey-git` (builds `main`) from the AUR. From a cloned Seekey checkout, the installer is another option:

```sh
./install.sh
```

The default puts the program in `~/.local/bin`; installing missing dependencies or a system udev rule can still require sudo. It does **not** install or replace niri. The desktop entry uses `--xdg` and offers a choice of settings or overlay on first launch.

**Build without installing.** Install the [build dependencies](https://github.com/Nakanomk/Seekey/wiki/Build-from-Source), then run in the checkout:

```sh
make
./seekey --config seekey.ini.example --validate-config
./seekey --xdg --config-gui
```

Use `--config-tui` for a terminal editor. `--config PATH` takes precedence over `--xdg`; without either, Seekey reads `./seekey.ini` if present, otherwise its built-in defaults. Use `seekey --xdg` for an installed overlay that shares the desktop menu's config.

## On current main

- **Bubbles or cat.** `--show-mouse` adds mouse buttons, touchpad taps and scrolling to bubbles, not pointer motion. `--visual-mode bongocat` shows held keys on a fixed 105-position US keyboard. See [Configuration](https://github.com/Nakanomk/Seekey/wiki/Configuration) for grouping, paw selection and the limits of the built-in key map.
- **Capsules.** `swap-accent-edge` exchanges each bubble’s fill and edge, including its glass tint. Normal and placeholder text keep their theme color when readable; otherwise Seekey picks light or dark text for the new fill. Set `foreground` or `placeholder-foreground` to pin either text color. Flat and optical bubbles share the default `key-radius=auto` silhouette; a numeric radius (0–80) changes only flat corners.
- **Optional StackLife material.** Only patched niri can refract the already-composed scene behind a layer-shell bubble. Seekey sends geometry, colors and opacity, never key labels; it receives no pixels. [StackLife on niri](https://github.com/Nakanomk/Seekey/wiki/StackLife-on-niri) covers installation, updates and the return to stock.
- **Colors and action icons.** Matugen's native JSON works without a template. A dynamic theme or `@matugen:` reference follows valid palette replacements in place; a failed reload keeps the previous colors. Fn shortcuts use the action Linux reports (e.g. brightness), not a guess based on an F-key number.
- **Editors.** The graphical menu uses fuzzel ≥ 1.11 or a built-in GTK backend. Unsaved appearance changes go to a synthetic preview that reads no devices. If a real overlay is already visible, it stays visible instead; general appearance edits take effect on restart.

## Privacy and desktop support

Device permissions are necessary, **not authorization to capture**. Seekey also requires login1 (systemd-logind or elogind) to identify an active, unlocked, local session belonging to the same user, and checks the device seat. Losing authorization closes the readers and clears queued input, visible content and held cat keys. Prefer active-session `uaccess`; persistent `input` group access exposes devices to other programs and does not bypass Seekey's checks.

`typing-display=full` is the default. `masked` shows one fixed label per typing burst, not its length; `off` hides ordinary character activity, not shortcuts or non-text actions. This also protects text-producing AltGr/ambiguous Ctrl+Alt chords, ISO/numpad characters, debug output and cat highlights. Editors can tighten privacy live; saving to disk and receiving confirmation from a running overlay are separate. Relaxing it requires a restart. **Stop the overlay if no activity may be visible:** Seekey cannot recognize password fields or a lock the desktop does not report to login1.

Layer-shell positioning and StackLife optics are separate capabilities. KWin Wayland can support layer-shell; stock niri still renders flat. Without layer-shell, `auto` uses a normal window subject to the desktop's positioning rules. High contrast, power saver or disabled optics also keep the flat face.

## Wiki

- **Set up:** [Installation](https://github.com/Nakanomk/Seekey/wiki/Installation) · [Build from Source](https://github.com/Nakanomk/Seekey/wiki/Build-from-Source) · [Autostart](https://github.com/Nakanomk/Seekey/wiki/Autostart)
- **Configure:** [Configuration](https://github.com/Nakanomk/Seekey/wiki/Configuration) · [Field reference](https://github.com/Nakanomk/Seekey/wiki/Configuration-Reference) · [GUI](https://github.com/Nakanomk/Seekey/wiki/GUI-Editor) · [TUI](https://github.com/Nakanomk/Seekey/wiki/TUI-Editor)
- **Appearance:** [Themes and Icons](https://github.com/Nakanomk/Seekey/wiki/Themes-and-Icons) · [Matugen](https://github.com/Nakanomk/Seekey/wiki/Matugen-Integration) · [StackLife on niri](https://github.com/Nakanomk/Seekey/wiki/StackLife-on-niri)
- **Desktop:** [Compositor Compatibility](https://github.com/Nakanomk/Seekey/wiki/Compositor-Compatibility) · [Window Position](https://github.com/Nakanomk/Seekey/wiki/Window-Position) · [Troubleshooting](https://github.com/Nakanomk/Seekey/wiki/Troubleshooting)
- **Contribute:** [Architecture](https://github.com/Nakanomk/Seekey/wiki/Architecture) · [Testing](https://github.com/Nakanomk/Seekey/wiki/Testing) · [Translations](https://github.com/Nakanomk/Seekey/wiki/Translations)

---

<a id="contributors-"></a>

## Contributors

Thanks to everyone contributing code, documentation, bug reports and fixes.
This project uses [All Contributors](https://allcontributors.org/) to recognize
contributions beyond Git's commit statistics; the icons link to the work.

<!-- ALL-CONTRIBUTORS-LIST:START - Do not remove or modify this section -->
<!-- prettier-ignore-start -->
<!-- markdownlint-disable -->
<table>
  <tbody>
    <tr>
      <td align="center" valign="top" width="14.28%"><a href="https://github.com/Nakanomk"><img src="https://avatars.githubusercontent.com/u/56832666?v=4&size=100" width="100px" height="100px" alt="Nakanosan"/><br /><sub><b>Nakanosan</b></sub></a><br /><a href="https://github.com/Nakanomk/Seekey/commits?author=Nakanomk" title="Code">💻</a> <a href="https://github.com/Nakanomk/Seekey/commits?author=Nakanomk" title="Documentation">📖</a></td>
      <td align="center" valign="top" width="14.28%"><a href="https://github.com/fzhnf"><img src="https://avatars.githubusercontent.com/u/93417786?v=4&size=100" width="100px" height="100px" alt="Tima Gutmensch"/><br /><sub><b>Tima Gutmensch</b></sub></a><br /><a href="https://github.com/Nakanomk/Seekey/pull/1" title="Code">💻</a></td>
      <td align="center" valign="top" width="14.28%"><a href="https://github.com/reivigloss9"><img src="https://avatars.githubusercontent.com/u/189671960?v=4&size=100" width="100px" height="100px" alt="reivigloss9"/><br /><sub><b>reivigloss9</b></sub></a><br /><a href="https://github.com/Nakanomk/Seekey/discussions/2" title="Bug reports">🐛</a> <a href="https://github.com/Nakanomk/Seekey/discussions/2" title="Code">💻</a></td>
    </tr>
  </tbody>
</table>

<!-- markdownlint-restore -->
<!-- prettier-ignore-end -->

<!-- ALL-CONTRIBUTORS-LIST:END -->

Maintainers: update `.all-contributorsrc`, then regenerate both READMEs with
`npx --yes --package=@all-contributors/cli@7.1.0 all-contributors generate`.
Node.js is only needed for this maintenance command, not to build or run Seekey.

---

<div align="center">

## 📄 License

Seekey is [MIT licensed](LICENSE). The [Bongo Cat assets](data/bongocat/SOURCE.json) have their [own MIT notice](data/bongocat/LICENSE-MIT); the [optional compositor port](contrib/niri/README.md) carries separate [licenses and attribution](contrib/niri/licenses/).

</div>
