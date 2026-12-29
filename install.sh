#!/usr/bin/env bash
# install.sh - install seekey for any Wayland environment
#
# What it does:
#   1. Detect the distro and ensure build dependencies (gtk4, libevdev, libinput,
#      ncursesw, json-glib, GLib tools, gettext, pkg-config, gcc, make) are installed.
#   2. Build seekey with `make`.
#   3. Install the binary to ~/.local/bin (or /usr/local/bin with --system).
#   4. Install the example config, desktop entry, and artwork license.
#   5. Remove unmodified input rules from older installers unless --no-input
#      is given. Never grant device access or change group membership.
#
# It does NOT install autostart entries; see the wiki (Autostart page) for
# compositor-specific startup instructions.

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
cd -- "${SCRIPT_DIR}"

# ---------- Defaults & argument parsing --------------------------------

PREFIX="${HOME}/.local"
BINDIR=""
DATADIR=""
APPLICATIONSDIR=""
LOCALEDIR=""
SYSTEM_INSTALL=false
MIGRATE_INPUT_RULES=true
UNINSTALL=false
DRY_RUN=false
INSTALL_DEPS=true

usage() {
    cat <<EOF
Usage: ./install.sh [OPTIONS]

Options:
  --user            Install to \$HOME/.local (default)
  --system          Install to /usr/local (requires sudo)
  --no-input        Do not inspect or remove old Seekey input rules
  --uninstall       Reverse a previous install
  --dry-run         Print what would be done, do nothing
  --no-deps         Don't try to install build dependencies
  -h, --help        Show this help

After install:
  - Run 'seekey' to start
  - Run 'seekey --config-gui' to open graphical settings
  - Run 'seekey --config-tui' to edit settings
  - Settings and synthetic previews do not need raw input access
  - Live input requires independent OS access and an authorized login1 seat
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --user)        PREFIX="${HOME}/.local"; SYSTEM_INSTALL=false ;;
        --system)      PREFIX="/usr/local"; SYSTEM_INSTALL=true ;;
        --no-input)    MIGRATE_INPUT_RULES=false ;;
        --input-group) echo "--input-group was removed. Omit it; Seekey no longer grants device access. Use settings/preview without access, or consult your administrator for live input." >&2; exit 2 ;;
        --force)       echo "--force was removed. Omit it; unmodified old rules are removed automatically. Review custom rules manually." >&2; exit 2 ;;
        --uninstall)   UNINSTALL=true ;;
        --dry-run)     DRY_RUN=true ;;
        --no-deps)     INSTALL_DEPS=false ;;
        -h|--help)     usage; exit 0 ;;
        *)             echo "Unknown option: $1" >&2; usage; exit 2 ;;
    esac
    shift
done

BINDIR="${PREFIX}/bin"
DATADIR="${PREFIX}/share/seekey"
APPLICATIONSDIR="${PREFIX}/share/applications"
LOCALEDIR="${PREFIX}/share/locale"
ROOT_CMD=()
if (( EUID != 0 )); then
    ROOT_CMD=(sudo)
fi
INSTALL_CMD=()
if $SYSTEM_INSTALL; then
    if (( EUID != 0 )) && ! $DRY_RUN && ! command -v sudo >/dev/null 2>&1; then
        echo "sudo is required for --system" >&2
        exit 1
    fi
    INSTALL_CMD=("${ROOT_CMD[@]}")
fi
UDEV_RULE_PATH="/etc/udev/rules.d/70-seekey-input.rules"
LEGACY_UDEV_RULE_PATH="/etc/udev/rules.d/99-seekey.rules"

# ---------- Logging helpers --------------------------------------------

log()  { printf '  \033[1;34m*\033[0m %s\n' "$*"; }
ok()   { printf '  \033[1;32m✓\033[0m %s\n' "$*"; }
warn() { printf '  \033[1;33m!\033[0m %s\n' "$*" >&2; }
die()  { printf '  \033[1;31m✗\033[0m %s\n' "$*" >&2; exit 1; }

run() {
    if $DRY_RUN; then
        printf '    $ %s\n' "$*"
    else
        "$@"
    fi
}

