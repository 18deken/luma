#!/bin/bash
# Builds the torrent engine library the app loads when a torrent is first played:
#   tools/build-engine.sh webos  -> build/webos/libsbengine.so     (ARMv7 soft-float, glibc, libc++ inside)
#   tools/build-engine.sh mac    -> build/mac/libsbengine.dylib    (the Mac preview)
#   tools/build-engine.sh atv-arm64 -> build/atv-arm64-v8a/libsbengine.so    (Android TV, NDK, API 21, libc++ inside)
#   tools/build-engine.sh atv-armv7 -> build/atv-armeabi-v7a/libsbengine.so
# Engine: the torrent engine (its source and licence in the README's Credits) at a pinned commit, libtorrent 2.0.12, Boost
# 1.86, plus tools/engine/engine.patch (streaming window that frees far pieces from flash, live rate
# limits, verified pieces served from disk in 256 KB reads, no UPnP/NAT-PMP, a window that scales down to
# 24 MB and can change while playing, libtorrent settings by name, payload deleted with its torrent). No OpenSSL: peer encryption works,
# HTTPS trackers do not. Sources and build folders live in $ORIGIN_BUILD/engine.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ORIGIN_BUILD="${ORIGIN_BUILD:-$HOME/origin-build}"   # the private build folder outside the repo: toolchain, SDK, sources, keys
OBREAL="$(cd "$ORIGIN_BUILD" 2>/dev/null && pwd -P || echo "$ORIGIN_BUILD")"   # (the build folder may be a link: compilers record its real path)
TARGET="${1:-webos}"
ED="${ENGINE_DIR:-$ROOT/tools/engine}"   # (Luma: the phone app builds its own engine, movil/tools/engine, with movil/src's interface)
EI="${ENGINE_INC:-$ROOT/src}"
W="${ENGINE_WORK:-$ORIGIN_BUILD/engine}"; mkdir -p "$W"
ZIG="${ZIG:-$ORIGIN_BUILD/zig-aarch64-macos-0.17.0/zig}"
COMMIT=99a1860
SRC="$W/src"
if [ ! -d "$SRC/.git" ]; then git clone -q https://github.com/NuvioMedia/nuvio-engine "$SRC"; fi
git -C "$SRC" checkout -q "$COMMIT"; git -C "$SRC" reset -q --hard "$COMMIT"; git -C "$SRC" clean -qfd -- src include tests cmake
git -C "$SRC" apply --whitespace=nowarn "$ED/engine.patch"
DEPS="${ENGINE_DEPS:-$W/deps}"; mkdir -p "$DEPS"
if [ ! -f "$DEPS/nuvio_boost-src/boost/version.hpp" ]; then
  curl -fsSL -o "$DEPS/boost.tar.bz2" https://archives.boost.io/release/1.86.0/source/boost_1_86_0.tar.bz2
  echo "1bed88e40401b2cb7a1f76d4bab499e352fa4d0c5f31c0dbae64e24d34d7513b  $DEPS/boost.tar.bz2" | shasum -a 256 -c -
  rm -rf "$DEPS/nuvio_boost-src"; mkdir -p "$DEPS/nuvio_boost-src"; tar -xjf "$DEPS/boost.tar.bz2" -C "$DEPS/nuvio_boost-src" --strip-components 1; rm -f "$DEPS/boost.tar.bz2"
fi
if [ ! -d "$DEPS/nuvio_libtorrent-src/.git" ]; then
  git clone -q https://github.com/arvidn/libtorrent.git "$DEPS/nuvio_libtorrent-src"
  git -C "$DEPS/nuvio_libtorrent-src" checkout -q 740a0b9aeabe00e762cc0efe4a0f27593db2550b
  git -C "$DEPS/nuvio_libtorrent-src" submodule update -q --init deps/try_signal
