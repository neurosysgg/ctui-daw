#!/bin/sh
# tools/pw-private.sh CMD [ARG...]: CMD with a PipeWire of its own --
# tools/pw-private.conf, a dummy driver and a null sink, no hardware --
# so the PipeWire driver's stream opens and runs without the desktop's PipeWire
# (or its speakers) noticing; DAW_TEST_PIPEWIRE=1 turns on
# tests/driver_test.c's PipeWire cases (`make test-pw`). ctui-mus's
# script of the same name, for ctui-daw's node. There's no session
# manager, so a linker loop joins the node's output ports to the sink as
# they appear. The daemon and its short runtime dir go when CMD ends.
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
dir=$(mktemp -d /tmp/daw-pw.XXXXXX)
export XDG_RUNTIME_DIR="$dir" PIPEWIRE_RUNTIME_DIR="$dir" PIPEWIRE_REMOTE=pipewire-0
export DAW_TEST_PIPEWIRE=1
unset PULSE_SERVER

pipewire -c "$here/tools/pw-private.conf" >"$dir/pipewire.log" 2>&1 &
pw=$!

# the clients' side: the system client.conf plus a drop-in giving a
# stream its ports (with no session manager, nothing else does)
mkdir -p "$dir/conf/client.conf.d"
cp /usr/share/pipewire/client.conf "$dir/conf/"
echo 'stream.properties = { adapter.auto-port-config = { mode = dsp } }' \
  >"$dir/conf/client.conf.d/ports.conf"
export PIPEWIRE_CONFIG_DIR="$dir/conf"
linker=
cleanup() {
  [ -n "$linker" ] && kill "$linker" 2>/dev/null
  kill "$pw" 2>/dev/null
  wait "$pw" 2>/dev/null || true
  rm -rf "$dir"
}
trap cleanup EXIT INT TERM

i=0
while [ ! -S "$dir/pipewire-0" ]; do
  i=$((i + 1))
  if [ $i -gt 50 ] || ! kill -0 "$pw" 2>/dev/null; then
    echo "pw-private: PipeWire didn't start:" >&2
    cat "$dir/pipewire.log" >&2
    exit 1
  fi
  sleep 0.1
done

# ctui-daw*:output_FL -> daw-test-sink:playback_FL, ..._FR
(
  while kill -0 "$pw" 2>/dev/null; do
    for port in $(pw-link -o 2>/dev/null | grep '^ctui-daw' || true); do
      pw-link "$port" "daw-test-sink:playback_${port##*_}" 2>/dev/null || true
    done
    sleep 0.05
  done
) &
linker=$!

"$@"