require_root_tool() {
    if (( EUID != 0 )) && ! $DRY_RUN && ! command -v sudo >/dev/null 2>&1; then
        die "sudo is required to install dependencies or remove an unmodified old Seekey rule"
    fi
}

# ---------- Distro / package manager detection -------------------------

detect_pkg_manager() {
    if command -v pacman >/dev/null 2>&1; then
        echo "pacman"
    elif command -v dnf >/dev/null 2>&1; then
        echo "dnf"
    elif command -v apt >/dev/null 2>&1; then
        echo "apt"
    elif command -v zypper >/dev/null 2>&1; then
        echo "zypper"
    elif command -v apk >/dev/null 2>&1; then
        echo "apk"
    elif command -v xbps-install >/dev/null 2>&1; then
        echo "xbps-install"
    else
        echo "unknown"
    fi
}

PM="$(detect_pkg_manager)"
log "Detected package manager: ${PM}"

PM_INSTALL_DEPS_ARGS=()
case "$PM" in
    pacman)
        PM_INSTALL_DEPS_ARGS=(pacman -S --needed --noconfirm
                              gtk4 glib2 wayland libevdev libinput systemd-libs ncurses json-glib
                              gettext pkgconf gcc make)
        ;;
    dnf)
        PM_INSTALL_DEPS_ARGS=(dnf install -y
                              gtk4-devel glib2-devel wayland-devel libevdev-devel libinput-devel systemd-devel ncurses-devel
                              json-glib-devel pkgconf-pkg-config
                              gettext gcc make gtk4-layer-shell-devel)
        ;;
    apt)
        PM_INSTALL_DEPS_ARGS=(apt install -y
                              libgtk-4-dev libglib2.0-dev-bin libwayland-dev libevdev-dev libinput-dev libudev-dev libncurses-dev
                              libjson-glib-dev gettext pkg-config build-essential)
        ;;
    zypper)
        PM_INSTALL_DEPS_ARGS=(zypper install -y
                              gtk4-devel glib2-devel wayland-devel libevdev-devel libinput-devel libudev-devel ncurses-devel
                              json-glib-devel gettext-tools pkg-config gcc make)
        ;;
    apk)
        PM_INSTALL_DEPS_ARGS=(apk add gtk4.0-dev glib-dev wayland-dev libevdev-dev libinput-dev eudev-dev
                              ncurses-dev json-glib-dev pkgconf
                              gettext gcc make musl-dev)
        ;;
    xbps-install)
        PM_INSTALL_DEPS_ARGS=(xbps-install -y
                              gtk4-devel glib-devel wayland-devel libevdev-devel libinput-devel libudev-devel ncurses-devel
                              json-glib-devel gettext pkg-config gcc make)
        ;;
    *)
        warn "Unknown package manager. Please install these manually:"
        warn "  - gtk4 (development files)"
        warn "  - Wayland client development files and wayland-scanner"
        warn "  - libevdev (development files)"
        warn "  - libinput >= 1.19 (development files)"
        warn "  - libudev (development files); systemd-logind or elogind for live capture"
        warn "  - ncursesw (development files)"
        warn "  - json-glib (development files)"
        warn "  - GLib development tools (glib-compile-resources)"
        warn "  - gettext, pkg-config, gcc, make"
        ;;
esac

# ---------- Dependency check ------------------------------------------

check_build_deps() {
    local missing=()
    for tool in pkg-config make gcc xgettext msgmerge msgfmt glib-compile-resources wayland-scanner; do
        command -v "$tool" >/dev/null 2>&1 || missing+=("$tool")
    done
    local common_deps=(gtk4 wayland-client libevdev 'libinput >= 1.19' libudev ncursesw json-glib-1.0)
    if [[ "$PM" == "dnf" ]]; then
        common_deps+=(gtk4-layer-shell-0)
    fi
    if command -v pkg-config >/dev/null 2>&1; then
        for pkg in "${common_deps[@]}"; do
            pkg-config --exists "$pkg" 2>/dev/null || missing+=("$pkg")
        done
    fi
    printf '%s\n' "${missing[@]}"
}

MISSING=()
if ! $UNINSTALL; then
    while IFS= read -r line; do
        [[ -n "$line" ]] && MISSING+=("$line")
    done < <(check_build_deps)
fi

