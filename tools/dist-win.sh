#!/bin/sh
# tools/dist-win.sh GUI.exe (`make WIN=1 dist-win`):
# ctui-daw-VERSION-windows-x64.zip in the repo's root, unpacked anywhere and
# run. ctui-daw.exe is the windowed program (GUI.exe), ctui-daw.com the
# console's: `ctui-daw` in a shell finds the .com first. VERSION has the
# commit after it unless HEAD is the release's tag, "-dirty" with changes not
# committed. The symbols of what's in it stay in build-win/dist/symbols/.
set -eu
gui=$1
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
deps=${WIN_DEPS:-$HOME/.cache/ctui-daw/mingw}
version=$(sed -n 's/^#define DAW_VERSION "\(.*\)"/\1/p' src/version.h)
if [ "$(git describe --tags --exact-match 2>/dev/null || true)" != "v$version" ]; then
  version=$version+$(git rev-parse --short HEAD)
fi
[ -z "$(git status --porcelain --untracked-files=no)" ] || version=$version-dirty
name=ctui-daw-$version-windows-x64
out=build-win/dist
rm -rf "$out"
mkdir -p "$out/$name/licenses" "$out/symbols"
dir=$out/$name

put() { # program, its name in the package
  cp "$1" "$out/symbols/$2"
  x86_64-w64-mingw32-strip -o "$dir/$2" "$1"
}
put "$gui" ctui-daw.exe
put ctui-daw.exe ctui-daw.com
put ctui-daw-vst3.exe ctui-daw-vst3.exe
cp -R presets docs "$dir/"
rm -f "$dir/docs/ctui-daw.1"
cp README.md CHANGELOG.md "$dir/"
# Notepad's: the page on Windows as text, CR LF
sed 's/$/\r/' docs/windows.md >"$dir/README.txt"
sed 's/$/\r/' LICENSE >"$dir/LICENSE.txt"

# what's linked in, each its licence whole; one missing stops the package
lic() { # NAME FILE
  [ -f "$2" ] || { echo "dist-win: no licence at $2" >&2; exit 1; }
  sed 's/\r*$/\r/' "$2" >"$dir/licenses/$1.txt"
}
one() { # PATTERN: the one file it matches
  # shellcheck disable=SC2086 # the pattern spreads
  set -- $1
  echo "$1"
}
src=$deps/src
lic libsndfile "$(one "$src/libsndfile-*/COPYING")"
lic flac "$(one "$src/flac-*/COPYING.Xiph")"
lic libogg "$(one "$src/libogg-*/COPYING")"
lic libvorbis "$(one "$src/libvorbis-*/COPYING")"
lic opus "$(one "$src/opus-*/COPYING")"
lic opusfile "$(one "$src/opusfile-*/COPYING")"
lic ctui vendor/ctui/LICENSE
lic c-udsp vendor/c-µdsp/LICENSE
lic vst3_c_api vendor/vst3_c_api/LICENSE.txt
lic jetbrains-mono vendor/ctui/src/vk/fonts/LICENSE.jetbrains-mono
lic mingw-w64 "${MINGW_LICENSE:-/usr/share/licenses/mingw-w64-crt/COPYING.MinGW-w64-runtime.txt}"
cat >"$dir/licenses/README.txt" <<TXT
What ctui-daw's programs have linked in, and its licence here. ctui-daw
itself is under the MIT license (LICENSE.txt).

libsndfile is under the GNU LGPL 2.1 and linked statically: ctui-daw's whole
source and its build are public (https://github.com/neurosysgg/ctui-daw,
"make WIN=1", tools/win-deps.sh for the libraries), so it can be built again
with another libsndfile. minimp3 is in the public domain (CC0).
TXT
sed -i 's/$/\r/' "$dir/licenses/README.txt"

python3 - "$out" "$name" <<'PY'
import pathlib
import sys
import zipfile

out, name = pathlib.Path(sys.argv[1]), sys.argv[2]
with zipfile.ZipFile(f"{name}.zip", "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for p in sorted((out / name).rglob("*")):
        if p.is_file():
            z.write(p, p.relative_to(out))
PY
echo "$name.zip"
