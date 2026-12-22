#!/bin/sh
# tools/win-screen.sh OUT [STEP...]: ctui-daw.exe (make WIN=1) under wine in
# our own prefix, on an X server of its own (tools/x-private.sh, sway's:
# river's window manager shows no window without a zone), Mesa's lavapipe
# its Vulkan; after each STEP ("ARGS|NAME": tools/winsend.c's ARGS) the
# compositor's picture in OUT-NAME.png (grim: XWayland is rootless, X's
# root has none), the program's output in OUT.log, and at the end whether
# it's still running. Without steps: one picture, OUT-start.png.
#   tools/win-screen.sh /tmp/w "vk:1B|esc" "text:?|help" "click:222,41|file"
set -eu
if [ -z "${WIN_SCREEN_INSIDE:-}" ]; then
  here=$(cd "$(dirname "$0")/.." && pwd)
  mkdir -p "$here/build-win"
  clang --target=x86_64-w64-mingw32 -O1 -static -o "$here/build-win/winsend.exe" \
    "$here/tools/winsend.c"
  WIN_SCREEN_INSIDE=1 CTUI_WM_DIR=/nonexistent exec "$here/tools/x-private.sh" "$0" "$@"
fi
out=$1
shift
[ $# -gt 0 ] || set -- "wait:0|start"
here=$(cd "$(dirname "$0")/.." && pwd)
export WINEPREFIX="${WINHOST_PREFIX:-$HOME/.cache/ctui-daw/winhost}"
export WINEDEBUG=-all WINEDLLOVERRIDES=winedbg.exe=d
export VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json
cd "$here"
# no sound unless asked for: wine's is the desktop's Pulse server, bar under
# tools/pulse-private.sh (WIN_SCREEN_DRIVER=wasapi there)
wine ./ctui-daw.exe --driver "${WIN_SCREEN_DRIVER:-null}" >"$out.log" 2>&1 &
pid=$!
sleep "${WIN_SCREEN_START:-10}"
# x-private's runtime dir: the one that wrote our display's name
rt=
for d in /tmp/daw-x.*; do
  if [ "$(cat "$d/display" 2>/dev/null)" = "$DISPLAY" ]; then
    rt=$d
  fi
done
for step in "$@"; do
  args=${step%|*}
  name=${step##*|}
  # shellcheck disable=SC2086 # ARGS are words
  wine build-win/winsend.exe $args >>"$out.log" 2>&1
  sleep 2
  XDG_RUNTIME_DIR=$rt WAYLAND_DISPLAY=wayland-1 grim "$out-$name.png"
done
if kill -0 "$pid" 2>/dev/null; then
  echo "win-screen: still running" >>"$out.log"
else
  echo "win-screen: exited" >>"$out.log"
fi
kill "$pid" 2>/dev/null || true
wineserver -k 2>/dev/null || true