if [[ ${#MISSING[@]} -gt 0 ]]; then
    log "Missing build dependencies: ${MISSING[*]}"
    if ! $INSTALL_DEPS; then
        die "Cannot proceed without dependencies (--no-deps given)."
    fi
    if [[ "$PM" == "unknown" ]]; then
        die "No known package manager. Install dependencies manually."
    fi
    log "Installing via ${PM}..."
    require_root_tool
    run "${ROOT_CMD[@]}" "${PM_INSTALL_DEPS_ARGS[@]}"
    if ! $DRY_RUN; then
        MISSING=()
        while IFS= read -r line; do
            [[ -n "$line" ]] && MISSING+=("$line")
        done < <(check_build_deps)
        if [[ ${#MISSING[@]} -gt 0 ]]; then
            die "Dependencies still missing after install: ${MISSING[*]}"
        fi
    fi
fi

# ---------- Compositor hints -------------------------------------------

print_compositor_hints() {
    local desktop="${XDG_CURRENT_DESKTOP:-unknown}"
    local desktop_lower="${desktop,,}"
    local wayland="${WAYLAND_DISPLAY:-}"
    echo
    echo "  Detected environment:"
    echo "    Desktop: ${desktop}"
    if [[ -n "${wayland}" ]]; then
        echo "    Wayland display: ${wayland}"
    else
        warn "  WAYLAND_DISPLAY is not set. seekey needs a Wayland session."
    fi
    case "${desktop_lower}" in
        *niri*|*hyprland*|*sway*|*river*|*wayfire*|*labwc*)
            if pkg-config --exists gtk4-layer-shell-0 2>/dev/null ||
               pkg-config --exists gtk4-layer-shell 2>/dev/null; then
                ok "  Compositor and build support wlr-layer-shell."
            else
                warn "  Compositor supports wlr-layer-shell, but gtk4-layer-shell"
                warn "  was not detected. Install it, then rebuild Seekey."
            fi ;;
        *gnome*)
            warn "GNOME does not support wlr-layer-shell. In the TUI set"
            warn "  layer-shell=off (or pass --no-layer-shell) to use a fallback window." ;;
        *kde*|*plasma*)
            warn "KDE Plasma does not support wlr-layer-shell. In the TUI set"
            warn "  layer-shell=off to use a fallback window." ;;
        *)
            warn "Unknown compositor. Try running seekey and check the output." ;;
    esac
}

# ---------- Files shared by installation and removal -------------------

for_each_file() {
    local action=$1 lang
    local -a languages=()
    "$action" "${BINDIR}/seekey" seekey 755
    "$action" "${DATADIR}/seekey.ini.example" seekey.ini.example 644
    "$action" "${APPLICATIONSDIR}/dev.seekey.desktop" data/dev.seekey.desktop 644
    "$action" "${PREFIX}/share/licenses/seekey/bongocat-LICENSE-MIT" data/bongocat/LICENSE-MIT 644

    # Match the Makefile, not stale build products or third-party translations.
    if [[ -f po/LINGUAS ]]; then
        while read -r -a languages || ((${#languages[@]})); do
            for lang in "${languages[@]}"; do
                "$action" "${LOCALEDIR}/${lang}/LC_MESSAGES/seekey.mo" \
                    "locale/${lang}/LC_MESSAGES/seekey.mo" 644
            done
        done < po/LINGUAS
    fi
}

# A link may belong to the niri installer or redirect cleanup outside the prefix.
regular_destination() {
    local path=$1 parent=${1%/*}
    [[ ! -L $path && ( ! -e $path || -f $path ) ]] || return 1
    while :; do
        [[ ! -L $parent && ( ! -e $parent || -d $parent ) ]] || return 1
        [[ $parent != "$PREFIX" ]] || break
        parent=${parent%/*}
    done
}

remove_file() {
    if regular_destination "$1"; then
        run "${INSTALL_CMD[@]}" rm -f -- "$1"
    else
        warn "Leaving linked or non-regular destination untouched: $1"
    fi
}

do_uninstall() {
    log "Uninstalling seekey from ${PREFIX}"
    for_each_file remove_file
    ok "Finished removing Seekey files"
    ok "Note: input group membership and your config were left untouched"
    exit 0
}

# ---------- Migration from installers that granted raw input access -----

remove_legacy_input_rules() {
    local rule_path digest removed=false
    for rule_path in "$UDEV_RULE_PATH" "$LEGACY_UDEV_RULE_PATH"; do
        [[ -L "$rule_path" || -e "$rule_path" ]] || continue
        if [[ -L /etc/udev || -L /etc/udev/rules.d || -L "$rule_path" ||
              ! -f "$rule_path" ]] || ! digest=$(sha256sum < "$rule_path"); then
            warn "Leaving ${rule_path} untouched; review its input policy manually."
            continue
        fi
        # Exact installed bytes, including the trailing newline. In order:
        # 9f47a6a (uaccess), 06db20f (0640 group), 8c8f867 (0660 group).
        case "${rule_path##*/}:${digest%% *}" in
            70-seekey-input.rules:b570a8b92fc07b934e8aff5bf723a7e07e4494ab01c11ce87fa7b67c3f5ec4d1|\
            99-seekey.rules:f72e752f011a33feac52453049c5210a59f832975601acf9d6ab10fc2a13d343|\
            99-seekey.rules:24a7b266eb55485947b47577cbe0cfa2a3e6470b120bc53585770f609265981b)
                require_root_tool
                log "Removing unmodified old Seekey rule ${rule_path}"
                run "${ROOT_CMD[@]}" rm -- "$rule_path"
                removed=true ;;
            *)  warn "Leaving modified or unknown ${rule_path} untouched; review it manually." ;;
        esac
    done
    if $removed; then
        warn "Rule removal does not clear existing device ACLs or close other programs' open handles."
        warn "After removing all old Seekey rules (including packaged copies), reboot to clear that access. Independent system policy and group memberships still apply."
    fi
}

# ---------- Build ------------------------------------------------------

build_seekey() {
    log "Building seekey"
    run make -B PREFIX="${PREFIX}"
}

# ---------- Install binary & data -------------------------------------

check_file() {
    regular_destination "$1" || die "Refusing to overwrite a linked or non-regular destination: $1"
    if ! $DRY_RUN && [[ ! -f $2 ]]; then
        die "Missing build artifact: $2"
    fi
}

install_file() {
    log "Installing $1"
    run "${INSTALL_CMD[@]}" install -Dm"$3" -- "$2" "$1"
}

install_files() {
    # Resolve conflicts before replacing even the first file of an existing install.
    for_each_file check_file
    for_each_file install_file

    if [[ ":${PATH}:" != *":${BINDIR}:"* ]]; then
        warn "${BINDIR} is not on your PATH."
        warn "  Add this to your shell rc (e.g. ~/.bashrc):"
        warn "    export PATH=\"${BINDIR}:\$PATH\""
    fi
}

# ---------- Main -------------------------------------------------------

if $MIGRATE_INPUT_RULES; then
    remove_legacy_input_rules
else
    log "Skipping legacy input rule migration (--no-input); review old grants separately."
fi

if $UNINSTALL; then
    do_uninstall
fi

echo
echo "Installing seekey"
echo "  Prefix:   ${PREFIX}"
echo "  Bindir:   ${BINDIR}"
echo "  Datadir:  ${DATADIR}"
echo "  Desktop:  ${APPLICATIONSDIR}/dev.seekey.desktop"
echo "  Locale:   ${LOCALEDIR}"
$DRY_RUN && echo "  (dry-run: no changes will be made)"
echo

build_seekey
install_files

print_compositor_hints

echo
ok "Done."
echo "  Run:    ${BINDIR}/seekey"
echo "  GUI:    ${BINDIR}/seekey --config-gui"
echo "  TUI:    ${BINDIR}/seekey --config-tui"
echo "  Settings and synthetic previews work without raw input access."
echo "  Live input requires independent OS device access and an authorized login1 seat."
if ! command -v fuzzel >/dev/null 2>&1; then
    warn "fuzzel is not installed. The settings menu (--config-gui) will use"
    warn "  the built-in fallback menu; install fuzzel for a native, themed"
    warn "  menu that follows your fuzzel.ini."
fi
echo
if $SYSTEM_INSTALL; then
    echo "  To uninstall: ./install.sh --system --uninstall"
else
    echo "  To uninstall: ./install.sh --uninstall"
fi
