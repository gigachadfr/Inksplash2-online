#!/bin/bash
# Builds the Linux kit of the installer (inksplash2-linuxkit-N.tar.xz, GitHub release, manifest.json "linuxkit"): what
# tools/install/setup.py needs to build the game on any Linux PC (glibc 2.35 or newer), with nothing from the distribution:
#   toolchain/  clang, clang++, lld, llvm-ar (official LLVM 23.1.5 release, trimmed)
#   sysroot/    Ubuntu 22.04 headers and libraries (glibc 2.35, libstdc++ 12, Vulkan loader, X11 / Wayland / audio headers)
#               made by ubuntu_sysroot.py from the Ubuntu archive
#   deps/       sdl3-install (shared, shipped with the game as lib/libSDL3.so.0), opus-install, vulkan-headers
#   syslib/     lib/libvpx.a, libshaderc_combined.a, libssl.a, libcrypto.a (static) and include/ (shaderc headers)
# Also builds a static SDL3 for the launcher (not in the kit): $WORK/release/sdl3-static-linux.
# Built with the kit's own clang against the sysroot. Sources (sha256 checked):
#   $WORK/release/kitsrc/LLVM-23.1.5-Linux-X64.tar.xz, $WORK/deps/SDL3-3.2.30.tar.gz, $WORK/deps/vulkan-headers,
#   $WORK/windeps/src/{opus-1.5.2,libvpx-1.14.1,openssl-3.0.15}.tar.gz and shaderc/ (google/shaderc with third_party/)
# usage: build_linuxkit.sh [kit number]   (default 1)  -> $WORK/release/out/inksplash2-linuxkit-N.tar.xz
set -euo pipefail
N="${1:-1}"
HERE="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
WORK="${WORK:-$HOME/Documents/splat/work}"
R="$WORK/release"
NAME="inksplash2-linuxkit-$N"
KIT="$R/kit/$NAME"
B="$R/kitbuild"
OUT="$R/out"
J=$(nproc)
mkdir -p "$KIT" "$B" "$OUT"

sha256sum -c --quiet - <<SUMS
f72edb0b36580ece7f52e23858f00c18fad4e87395ea7ad05d7e55c39f8fc78a  $R/kitsrc/LLVM-23.1.5-Linux-X64.tar.xz
4c3b09330d866dc52eb65b66259a6684ad387252ca8c57901b3a2b534eb42e3d  $WORK/deps/SDL3-3.2.30.tar.gz
65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1  $WORK/windeps/src/opus-1.5.2.tar.gz
901747254d80a7937c933d03bd7c5d41e8e6c883e0665fadcb172542167c7977  $WORK/windeps/src/libvpx-1.14.1.tar.gz
23c666d0edf20f14249b3d8f0368acaee9ab585b09e1de82107c66e1f3ec9533  $WORK/windeps/src/openssl-3.0.15.tar.gz
SUMS

# ---- sysroots: the full one builds the libraries (SDL3 needs the X11 / Wayland / audio headers), the kit's one only has
# what the game links against (glibc, libstdc++ 12, the Vulkan loader)
if [ ! -f "$B/sysroot-full/PACKAGES.txt" ]; then
  echo "== sysroot (Ubuntu 22.04, full)"
  python3 -I "$HERE/ubuntu_sysroot.py" "$B/sysroot-full" "$R/debcache"
fi
if [ ! -f "$KIT/sysroot/PACKAGES.txt" ]; then
  echo "== sysroot (Ubuntu 22.04, kit)"
  python3 -I "$HERE/ubuntu_sysroot.py" "$KIT/sysroot" "$R/debcache" libc6-dev linux-libc-dev libgcc-12-dev libstdc++-12-dev libvulkan-dev
  find "$KIT/sysroot" \( -name 'lib*san.*' -o -name 'lib*san.so*' -o -name 'libhwasan*' \) -delete
fi
SR="$B/sysroot-full"

