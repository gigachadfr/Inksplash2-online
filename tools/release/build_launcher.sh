#!/bin/bash
# Builds the Inksplash2 launcher / install wizard (baseline/inksplash2-runtime/launcher), one self-contained program.
#   build_launcher.sh dev      this PC's compiler, SDL3 of work/deps/sdl3-install (shared): local tests only
#                              (SAN=address,undefined or thread OBJ=... OUT=...: a checked build)
#   TESTS=1 OBJ=... OUT=... build_launcher.sh linux | windows    with --shot / --script, to test there: never published
#   build_launcher.sh linux    the Linux kit (clang + glibc 2.35 sysroot) and a static SDL3 -> Inksplash2-Setup-linux
#   build_launcher.sh windows  llvm-mingw and a static SDL3 -> Inksplash2-Setup.exe
# Environment: WORK (default ~/Documents/splat/work), OUT (default $WORK/release/out), KIT (the unpacked Linux kit),
# SDL_STATIC_LINUX / SDL_STATIC_WIN (static SDL3 installs), LLVM_MINGW (default $WORK/llvm-mingw).
# Third-party sources ($WORK/release/launcherdeps, fetched by hand, sha256 below): Dear ImGui 1.92.9b, stb, dr_libs (public domain), Rubik (google/fonts
# e09ebe4, ofl/rubik; OFL), Inter 4.1 (OFL), Phosphor icons 2.1.2 (MIT), Noto Sans JP Medium / Bold (notofonts/noto-cjk f8d1575,
# Sans/SubsetOTF/JP; OFL). fonttools makes Rubik's three weights and cuts the icons down to those of launcher/icons.h, and the
# bold Japanese font to the texts of launcher/i18n.txt (the medium one is whole: the players' names).
# The Play page's picture: launcher/assets/play-background.jpg; without that file the launcher draws its own background.
set -euo pipefail
T="${1:?dev | linux | windows}"
HERE="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
SRC="$REPO/baseline/inksplash2-runtime/launcher"
WORK="${WORK:-$HOME/Documents/splat/work}"
D="${DEPS:-$WORK/release/launcherdeps}"
IM="$D/imgui-1.92.9b"
OUT="${OUT:-$WORK/release/out}"
OBJ="${OBJ:-$WORK/release/launcher2-obj-$T}"
mkdir -p "$OUT" "$OBJ"

