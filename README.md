# Inksplash2-online

**Splatoon 2 on PC (Windows and Linux), recompiled from your own copy of the game, with online play on our own
server.**

The game's code (Splatoon 2's `main` module, version **5.5.2**) is translated from the Switch's ARM code to C, then
compiled for your CPU (Intel or AMD). There is no emulator: the game runs natively. The parts of the Switch's system
are rewritten in C++ (network, accounts, saves, sound…), and rendering goes through Vulkan.

> **No game files, keys or game code in this repository.** You need your own Splatoon 2 dumped from your Switch
> (`prod.keys` + the `.nsp` files). The installer builds the game on your PC, from your files.

## 🎮 Play

- **Windows 10/11:** follow [`windows/README.md`](windows/README.md). In short: your `.nsp` files and `prod.keys` in
  `windows\game`, double-click `windows\setup.bat`, then `Play.bat`. When a new version is out, `Play.bat` offers to
  install it at start (or run `windows\update.bat` yourself).
- **Linux:** launcher [`linux/inksplash2.sh`](linux/inksplash2.sh) (building: see
  [`notes/HANDOFF.md`](notes/HANDOFF.md) and [`notes/INK_NOTES.md`](notes/INK_NOTES.md)).

You need a **Vulkan** graphics card, about 25 GB free for the install and 16 GB of RAM recommended.

Website: **[splat.giga-chad.eu](https://splat.giga-chad.eu)** (schedules, Splatfest, friends, profiles, plaza posts,
server status).

## ✅ What works

**Single player**
- The full game in **5.5.2**: character creation, **the tutorial**, **Inkopolis Square** (the hub), **Hero Mode**.
- **Octo Expansion** (the DLC, from your own dump): playable **from start to finish**.
- **Ink and painting**, **swimming as a squid**, wall climbing, shooting and weapons.
- **Sound**, **shadows**, **lighting** (ambient light, ink tank glow).
- **Controllers**: Xbox / generic pads, DualSense, **Pro Controller and Joy-Con with their real gyro** (motion
  aiming), gyro aiming simulated with the right stick on pads without one, **rumble**; the **mouse is the touch
  screen** (left button = finger: drawing posts, touch menus). Keyboard / mouse play is off (`INKSPLASH_KBM=1` to bring it back);
  60 fps in battle, 30 in the hub like on the Switch.
