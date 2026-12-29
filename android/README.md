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

## The game

`GameActivity` (SDL's activity, in its own process) loads `libinksplash2.so` from the app's folder on the phone, `files/game/`: the
player's code, translated and compiled on their PC like on Windows and Linux, beside `data/img`, `data/romfs` and `env.txt` (settings, one
`NAME=value` per line). Nothing of the game is in the repository or in the APK.

- `game/build_libs.sh`: SDL3, OpenSSL, Opus, libvpx and shaderc for arm64-v8a and x86_64. `game/build_game.sh`: the runtime and the
  translated code, for either. `build.sh` needs `LIBS=` (the first script's output) for SDL's activity.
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
