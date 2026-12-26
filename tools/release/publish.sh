#!/bin/bash
# Builds the prebuilt files of an Inksplash2 installer release (no game code in any of them) and fills their sha256 in
# tools/install/manifest.json:
#   inksplash2-extract-3.exe / -3-linux   tools/extract (LibHac), self-contained .NET single file
#   inksplash2-login-3.exe / -3-linux     server/cmd/inksplash2-login   (inksplash2-windeps.zip is uploaded as it is)
#   inksplash2-linuxkit-1.tar.xz          tools/release/build_linuxkit.sh
#   Inksplash2-Setup.exe / -linux         the launcher and install wizard (tools/release/build_launcher.sh)
# usage: publish.sh            build + manifest (nothing leaves this PC)
#        publish.sh --upload   then creates the GitHub release named by the manifest's release_base (gh release create)
# Order: the launcher embeds manifest.json (Python, extraction tool), so the other files' sha256 are filled in first.
set -euo pipefail
HERE="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
WORK="${WORK:-$HOME/Documents/splat/work}"
OUT="${OUT:-$WORK/release/out}"
LIBHAC="${LIBHAC:-$HOME/.cache/yay/ryujinx-canary/nuget-home/.nuget/packages/ryujinx.libhac/0.21.0-alpha.133/lib/net8.0/LibHac.dll}"
mkdir -p "$OUT"
export OUT WORK

echo "== extraction tool"
for rid in win-x64 linux-x64; do
  d="$WORK/release/extract-$rid"
  dotnet publish "$REPO/tools/extract" -c Release -r $rid --self-contained -p:PublishSingleFile=true \
    -p:EnableCompressionInSingleFile=true -p:LibHacDll="$LIBHAC" -o "$d" > "$d.log"
done
cp "$WORK/release/extract-win-x64/inksplash2-extract.exe" "$OUT/inksplash2-extract-3.exe"
cp "$WORK/release/extract-linux-x64/inksplash2-extract" "$OUT/inksplash2-extract-3-linux"

echo "== login"
( cd "$REPO/server/cmd/inksplash2-login" && export CGO_ENABLED=0 GOARCH=amd64 &&
  GOOS=linux go build -trimpath -ldflags="-s -w" -o "$OUT/inksplash2-login-3-linux" . &&
  GOOS=windows go build -trimpath -ldflags="-s -w" -o "$OUT/inksplash2-login-3.exe" . )

echo "== linux kit"
[ -f "$OUT/inksplash2-linuxkit-1.tar.xz" ] || "$HERE/build_linuxkit.sh" 1

fill() {   # fill the sha256 of the manifest's "release" files found in $OUT
  python3 -I - "$REPO/tools/install/manifest.json" "$OUT" <<'EOF'
import hashlib, json, os, sys
p, out = sys.argv[1], sys.argv[2]
m = json.load(open(p, encoding='utf-8'))
for osk in ('windows', 'linux'):
    for key, e in m[osk]['files'].items():
        f = os.path.join(out, e.get('release', ''))
        if e.get('release') and os.path.isfile(f):
            h = hashlib.sha256(open(f, 'rb').read()).hexdigest()
            if e.get('sha256') != h:
                print(f'  {osk}.{key}: {e["release"]} {h}')
                e['sha256'] = h
json.dump(m, open(p + '.tmp', 'w', encoding='utf-8'), indent=2, ensure_ascii=False)
open(p + '.tmp', 'a').write('\n')
os.replace(p + '.tmp', p)
EOF
}
fill

echo "== launcher"
KIT="$WORK/release/kit/inksplash2-linuxkit-1" SDL_STATIC_LINUX="$WORK/release/sdl3-static-linux" "$HERE/build_launcher.sh" linux
"$HERE/build_launcher.sh" windows
fill
ls -la "$OUT"

if [ "${1:-}" = "--upload" ]; then
  base="$(python3 -I -c "import json,sys; print(json.load(open(sys.argv[1]))['release_base'])" "$REPO/tools/install/manifest.json")"
  tag="${base##*/}"
  repo="$(python3 -I -c "import json,sys; print(json.load(open(sys.argv[1]))['repo'])" "$REPO/tools/install/manifest.json")"
  gh release create "$tag" --repo "$repo" --title "Inksplash2 installer ($tag)" \
    --notes "Prebuilt tools of the Inksplash2 installer (no game code): extraction and login tools, the Linux build kit, the launcher / install wizard. sha256 in tools/install/manifest.json." \
    "$OUT/inksplash2-extract-3.exe" "$OUT/inksplash2-extract-3-linux" "$OUT/inksplash2-login-3.exe" "$OUT/inksplash2-login-3-linux" \
    "$OUT/inksplash2-linuxkit-1.tar.xz" "$OUT/Inksplash2-Setup.exe" "$OUT/Inksplash2-Setup-linux"
fi
