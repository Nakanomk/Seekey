<div align="center">

# ⌨️ Seekey

**A tiny Wayland keyboard visualizer.**

See the last few keystrokes as floating bubbles, or let a Bongo Cat tap along as you type.

<picture>
  <source media="(max-width: 600px)" srcset="docs/images/seekey-hero-mobile.webp">
  <img src="docs/images/seekey-hero.webp" width="100%" alt="Glass bubbles show Shift, Ctrl + C, Ctrl + C x3 and Hello world! over four small wallpaper corners, each with its own Matugen palette.">
</picture>

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
![Language: C](https://img.shields.io/badge/Language-C-00599C.svg)
![Platform: Linux](https://img.shields.io/badge/Platform-Linux%20%2F%20Wayland-FCC624.svg)
![GTK4](https://img.shields.io/badge/GTK-4-7FE7FE.svg)
[![Release: v0.3.3](https://img.shields.io/badge/version-0.3.3-44cc11.svg)](https://github.com/Nakanomk/Seekey/releases/tag/v0.3.3)
<!-- ALL-CONTRIBUTORS-BADGE:START - Do not remove or modify this section -->
[![All Contributors](https://img.shields.io/badge/all_contributors-3-orange.svg?style=flat-square)](#contributors-)
<!-- ALL-CONTRIBUTORS-BADGE:END -->

**[English](README.md)** · **[简体中文](README.zh-CN.md)** · **[📖 Wiki](https://github.com/Nakanomk/Seekey/wiki)**

</div>

---

## ✨ What is this?

Ever watched a tutorial where a window moved and nobody said which shortcut did it?
Seekey shows the keys along the bottom of your Wayland desktop. The overlay lets
clicks through and doesn't take keyboard focus. For a quieter corner of the screen,
switch to Bongo Cat: its paws follow the keys you hold on a little US keyboard.

> Recording a tutorial? Try the settings preview first. It plays sample input;
> you can choose a look without showing a single real keystroke.

---

## 🚀 Quick start

Get the [v0.3.3 source](https://github.com/Nakanomk/Seekey/releases/tag/v0.3.3)
on GitHub; this release is **not published to the AUR**. With the
[build dependencies](https://github.com/Nakanomk/Seekey/wiki/Build-from-Source)
installed, try it from the source directory without installing:

```sh
make
./seekey --config seekey.ini.example --validate-config
./seekey --xdg --config-gui
```

The menu uses fuzzel ≥ 1.11 when available, or GTK otherwise. Prefer a terminal?
Use `--config-tui` instead. If a real overlay is already running, the editor leaves
it on screen rather than drawing a second preview. Save and restart that overlay
to apply general appearance changes.

When you're ready to show real input, run `./seekey --xdg` from your desktop
session. The desktop entry also uses `--xdg`. Without it, Seekey uses
`./seekey.ini` if present, then built-in defaults. An explicit `--config PATH`
takes priority. See the [example INI](seekey.ini.example) for a starting point.

> **Preview works, but no keys appear live?** Seekey needs **both** OS permission
> to read the device and login1 verification of the capture process's **own**
> active, unlocked, local session on that device's seat. A session ID in the
> environment cannot authorize a sessionless service. The installer does not
> grant device access; ask your administrator about local policy.

---

## 🌟 Highlights

| Try this | What you'll see |
|---|---|
| Show a click | `--show-mouse` adds mouse buttons, touchpad taps and scrolling to bubbles. Moving the pointer alone draws nothing. |
| Switch to the cat | `--visual-mode bongocat` highlights held keys on 105 fixed US key positions, independent of your layout or input method. |
| Match your desktop | Choose a theme or use Matugen's native JSON. A dynamic theme or `@matugen:` color follows valid palette changes; a bad update keeps the last good colors. |
| Shape a bubble | `key-radius=auto` makes a capsule; `0`–`80` changes flat corners only. `swap-accent-edge` exchanges fill and edge, including the glass tint. Inherited text adjusts for contrast; explicit text colors stay put. |
| Show a media key | Fn icons follow the action Linux reports, such as volume or brightness. An ordinary F2 stays F2; an action that firmware doesn't report can't be shown. |

**Flat or glass?** Layer-shell lets the bubbles stay anchored. Without it, `auto`
uses a normal window positioned by your desktop. Stock niri draws flat bubbles.
Only the [optional niri port](contrib/niri/README.md) refracts the scene beneath
a layer-shell bubble. The compositor gets geometry, colors and opacity, **not key
labels**; Seekey gets no pixels back. High contrast, power saver, disabled optics
or an exhausted rendering budget also keep the flat look.

### Choose what viewers can see

`typing-display=full` shows typed characters by default. `masked` shows one fixed
label per typing burst, not its length; `off` hides the character keys. Both
protect the `A` in `Ctrl+A`, even in debug output and cat highlights. Non-text
shortcuts such as `Ctrl+F2` can still appear.

The editor can tighten privacy live; a disk save alone does **not** confirm the
running overlay changed. Relaxing privacy requires a restart. The live overlay
and controls need a private, user-owned `XDG_RUNTIME_DIR`.

If capture loses authorization, Seekey closes its readers and clears pending input,
visible history and held cat keys. It pauses if it can't monitor device permissions
and drops a queue that overruns rather than replaying old keys. It cannot recognize
password fields or a lock your desktop doesn't report to login1. **Stop the overlay
if no activity may be visible.**

---

## 📦 Install

Run `./install.sh` from the release source to build and install under `~/.local`,
including the desktop entry. Use `--system` for `/usr/local`; `--uninstall` reverses
an install (add `--system` for a system install). Even a user install may request
sudo for missing dependencies or old rule cleanup. The [installer](install.sh)
does **not** add device ACLs, install an input rule, change group membership or
replace niri.

### Upgrading from v0.3.2 or earlier

1. **Check both rule locations.** The old `70-seekey-input.rules` requested
   `uaccess` for *all* input event devices, not just for Seekey. Earlier installs
   used `99-seekey.rules` and the `input` group. On install or uninstall, the
   v0.3.3 script removes only exact shipped copies in `/etc/udev/rules.d/`.
   It leaves custom files, symlinks and group memberships alone. `--no-input`
   skips even this check and leaves any rules in place.
2. **Use the package manager for package-owned rules.** If a copy is in
   `/usr/lib/udev/rules.d/`, upgrade to a package that no longer ships it or
   uninstall the old package. Review any custom rules with your administrator.
3. **Reboot after all old rules are gone.** Deleting a rule does not clear
   existing device ACLs; reloading udev or even removing an ACL cannot close
   another process's open input handle. Rebooting closes those handles and
   recreates the devices under current policy. Other OS rules or `input` group
   membership may still grant access; don't clear unrelated ACLs or groups.

---

## 📚 Where to go next

| I want to… | Start here |
|---|---|
| Set up my desktop | [Build from source](https://github.com/Nakanomk/Seekey/wiki/Build-from-Source) · [Window position](https://github.com/Nakanomk/Seekey/wiki/Window-Position) · [Compositor compatibility](https://github.com/Nakanomk/Seekey/wiki/Compositor-Compatibility) |
| Change a setting | [Example INI](seekey.ini.example) · [Field reference](https://github.com/Nakanomk/Seekey/wiki/Configuration-Reference) · [GUI](https://github.com/Nakanomk/Seekey/wiki/GUI-Editor) · [TUI](https://github.com/Nakanomk/Seekey/wiki/TUI-Editor) |
| Change the look | [Themes and icons](https://github.com/Nakanomk/Seekey/wiki/Themes-and-Icons) · [Matugen](https://github.com/Nakanomk/Seekey/wiki/Matugen-Integration) · [StackLife on niri](contrib/niri/README.md) |
| Contribute | [Architecture](https://github.com/Nakanomk/Seekey/wiki/Architecture) · [Testing](https://github.com/Nakanomk/Seekey/wiki/Testing) · [Translations](https://github.com/Nakanomk/Seekey/wiki/Translations) |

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

The header shows synthetic keystrokes over small outer corners of four Touhou wallpapers, not the characters or full illustrations. The underlying artwork is not covered by Seekey’s MIT license.

</div>
