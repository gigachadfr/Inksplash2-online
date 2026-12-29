#!/bin/bash
# build.sh [debug] : the Android app, without Gradle: Android's own tools and nothing else (README.md).
#   SDK    a folder with build-tools/ and platform-36/android.jar;  OUT  where the app goes (default out/)
#   LIBS   what game/build_libs.sh made: SDL3, for the game's screen (its Java side, and libSDL3.so of each processor)
#   GAME   what game/build_game.sh made: <processor>/libinksplash2.so, the runtime (none for a processor: an app without the game there)
#   GET    <processor>/libinkget.so: server/cmd/inksplash2-get, which receives the game from the PC (README.md)
#   CODE   the version's number, which only ever goes up (default: how many commits there are)
#   debug  a second app beside the real one ("Inksplash2 dev"), for a server of one's own at BASE (default http://127.0.0.1:8444)
# The signing key lives outside the repository, in ~/.local/share/inksplash2-android: whoever has it can replace the app on every
# phone, and without it no update installs. Back it up.
set -euo pipefail
cd "$(dirname "$0")"
SDK=${SDK:?a folder with build-tools/ and platform-36/android.jar} LIBS=${LIBS:?the OUT of game/build_libs.sh} GAME=${GAME:-} GET=${GET:-} KIND=${1:-release} OUT=${OUT:-$PWD/out}
T=$SDK/build-tools J=$SDK/platform-36/android.jar KEYS=$HOME/.local/share/inksplash2-android
VERSION=1.0 CODE=${CODE:-$(git rev-list --count HEAD)} ABI=$(sed -n 's/^#define GAME_ABI \([0-9]*\).*/\1/p' game/game_abi.h) MIN=29
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
mkdir -p "$OUT" "$W/res" "$W/gen/eu/gigachad/inksplash2" "$W/classes"
cp -r res/. "$W/res"

PKG=eu.gigachad.inksplash2 NAME=Inksplash2 DEBUG=false BASE_=https://splat.giga-chad.eu CLEAR=false
[ "$KIND" = debug ] && PKG=$PKG.dev NAME="Inksplash2 dev" DEBUG=true BASE_=${BASE:-http://127.0.0.1:8444} CLEAR=true
python3 strings.py "$W/res" "$NAME" "$CLEAR"
cat > "$W/gen/eu/gigachad/inksplash2/Cfg.java" <<J
package eu.gigachad.inksplash2;
final class Cfg {
    static final String BASE = "$BASE_", VERSION = "$VERSION", AGENT = "InksplashApp/$VERSION (Android)";
    static final boolean DEBUG = $DEBUG;
    static final int CODE = $CODE, GAME_ABI = $ABI;
    static String AGENT_OF(String web) { return web + " InksplashApp/$VERSION"; }
}
J
"$T/aapt2" compile --dir "$W/res" -o "$W/res.zip"
cp AndroidManifest.xml "$W/"
EXTRA=(); [ "$KIND" = debug ] && EXTRA=(--rename-manifest-package "$PKG" --debug-mode) &&
    python3 - "$W/AndroidManifest.xml" <<'P'   # (a test build's game can be started with adb: am start -n .../.GameActivity)
import sys; p = sys.argv[1]; s = open(p).read(); a = 'android:name=".GameActivity"\n            android:exported="false"'
assert a in s; open(p, 'w').write(s.replace(a, a.replace('false', 'true')))
P
"$T/aapt2" link -I "$J" --manifest "$W/AndroidManifest.xml" --java "$W/gen" --min-sdk-version $MIN --target-sdk-version 36 \
    --version-code "$CODE" --version-name "$VERSION" "${EXTRA[@]}" -o "$W/app.apk" "$W/res.zip"
JH=${JAVA_HOME:-/usr/lib/jvm/java-21-openjdk}
"$JH/bin/javac" -Xlint:-deprecation,-options -Xlint:-removal -source 17 -target 17 -classpath "$J" -d "$W/classes" $(find src "$W/gen" "$LIBS/java" -name '*.java')
PATH="$JH/bin:$PATH" "$T/d8" --release --min-api $MIN --lib "$J" --output "$W" $(find "$W/classes" -name '*.class')
(cd "$W" && python3 -c "import zipfile; z = zipfile.ZipFile('app.apk', 'a', zipfile.ZIP_DEFLATED); z.write('classes.dex')")
STRIP=$(ls -d "${NDK:-/nowhere}"/toolchains/llvm/prebuilt/*/bin/llvm-strip 2>/dev/null || true)
for a in ${ABIS:-arm64-v8a x86_64}; do
    mkdir -p "$W/lib/$a"; cp "$LIBS/$a/lib/libSDL3.so" "$W/lib/$a/"
    [ -f "$GAME/$a/libinksplash2.so" ] && "${STRIP:?NDK: the folder of the Android NDK}" --strip-all -o "$W/lib/$a/libinksplash2.so" "$GAME/$a/libinksplash2.so"
    [ -f "$GET/$a/libinkget.so" ] && cp "$GET/$a/libinkget.so" "$W/lib/$a/"
done
! grep -al -e "$HOME/" -e "$(cd "$LIBS/.." && pwd)/" "$W"/lib/*/*.so || { echo "a folder of this PC in a library"; exit 1; }
(cd "$W" && python3 -c "import zipfile, glob; z = zipfile.ZipFile('app.apk', 'a', zipfile.ZIP_DEFLATED); [z.write(f) for f in glob.glob('lib/*/*.so')]")
"$T/zipalign" -f -p 4 "$W/app.apk" "$W/aligned.apk"
if [ ! -f "$KEYS/release.jks" ]; then
    mkdir -p "$KEYS"; chmod 700 "$KEYS"
    (umask 077; head -c 32 /dev/urandom | base64 | tr -d '/+=\n' > "$KEYS/password")
    "$JH/bin/keytool" -genkeypair -keystore "$KEYS/release.jks" -storetype PKCS12 -storepass:file "$KEYS/password" -alias inksplash2 \
        -keyalg RSA -keysize 4096 -validity 14600 -dname "CN=Inksplash2" 2>/dev/null
    chmod 600 "$KEYS/release.jks"; echo "new signing key in $KEYS: back it up"
fi
F=$OUT/Inksplash2$([ "$KIND" = debug ] && echo -dev || true).apk
PATH="$JH/bin:$PATH" "$T/apksigner" sign --ks "$KEYS/release.jks" --ks-pass "file:$KEYS/password" --ks-key-alias inksplash2 --v1-signing-enabled false --out "$F" "$W/aligned.apk"
rm -f "$F.idsig"
# what the installed apps ask the release (Update.java): uploaded with the APK, after it
printf '{"code":%d,"name":"%s","size":%d,"sha256":"%s","abi":%d,"min":%d}\n' "$CODE" "$VERSION" "$(stat -c %s "$F")" "$(sha256sum "$F" | cut -d' ' -f1)" "$ABI" $MIN > "${F%.apk}-android.json"
echo "$F $(stat -c %s "$F") bytes, version $VERSION ($CODE)"
[ "$KIND" = debug ] || PATH="$JH/bin:$PATH" "$T/apksigner" verify --print-certs "$F" | sed -n 's/.*SHA-256 digest: /certificate SHA-256 /p'
