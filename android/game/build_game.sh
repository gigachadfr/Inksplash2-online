#!/bin/bash
# The game for Android, two libraries: the runtime, libinksplash2.so, which goes in the APK (../build.sh, GAME=), and libgame.so, the code
# generated from the player's own files, never in the repository, never in the APK. The players' PCs make the second one with
# tools/install/android.py; here it is for tests, and for Waydroid (x86_64).
# usage: NDK=... LIBS=(build_libs.sh's OUT) GEN=(<install>/work/gen) OUT=... build_game.sh arm64-v8a|x86_64 [rt|gen|link|game|all]   (link: the runtime; game: libgame.so)
# (EXTRA: more objects for the link, for tests)
set -uo pipefail
ABI=$1; WHAT=${2:-all}; HERE=$(cd "$(dirname "$(readlink -f "$0")")" && pwd); export R=$(cd "$HERE/../../baseline/inksplash2-runtime/runtime" && pwd)
: "${NDK:?}" "${LIBS:?}" "${GEN:?}" "${OUT:?}"; export GEN; J=${JOBS:-5}; HDR=${HDR:-$HOME/Documents/splat/work/deps/vulkan-headers/include}
case $ABI in arm64-v8a) T=aarch64-linux-android; M=-march=armv8.2-a;; x86_64) T=x86_64-linux-android; M=-march=x86-64-v3;; *) echo "abi?"; exit 1;; esac
export TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin L=$LIBS/$ABI; export O=$OUT/$ABI; export CXX=$TC/${T}33-clang++ CC=$TC/${T}33-clang; mkdir -p "$O/gen" "$O/sdk" "$O/rt"
BASE="-O2 $M -fPIC -Wno-everything -pthread -ffile-prefix-map=${R%/*}/= -I$L/include"
A=; [ $ABI = arm64-v8a ] && A="-include $HERE/rt_arm64.h"   # (the generated code only)
export CXXF="-std=c++20 -fno-exceptions $BASE -I$R/linux -I$R" GENF="$A" CF="-std=gnu17 $BASE -I$R/linux -I$R/nvn"; export VKF="$CF -I$HDR -I$R/linux/vmashim -include $R/linux/compat_posix.h"
one() { f=$1; o=$2; [ "$o" -nt "$f" ] && [ -z "${FORCE:-}" ] && exit 0
  case $f in "$GEN"/*) c="$CXX $CXXF $GENF";; *.cpp) c="$CXX $CXXF";; */vulkan/*|*/maxwell/*|*shim_sdl3*) c="$CC $VKF";; *) c="$CC $CF";; esac
  $c -c "$f" -o "$o" 2> "$o.err" && { echo "ok $o"; rm -f "$o.err"; } || { rm -f "$o"; echo "FAIL $f"; head -3 "$o.err"; }; }
export -f one; S=$(date +%s)
if [[ $WHAT = all || $WHAT = gen ]]; then { ls -S "$GEN"/main/*.cpp | sed "s#.*/\(.*\)\.cpp#& $O/gen/\1.o#"; ls -S "$GEN"/sdk/*.cpp | sed "s#.*/\(.*\)\.cpp#& $O/sdk/\1.o#"; } | nice -n 15 xargs -P $J -L1 bash -c 'one $0 $1' > "$O/gen.log"; echo "gen: $(ls "$O"/gen/*.o "$O"/sdk/*.o | wc -l) files, $(grep -c FAIL "$O/gen.log") failed, $(( $(date +%s) - S )) s"; grep -A3 FAIL "$O/gen.log"; fi
if [[ $WHAT = all || $WHAT = rt ]]; then rm -f "$O"/rt/*.o   # (small, and their headers change: always all of them)
  { ls "$R"/*.cpp "$R"/linux/plat_posix.cpp "$R"/linux/shim_sdl3.c "$R"/nvn/vulkan/*.c "$R"/nvn/maxwell/*.c "$R"/nvn/*.c | grep -v 'backend_null\|shim_win'; } | sed "s#.*/\(.*\)\.c[p]*\$#& $O/rt/\1.o#" | nice xargs -P $J -L1 bash -c 'one $0 $1' > "$O/rt.log"; echo "rt: $(ls "$O"/rt/*.o | wc -l) files, $(grep -c FAIL "$O/rt.log") failed"; grep -A3 FAIL "$O/rt.log"; fi
if [[ $WHAT = all || $WHAT = link ]]; then
  printf '{ global: main; Java_*; %s local: *; };\n' "$(sed 's/$/;/' "$HERE/exports.txt" | tr '\n' ' ')" > "$O/exports.map"
  $CXX -shared -fuse-ld=lld -static-libstdc++ -Wl,-z,max-page-size=16384 -Wl,-soname,libinksplash2.so -Wl,--no-undefined -Wl,--gc-sections -Wl,--version-script="$O/exports.map" -o "$O/libinksplash2.so" "$O"/rt/*.o ${EXTRA:-} \
    -L"$L/lib" -lSDL3 "$L"/lib/{libssl,libcrypto,libopus,libvpx,libshaderc_combined}.a -lvulkan -llog -landroid -ldl -lm > "$O/link.log" 2>&1 && ls -la "$O/libinksplash2.so" || { echo "link failed"; grep -m12 error "$O/link.log"; }; fi
if [[ $WHAT = all || $WHAT = game ]]; then
  $CXX $CXXF -c "$HERE/game_abi.cpp" -o "$O/game_abi.o" && $CXX -shared -fuse-ld=lld -static-libstdc++ -Wl,-z,max-page-size=16384 -Wl,-soname,libgame.so -Wl,-Bsymbolic -o "$O/libgame.so" "$O"/gen/*.o "$O"/sdk/*.o "$O/game_abi.o" -L"$O" -linksplash2 -lm > "$O/game.log" 2>&1 && ls -la "$O/libgame.so" || { echo "link failed"; grep -m12 error "$O/game.log"; }; fi
