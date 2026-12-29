#!/usr/bin/env bash
# Test only on our private Xvfb -> niri -> Wayland socket. Never capture the user's display.
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
case ${1:-} in
--sandbox)
    t=$TMPDIR
    [[ $HOME == "$t/home" && $XDG_RUNTIME_DIR == "$t/run" && $XAUTHORITY == "$t/Xauthority" ]]
    bwrap --die-with-parent --ro-bind / / --dev /dev --tmpfs /dev/shm \
        --perms 1777 --tmpfs /tmp --ro-bind /tmp/.X11-unix /tmp/.X11-unix \
        --bind "$t" "$t" --ro-bind "$root" "$t/source" --ro-bind "$2" "$t/niri" \
        bash "$t/source/contrib/niri/test-nested.sh" --inside "$t/niri"
    if [[ -n $3 ]]; then mkdir -p -- "$3"; cp -- "$t/material.png" "$t/swapped.png" "$t/flat.png" "$3/"; fi
    exit ;;
--inside) ;;
*)
    niri=$(realpath -- "${1:?pass the locally built niri binary}")
    [[ -f $niri && -x $niri ]]
    exec bash "$root/tests/run-gtk.sh" bash "$root/contrib/niri/test-nested.sh" --sandbox "$niri" "${2:-}" ;;
esac
[[ ! -e /dev/input && $HOME == "$TMPDIR/home" && $XDG_RUNTIME_DIR == "$TMPDIR/run" ]]
export LIBGL_ALWAYS_SOFTWARE=1 WINIT_UNIX_BACKEND=x11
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
GDK_BACKEND=wayland python3 "$root/tests/test_stacklife_surface.py" "$2"