( cd "$D" && sha256sum -c --quiet <<'EOF'
21d8a0a565e85dce943e375db00812c2f3f0ab21f3f0f7964e364a63422d7f99  imgui-1.92.9b.tar.gz
1b3a7437ba2af80e465e773ed60c5036d1ba6ace492d89046dbcf18fb31e4e88  rubik/Rubik-wght.ttf
10a0a1cb4f8156a420f9f84cf34c4e9871e58ed2ddea1f6a8079ad07243a7fb2  phosphor/Phosphor-Bold.ttf
a53f5d2630cab5e3b7536ecb9d69d71519a2190298c22b1f8d770dd37bc2940a  phosphor/Phosphor-Fill.ttf
9883fdd4a49d4fb66bd8177ba6625ef9a64aa45899767dde3d36aa425756b11e  Inter-4.1.zip
dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020  stb_image.h
5d89edc8bffd848f3e138b2a1dbec67aadbed591894bde16ade7c83dc233af9b  stb_image_write.h
f396a3b57256e4515be9cb41f7aac54766d654890082a9f1b5c2451b5c093d8a  notojp/NotoSansJP-Medium.otf
1b0edfb500b73a4fa8a4fcaae1bbbd403994e08e73e3e0da37e70d3853f42c5f  notojp/NotoSansJP-Bold.otf
63ad404f8ef7b46effd0ad467d3838252a5de5e777a823ecc6b779da11794183  dr_flac.h
05a30002bb6e9537d95d3ed2f9e742969908fa9d7bb019a8793d2afff92b6f8d  dr_mp3.h
927ffff228635c21e6e5d46bb954bc85fcbc4177ddc1c80e0921b0602fad2f3f  dr_wav.h
97a8febc738e6a29fafc8d8bc557c7f17ad3db7ba6544485f59395cc6008b764  stb_vorbis.c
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
# texts (the launcher's, and the website's that it shows too): every line has its 8 columns and the same %s / %d in each
SITE="$REPO/server/cmd/inksplash2-server/site/i18n.txt"
python3 -I - "$OBJ/gen" "$SITE" "$SRC/i18n.txt" "$SRC/icons.h" <<'PY'
import os, re, sys
gen, *texts, icons = sys.argv[1:]
chars = set('日本語 Русский Français Español')
def put(name, text):   # (written only when it changed: the fonts are not made again for nothing)
    p = os.path.join(gen, name)
    if not os.path.exists(p) or open(p, encoding='utf-8').read() != text: open(p, 'w', encoding='utf-8').write(text)
for path in texts:
    for n, l in enumerate(open(path, encoding='utf-8'), 1):
        l = l.rstrip('\n')
        if not l.strip() or l.startswith('#'): continue
        f = l.split(' | ')
        if len(f) != 9: sys.exit(f'{path}:{n}: {len(f)} columns, not 9')
        ph = [re.findall(r'%[sd]', x) for x in f[1:]]
        if any(p != ph[0] for p in ph): sys.exit(f'{path}:{n}: {f[0]}: not the same %s / %d in every language')
        chars |= set(f[8])
put('jp-chars.txt', ''.join(sorted(c for c in chars if ord(c) > 0x7e)))
put('icon-chars.txt', ''.join(sorted({bytes(int(h, 16) for h in re.findall(r'\\x([0-9a-f]{2})', l)).decode() for l in re.findall(r'"((?:\\x[0-9a-f]{2})+)"', open(icons).read())})))
PY
newer() { [ ! -f "$2" ] || [ "$1" -nt "$2" ]; }
G="$OBJ/gen"
for w in 500 700 900; do
  if newer "$D/rubik/Rubik-wght.ttf" "$G/rubik-$w.ttf"; then
    fonttools varLib.instancer -q "$D/rubik/Rubik-wght.ttf" "wght=$w" -o "$G/rubik-$w.all.ttf"
    pyftsubset "$G/rubik-$w.all.ttf" --unicodes='U+0020-024F,U+0300-036F,U+0400-052F,U+1E00-1EFF,U+2000-206F,U+20A0-20BF,U+2100-2122,U+2190-2193,U+2212,U+2026' \
      --output-file="$G/rubik-$w.sub.ttf" --layout-features='' --no-hinting
    # (Rubik's space gets narrower as the letters get heavier, 186 / 1000 in the black cut: two words read as one in the titles)
    python3 -I -c 'import sys; from fontTools.ttLib import TTFont
f = TTFont(sys.argv[1]); m = f["hmtx"]; c = f.getBestCmap()
for g in {c[0x20], c[0xa0]}: m[g] = (270, m[g][1])
f.save(sys.argv[2])' "$G/rubik-$w.sub.ttf" "$G/rubik-$w.ttf"
  fi
done
newer "$G/jp-chars.txt" "$G/jp-Bold.otf" && pyftsubset "$D/notojp/NotoSansJP-Bold.otf" --text-file="$G/jp-chars.txt" --output-file="$G/jp-Bold.otf" \
  --layout-features='' --no-hinting --desubroutinize
for w in Bold Fill; do
  newer "$G/icon-chars.txt" "$G/icons-$w.ttf" && pyftsubset "$D/phosphor/Phosphor-$w.ttf" --text-file="$G/icon-chars.txt" --output-file="$G/icons-$w.ttf" --layout-features='' --no-hinting
done
BACKGROUND="$SRC/assets/play-background.jpg"
[ -f "$BACKGROUND" ] || { : > "$G/none"; BACKGROUND="$G/none"; }
python3 "$REPO/baseline/inksplash2-runtime/tools/gen_embed.py" "$G" \
  font_reg="$G/rubik-500.ttf" font_bold="$G/rubik-700.ttf" font_black="$G/rubik-900.ttf" font_other="$D/inter/extras/ttf/Inter-Medium.ttf" \
  font_jp="$D/notojp/NotoSansJP-Medium.otf" font_jp_bold="$G/jp-Bold.otf" font_icons="$G/icons-Bold.ttf" font_icons_fill="$G/icons-Fill.ttf" \
  play_background="$BACKGROUND" icon_png="$ICON" i18n_txt="$SRC/i18n.txt" site_i18n_txt="$SITE" \
  manifest_json="$REPO/tools/install/manifest.json" update_py="$REPO/tools/install/update.py"

VER="$(git -C "$REPO" rev-parse --short HEAD 2>/dev/null || echo dev)$(git -C "$REPO" diff --quiet 2>/dev/null || echo +)"
case "$T" in
  dev)
    CXX="${CXX:-clang++}"
    SDL="$WORK/deps/sdl3-install"
    CXXFLAGS="-O1 -g -DINKSPLASH_DEV_BUILD -DIMGUI_ENABLE_TEST_ENGINE ${SAN:+-fsanitize=$SAN -fno-omit-frame-pointer}"
    CXXFLAGS="$CXXFLAGS -I/usr/include/opus"
    LIBS="-L$SDL/lib -lSDL3 -Wl,-rpath,$SDL/lib -lopus -lpthread ${SAN:+-fsanitize=$SAN}"
    EXE="$OUT/Inksplash2-dev"
    ;;
  linux)
    KIT="${KIT:?KIT=<unpacked linux kit>}"
    SDL="${SDL_STATIC_LINUX:-$KIT/deps/sdl3-static}"
    CXX="$KIT/toolchain/bin/clang++ --sysroot=$KIT/sysroot --target=x86_64-linux-gnu"
    CXXFLAGS="-O2 -DNDEBUG -ffunction-sections -fdata-sections ${TESTS:+-DINKSPLASH_DEV_BUILD -DIMGUI_ENABLE_TEST_ENGINE}"
    # (SDL3 loads X11 / Wayland / audio libraries at run time: only libc, libm and libdl are linked)
    OPUS="$KIT/deps/opus-install"   # (.ogg files of the mods: the game's own Opus library)
    CXXFLAGS="$CXXFLAGS -I$OPUS/include/opus"
    LIBS="$SDL/lib/libSDL3.a $OPUS/lib/libopus.a -fuse-ld=lld -static-libstdc++ -static-libgcc -Wl,--gc-sections -Wl,-s -lpthread -ldl -lm"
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
    CXXFLAGS="-O2 -DNDEBUG -ffunction-sections -fdata-sections ${TESTS:+-DINKSPLASH_DEV_BUILD -DIMGUI_ENABLE_TEST_ENGINE}"
    "$LM/bin/x86_64-w64-mingw32-windres" -I"$OBJ/gen" "$OBJ/gen/app.rc" -O coff -o "$OBJ/app.res.o" 2>/dev/null || true
    OPUS="${WINDEPS:-$WORK/release/windeps}"
    CXXFLAGS="$CXXFLAGS -I$OPUS/include/opus"
    LIBS="$SDL/lib/libSDL3.a $OPUS/lib/libopus.a -static -mwindows -Wl,--gc-sections -s -lsetupapi -lwinmm -limm32 -lversion -lole32 -loleaut32 -luuid -lshell32 -ladvapi32 -lgdi32 -luser32 -lcfgmgr32"
    EXE="$OUT/Inksplash2-Setup.exe"
    ;;
  *) echo "unknown target $T"; exit 1 ;;
