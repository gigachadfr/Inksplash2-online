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
  `windows\game`, double-click `windows\setup.bat`, then `Play.bat`. To update: `windows\update.bat`.
- **Linux:** launcher [`linux/inksplash2.sh`](linux/inksplash2.sh) (building: see
  [`notes/HANDOFF.md`](notes/HANDOFF.md) and [`notes/INK_NOTES.md`](notes/INK_NOTES.md)).

You need a **Vulkan** graphics card, about 25 GB free for the install and 16 GB of RAM recommended.

## ✅ What works

**Single player**
- The full game in **5.5.2**, with the **Octo Expansion DLC** if you own it.
- Character creation, **the tutorial (completed)**, **Inkopolis Square** (the hub), **Hero Mode** (story).
- **Ink and painting**, **swimming as a squid**, wall climbing, shooting and weapons.
- **Sound**, **shadows**, **lighting** (ambient light, ink tank glow).
- **Controllers** (gyro aiming simulated with the stick, Bluetooth pads), keyboard and mouse;
  60 fps in battle, 30 in the hub like on the Switch.

**Online** (Inksplash2 server, [`server/`](server/))
- **Sign-in with Discord**: your Discord name becomes your in-game name.
- Server connection, **the lobby**, **match search** and **matchmaking** (Turf War): it reaches "Waiting for
  players…" with the current stages.
- Stage / mode schedules and Splatfest content (BCAT) sent by the server.
- Matches are **peer-to-peer** like on the Switch: the server only handles sign-in and matchmaking.

## 🚧 In progress / not tested yet

- **The first real multiplayer match**: being tested right now with the first Windows players.
- Players behind **CGNAT** (Starlink, some 4G/5G boxes): a relay is still missing. They reach the lobby, but matches
  with them may fail.
- Private battles and online Salmon Run: not tested yet. Friend list, rankings and replays (data storage): not done
  yet.
- Known issues: a face is sometimes missing, the hub's jellyfish are stretched, part of the audio effects (reverb) is
  disabled, and the title screen's version text is garbled on Windows.

## 🖥️ The server

The server is written in Go ([`server/`](server/)). It handles:
- Discord sign-in (OAuth) and the players' tokens;
- the game's online protocol (NEX over WebSocket: authentication, matchmaking, NAT traversal);
- the NAT check;
- BCAT content delivery.

It is currently hosted temporarily behind a Cloudflare tunnel, until an Oracle Cloud instance is available.
Setup and variants: [`server/DEPLOY.md`](server/DEPLOY.md).

## 🔧 How it is built

| Folder | Contents |
|---|---|
| `baseline/totk-recomp/` | Runtime and recompiler (`tools/recomp/gen.py`: AArch64 → C), HLE of the Switch services (`runtime/hle_*.cpp`: network, TLS, accounts, BCAT, sound, controllers…), NVN → Vulkan rendering |
| `windows/` | Windows installer (`setup.bat` / `setup.py`), updater (`update.bat`) and player guide |
| `linux/` | Linux launcher |
| `server/` | Online server (Go) and the `inksplash2-login` sign-in tool |
| `tools/extract/` | `.nsp` extraction (ExeFS, RomFS, update, DLC) with LibHac |
| `tools/windows/` | Build of the Windows libraries (SDL3, Opus, libvpx, OpenSSL) |
| `notes/` | Research and debugging notes (ink, lighting, network, Windows port…) |
| `net/` | Research on Splatoon 2's network stack (Pia, NEX) |

## Credits and license

- **[totk-recomp](https://github.com/Muhammad1259-sigma/totk-recomp)** by the totk-recomp contributors (MIT): the
  static-recompilation runtime (the *Tears of the Kingdom* Linux / Steam Deck port) this project is built on, under
  `baseline/totk-recomp/`, with its own `LICENSE` and third-party notices.
- **[Inksplash2](https://github.com/azlekayn/Inksplash2)** by azlekayn: the Splatoon 2 port on this runtime, which this
  repository is a fork of.
- **[sp2decomp](https://github.com/bangmcpe3321/sp2decomp)** by bangmcpe3321 (MIT): the Splatoon 2 reverse-engineering
  notes and NSO tooling (`tools/nso`, `tools/static`).
- **[LibHac](https://github.com/Thealexbarney/LibHac)** (MIT): `.nsp` reading in the extraction tool
  (`tools/extract/LICENSE-LibHac.txt`).

This project is MIT-licensed (see [`LICENSE`](LICENSE)).
Splatoon is a trademark of Nintendo. This project is not affiliated with or endorsed by Nintendo.
