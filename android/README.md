# The Android app

Inksplash2's launcher on a phone: schedules, Splatfest, profiles, friends, rankings, plaza, 2D replays, notifications, and the Play
button. **The game itself does not run on Android**: the button says so, and `Bridge.play()` is where it will start from.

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
