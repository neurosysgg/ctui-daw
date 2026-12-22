#!/bin/sh
# tools/pulse-private.sh CMD [ARG...]: CMD with a Pulse server of its own,
# for programs under wine (whose sound is Pulse's): pw-private.conf's
# PipeWire (a null sink, a virtual source, no hardware), pipewire-pulse on
# it, and a WirePlumber that links the streams with every hardware monitor
# off. Everything, the runtime, config and state folders and the D-Bus
# address too, is its own: the desktop's sound is neither heard nor
# touched. DAW_TEST_WASAPI=1 turns on tests/wasapi_test.c's cases (`make
# WIN=1 test-wasapi`). MIDI is the exception: wine reaches the kernel's
# sequencer, so the suite sends to its "Midi Through" port alone.
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
dir=$(mktemp -d /tmp/daw-pulse.XXXXXX)
pids=
cleanup() {
  for p in $pids; do kill "$p" 2>/dev/null || true; done
  for p in $pids; do wait "$p" 2>/dev/null || true; done
  rm -rf "$dir"
}
trap cleanup EXIT INT TERM

mkdir -p "$dir/config/wireplumber/wireplumber.conf.d" "$dir/state"
cat >"$dir/config/wireplumber/wireplumber.conf.d/private.conf" <<'CONF'
wireplumber.profiles = {
  daw-private = {
    inherits = [ policy, mixin.systemwide-session, mixin.stateless ]
    hardware.audio = disabled
    hardware.bluetooth = disabled
    hardware.video-capture = disabled
    monitor.alsa = disabled
    monitor.alsa-midi = disabled
    monitor.bluez = disabled
    monitor.bluez-midi = disabled
    monitor.v4l2 = disabled
    monitor.libcamera = disabled
  }
}
CONF

# the daemons' environment; CMD keeps its own but for the server (wine's
# prefix is found through HOME, and make's caches)
own() {
  env XDG_RUNTIME_DIR="$dir" PIPEWIRE_RUNTIME_DIR="$dir" \
    PIPEWIRE_REMOTE=pipewire-0 XDG_CONFIG_HOME="$dir/config" \
    XDG_STATE_HOME="$dir/state" DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent \
    "$@"
}

wait_for() { # socket pid log
  i=0
  while [ ! -S "$1" ]; do
    i=$((i + 1))
    if [ $i -gt 50 ] || ! kill -0 "$2" 2>/dev/null; then
      echo "pulse-private: no $1:" >&2
      cat "$3" >&2
      exit 1
    fi
    sleep 0.1
  done
}

own pipewire -c "$here/tools/pw-private.conf" >"$dir/pipewire.log" 2>&1 &
pids="$!"
wait_for "$dir/pipewire-0" "$!" "$dir/pipewire.log"
own wireplumber -p daw-private >"$dir/wireplumber.log" 2>&1 &
pids="$! $pids"
own pipewire-pulse >"$dir/pulse.log" 2>&1 &
pids="$! $pids"
wait_for "$dir/pulse/native" "$!" "$dir/pulse.log"

export PULSE_SERVER="unix:$dir/pulse/native" DAW_TEST_WASAPI=1
unset PIPEWIRE_REMOTE PULSE_SINK PULSE_SOURCE
# the sink there, whatever the session manager is still doing
i=0
until pactl info 2>/dev/null | grep -q 'Default Sink: daw-test-sink'; do
  i=$((i + 1))
  if [ $i -gt 50 ]; then
    echo "pulse-private: no default sink:" >&2
    pactl info >&2 || true
    cat "$dir/wireplumber.log" >&2
    exit 1
  fi
  sleep 0.1
done

if [ "${DAW_PULSE_LOGS:-}" ]; then
  cat "$dir"/*.log >&2
fi
"$@"
