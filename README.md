# Inksplash2-online

**Splatoon 2 on PC (Windows and Linux), recompiled from your own copy of the game, with online play on our own
server.**

The game's code (Splatoon 2's `main` module, version **5.5.2**) is translated from the Switch's ARM code to C, then
compiled for your CPU (Intel or AMD). There is no emulator: the game runs natively. The parts of the Switch's system
are rewritten in C++ (network, accounts, saves, sound…), and rendering goes through Vulkan.

**Community, help and announcements: [Discord](https://discord.gg/nTvYYHFYGR)** · Website:
**[splat.giga-chad.eu](https://splat.giga-chad.eu)**

> **No game files, keys or game code in this repository.** You need your own Splatoon 2 dumped from your Switch
> (`prod.keys` + the `.nsp` files). The installer builds the game on your PC, from your files.

## 🎮 Play

Step by step, with pictures (Windows, Linux, Android): **[splat.giga-chad.eu/installer](https://splat.giga-chad.eu/installer)**.
`splat.giga-chad.eu/telecharger` gives each device its own file.

Download the **installer** from the [latest release](https://github.com/gigachadfr/Inksplash2-online/releases/latest):

- **Windows 10/11:** `Inksplash2-Setup.exe`
- **Linux** (any distribution with glibc 2.35 or newer: Ubuntu 22.04+, Debian 12+, Fedora 36+, Arch, SteamOS…):
  `Inksplash2-Setup-linux` (make it executable: `chmod +x Inksplash2-Setup-linux`, or in its file properties)

Start it. It asks for the install folder and your files (the game `.nsp`/`.xci`, update 5.5.2, the DLC if you have it,
`prod.keys`), then does everything by itself: tools, extraction, recompilation and compilation (**15 minutes to 1
hour**, depending on the PC). At the end it offers a desktop / menu shortcut to the **launcher**, where you sign in
with Discord, change the game's settings, get the updates and press **Play**. Nothing is installed outside the folder
you choose (saves, logs and account: `%APPDATA%\Inksplash2` / `~/.local/share/inksplash2`).
The installer, the launcher and the website speak the game's languages (Japanese, English, French, German, Italian,
Spanish, Dutch, Russian): your system's language by default, the flag button to change it.

Without a window (tests, remote machines): `Inksplash2-Setup-linux --install DIR --base GAME.nsp --update UPDATE.nsp
[--dlc DLC.nsp ...] --keys prod.keys`.

Already installed with `windows\setup.bat`? It keeps working (`Play.bat`, `update.bat`): see
[`windows/README.md`](windows/README.md). Linux developers: [`linux/inksplash2.sh`](linux/inksplash2.sh) and
[`notes/HANDOFF.md`](notes/HANDOFF.md).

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
  screen** (left button = finger: drawing posts, touch menus).
- **Keyboard and mouse** (off by default): launcher → Settings → Controls → *Keyboard and mouse*, with its sensitivity and
  a page to **choose the keys**. The mouse aims directly, like the gyro, whatever the game's own motion control options.
  By default: WASD (ZQSD on a French keyboard), left click shoots, right click throws the sub weapon, middle click is the
  special, Shift is the squid, Space jumps, E confirms, Tab opens the map or the menu; **F8** frees the mouse to draw.
- **Frame rate**: 60 fps in battle, 30 in the hub like on the Switch. **More than 60 fps** (experimental, off by
  default): launcher → Settings → Display → *Higher frame rate* (60, 120 or your display's refresh rate). Real pictures
  are drawn between two steps of the game, whose speed does not change; see [Performance](#-performance).
- **amiibo**: when the game asks for one, press **R3** (right stick click) to open a file picker: choose an amiibo dump (`.bin`) or a Flipper Zero
  `.nfc` file (on Linux it opens as your desktop's own file dialog, floating over the game). The game's amiibo data is
  kept next to your saves (`userdata/amiibo/`); your file is never changed.

**Online** (Inksplash2 server, [`server/`](server/))
- **Sign-in with Discord**: your Discord name becomes your in-game name.
- **Real matches between players at home** (Turf War, ranked rules): matchmaking on the server, then
  **peer-to-peer** like on the Switch. A battle does not wait for 8 players: when the game's countdown (top right)
  ends, it starts with the players present (2 or more). Each game learns its public address and port from a public
  STUN server, so home routers that change the port work, and players behind **CGNAT** (Starlink, 4G/5G boxes) can play too.
- **Private battles** (join a friend's room) and **private Salmon Run** jobs.
- **Friends**: real friend lists (requests, friend codes `SW-1234-5678-9012`), managed on the website or with the
  Discord bot. Your **Discord friends** who play here are added by themselves when you sign in; in the game you see and
  join your friends, with their **Discord avatar** and online status.
- **Plaza posts**: drawings posted from the game's mailbox are uploaded, shown on the website and, in the game, above
  their authors' heads in other players' Inkopolis Square.
- **Battle and Salmon Run history**: each online battle (result, mode, stage, score, kills, deaths, specials, inked
  turf, both teams) and each Salmon Run shift (stage, weapons, eggs, bosses, grade) is recorded and shown on your
  profile, with the gear of your last battle.
- **Match replays**: each online battle can be watched again on the website, seen from above (a plain or a detailed
  map): the players' paths, splats, specials and, second by second, which ground is covered by which team's ink. The ink
  needs an up-to-date game; ink on the walls is not shown, and the shares are estimates (≈).
  Salmon Run shifts too: the Salmonids, the golden eggs, the basket, each wave with its quota and its tide.
- **SplatNet gear orders**: order on the website a piece of gear seen on a player's profile (with its main ability),
  then pick it up in the game from Murch in the Square and pay its shop price, as with the SplatNet 2 shop.
- **Splatfests**: made on the website (dates, teams, colours, pictures, Square decoration, Pearl and Marina's lines
  in the game's languages) and sent to the game by the server, with the stage / mode schedules and Salmon Run shifts
  (BCAT).

**Website** ([splat.giga-chad.eu](https://splat.giga-chad.eu)), in the game's languages: schedules, Salmon Run,
Splatfest, friends, profiles (battle and Salmon Run history, gear), plaza drawings, rankings (Turf War splats and turf
inked: today, this week, all time; League Battle teams), match replays, server status.

**Discord**
- **Rich Presence**: your Discord profile shows what you are doing (in the Square, the lobby or a match of each mode,
  a Salmon Run shift, an Octo Canyon mission, an Octo Expansion station...), with the stage's picture. Nothing to set
  up: Discord just has to be open (`INKSPLASH_RPC=0` turns it off).
- **Bot** on the [community server](https://discord.gg/nTvYYHFYGR): a live status message (services, players,
  machine), announcements, and the Splatfests: a Discord event a week before, a ping when the vote opens, and a
  temporary **team role** for each player who voted (removed 2 days after the Splatfest). Commands: `/friend`,
  `/online`, `/rotation`, `/salmon`, `/splatfest`, `/profile`, `/status`.

**Launcher**
- Sign-in, settings, updates, crash reports (asked after a crash, or sent by themselves); **shader cache** export / import as one `.inkshaders` file (Tools), to keep
  it when you change PC or install; the game's extra `INKSPLASH_*` options in Settings → Advanced.
- **Move the install** to another folder or drive (Tools): shortcuts follow, saves and account stay where they are, and the
  game is not compiled again.

## ⚡ Performance

- **Memory:** on Linux with an NVIDIA card, the game takes RAM as it needs it instead of 3.2 GB at once. On every
  system, video memory is shared out better, which avoids big slowdowns when the card is nearly full.
- **Freezes:** the first start prepares the known shaders (several minutes, the next ones are much shorter). A scene never
  seen before can still make the game stop for a moment while its shaders compile.
- **Higher frame rate** (experimental): tested on Linux with an RTX 3060 Ti, 1440p, in an online battle: 120 fps shown,
  the game at its normal 60 steps per second. It asks more of the processor and the graphics card, adds a little latency
  (more in the hub, where the game runs at 30), and is not made for cards with 4 GB of memory. **Not tested yet:** Windows,
  AMD cards, battles with 8 players.

## 🚧 In progress / known issues

- **AMD cards on Windows:** the freeze in the tutorial is fixed; fixes for the graphics crashes that remained are in, but
  no player has confirmed them yet. If the game stops, send the crash report the launcher offers.
- Not done yet: Ranked and X Rank rankings (they need real battles to finish decoding).

## 🖥️ The server

The server is written in Go ([`server/`](server/)). It handles:
- Discord sign-in (OAuth) and the players' tokens;
- the game's online protocol (NEX over WebSocket: authentication, matchmaking, private rooms, NAT traversal);
- friend lists, presence and Discord avatars (for the game's friend list);
- plaza posts and Salmon Run / match results (DataStore);
- the website (in the game's languages, with the game's own names), and a local API for the Discord bot (`server/cmd/inksplash2-bot`);
- the Nintendo Switch Online app calls a private room makes (answered, no app behind them);
- BCAT content delivery.

It is currently hosted temporarily behind a Cloudflare tunnel, until an Oracle Cloud instance is available.
Setup and variants: [`server/DEPLOY.md`](server/DEPLOY.md).

## 🔧 How it is built

| Folder | Contents |
|---|---|
| `baseline/inksplash2-runtime/` | Runtime and recompiler (`tools/recomp/gen.py`: AArch64 → C), HLE of the Switch services (`runtime/hle_*.cpp`: network, TLS, accounts, BCAT, sound, controllers…), NVN → Vulkan rendering |
| `branding/` | The application icon (`app-icon.png`, 256×256): compiled into `inksplash2.exe`, installed as a desktop entry on Linux (see its README) |
| `baseline/inksplash2-runtime/launcher/` | The installer / launcher (one program, SDL3 + Dear ImGui): install wizard when started on its own, launcher once installed |
| `tools/install/` | The install engine both systems use (`setup.py`: tools, extraction, recompilation, compilation), `update.py`, and `manifest.json` (every download, sha256-checked) |
| `tools/release/` | Building a release: the launcher, the Linux build kit (clang + an Ubuntu 22.04 sysroot + libraries), `publish.sh` |
| `windows/` | The older Windows install (`setup.bat` → `tools/install/setup.py`), updater (`update.bat`) and player guide |
| `linux/` | Linux launcher |
| `server/` | Online server (Go) and the `inksplash2-login` sign-in tool |
| `tools/extract/` | `.nsp` extraction (ExeFS, RomFS, update, DLC; `--dlc`: the DLC alone) with LibHac |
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
- **[Dear ImGui](https://github.com/ocornut/imgui)** (MIT), **[SDL3](https://libsdl.org)** (zlib) and
  **[stb](https://github.com/nothings/stb)** (public domain / MIT): the launcher's interface.
- **[Inter](https://rsms.me/inter/)** by Rasmus Andersson and **[Noto Sans JP](https://github.com/notofonts/noto-cjk)** by
  Google and Adobe, both under the [SIL Open Font License 1.1](https://openfontlicense.org): the launcher's fonts (Noto
  Sans JP for its Japanese texts, cut down to the characters they use). The website uses
  **[Rubik](https://fonts.google.com/specimen/Rubik)** (SIL Open Font License 1.1), served by Google Fonts.

This project is MIT-licensed (see [`LICENSE`](LICENSE)).
Splatoon is a trademark of Nintendo. This project is not affiliated with or endorsed by Nintendo.
