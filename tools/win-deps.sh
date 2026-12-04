#!/bin/sh
# win-deps.sh: the codecs cross-built for Windows (clang targeting
# x86_64-w64-mingw32, static), into a prefix of our own:
# ~/.cache/ctui-daw/mingw/ (include/, lib/, lib/pkgconfig/). `make WIN=1`
# finds them there. The versions are the ones this machine's packages have;
# each tarball is checked against its hash before it's unpacked.
#
#   tools/win-deps.sh          build what isn't built yet
#   tools/win-deps.sh clean    remove the prefix's builds (not the downloads)
set -eu

ROOT=${WIN_DEPS:-$HOME/.cache/ctui-daw/mingw}
DL=$ROOT/dl
SRC=$ROOT/src
PREFIX=$ROOT
TARGET=x86_64-w64-mingw32
# the codecs' own floats under the same rule as ours: no contraction;
# FLAC's headers static, not a DLL's imports (libsndfile includes them)
CFLAGS_DEPS="-O2 -ffp-contract=off -DFLAC__NO_DLL"

if [ "${1:-}" = clean ]; then
  rm -rf "${SRC:?}" "${PREFIX:?}/include" "${PREFIX:?}/lib" "${PREFIX:?}/bin" \
    "$PREFIX/share" "$PREFIX/toolchain.cmake"
  exit 0
fi

mkdir -p "$DL" "$SRC"

fetch() { # url sha256 [name: the url's own file name otherwise]
  f=$DL/${3:-$(basename "$1")}
  [ -f "$f" ] || curl -fsSL -o "$f.part" "$1" && { [ ! -f "$f.part" ] || mv "$f.part" "$f"; }
  echo "$2  $f" | sha256sum -c --quiet - || {
    echo "win-deps: $f: wrong hash" >&2
    exit 1
  }
}

unpack() { # tarball dir
  [ -d "$SRC/$2" ] || tar -C "$SRC" -xf "$DL/$1"
}

TC=$PREFIX/toolchain.cmake
cat >"$TC" <<EOF
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER clang)
set(CMAKE_C_COMPILER_TARGET $TARGET)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_CXX_COMPILER_TARGET $TARGET)
set(CMAKE_RC_COMPILER llvm-rc)
set(CMAKE_FIND_ROOT_PATH $PREFIX /usr/$TARGET)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
EOF

cmake_build() { # dir [cmake options...]
  d=$1
  shift
  [ -f "$SRC/$d/.built" ] && return 0
  echo "win-deps: $d" >&2
  cmake -S "$SRC/$d" -B "$SRC/$d/build-win" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_FLAGS_RELEASE="$CFLAGS_DEPS" \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_PREFIX_PATH="$PREFIX" \
    -DBUILD_SHARED_LIBS=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
    -DBUILD_TESTING=OFF "$@" >"$SRC/$d/build-win.log" 2>&1 ||
    { tail -30 "$SRC/$d/build-win.log" >&2; exit 1; }
  { cmake --build "$SRC/$d/build-win" &&
    cmake --install "$SRC/$d/build-win"; } >>"$SRC/$d/build-win.log" 2>&1 ||
    { tail -30 "$SRC/$d/build-win.log" >&2; exit 1; }
  touch "$SRC/$d/.built"
}

XIPH=https://downloads.xiph.org/releases
fetch $XIPH/ogg/libogg-1.3.6.tar.xz \
  5c8253428e181840cd20d41f3ca16557a9cc04bad4a3d04cce84808677fa1061
fetch $XIPH/vorbis/libvorbis-1.3.7.tar.xz \
  b33cc4934322bcbf6efcbacf49e3ca01aadbea4114ec9589d1b1e9d20f72954b
fetch $XIPH/flac/flac-1.5.0.tar.xz \
  f2c1c76592a82ffff8413ba3c4a1299b6c7ab06c734dee03fd88630485c2b920
fetch $XIPH/opus/opus-1.6.1.tar.gz \
  6ffcb593207be92584df15b32466ed64bbec99109f007c82205f0194572411a1
fetch $XIPH/opus/opusfile-0.12.tar.gz \
  118d8601c12dd6a44f52423e68ca9083cc9f2bfe72da7a8c1acb22a80ae3550b
fetch https://github.com/libsndfile/libsndfile/releases/download/1.2.2/libsndfile-1.2.2.tar.xz \
  3799ca9924d3125038880367bf1468e53a1b7e3686a934f098b7e1d286cdb80e
# the window's (w2): Vulkan's headers, and the loader's exports for its
# import library (vulkan-1.dll is Windows' own, or the GPU driver's)
KG=https://github.com/KhronosGroup
VK=1.4.363
fetch $KG/Vulkan-Headers/archive/refs/tags/v$VK.tar.gz \
  cbaf687d3c59b9666fe080e7f8396b6b4f4d344a768ee6b337c59852f4526b68 Vulkan-Headers-$VK.tar.gz