fi
case "$TARGET" in
  webos) ZT="-target arm-linux-gnueabi.${GLIBC:-2.17} -mcpu=cortex_a9-neon -mfloat-abi=softfp"; OUT="$ROOT/build/webos/libsbengine.so"; SYS=Linux; PROC=arm ;;   # soft-float ABI like the app; this compiler drops NEON from the assembler there, so libtorrent takes its portable paths
  mac)   ZT=""; OUT="$ROOT/build/mac/libsbengine.dylib"; SYS=Darwin; PROC=aarch64 ;;
  atv-arm64) ABI=arm64-v8a; TRIPLE=aarch64-linux-android24; OUT="${ENGINE_OUT:-$ROOT/build/atv-$ABI/libsbengine.so}" ;;
  atv-armv7) ABI=armeabi-v7a; TRIPLE=armv7a-linux-androideabi24; OUT="${ENGINE_OUT:-$ROOT/build/atv-$ABI/libsbengine.so}" ;;
  *) echo "unknown target $TARGET"; exit 1 ;;
esac
TC="$W/tc-$TARGET"; mkdir -p "$TC"
case "$TARGET" in atv-*)   # the NDK's own toolchain: c++_static, so the library needs no libc++_shared.so
  NDK="${NDK:-${ORIGIN_BUILD:-$HOME/origin-build}/android/sdk/ndk/27.2.12479018}"; NBIN="$NDK/toolchains/llvm/prebuilt/$(uname -s | tr "[:upper:]" "[:lower:]")-x86_64/bin"
  printf '#!/bin/sh\nexec "%s" --target=%s "$@"\n' "$NBIN/clang++" "$TRIPLE" > "$TC/c++"; chmod 755 "$TC/c++"
  TCARGS=(-DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI="$ABI" -DANDROID_PLATFORM=android-24 -DANDROID_STL=c++_static) ;;   # 24: libtorrent lists the network with getifaddrs (tools/engine/android_compat.c keeps it loading on 21-23)
*)
printf '#!/bin/sh\nexec "%s" cc %s "$@"\n' "$ZIG" "$ZT" > "$TC/cc"; printf '#!/bin/sh\nexec "%s" c++ %s "$@"\n' "$ZIG" "$ZT" > "$TC/c++"
printf '#!/bin/sh\nexec "%s" ar "$@"\n' "$ZIG" > "$TC/ar"; printf '#!/bin/sh\nexec "%s" ranlib "$@"\n' "$ZIG" > "$TC/ranlib"
chmod 755 "$TC/cc" "$TC/c++" "$TC/ar" "$TC/ranlib"
cat > "$TC/toolchain.cmake" <<T
set(CMAKE_SYSTEM_NAME $SYS)
set(CMAKE_SYSTEM_PROCESSOR $PROC)
set(CMAKE_C_COMPILER $TC/cc)
set(CMAKE_CXX_COMPILER $TC/c++)
set(CMAKE_AR $TC/ar)
set(CMAKE_RANLIB $TC/ranlib)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
T
TCARGS=(-DCMAKE_TOOLCHAIN_FILE="$TC/toolchain.cmake") ;;
esac
B="$W/build-$TARGET"
SSL=(-DCMAKE_DISABLE_FIND_PACKAGE_OpenSSL=ON); SSLLIB=()
if [ "$TARGET" = mac ]; then OSSL="$(brew --prefix openssl@3)"; SSL=(-DOPENSSL_ROOT_DIR="$OSSL"); SSLLIB=("$OSSL/lib/libssl.a" "$OSSL/lib/libcrypto.a"); export PKG_CONFIG_PATH="$OSSL/lib/pkgconfig"; fi   # the engine needs it on macOS (system trust store)
FL0="-ffunction-sections -fdata-sections -fvisibility=hidden -fvisibility-inlines-hidden -D_LARGEFILE64_SOURCE -D_LARGEFILE_SOURCE -D_FILE_OFFSET_BITS=64 -ffile-prefix-map=$HOME=/src -ffile-prefix-map=$ORIGIN_BUILD=/build -ffile-prefix-map=$OBREAL=/build -ffile-prefix-map=$ROOT=/app -ffile-prefix-map=$W=/engine"   # no local paths in the library (source names in asserts)
FL="$FL0"; case "$TARGET" in atv-*) FL="$FL -fexperimental-library" ;; esac   # the NDK's libc++ keeps std::jthread / stop_token behind this
if [ "$TARGET" = mac ]; then mkdir -p "$W/ossl3"; ln -sfn "$OSSL/include/openssl" "$W/ossl3/openssl"; FL="$FL -I$W/ossl3"; fi   # OpenSSL 3 ahead of the compiler's own /opt/homebrew/include (OpenSSL 4 there does not build the pinned libtorrent; the same folder given twice is dropped, hence the link)
[ "$TARGET" = mac ] && [ -n "${ENGINE_MAC_PREBUILT:-}" ] || cmake -S "$SRC" -B "$B" -G Ninja -DNUVIO_ENGINE_ENABLE_LIBTORRENT=ON -DNUVIO_ENGINE_BUILD_TESTS=OFF \
  -DFETCHCONTENT_SOURCE_DIR_NUVIO_BOOST="$DEPS/nuvio_boost-src" -DFETCHCONTENT_SOURCE_DIR_NUVIO_LIBTORRENT="$DEPS/nuvio_libtorrent-src" \
  "${TCARGS[@]}" -DCMAKE_BUILD_TYPE=MinSizeRel -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
  "${SSL[@]}" -DCMAKE_DISABLE_FIND_PACKAGE_GnuTLS=ON -DCMAKE_DISABLE_FIND_PACKAGE_LibGcrypt=ON \
  -DCMAKE_C_FLAGS="$FL" -DCMAKE_CXX_FLAGS="$FL" >/dev/null
