#!/usr/bin/env bash
# Test only on our private Xvfb -> niri -> Wayland socket. Never capture the user's display.
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
if [[ ${1:-} != --inside ]]; then
    niri=$(realpath -- "${1:?pass the locally built niri binary}")
    [[ -x $niri ]]
    t=$(mktemp -d); trap 'rm -rf -- "$t"' EXIT
    export HOME=$t/home TMPDIR=$t XDG_RUNTIME_DIR=$t/run XDG_CONFIG_HOME=$t/config XDG_CACHE_HOME=$t/cache XDG_STATE_HOME=$t/state XDG_DATA_HOME=$t/data
    mkdir -m 700 "$HOME" "$XDG_RUNTIME_DIR" "$XDG_CONFIG_HOME" "$XDG_CACHE_HOME" "$XDG_STATE_HOME" "$XDG_DATA_HOME"
    unset DISPLAY WAYLAND_DISPLAY WAYLAND_SOCKET NIRI_SOCKET XDG_SESSION_ID XDG_SESSION_TYPE XDG_SEAT XDG_CURRENT_DESKTOP DBUS_SESSION_BUS_ADDRESS AT_SPI_BUS_ADDRESS
    export LC_ALL=C.UTF-8 GTK_A11Y=none G_DEBUG=fatal-criticals GSK_RENDERER=cairo LIBGL_ALWAYS_SOFTWARE=1 WINIT_UNIX_BACKEND=x11 DBUS_SYSTEM_BUS_ADDRESS="unix:path=$t/no-system-bus"
    printf '<busconfig><type>session</type><listen>unix:path=%s/session</listen><policy context="default"><allow own="*"/><allow send_destination="*"/><allow receive_sender="*"/></policy></busconfig>' "$t" >"$t/bus.conf"
    xvfb-run -a -s '-screen 0 1280x800x24 -nolisten tcp' dbus-run-session --config-file="$t/bus.conf" -- bwrap --die-with-parent --ro-bind / / --dev /dev --tmpfs /dev/shm --perms 1777 --tmpfs /tmp --ro-bind /tmp/.X11-unix /tmp/.X11-unix --bind "$t" "$t" bash "$root/contrib/niri/test-nested.sh" --inside "$niri"
    if [[ -n ${2:-} ]]; then mkdir -p -- "$2"; cp -- "$t/material.png" "$t/swapped.png" "$t/flat.png" "$2/"; fi
    exit
fi
[[ ! -e /dev/input && $HOME == "$TMPDIR/home" && $XDG_RUNTIME_DIR == "$TMPDIR/run" ]]
cd "$TMPDIR"
cat >niri.kdl <<'KDL'
animations { off; }
hotkey-overlay { skip-at-startup; }
window-rule {
    match title="^Blocked optical test donor$"
    block-out-from "screen-capture"
}
KDL
"$2" -c "$TMPDIR/niri.kdl" >niri.log 2>&1 & pid=$!
finish(){ result=$?; kill "$pid" 2>/dev/null || :; wait "$pid" 2>/dev/null || :; if [[ $result != 0 ]]; then tail -30 niri.log; fi; }; trap finish EXIT
for ((i=0; i<130; i++)); do
    for s in "$XDG_RUNTIME_DIR"/wayland-*; do [[ ! -S $s ]] || export WAYLAND_DISPLAY=${s##*/}; done
    for s in "$XDG_RUNTIME_DIR"/niri.*.sock; do [[ ! -S $s ]] || export NIRI_SOCKET=$s; done
    if [[ -n ${WAYLAND_DISPLAY:-} && -S ${NIRI_SOCKET:-/dev/null} ]] && "$2" msg outputs >/dev/null 2>&1; then break; fi
    kill -0 "$pid"; sleep .04
done
[[ -S $XDG_RUNTIME_DIR/${WAYLAND_DISPLAY:?no nested Wayland socket} && -S ${NIRI_SOCKET:?no nested IPC socket} ]]
GDK_BACKEND=wayland python3 "$root/tests/test_stacklife_surface.py"