fetch $KG/Vulkan-Loader/archive/refs/tags/v$VK.tar.gz \
  cc520304a4d8de9a6a1699553d6090aef0c25f87ef6cbc16b7c84ebd99093264 Vulkan-Loader-$VK.tar.gz

unpack libogg-1.3.6.tar.xz libogg-1.3.6
unpack libvorbis-1.3.7.tar.xz libvorbis-1.3.7
unpack flac-1.5.0.tar.xz flac-1.5.0
unpack opus-1.6.1.tar.gz opus-1.6.1
unpack opusfile-0.12.tar.gz opusfile-0.12
unpack libsndfile-1.2.2.tar.xz libsndfile-1.2.2
unpack Vulkan-Headers-$VK.tar.gz Vulkan-Headers-$VK
unpack Vulkan-Loader-$VK.tar.gz Vulkan-Loader-$VK

cmake_build libogg-1.3.6 -DINSTALL_DOCS=OFF
cmake_build libvorbis-1.3.7
cmake_build flac-1.5.0 -DBUILD_PROGRAMS=OFF -DBUILD_EXAMPLES=OFF \
  -DBUILD_DOCS=OFF -DBUILD_CXXLIBS=OFF -DINSTALL_MANPAGES=OFF \
  -DWITH_FORTIFY_SOURCE=OFF -DWITH_STACK_PROTECTOR=OFF
# and so for whoever includes FLAC's headers through its .pc (us)
grep -q FLAC__NO_DLL "$PREFIX/lib/pkgconfig/flac.pc" ||
  sed -i 's|^Cflags: \(.*\)|Cflags: \1 -DFLAC__NO_DLL|' "$PREFIX/lib/pkgconfig/flac.pc"
cmake_build opus-1.6.1 -DOPUS_BUILD_PROGRAMS=OFF -DOPUS_BUILD_TESTING=OFF \
  -DOPUS_FORTIFY_SOURCE=OFF -DOPUS_STACK_PROTECTOR=OFF
cmake_build libsndfile-1.2.2 -DBUILD_PROGRAMS=OFF -DBUILD_EXAMPLES=OFF \
  -DENABLE_CPACK=OFF -DENABLE_MPEG=OFF -DINSTALL_MANPAGES=OFF \
  -DBUILD_REGTEST=OFF -DENABLE_EXTERNAL_LIBS=ON

# opusfile: autotools upstream, four files without the http part
OF=$SRC/opusfile-0.12
if [ ! -f "$OF/.built" ]; then
  echo "win-deps: opusfile-0.12" >&2
  mkdir -p "$OF/build-win" "$PREFIX/include/opus"
  for f in info internal opusfile stream; do
    # shellcheck disable=SC2086 # the flags are words
    clang --target=$TARGET $CFLAGS_DEPS -I"$OF/include" \
      -I"$PREFIX/include" -I"$PREFIX/include/opus" \
      -c "$OF/src/$f.c" -o "$OF/build-win/$f.o"
  done
  llvm-ar rcs "$PREFIX/lib/libopusfile.a" "$OF"/build-win/*.o
  cp "$OF/include/opusfile.h" "$PREFIX/include/opus/"
  cat >"$PREFIX/lib/pkgconfig/opusfile.pc" <<EOF
prefix=$PREFIX
libdir=\${prefix}/lib
includedir=\${prefix}/include

Name: opusfile
Description: High-level Opus decoding library
Version: 0.12
Requires: ogg >= 1.3 opus >= 1.0.1
Libs: -L\${libdir} -lopusfile
Cflags: -I\${includedir}/opus
EOF
  touch "$OF/.built"
fi

if [ ! -f "$SRC/Vulkan-Loader-$VK/.built" ]; then
  echo "win-deps: vulkan $VK" >&2
  mkdir -p "$PREFIX/include" "$PREFIX/lib"
  rm -rf "${PREFIX:?}/include/vulkan" "${PREFIX:?}/include/vk_video"
  cp -r "$SRC/Vulkan-Headers-$VK/include/vulkan" \
    "$SRC/Vulkan-Headers-$VK/include/vk_video" "$PREFIX/include/"
  llvm-dlltool -m i386:x86-64 -D vulkan-1.dll \
    -d "$SRC/Vulkan-Loader-$VK/loader/vulkan-1.def" -l "$PREFIX/lib/libvulkan-1.a"
  touch "$SRC/Vulkan-Loader-$VK/.built"
fi

echo "win-deps: done ($PREFIX)" >&2
