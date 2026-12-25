# Splatoon 2 on PC (Windows) — Inksplash2-online

The game is **recompiled on your PC from YOUR copy** of Splatoon 2: no game file is provided here, and the
`Splatoon2` folder the installer creates is for you only (do not share it).

## What you need

- Windows 10 or 11, 64-bit, a **Vulkan** graphics card (up-to-date drivers: NVIDIA, AMD, Intel Arc;
  graphics built into Intel processors: the game starts on an Iris Xe but is slow, close other programs to free RAM).
- 16 GB of RAM recommended (12 minimum), about **25 GB free**, a CPU with AVX2 (every Ryzen, Intel since 2013;
  otherwise a slower build is compiled).
- From **your Switch**: `prod.keys` and the Splatoon 2 `.nsp` files — the game, **update 5.5.2**, and the DLC if you
  have it (Octo Expansion…).

## Install

**Recommended:** download `Inksplash2-Setup.exe` from the
[latest release](https://github.com/gigachadfr/Inksplash2-online/releases/latest) and start it: it asks for the install
folder and your files, does the whole install, then installs the launcher (Discord sign-in, settings, updates, Play)
with a desktop / Start menu shortcut. The rest of this page is about the older install below, which keeps working.

**Older install (ZIP + setup.bat):**

1. Download this repository (green **Code → Download ZIP** button) and unzip it in a folder with **no spaces or
   accents** in its path, for example `C:\Inksplash2`.
2. Put `prod.keys` and your `.nsp` files in the `windows\game` folder (create it if it does not exist).
3. Double-click `windows\setup.bat`. It downloads the tools, extracts the game, recompiles it and builds it:
   **15 minutes to 1 hour** depending on the PC. If it stops on an error, run it again: it resumes where it was.
   If something goes wrong, send `windows\cache\setup.log` (and the latest log in `windows\cache`).
4. Start the game with `windows\Splatoon2\Play.bat`.

## Update

When a new version is out, `Play.bat` asks at start whether to install it (O/N): the update opens in its own window,
start `Play.bat` again once it is done. Set `INKSPLASH_NO_UPDATE_CHECK=1` to skip the question.

You can also double-click `windows\update.bat` yourself: it downloads the latest version from GitHub, replaces the
project files (without touching `windows\game`, `work`, `cache` or `Splatoon2`) and runs `setup.bat` again, which only
rebuilds what changed. No need to download the ZIP again.

## Online

The first time, `Play.bat` opens your browser to sign in with **Discord** (your Discord name becomes your in-game
name, 10 characters max). After that it is automatic. Matches are **peer-to-peer**, like on the Switch: the server
only handles sign-in and matchmaking.

To play offline: run `Play.bat` with an empty `SERVER` variable (`set SERVER=` in a command prompt, then `Play.bat`).

Saves and logs: `%APPDATA%\Inksplash2`.

**Controllers:** Xbox pads, DualSense and the **Pro Controller** (USB or Bluetooth) work, with rumble. To aim with the
**gyro**, turn on motion controls in the game's options; pads without a gyro tilt with the right stick instead.

**If the game crashes:** send the crash report when `Play.bat` offers it, and tell us on the
[Discord](https://discord.gg/nTvYYHFYGR). The overlay layers of OBS, Steam, Epic and RivaTuner are turned off for the
game (`set INKSPLASH_OVERLAYS=1` before `Play.bat` to keep them).

**Mouse = touch screen:** hold the left button to draw (posts) or touch menus.

**Keyboard and mouse:** off by default; in the launcher, Settings → Controls → *Keyboard and mouse* (sensitivity and keys
are there too); with `Play.bat`, `set INKSPLASH_KBM=1` before starting it. **F8** frees the mouse to draw or use touch menus.

**More than 60 fps (experimental):** in the launcher, Settings → Display → *Higher frame rate*; with `Play.bat`,
`set INKSPLASH_REDRAW=120` before starting it (`60`, `120`, or `auto` for your display's refresh rate). The game's speed does
not change. Not tested on Windows yet: tell us on the Discord how it goes, and turn it off if something looks wrong.

**amiibo:** when the game asks you to touch an amiibo, press **R3** (right stick click) to open a file picker: choose an amiibo dump (`.bin`) or a
Flipper Zero `.nfc` file. The game's amiibo data is kept in `%APPDATA%\Inksplash2\userdata\amiibo`; your file is never
changed.

**Reporting a problem:** after a crash, `Play.bat` asks whether to send the crash report to the server: answer `O`
(yes) and that's it. Otherwise, send `%APPDATA%\Inksplash2\splat2.short.log` (a short summary of the game's log,
written when the game closes). Send the full `splat2.log` only if you are asked for it.
