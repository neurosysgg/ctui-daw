#!/bin/sh
# tools/winhost/check.sh DIR: vst3host.exe (DIR's) on the suites' plugin
# built for Windows (DIR/ctui-daw-test.vst3), under wine: its classes,
# its parameters and their texts, a sweep, a gain set at the first frame
# heard from it, its state after that change written -- and read back
# through a .vstpreset made of it. `make test-wine`.
set -eu
dir=$1
here=$(dirname "$0")
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
W() { "$here/run.sh" "$dir/vst3host.exe" "$dir/ctui-daw-test.vst3" "$@"; }
fail=0
ok() { if eval "$2"; then echo "  ok  $1"; else echo "  FAIL  $1"; fail=1; fi; }

W classes > "$tmp/classes"
ok "its classes listed, the ids as text (Windows' COM order turned)" \
  'grep -q "^C7D1A0E16A2B4C3D9E8F706152433A01	Audio Module Class	ctui-daw Test Gain$" "$tmp/classes"'
W params - > "$tmp/params"
ok "its parameters, the gain at 0 dB" 'grep -q "^0	Gain	dB	0.500000	0 steps	flags 1	0.0$" "$tmp/params"'
W sweep - 0 4 > "$tmp/sweep"
ok "the gain swept: -inf, -6.0, 0.0, 3.5, 6.0" \
  '[ "$(cut -f3 "$tmp/sweep" | tr "\n" " ")" = "-inf -6.0 0.0 3.5 6.0 " ]'
python3 -I - "$tmp/in.raw" <<'PY'
import struct, sys
open(sys.argv[1], "wb").write(b"".join(struct.pack("<ff", 0.25, -0.5) for _ in range(1000)))
PY
W proc - "$tmp/in.raw" "$tmp/out.raw" 0=0.25 2> "$tmp/proc.err"
ok "through it at 0.25 (-6 dB): halved from the first frame, latency 0" \
  'grep -q "^latency 0, 1000 frames" "$tmp/proc.err" && python3 -I -c "
import struct, sys
y = struct.unpack(\"<2000f\", open(\"$tmp/out.raw\", \"rb\").read())
sys.exit(not all(abs(y[2 * i] - 0.125) < 1e-7 and abs(y[2 * i + 1] + 0.25) < 1e-7 for i in range(1000)))"'
W state - "$tmp/state" 0=0.25
cid=$(grep "	ctui-daw Test Gain$" "$tmp/classes" | grep "Audio Module" | cut -f1)
python3 -I - "$tmp/state" "$tmp/set.vstpreset" "$cid" <<'PY'
import struct, sys
comp = open(sys.argv[1], "rb").read()
cid = sys.argv[3].encode()
head = b"VST3" + struct.pack("<i", 1) + cid
data_at = len(head) + 8
lst = b"List" + struct.pack("<i", 1) + b"Comp" + struct.pack("<qq", data_at, len(comp))
open(sys.argv[2], "wb").write(head + struct.pack("<q", data_at + len(comp)) + comp + lst)
PY
W params "$tmp/set.vstpreset" > "$tmp/params2"
ok "its state after the change, read back through a .vstpreset: -6.0" \
  'grep -q "^0	Gain	dB	0.250000	0 steps	flags 1	-6.0$" "$tmp/params2"'
exit $fail
