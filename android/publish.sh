#!/bin/bash
# publish.sh DIR [--upload] : the app of DIR (build.sh's OUT: Inksplash2.apk and Inksplash2-android.json) in the release. Every phone
# installs by itself what is put here (Update.java), so it is checked first; without --upload, nothing leaves this PC.
# The APK goes first: the phones only hear of it from the other file.
set -euo pipefail
cd "$(dirname "$0")"
D=${1:?the OUT of build.sh} R=../tools/install/manifest.json SDK=${SDK:?a folder with build-tools/}
APK=$D/Inksplash2.apk JSON=$D/Inksplash2-android.json
get() { python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1])).get(sys.argv[2], ""))' "$1" "$2"; }
repo=$(get $R repo) base=$(get $R release_base)
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
no() { echo "not published: $*"; exit 1; }
code=$(get "$JSON" code)
[ "$(get "$JSON" sha256)" = "$(sha256sum "$APK" | cut -d' ' -f1)" ] || no "the two files are not of the same build"
"$SDK/build-tools/aapt2" dump badging "$APK" > "$W/badging"
grep -q "^package: name='eu.gigachad.inksplash2' versionCode='$code' " "$W/badging" || no "another package or number in the APK"
! grep -q '^application-debuggable' "$W/badging" || no "a debug build"
cert=$(PATH="${JAVA_HOME:-/usr/lib/jvm/java-21-openjdk}/bin:$PATH" "$SDK/build-tools/apksigner" verify --print-certs "$APK" | sed -n 's/.*certificate SHA-256 digest: //p' | head -1)
known=$(sed -n '/^var appCertificates/s/[^"]*"\([^"]*\)".*/\1/p' ../server/cmd/inksplash2-server/appmode.go | tr -d : | tr A-F a-f)
[ -n "$cert" ] && [ "$cert" = "$known" ] || no "not signed with the app's key"
for a in arm64-v8a; do for l in inksplash2 inkget SDL3; do unzip -l "$APK" "lib/$a/lib$l.so" > /dev/null || no "no lib$l.so for $a"; done; done
if curl -sfL -m 20 -o "$W/now.json" "$base/Inksplash2-android.json"; then
    was=$(get "$W/now.json" code); echo "published now: $was"
    [ "$code" -gt "$was" ] || no "$code is not newer than $was"
    [ "$(get "$JSON" abi)" = "$(get "$W/now.json" abi)" ] || echo "NOTE: another GAME_ABI: the players will have to send the game from their PC again"
fi
echo "ready: $code, $(stat -c %s "$APK") bytes"
[ "${2:-}" = --upload ] || exit 0
gh release upload "${base##*/}" "$APK" --repo "$repo" --clobber
for try in $(seq 12); do   # (GitHub's address may answer 404, or the old file, for a minute or two)
    curl -sfL -m 60 -o "$W/back.apk" "$base/Inksplash2.apk" && cmp -s "$W/back.apk" "$APK" && break
    [ "$try" -lt 12 ] || no "the release does not give this APK back yet; the phones have not been told of it. Upload the .json by hand once it does"
    sleep 10
done
gh release upload "${base##*/}" "$JSON" --repo "$repo" --clobber
echo "published: $code"