# ---- toolchain: everything the libraries' builds use here; the kit gets clang, lld and llvm-ar, stripped
if [ ! -x "$B/toolchain/bin/clang" ]; then
  echo "== toolchain (LLVM 23.1.5)"
  rm -rf "$B/llvm" && mkdir -p "$B/llvm"
  L=LLVM-23.1.5-Linux-X64
  tar -xf "$R/kitsrc/$L.tar.xz" -C "$B/llvm" $L/bin/clang-23 $L/bin/clang $L/bin/clang++ $L/bin/lld $L/bin/ld.lld \
      $L/bin/llvm-ar $L/bin/llvm-ranlib $L/bin/llvm-strip $L/bin/llvm-objcopy $L/bin/llvm-nm $L/lib/clang/23/include
  rm -rf "$B/toolchain" && mv "$B/llvm/$L" "$B/toolchain"
fi
if [ ! -x "$KIT/toolchain/bin/clang" ]; then
  mkdir -p "$KIT/toolchain/bin" "$KIT/toolchain/lib/clang/23"
  for f in clang-23 lld llvm-ar; do "$B/toolchain/bin/llvm-strip" -o "$KIT/toolchain/bin/$f" "$B/toolchain/bin/$f"; done
  ln -sf clang-23 "$KIT/toolchain/bin/clang"; ln -sf clang-23 "$KIT/toolchain/bin/clang++"
  ln -sf lld "$KIT/toolchain/bin/ld.lld"; ln -sf llvm-ar "$KIT/toolchain/bin/llvm-ranlib"
  cp -r "$B/toolchain/lib/clang/23/include" "$KIT/toolchain/lib/clang/23/"
fi
TC="$B/toolchain/bin"
CC="$TC/clang --target=x86_64-linux-gnu --sysroot=$SR"
CXX="$TC/clang++ --target=x86_64-linux-gnu --sysroot=$SR"
FLAGS="-O2 -fPIC"
export PKG_CONFIG_SYSROOT_DIR="$SR"
export PKG_CONFIG_LIBDIR="$SR/usr/lib/x86_64-linux-gnu/pkgconfig:$SR/usr/share/pkgconfig"
export PKG_CONFIG_PATH=

cat > "$B/kit.cmake" <<EOF
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_SYSROOT "$SR")
set(CMAKE_C_COMPILER "$TC/clang")
set(CMAKE_CXX_COMPILER "$TC/clang++")
set(CMAKE_C_COMPILER_TARGET x86_64-linux-gnu)
set(CMAKE_CXX_COMPILER_TARGET x86_64-linux-gnu)
set(CMAKE_AR "$TC/llvm-ar")
set(CMAKE_RANLIB "$TC/llvm-ranlib")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-fuse-ld=lld")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-fuse-ld=lld")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-fuse-ld=lld")
set(CMAKE_FIND_ROOT_PATH "$SR")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
EOF
CM="cmake -G Ninja -DCMAKE_TOOLCHAIN_FILE=$B/kit.cmake -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS=-O2 -DCMAKE_CXX_FLAGS=-O2 -DCMAKE_POSITION_INDEPENDENT_CODE=ON"
D="$KIT/deps"
mkdir -p "$D" "$KIT/syslib/lib" "$KIT/syslib/include"

# ---- SDL3: shared for the game, static for the launcher (same options as tools/linux/build_deps.sh)
SDLOPTS="-DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_INSTALL_TESTS=OFF -DSDL_X11=ON -DSDL_WAYLAND=ON -DSDL_PIPEWIRE=ON
  -DSDL_PULSEAUDIO=ON -DSDL_ALSA=ON -DSDL_HIDAPI=ON -DSDL_HIDAPI_LIBUSB=OFF -DSDL_LIBUDEV=ON -DSDL_DBUS=ON -DSDL_VULKAN=ON
  -DSDL_KMSDRM=ON -DSDL_OPENGL=ON -DSDL_OPENGLES=ON -DSDL_JACK=OFF -DSDL_SNDIO=OFF -DSDL_OSS=OFF -DSDL_UNIX_CONSOLE_BUILD=OFF
  -DSDL_LIBDECOR=ON"