esac
FLAGS="-std=c++17 $CXXFLAGS -I$IM -I$IM/backends -I$D -I$SDL/include -I$OBJ/gen -DIMGUI_DISABLE_OBSOLETE_FUNCTIONS -DIMGUI_DEFINE_MATH_OPERATORS -DIMGUI_USE_WCHAR32"

# (what changed only; a launcher source also when one of its headers did)
JOBS="${JOBS:-$(nproc)}"
HEADERS="$(ls -t "$SRC"/*.h "$SRC"/../runtime/pad_keys.h "$SRC"/../runtime/kbm_keys.h "$SRC"/../runtime/{modpack,qoa,sound_index,json_lite}.h "$OBJ/gen/embed.h" | head -1)"
objs=()
compile() {   # SOURCE OBJECT FLAGS...
  local f="$1" o="$2"
  shift 2
  objs+=("$o")
  rm -f "$o"
  while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n || true; done
  $CXX $FLAGS "$@" -c "$f" -o "$o" &
}
for f in $IM/imgui.cpp $IM/imgui_draw.cpp $IM/imgui_tables.cpp $IM/imgui_widgets.cpp \
         $IM/backends/imgui_impl_sdl3.cpp $IM/backends/imgui_impl_sdlrenderer3.cpp "$OBJ/gen/embed.cpp"; do
  o="$OBJ/$(basename "$f" .cpp).o"
  if [ "$o" -nt "$f" ]; then objs+=("$o"); else compile "$f" "$o" -w; fi
done
ASTC="$SRC/../runtime/nvn/astc.c"   # (the game's own ASTC decoder, in C: its pictures shown by the launcher)
if [ "$OBJ/astc.o" -nt "$ASTC" ]; then objs+=("$OBJ/astc.o"); else
  objs+=("$OBJ/astc.o")
  $CXX -x c $CXXFLAGS -O2 -w -c "$ASTC" -o "$OBJ/astc.o"
fi
for f in "$SRC"/*.cpp; do
  o="$OBJ/$(basename "$f" .cpp).o"
  if [ "$o" -nt "$f" ] && [ "$o" -nt "$HEADERS" ] && [ "$(basename "$f")" != main.cpp ]; then objs+=("$o"); continue; fi
  compile "$f" "$o" -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -DINKSPLASH_LAUNCHER_VERSION="\"$VER\""
done
wait
for o in "${objs[@]}"; do [ -f "$o" ] || { echo "not compiled: $o"; exit 1; }; done
[ -f "$OBJ/app.res.o" ] && objs+=("$OBJ/app.res.o")
$CXX -o "$EXE" "${objs[@]}" $LIBS
ls -la "$EXE"
