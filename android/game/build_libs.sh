#!/bin/bash
# The outside libraries the game needs, built for Android: SDL3 (shared), Opus, libvpx, OpenSSL, shaderc (static).
# The same sources and versions as the PC's kit (tools/release/build_linuxkit.sh), from $WORK.
# usage: NDK=... OUT=... build_libs.sh arm64-v8a|x86_64      -> $OUT/<abi>/{lib,include}, $OUT/java   (x86_64: for Waydroid)
set -euo pipefail
ABI=$1; NDK=${NDK:?the folder of the Android NDK}; OUT=${OUT:?where to build}; WORK=${WORK:-$HOME/Documents/splat/work}; J=${JOBS:-6}; API=33
case $ABI in arm64-v8a) T=aarch64-linux-android; OSSL=android-arm64; VPX=arm64-android-gcc; X=;; x86_64) T=x86_64-linux-android; OSSL=android-x86_64; VPX=x86_64-android-gcc; X=--as=nasm;; *) echo "abi?"; exit 1;; esac
TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin; P=$OUT/$ABI; B=$OUT/build-$ABI; mkdir -p "$P/lib" "$P/include" "$B"
sha256sum -c --quiet - <<SUMS
4c3b09330d866dc52eb65b66259a6684ad387252ca8c57901b3a2b534eb42e3d  $WORK/deps/SDL3-3.2.30.tar.gz
65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1  $WORK/windeps/src/opus-1.5.2.tar.gz
901747254d80a7937c933d03bd7c5d41e8e6c883e0665fadcb172542167c7977  $WORK/windeps/src/libvpx-1.14.1.tar.gz
23c666d0edf20f14249b3d8f0368acaee9ab585b09e1de82107c66e1f3ec9533  $WORK/windeps/src/openssl-3.0.15.tar.gz
SUMS
CM="cmake -G Ninja -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake -DANDROID_ABI=$ABI -DANDROID_PLATFORM=android-$API -DANDROID_STL=c++_static
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_INSTALL_PREFIX=$P -DCMAKE_INSTALL_LIBDIR=lib"
src() { rm -rf "${B:?}/$1"; mkdir -p "$B/$1"; tar -xf "$2" -C "$B/$1" --strip-components=1; }
if [ ! -f "$P/lib/libSDL3.so" ]; then echo "== SDL3"
  src sdl "$WORK/deps/SDL3-3.2.30.tar.gz"
  # (it goes in the APK: no folder of this PC in its messages)
  $CM -DCMAKE_C_FLAGS="-ffile-prefix-map=$B/=" -S "$B/sdl" -B "$B/sdl/b" -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_TEST_LIBRARY=OFF > "$B/sdl.log" 2>&1
  ninja -C "$B/sdl/b" -j$J install >> "$B/sdl.log" 2>&1; fi
[ -d "$OUT/java" ] || cp -r "$B/sdl/android-project/app/src/main/java" "$OUT/java"   # (SDL's side of the activity: ../build.sh)
if [ ! -f "$P/lib/libopus.a" ]; then echo "== Opus"
  src opus "$WORK/windeps/src/opus-1.5.2.tar.gz"
  $CM -DCMAKE_C_FLAGS="-ffile-prefix-map=$B/=" -S "$B/opus" -B "$B/opus/b" -DBUILD_SHARED_LIBS=OFF -DOPUS_BUILD_PROGRAMS=OFF -DOPUS_BUILD_TESTING=OFF > "$B/opus.log" 2>&1
  ninja -C "$B/opus/b" -j$J install >> "$B/opus.log" 2>&1; fi
if [ ! -f "$P/lib/libvpx.a" ]; then echo "== libvpx"
  src vpx "$WORK/windeps/src/libvpx-1.14.1.tar.gz"
  (cd "$B/vpx" && export CC=$TC/$T$API-clang CXX=$TC/$T$API-clang++ LD=$TC/$T$API-clang AS=$TC/$T$API-clang AR=$TC/llvm-ar STRIP=$TC/llvm-strip NM=$TC/llvm-nm && { [ -z "$X" ] || unset AS; } &&
     ./configure --target=$VPX $X --prefix="$P" --enable-static --disable-shared --enable-pic --disable-examples --disable-tools --disable-docs \
     --disable-unit-tests --enable-vp9 --disable-vp8-encoder --disable-vp9-encoder --disable-webm-io --disable-runtime-cpu-detect && make -j$J && make install) > "$B/vpx.log" 2>&1; fi
if [ ! -f "$P/lib/libssl.a" ]; then echo "== OpenSSL"
  src ossl "$WORK/windeps/src/openssl-3.0.15.tar.gz"
  (cd "$B/ossl" && export ANDROID_NDK_ROOT=$NDK PATH="$TC:$PATH" && ./Configure $OSSL -D__ANDROID_API__=$API --prefix=/inksplash2 --openssldir=/inksplash2 --libdir=lib no-shared no-tests && make -j$J build_libs &&
     make install_dev DESTDIR="$B/ossl-out" && cp -r "$B/ossl-out/inksplash2/." "$P/") > "$B/ossl.log" 2>&1; fi   # (these folders end up in the library: none of this PC)
if [ ! -f "$P/lib/libshaderc_combined.a" ]; then echo "== shaderc"
  $CM -S "$WORK/windeps/src/shaderc" -B "$B/shaderc" -DSHADERC_SKIP_TESTS=ON -DSHADERC_SKIP_EXAMPLES=ON -DSHADERC_SKIP_COPYRIGHT_CHECK=ON > "$B/shaderc.log" 2>&1
  ninja -C "$B/shaderc" -j$J libshaderc/libshaderc_combined.a >> "$B/shaderc.log" 2>&1; cp "$B/shaderc/libshaderc/libshaderc_combined.a" "$P/lib/"
  mkdir -p "$P/include/shaderc"; cp "$WORK"/windeps/src/shaderc/libshaderc/include/shaderc/*.h "$P/include/shaderc/"; fi
"$TC/llvm-strip" --strip-debug "$P/lib/libSDL3.so"; ls -la "$P/lib" | grep -E "\.a|\.so"
