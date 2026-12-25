#!/bin/bash
# Builds the Inksplash2 launcher / install wizard (baseline/inksplash2-runtime/launcher), one self-contained program.
#   build_launcher.sh dev      this PC's compiler, SDL3 of work/deps/sdl3-install (shared): local tests only
#   build_launcher.sh linux    the Linux kit (clang + glibc 2.35 sysroot) and a static SDL3 -> Inksplash2-Setup-linux
#   build_launcher.sh windows  llvm-mingw and a static SDL3 -> Inksplash2-Setup.exe
# Environment: WORK (default ~/Documents/splat/work), OUT (default $WORK/release/out), KIT (the unpacked Linux kit),
# SDL_STATIC_LINUX / SDL_STATIC_WIN (static SDL3 installs), LLVM_MINGW (default $WORK/llvm-mingw).
# Third-party sources ($WORK/release/launcherdeps, fetched by hand, sha256 below): Dear ImGui 1.91.8, Inter 4.1, stb,
# Noto Sans JP Medium / Bold (notofonts/noto-cjk f8d1575, Sans/SubsetOTF/JP; OFL) cut down to the Japanese texts of
# launcher/i18n.txt with fonttools' pyftsubset.
set -euo pipefail
T="${1:?dev | linux | windows}"
HERE="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
SRC="$REPO/baseline/inksplash2-runtime/launcher"
WORK="${WORK:-$HOME/Documents/splat/work}"
D="${DEPS:-$WORK/release/launcherdeps}"
IM="$D/imgui-1.91.8"
OUT="${OUT:-$WORK/release/out}"
OBJ="$WORK/release/launcher-obj-$T"
mkdir -p "$OUT" "$OBJ"

( cd "$D" && sha256sum -c --quiet <<'EOF'
db3a2e02bfd6c269adf0968950573053d002f40bdfb9ef2e4a90bce804b0f286  imgui-1.91.8.tar.gz
9883fdd4a49d4fb66bd8177ba6625ef9a64aa45899767dde3d36aa425756b11e  Inter-4.1.zip
dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020  stb_image.h
5d89edc8bffd848f3e138b2a1dbec67aadbed591894bde16ade7c83dc233af9b  stb_image_write.h
f396a3b57256e4515be9cb41f7aac54766d654890082a9f1b5c2451b5c093d8a  notojp/NotoSansJP-Medium.otf
1b0edfb500b73a4fa8a4fcaae1bbbd403994e08e73e3e0da37e70d3853f42c5f  notojp/NotoSansJP-Bold.otf
EOF
)

# embedded files: fonts, icon (branding/app-icon.png, else the website's logo), the installer's manifest and update.py
# (the website's logo is a JPEG: made into a 256x256 PNG, and a Windows .ico, with ImageMagick)
ICON="$REPO/branding/app-icon.png"
[ -f "$ICON" ] || ICON="$REPO/server/cmd/inksplash2-server/site/static/logo.png"
mkdir -p "$OBJ/gen"
if [ "$ICON" -nt "$OBJ/gen/icon.png" ]; then
  magick "$ICON" -resize 256x256 -background none -gravity center -extent 256x256 "png32:$OBJ/gen/icon.png"
  magick "$OBJ/gen/icon.png" -define icon:auto-resize=256,128,64,48,32,16 "$OBJ/gen/app.ico"
  printf '1 ICON "app.ico"\n' > "$OBJ/gen/app.rc"
fi
ICON="$OBJ/gen/icon.png"
# texts: every line has its 8 columns and the same %s / %d in each; the Japanese font keeps only the characters they use
python3 -I - "$SRC/i18n.txt" "$OBJ/gen/jp-chars.txt" <<'PY'
import re, sys
chars = set('日本語 Русский Français Español')
for n, l in enumerate(open(sys.argv[1], encoding='utf-8'), 1):
    l = l.rstrip('\n')
    if not l.strip() or l.startswith('#'): continue
    f = l.split(' | ')
    if len(f) != 9: sys.exit(f'i18n.txt:{n}: {len(f)} columns, not 9')
    ph = [re.findall(r'%[sd]', x) for x in f[1:]]
    if any(p != ph[0] for p in ph): sys.exit(f'i18n.txt:{n}: {f[0]}: not the same %s / %d in every language')
    chars |= set(f[8])
open(sys.argv[2], 'w', encoding='utf-8').write(''.join(sorted(c for c in chars if ord(c) > 0x7e)))
PY
for w in Medium Bold; do
  if [ "$OBJ/gen/jp-chars.txt" -nt "$OBJ/gen/jp-$w.otf" ] || [ ! -f "$OBJ/gen/jp-$w.otf" ]; then
    pyftsubset "$D/notojp/NotoSansJP-$w.otf" --text-file="$OBJ/gen/jp-chars.txt" --output-file="$OBJ/gen/jp-$w.otf" \
      --layout-features='' --no-hinting --desubroutinize
  fi
done
python3 "$REPO/baseline/inksplash2-runtime/tools/gen_embed.py" "$OBJ/gen" \
  font_medium="$D/inter/extras/ttf/Inter-Medium.ttf" font_bold="$D/inter/extras/ttf/Inter-Bold.ttf" \
  font_black="$D/inter/extras/ttf/InterDisplay-Black.ttf" font_jp="$OBJ/gen/jp-Medium.otf" font_jp_bold="$OBJ/gen/jp-Bold.otf" \
  icon_png="$ICON" i18n_txt="$SRC/i18n.txt" \
  manifest_json="$REPO/tools/install/manifest.json" update_py="$REPO/tools/install/update.py"

