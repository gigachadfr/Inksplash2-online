#!/bin/bash
# Builds the third-party libraries of the Windows runtime with a mingw-w64 cross toolchain (run on Linux; the output is
# packaged for the Windows installer): opus, libvpx, OpenSSL (static, C API) and SDL3 (official mingw release).
# usage: build_windeps.sh <work dir>      (sources are expected in <work dir>/src, see the sha256 list below)
set -euo pipefail
W="$(readlink -f "$1")"; S="$W/src"; P="$W/prefix"; B="$W/build"
HOST=x86_64-w64-mingw32
J=$(nproc)
mkdir -p "$P" "$B"
cd "$S"
sha256sum -c - <<'SUMS'
65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1  opus-1.5.2.tar.gz
901747254d80a7937c933d03bd7c5d41e8e6c883e0665fadcb172542167c7977  libvpx-1.14.1.tar.gz
23c666d0edf20f14249b3d8f0368acaee9ab585b09e1de82107c66e1f3ec9533  openssl-3.0.15.tar.gz
5aace39ddf66bd490834498359528bd9f07434f1a0dab3a27ed0e3e254f7e1fa  SDL3-devel-3.2.30-mingw.tar.gz
SUMS

# SDL3: official mingw build
if [ ! -f "$P/lib/libSDL3.dll.a" ]; then
    rm -rf "$B/sdl3" && mkdir -p "$B/sdl3" && tar xf SDL3-devel-3.2.30-mingw.tar.gz -C "$B/sdl3"
    cp -r "$B/sdl3"/SDL3-3.2.30/x86_64-w64-mingw32/* "$P/"
fi
# opus
if [ ! -f "$P/lib/libopus.a" ]; then
    rm -rf "$B/opus" && mkdir -p "$B/opus" && tar xf opus-1.5.2.tar.gz -C "$B/opus" --strip-components=1
    (cd "$B/opus" && ./configure --host=$HOST --prefix="$P" --enable-static --disable-shared --disable-doc --disable-extra-programs \
        CFLAGS="-O2 -march=x86-64-v3" >/dev/null && make -j$J >/dev/null && make install >/dev/null)
fi
# libvpx (VP9 movies)
if [ ! -f "$P/lib/libvpx.a" ]; then
    rm -rf "$B/vpx" && mkdir -p "$B/vpx" && tar xf libvpx-1.14.1.tar.gz -C "$B/vpx" --strip-components=1
    (cd "$B/vpx" && CROSS=$HOST- ./configure --target=x86_64-win64-gcc --prefix="$P" --enable-static --disable-shared \
        --disable-examples --disable-tools --disable-docs --disable-unit-tests --enable-vp9 --disable-vp8-encoder \
        --disable-vp9-encoder >/dev/null && make -j$J >/dev/null && make install >/dev/null)
fi
# OpenSSL (TLS to the Inksplash2 server)
if [ ! -f "$P/lib64/libssl.a" ] && [ ! -f "$P/lib/libssl.a" ]; then
    rm -rf "$B/ossl" && mkdir -p "$B/ossl" && tar xf openssl-3.0.15.tar.gz -C "$B/ossl" --strip-components=1
    (cd "$B/ossl" && ./Configure mingw64 --cross-compile-prefix=$HOST- --prefix="$P" --libdir=lib no-shared no-tests >/dev/null && make -j$J build_libs >/dev/null && make install_dev >/dev/null)
fi
echo "Windows dependencies in $P"