if [ ! -f "$D/sdl3-install/lib/libSDL3.so.0" ] || [ ! -f "$R/sdl3-static-linux/lib/libSDL3.a" ]; then
  echo "== SDL3 3.2.30"
  rm -rf "$B/SDL3-3.2.30" && tar -xf "$WORK/deps/SDL3-3.2.30.tar.gz" -C "$B"
  $CM -S "$B/SDL3-3.2.30" -B "$B/sdl3-shared" -DCMAKE_INSTALL_PREFIX="$D/sdl3-install" -DSDL_SHARED=ON -DSDL_STATIC=OFF $SDLOPTS > "$B/sdl3-shared.log"
  ninja -C "$B/sdl3-shared" -j$J install >> "$B/sdl3-shared.log"
  $CM -S "$B/SDL3-3.2.30" -B "$B/sdl3-static" -DCMAKE_INSTALL_PREFIX="$R/sdl3-static-linux" -DSDL_SHARED=OFF -DSDL_STATIC=ON $SDLOPTS > "$B/sdl3-static.log"
  ninja -C "$B/sdl3-static" -j$J install >> "$B/sdl3-static.log"
  grep -E "^-- +(SDL_(X11|WAYLAND|PIPEWIRE|PULSEAUDIO|ALSA|LIBUDEV|DBUS|KMSDRM|LIBDECOR)) " "$B/sdl3-shared.log" | head -20 || true
fi

# ---- Opus
if [ ! -f "$D/opus-install/lib/libopus.a" ]; then
  echo "== Opus 1.5.2"
  rm -rf "$B/opus" && mkdir -p "$B/opus" && tar -xf "$WORK/windeps/src/opus-1.5.2.tar.gz" -C "$B/opus" --strip-components=1
  $CM -S "$B/opus" -B "$B/opus/build" -DCMAKE_INSTALL_PREFIX="$D/opus-install" -DBUILD_SHARED_LIBS=OFF -DOPUS_BUILD_PROGRAMS=OFF \
    -DOPUS_BUILD_TESTING=OFF -DOPUS_INSTALL_PKG_CONFIG_MODULE=OFF -DOPUS_INSTALL_CMAKE_CONFIG_MODULE=OFF > "$B/opus.log"
  ninja -C "$B/opus/build" -j$J install >> "$B/opus.log"
fi

# ---- Vulkan-Headers 1.4.357 (headers only)
if [ ! -f "$D/vulkan-headers/include/vulkan/vulkan_core.h" ]; then
  rm -rf "$D/vulkan-headers" && cp -r "$WORK/deps/vulkan-headers" "$D/vulkan-headers"
fi

# ---- libvpx (VP9 movies)
if [ ! -f "$KIT/syslib/lib/libvpx.a" ]; then
  echo "== libvpx 1.14.1"
  rm -rf "$B/vpx" && mkdir -p "$B/vpx" && tar -xf "$WORK/windeps/src/libvpx-1.14.1.tar.gz" -C "$B/vpx" --strip-components=1
  (cd "$B/vpx" && CC="$CC" CXX="$CXX" LD="$CC" AR="$TC/llvm-ar" STRIP="$TC/llvm-strip" NM="$TC/llvm-nm" \
     LDFLAGS="-fuse-ld=lld" ./configure --target=x86_64-linux-gcc --as=nasm --prefix="$B/vpx-install" --enable-static --disable-shared \
     --enable-pic --disable-examples --disable-tools --disable-docs --disable-unit-tests --enable-vp9 --disable-vp8-encoder \
     --disable-vp9-encoder > "$B/vpx.log" && make -j$J >> "$B/vpx.log" && make install >> "$B/vpx.log")
  cp "$B/vpx-install/lib/libvpx.a" "$KIT/syslib/lib/"