VER="$(git -C "$REPO" rev-parse --short HEAD 2>/dev/null || echo dev)$(git -C "$REPO" diff --quiet 2>/dev/null || echo +)"
case "$T" in
  dev)
    CXX="${CXX:-clang++}"
    SDL="$WORK/deps/sdl3-install"
    CXXFLAGS="-O1 -g"
    LIBS="-L$SDL/lib -lSDL3 -Wl,-rpath,$SDL/lib -lpthread"
    EXE="$OUT/Inksplash2-dev"
    ;;
  linux)
    KIT="${KIT:?KIT=<unpacked linux kit>}"
    SDL="${SDL_STATIC_LINUX:-$KIT/deps/sdl3-static}"
    CXX="$KIT/toolchain/bin/clang++ --sysroot=$KIT/sysroot --target=x86_64-linux-gnu"
    CXXFLAGS="-O2 -ffunction-sections -fdata-sections"
    # (SDL3 loads X11 / Wayland / audio libraries at run time: only libc, libm and libdl are linked)
    LIBS="$SDL/lib/libSDL3.a -fuse-ld=lld -static-libstdc++ -static-libgcc -Wl,--gc-sections -Wl,-s -lpthread -ldl -lm"
    EXE="$OUT/Inksplash2-Setup-linux"
    ;;
  windows)
    LM="${LLVM_MINGW:-$(ls -d "$WORK"/llvm-mingw/llvm-mingw-*/ | head -1)}"
    SDL="${SDL_STATIC_WIN:-$WORK/release/sdl3-static-win}"
    if [ ! -f "$SDL/lib/libSDL3.a" ]; then   # (the official mingw release has only the DLL: a static one, cross-built)
      echo "== SDL3 3.2.30 (static, mingw)"
      SB="$WORK/release/sdl3-win-build"
      rm -rf "$SB" && mkdir -p "$SB" && tar -xf "$WORK/deps/SDL3-3.2.30.tar.gz" -C "$SB"
      echo "4c3b09330d866dc52eb65b66259a6684ad387252ca8c57901b3a2b534eb42e3d  $WORK/deps/SDL3-3.2.30.tar.gz" | sha256sum -c --quiet
      cat > "$SB/mingw.cmake" <<TC
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER "$LM/bin/x86_64-w64-mingw32-clang")
set(CMAKE_CXX_COMPILER "$LM/bin/x86_64-w64-mingw32-clang++")
set(CMAKE_RC_COMPILER "$LM/bin/x86_64-w64-mingw32-windres")
set(CMAKE_FIND_ROOT_PATH "$LM/x86_64-w64-mingw32")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
TC
      cmake -G Ninja -S "$SB/SDL3-3.2.30" -B "$SB/build" -DCMAKE_TOOLCHAIN_FILE="$SB/mingw.cmake" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$SDL" -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF > "$SB/cmake.log"
      ninja -C "$SB/build" install > "$SB/build.log"
    fi
    CXX="$LM/bin/x86_64-w64-mingw32-clang++"
    CXXFLAGS="-O2 -ffunction-sections -fdata-sections"
    "$LM/bin/x86_64-w64-mingw32-windres" -I"$OBJ/gen" "$OBJ/gen/app.rc" -O coff -o "$OBJ/app.res.o" 2>/dev/null || true
    LIBS="$SDL/lib/libSDL3.a -static -mwindows -Wl,--gc-sections -s -lsetupapi -lwinmm -limm32 -lversion -lole32 -loleaut32 -luuid -lshell32 -ladvapi32 -lgdi32 -luser32 -lcfgmgr32"
    EXE="$OUT/Inksplash2-Setup.exe"
    ;;
  *) echo "unknown target $T"; exit 1 ;;
esac
FLAGS="-std=c++17 $CXXFLAGS -I$IM -I$IM/backends -I$D -I$SDL/include -I$OBJ/gen -DIMGUI_DISABLE_OBSOLETE_FUNCTIONS"

objs=()
for f in $IM/imgui.cpp $IM/imgui_draw.cpp $IM/imgui_tables.cpp $IM/imgui_widgets.cpp \
         $IM/backends/imgui_impl_sdl3.cpp $IM/backends/imgui_impl_sdlrenderer3.cpp "$OBJ/gen/embed.cpp"; do
  o="$OBJ/$(basename "$f" .cpp).o"
  [ "$o" -nt "$f" ] || $CXX $FLAGS -c "$f" -o "$o" &
  objs+=("$o")
done
for f in main ui i18n platform wizard launcher_ui game move; do
  o="$OBJ/$f.o"
  $CXX $FLAGS -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -DINKSPLASH_LAUNCHER_VERSION="\"$VER\"" -c "$SRC/$f.cpp" -o "$o" &
  objs+=("$o")
done
wait
[ -f "$OBJ/app.res.o" ] && objs+=("$OBJ/app.res.o")
$CXX -o "$EXE" "${objs[@]}" $LIBS
ls -la "$EXE"
