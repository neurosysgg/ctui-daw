#!/bin/sh
# tools/winhost/run.sh HOST.exe ARGS...: a Windows host (build/winhost/)
# under wine in a scratch prefix of its own (~/.cache/ctui-daw/winhost,
# or WINHOST_PREFIX) -- never the user's prefixes; no Mono / Gecko
# prompts (their installers overridden away), no display, wine's chatter
# off. A plugin's paths are wine's: a Linux path works as one (Z:).
# WINHOST_DISPLAY=:N lends it an X display -- a headless one (sway with
# Xwayland), never the desktop's: iZotope's plugins open a window as they
# load and die without one.
set -e
prefix="${WINHOST_PREFIX:-$HOME/.cache/ctui-daw/winhost}"
mkdir -p "$prefix"
export WINEPREFIX="$prefix" WINEDLLOVERRIDES="mscoree,mshtml=" WINEDEBUG=-all
unset DISPLAY WAYLAND_DISPLAY
[ -z "${WINHOST_DISPLAY:-}" ] || export DISPLAY="$WINHOST_DISPLAY"
exec timeout "${WINHOST_TIMEOUT:-300}" wine "$@"
