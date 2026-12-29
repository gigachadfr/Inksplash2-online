# The Android app

Inksplash2's launcher on a phone: schedules, Splatfest, profiles, friends, rankings, plaza, 2D replays, notifications, and the Play
button, which starts the game when the player's own copy of it is on the phone (see "The game" below).

- **Upright**: the website's phone layout. **Sideways**: the PC launcher's (tabs on the left, Play, the cards beside it).
- The pages come from the server, which knows the app by its User-Agent (`InksplashApp/<version>`) and adds `app.css`, `appmode.js`
  and the settings page `/app` (server: `appmode.go`). A page can change without a new APK.
- Signing in works like the PC launcher: a code from the server, Discord in the browser, a credential in return, kept ciphered with a
  key of the Android Keystore. `POST /api/app/session` turns it into the website's session for the pages.
- Notifications: `Watch` asks the feed every 15 minutes (the shortest Android allows), `Notes` tells what changed. No Google service.

## Building

No Gradle, no library: `build.sh` calls aapt2, javac, d8 and apksigner. It needs a JDK (17 or later), Python 3 and a folder with
Android's `build-tools/` and `platform-36/android.jar` (`SDK=...`).

    ./build.sh          # Inksplash2.apk, for https://splat.giga-chad.eu
    ./build.sh debug    # "Inksplash2 dev", beside the other one, for a server at BASE (default http://127.0.0.1:8444)

For the second one with a phone on a cable: start a server with `-dev-login` on the PC, then `adb reverse tcp:8444 tcp:8444`.

The signing key is made by the first build in `~/.local/share/inksplash2-android`, outside the repository. **Back it up**: without it,
no update installs over the app. The server lists its certificate (`appCertificates` in `appmode.go`) so that the site's `/replay/` and
`/profil/` links open in the app.

- `strings.py`: the texts, in the launcher's 8 languages (`strings.txt` for the few that are only here).
- `icons.py`: the icon and the splash screen, from the site's logo.

## Its own updates

`build.sh` also writes `Inksplash2-android.json` (the version's number, its size, its SHA-256, its `GAME_ABI`). Both files go to the
release, with `publish.sh`; the server sends `/android` and `/android/version` on to them, so a new version needs no change on the server.

- `Update` asks for that file when the app opens (once an hour at most) and from `Watch` (every six hours), and fetches a newer APK: on
  Wi-Fi at any time, on mobile data only while the app is open. A cut goes on from where it stopped.
- It installs by itself while the phone sleeps, never during a game, a reception or a sign-in. Android closes an app it replaces and lets
  none open again by itself. The settings page (`/app`) says where it stands, installs at once, and can turn all this off.
- Android asks the player once to let the app install apps; before Android 12, a yes for each version.
- **Play Protect** shows its own window for a file Google has never seen ("Scan app"), whatever the app does: over the screen when the
  player pressed the button, else when they unlock the phone. A no there is kept: the app then only asks when it is opened.
- A version with another `GAME_ABI` is never installed without a yes: the game has to come from the PC again.
- `versionCode` is the number of commits (`CODE=` for tests). To try it: two debug builds with two numbers, a folder with the newer one as
  `Inksplash2.apk` and `Inksplash2-android.json` behind any web server, and `INKSPLASH_APP_RELEASE=<its address>` for ours.

## The game

Two libraries. `libinksplash2.so`, the runtime, is ours and comes in the APK. `libgame.so` is the player's: their own game's code, translated
and compiled on their PC like on Windows and Linux, in the app's folder on the phone (`files/game/`) beside `data/img`, `data/romfs` and,
for tests, `env.txt` (settings, one `NAME=value` per line). `GameActivity` (SDL's activity, in its own process) loads the first, which opens
the second and checks that they fit (`GAME_ABI`, `game/game_abi.h`: to raise when the runtime and older code no longer go together; players
then have to make their phone version again). Nothing of the game is in the repository or in the APK.

### From the PC to the phone

The launcher's Settings > Installation > Play on a phone (`launcher/phone.cpp`):

- `tools/install/android.py` compiles `libgame.so` with the compiler the install already uses (the few Android headers it needs
  come in `game/headers.zip`): about 6 minutes on 20 cores, then only what changed.
- `inksplash2-login -send` (`server/send`) shows a code. The phone gives it (`Install`), and `libinkget.so`, a program run by the service
  `Receive`, brings the files: through the USB cable when there is one, else straight from the PC (QUIC), else through our server, which only
  relays what it cannot read. Both have to be signed in to the same account. A cut or a pause loses nothing, and an update only sends what changed.
- What is said on the connection: `server/send/proto.go`.

- `game/build_libs.sh`: SDL3, OpenSSL, Opus, libvpx and shaderc for arm64-v8a and x86_64. `game/build_game.sh`: the runtime and the
  translated code, for either. `build_get.sh`: `libinkget.so`.
- `build.sh` puts them in the APK: `LIBS=` (the first script's output: SDL), `GAME=` (a folder with `arm64-v8a/libinksplash2.so`), `GET=` (the
  same with `libinkget.so`) and `NDK=` (its `llvm-strip`). It refuses libraries that carry a path of this PC. Without `GAME=` and `GET=`, the
  app is the launcher alone.
- `game/rt_arm64.h`: the game's arithmetic with the phone's own instructions (it is ARM code: what the PC imitates exists here).
  It is not in `rt.h`, because a change there makes every player compile the whole game again.
- Measured on a Galaxy S26 (Exynos 2600, Xclipse 960), 2026-12-29: Octo Canyon 60 fps in 720p with the GPU at 76 % of 456 MHz; in
  1080p it is at 100 % and the phone heats. Vertices are read in place (`guest_direct`), the copies cost 20 fps.
- Slower there, do not turn on: the write watch of the guest heap (`INKSPLASH_HEAP_WW`), by signals (Square 22 fps instead of 30) or by
  the kernel (54 instead of 60).
- Play (`MainActivity.play`) does what the PC launcher does: `Save` brings the newest save from the server and sends it after the game
  (launcher/cloud.cpp's rules, and its file to the byte: `Pack`), `Online` gets the account's token, the way to the server and the
  schedules, `GameActivity` gives them to the game. After a crash (Android remembers why the process ended), the log is offered as a report.
- The game's folder has to be made by the app itself (`Game.folder`): made with adb, Android does not let the app read it. What adb puts
  in it needs `chmod -R a+rwX`. `cache/` in it: shaders already made for this phone, taken once (`Game.seed`).
- The certificates are read one by one from `/apex/com.android.conscrypt/cacerts` (hle_ssl.cpp): their names use a hash OpenSSL no longer has.
- Measured in a Turf War, Walleye Warehouse, alone: 60 fps, GPU at 35 % of 226 MHz. The mobile network kept the UDP port (STUN), so direct
  links between players should work; a match between two players is still to be tested.