fi
[ -d "$KIT/syslib/include/vpx" ] || cp -r "$B/vpx-install/include/vpx" "$KIT/syslib/include/"

# ---- OpenSSL (TLS to the Inksplash2 server; static: no dependency on the system's libssl version)
if [ ! -f "$KIT/syslib/lib/libssl.a" ]; then
  echo "== OpenSSL 3.0.15"
  rm -rf "$B/ossl" && mkdir -p "$B/ossl" && tar -xf "$WORK/windeps/src/openssl-3.0.15.tar.gz" -C "$B/ossl" --strip-components=1
  (cd "$B/ossl" && CC="$CC" AR="$TC/llvm-ar" RANLIB="$TC/llvm-ranlib" LDFLAGS="-fuse-ld=lld" \
     ./Configure linux-x86_64 --prefix="$B/ossl-install" --libdir=lib no-shared no-tests > "$B/ossl.log" \
     && make -j$J build_libs >> "$B/ossl.log" && make install_dev >> "$B/ossl.log")
  cp "$B/ossl-install/lib/libssl.a" "$B/ossl-install/lib/libcrypto.a" "$KIT/syslib/lib/"
  # (the headers: the sysroot has none of OpenSSL's, the game includes <openssl/ssl.h>)
  rm -rf "$KIT/syslib/include/openssl" && cp -r "$B/ossl-install/include/openssl" "$KIT/syslib/include/"
fi

# ---- shaderc (GLSL -> SPIR-V at run time), one combined static archive
if [ ! -f "$KIT/syslib/lib/libshaderc_combined.a" ]; then
  echo "== shaderc"
  $CM -S "$WORK/windeps/src/shaderc" -B "$B/shaderc" -DSHADERC_SKIP_TESTS=ON -DSHADERC_SKIP_EXAMPLES=ON -DSHADERC_SKIP_COPYRIGHT_CHECK=ON \
    -DSPIRV_SKIP_TESTS=ON -DSPIRV_SKIP_EXECUTABLES=ON -DENABLE_GLSLANG_BINARIES=OFF -DSPIRV_TOOLS_BUILD_STATIC=ON -DSHADERC_ENABLE_SHARED_CRT=OFF \
    -DPython3_EXECUTABLE="$(command -v python3)" > "$B/shaderc.log"
  ninja -C "$B/shaderc" -j$J shaderc_combined >> "$B/shaderc.log"
  cp "$B/shaderc/libshaderc/libshaderc_combined.a" "$KIT/syslib/lib/"
  rm -rf "$KIT/syslib/include/shaderc" && cp -r "$WORK/windeps/src/shaderc/libshaderc/include/shaderc" "$KIT/syslib/include/"
fi

# ---- licenses, readme, archive
cat > "$KIT/README.txt" <<EOF
Inksplash2 Linux kit $N: the build tools of the Inksplash2 installer (tools/install/setup.py). No game code.
toolchain/: LLVM 23.1.5 (Apache-2.0 WITH LLVM-exception)   sysroot/: Ubuntu 22.04 packages (list: sysroot/PACKAGES.txt;
their licenses: sysroot/usr/share/doc is not kept, see https://packages.ubuntu.com)   deps/: SDL3 3.2.30 (zlib), Opus 1.5.2 (BSD),
Vulkan-Headers 1.4.357 (Apache-2.0 / MIT)   syslib/: libvpx 1.14.1 (BSD), OpenSSL 3.0.15 (Apache-2.0), shaderc + glslang + SPIRV-Tools (Apache-2.0 / BSD)
Built by tools/release/build_linuxkit.sh.
EOF
echo "== archive"
tar -C "$R/kit" -cf - "$NAME" | xz -T0 -6 > "$OUT/$NAME.tar.xz.part"
mv "$OUT/$NAME.tar.xz.part" "$OUT/$NAME.tar.xz"
du -sh "$KIT"/* "$OUT/$NAME.tar.xz"
sha256sum "$OUT/$NAME.tar.xz"