- **amiibo**: when the game asks for one, a file picker opens: choose an amiibo dump (`.bin`) or a Flipper Zero
  `.nfc` file (on Linux it opens as your desktop's own file dialog, floating over the game). The game's amiibo data is
  kept next to your saves (`userdata/amiibo/`); your file is never changed.

**Online** (Inksplash2 server, [`server/`](server/))
- **Sign-in with Discord**: your Discord name becomes your in-game name.
- **Real matches between players at home** (Turf War, ranked rules): matchmaking on the server, then
  **peer-to-peer** like on the Switch. Each game learns its public address and port from a public STUN server, so
  home routers that change the port work, and players behind **CGNAT** (Starlink, 4G/5G boxes) can play too.
- **Private battles** (join a friend's room) and **private Salmon Run** jobs.
- **Friends**: real friend lists (requests, friend codes `SW-1234-5678-9012`), managed on the website or with the
  Discord bot; in the game you see and join your friends, with their **Discord avatar** and online status.
- **Plaza posts**: drawings posted from the game's mailbox are uploaded and shown on the website.
- **Salmon Run history**: each shift is recorded (stage, weapons, eggs, bosses, grade) and shown on your profile.
- Stage / mode schedules, Salmon Run shifts and Splatfest content (BCAT) sent by the server.

**Discord**
- **Rich Presence**: your Discord profile shows what you are doing (in the Square, the lobby or a match of each mode,
  a Salmon Run shift, an Octo Canyon mission, an Octo Expansion station...), with the stage's picture. Nothing to set
  up: Discord just has to be open (`INKSPLASH_RPC=0` turns it off).
- **Bot** on the community server: a live status message (services, players, machine), an updates channel (new
  versions, Splatfests) and commands: `/friend`, `/online`, `/rotation`, `/salmon`, `/splatfest`, `/profile`,
  `/status`.

## 🚧 In progress / not tested yet

- **NVIDIA** (Windows and Linux): the game can crash now and then inside the driver, while a frame is sent to the
  GPU. Being investigated (Vulkan validation next). The OBS, Steam, Epic and RivaTuner overlay layers are now turned off for the game (set
  `INKSPLASH_OVERLAYS=1` to keep them). After a crash, the launcher offers to send the crash report to the server.
- A private room made **"with the Nintendo Switch Online app"** (lounge, app voice chat) can still fail: make the
  room without it.
- **Match history and gear on profiles**: the game's match results are recorded, their format is being decoded.
- **Other players' plaza posts in the game** (the website already shows them), Ranked / League schedules on the
  website and bot, rankings and replays: not done yet.
- Known issues: a face is sometimes missing, the hub's jellyfish are stretched, part of the audio effects (reverb) is
  disabled, and the title screen's version text is garbled on Windows.

**Test option:** `INKSPLASH_TEST_LEVEL=4` (environment variable) makes the game see a player level of at least 4,
enough for Salmon Run (10 for ranked battles). The save itself is not changed.

## 🖥️ The server

The server is written in Go ([`server/`](server/)). It handles:
- Discord sign-in (OAuth) and the players' tokens;
- the game's online protocol (NEX over WebSocket: authentication, matchmaking, private rooms, NAT traversal);
- friend lists, presence and Discord avatars (for the game's friend list);
- plaza posts and Salmon Run / match results (DataStore);
- the website, and a local API for the Discord bot (`server/cmd/inksplash2-bot`);
- the Nintendo Switch Online app calls a private room makes (answered, no app behind them);
- BCAT content delivery.

It is currently hosted temporarily behind a Cloudflare tunnel, until an Oracle Cloud instance is available.
Setup and variants: [`server/DEPLOY.md`](server/DEPLOY.md).

## 🔧 How it is built

| Folder | Contents |
|---|---|
| `baseline/inksplash2-runtime/` | Runtime and recompiler (`tools/recomp/gen.py`: AArch64 → C), HLE of the Switch services (`runtime/hle_*.cpp`: network, TLS, accounts, BCAT, sound, controllers…), NVN → Vulkan rendering |
| `branding/` | The application icon (`app-icon.png`, 256×256): compiled into `inksplash2.exe`, installed as a desktop entry on Linux (see its README) |
| `windows/` | Windows installer (`setup.bat` / `setup.py`), updater (`update.bat`) and player guide |
| `linux/` | Linux launcher |
| `server/` | Online server (Go) and the `inksplash2-login` sign-in tool |
| `tools/extract/` | `.nsp` extraction (ExeFS, RomFS, update, DLC) with LibHac |
| `tools/windows/` | Build of the Windows libraries (SDL3, Opus, libvpx, OpenSSL) |
| `notes/` | Research and debugging notes (ink, lighting, network, Windows port…) |
| `net/` | Research on Splatoon 2's network stack (Pia, NEX) |

The game is `inksplash2` (`inksplash2.exe` on Windows); its settings are `INKSPLASH_*` environment variables. The runtime
started as totk-recomp: the old `TOTK_*` names are still read, and an existing `~/.local/share/totk-recomp` data folder
is still used.

## Credits and license

- **[totk-recomp](https://github.com/Muhammad1259-sigma/totk-recomp)** by the totk-recomp contributors (MIT): the
  static-recompilation runtime (the *Tears of the Kingdom* Linux / Steam Deck port) this project is built on, under
  `baseline/inksplash2-runtime/`, with its own `LICENSE` and third-party notices.
- **[Inksplash2](https://github.com/azlekayn/Inksplash2)** by azlekayn: the Splatoon 2 port on this runtime, which this
  repository is a fork of.
- **[sp2decomp](https://github.com/bangmcpe3321/sp2decomp)** by bangmcpe3321 (MIT): the Splatoon 2 reverse-engineering
  notes and NSO tooling (`tools/nso`, `tools/static`).
- **[LibHac](https://github.com/Thealexbarney/LibHac)** (MIT): `.nsp` reading in the extraction tool
  (`tools/extract/LICENSE-LibHac.txt`).

This project is MIT-licensed (see [`LICENSE`](LICENSE)).
Splatoon is a trademark of Nintendo. This project is not affiliated with or endorsed by Nintendo.
