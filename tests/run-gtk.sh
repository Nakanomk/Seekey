#!/usr/bin/env bash
# The GTK tests map real windows. Never inherit the caller's display or bus.
set -euo pipefail
sandbox=$(mktemp -d /tmp/seekey-gtk.XXXXXXXX)
cleanup() {
    local pid=${xserver_PID:-}
    if [[ -n $pid ]]; then
        kill "$pid" 2>/dev/null || :
        wait "$pid" 2>/dev/null || :
    fi
    rm -rf -- "$sandbox"
}
trap cleanup EXIT
export HOME=$sandbox/home TMPDIR=$sandbox XDG_RUNTIME_DIR=$sandbox/run
export XDG_CONFIG_HOME=$sandbox/config XDG_CACHE_HOME=$sandbox/cache
export XDG_DATA_HOME=$sandbox/data XDG_STATE_HOME=$sandbox/state
mkdir -m 700 "$HOME" "$XDG_RUNTIME_DIR" "$XDG_CONFIG_HOME" \
    "$XDG_CACHE_HOME" "$XDG_DATA_HOME" "$XDG_STATE_HOME"
unset DISPLAY WAYLAND_DISPLAY WAYLAND_SOCKET NIRI_SOCKET DBUS_SESSION_BUS_ADDRESS AT_SPI_BUS_ADDRESS
unset XDG_SEAT XDG_SESSION_ID XDG_CURRENT_DESKTOP GDK_SCALE GDK_DPI_SCALE GTK_THEME
unset MATUGEN_COLORS SEEKEY_MENU_PRIVACY_FLOOR
export LC_ALL=C.UTF-8 GDK_BACKEND=x11 XDG_SESSION_TYPE=x11 GSK_RENDERER=cairo GTK_A11Y=none
export GSETTINGS_BACKEND=memory G_DEBUG=fatal-criticals DBUS_SYSTEM_BUS_ADDRESS="unix:path=$sandbox/no-system-bus"

# Let Xvfb reserve a display atomically. Two xvfb-run -a instances can select
# the same number during a parallel build and kill each other's test display.
export XAUTHORITY=$sandbox/Xauthority
: >"$XAUTHORITY"
cookie=$(mcookie)
# Xvfb reads the cookie regardless of the display number. Clients need the
# matching entry for the actual number, once the server has announced it.
xauth add :0 . "$cookie"
coproc xserver { exec Xvfb -displayfd 1 -screen 0 1280x800x24 -nolisten tcp -auth "$XAUTHORITY"; }
read -r -t 10 -u "${xserver[0]}" number
[[ $number =~ ^[0-9]+$ ]]
export DISPLAY=:$number
xauth add "$DISPLAY" . "$cookie"

# A private bus without the desktop's activatable services.
cat >"$sandbox/bus.conf" <<EOF
<busconfig>
  <type>session</type><listen>unix:path=$sandbox/session</listen>
  <policy context="default"><allow own="*"/><allow send_destination="*"/><allow receive_sender="*"/></policy>
</busconfig>
EOF
dbus-run-session --config-file="$sandbox/bus.conf" -- "$@"