if [ "$TARGET" = mac ] && [ -n "${ENGINE_MAC_PREBUILT:-}" ]; then B="$ENGINE_MAC_PREBUILT"   # the Mac preview only: archives built earlier (Homebrew's newer OpenSSL no longer compiles the pinned libtorrent)
else ninja -j "${ENGINE_JOBS:-4}" -C "$B" nuvio_engine; fi   # a few jobs: the Mac stays usable
mkdir -p "$(dirname "$OUT")"
LT="$B/_deps/nuvio_libtorrent-build/libtorrent-rasterbar.a"
COMPAT=""; case "$TARGET" in atv-*) "$NBIN/clang" --target="$TRIPLE" -fPIC -Os -fvisibility=hidden -c "$ED/android_compat.c" -o "$TC/android_compat.o"; COMPAT="$TC/android_compat.o" ;; esac   # (tools/engine/android_compat.c)
if [ "$TARGET" != mac ]; then
  echo '{ global: sbe_get; local: *; };' > "$TC/exports.map"
  "$TC/c++" -std=c++20 -Os -fPIC $FL -shared -I"$SRC/include" -I"$EI" "$ED/sbengine.cpp" \
    "$B/libnuvio_engine.a" "$LT" ${COMPAT:-} -Wl,--gc-sections $([ "$TARGET" = webos ] && echo -Wl,-T,"$ROOT/tools/webos-relocs.ld") -Wl,--version-script="$TC/exports.map" -Wl,--strip-all -Wl,-soname,libsbengine.so $([ "$TARGET" = webos ] && echo -lpthread || echo -static-libstdc++ -Wl,-z,max-page-size=16384 -Wl,--hash-style=both) -o "$OUT"   # (both hash tables: Android 5 and 6 load only the old one)
  if [ "$TARGET" = webos ]; then python3 "$ROOT/tools/relocs-check.py" "$OUT"; fi   # (webOS 3 starts it only with them together)
else
  "$TC/c++" -std=c++20 -Os $FL -shared -I"$SRC/include" -I"$EI" "$ED/sbengine.cpp" \
    "$B/libnuvio_engine.a" "$LT" "${SSLLIB[@]}" -framework Security -framework CoreFoundation -framework SystemConfiguration \
    -Wl,-dead_strip -o "$OUT"
fi
ls -l "$OUT"
