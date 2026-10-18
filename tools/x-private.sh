#!/bin/sh
# tools/x-private.sh CMD [ARG...]: CMD with an X server of its own -- a
# headless compositor (no outputs on screen, pixman: no GPU) running
# XWayland in a short runtime dir of its own -- so the plugins' editors
# open windows nobody sees, never on the desktop's display;
# DAW_TEST_X=1 turns on the suites' editor cases (`make test-x`). The
# compositor is river with ctui-wm's window manager (`ctui-wm wm`, the
# desktop these windows live on) when $CTUI_WM_DIR (../ctui-wm) has it
# built, else sway (DAW_TEST_X_WM=sway: sway doesn't follow a shown
# window's resize, so that case is skipped). CMD's config and data dirs
# are scratch ones too (a plugin's GUI writes its settings there: LSP's
# first-run greeting, ...); the cache stays (the plugins' scan). The
# compositor and its dirs go when CMD ends.
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
wm_dir=${CTUI_WM_DIR:-$here/../ctui-wm}
dir=$(mktemp -d /tmp/daw-x.XXXXXX)
unset WAYLAND_DISPLAY DISPLAY SWAYSOCK

if [ -x "$wm_dir/ctui-wm" ] && command -v river >/dev/null; then
  wm=river
  echo '{"screens": {"HEADLESS-1": {"zones": {}}}, "wm": {}}' >"$dir/cfg.json"
  cat >"$dir/init" <<INIT
#!/bin/sh
echo "\$DISPLAY" > "$dir/display"
cd "$dir" && exec env CTUI_WM_PLUGIN_PATH="$wm_dir/plugins" \
  XDG_STATE_HOME="$dir/state" HOME="$dir/home" \
  "$wm_dir/ctui-wm" wm -c "$dir/cfg.json" >"$dir/wm.log" 2>&1
INIT
  chmod +x "$dir/init"
  XDG_RUNTIME_DIR="$dir" WLR_BACKENDS=headless WLR_RENDERER=pixman \
    WLR_LIBINPUT_NO_DEVICES=1 river -c "$dir/init" >"$dir/compositor.log" 2>&1 &
else
  wm=sway
  cat >"$dir/sway.conf" <<CONF
xwayland enable
output HEADLESS-1 resolution 1920x1080
exec sh -c 'echo "\$DISPLAY" > "$dir/display"'
CONF
  XDG_RUNTIME_DIR="$dir" WLR_BACKENDS=headless WLR_RENDERER=pixman \
    WLR_LIBINPUT_NO_DEVICES=1 \
    sway --unsupported-gpu -c "$dir/sway.conf" >"$dir/compositor.log" 2>&1 &
fi
comp=$!
cleanup() {
  kill "$comp" 2>/dev/null
  wait "$comp" 2>/dev/null || true
  rm -rf "$dir"
}
trap cleanup EXIT INT TERM

i=0
while [ ! -s "$dir/display" ]; do
  i=$((i + 1))
  if [ $i -gt 100 ] || ! kill -0 "$comp" 2>/dev/null; then
    echo "x-private: no X server ($wm):" >&2
    cat "$dir/compositor.log" >&2
    exit 1
  fi
  sleep 0.05
done
sleep 0.3 # the window manager up
DISPLAY=$(cat "$dir/display")
export DISPLAY XDG_RUNTIME_DIR="$dir" XDG_CONFIG_HOME="$dir/config" \
  XDG_DATA_HOME="$dir/data" DAW_TEST_X=1 DAW_TEST_X_WM=$wm
"$@"
