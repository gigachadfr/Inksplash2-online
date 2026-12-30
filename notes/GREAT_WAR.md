# Great War: a Salmon Run with more than four players in one game

Branch `great-war`, local only (started 2026-12-30). Nothing here is in a published version.

Goal: the "Online Lounge" button of Grizzco becomes "Great War", a shift with up to 12 players **in one game**, and the parts made
for it can be used again for other modes. The server must not carry the matches: they stay between the players' machines, as in the
rest of the game.

## Where it stands

| | |
|---|---|
| Ten players in one shift, nine of them dummies | works to the results and "Work another shift?" (60 fps) |
| Two real games in one shift, the second in **slot six**, four dummies between | works: both see each other, positions, state, power eggs agree |
| Golden eggs taken / brought by a player above slot four | code read and widened, **not seen working yet** |
| More than two real games at once | **not tried** (memory: 8.7 GB and 3 GB of video memory a game) |
| A real crew of five or more made by the server | **not done** (see "Next") |
| 12 players | **not done**: the engine itself stops at ten (see "Beyond ten") |
| Button, texts, crew screen, icons and results for more than four | **not done** |
| Windows, phone, installer | **not done** (the hooks and the patch file must be given to gen.py by setup.py) |

## The tools made for it (for any later mode)

- `gen.py --patch FILE` (`tools/recomp/patches_main.txt`): changes to the game's own code while it is translated.
  `imm OLD NEW` a number in an instruction (checked), `far SLOT DST N EXTRA` a table entry that moved for the slots from N on,
  `before` / `after` C++ around an instruction. Nothing is changed in the player's files.
- `gen.py --hook OFFSET`: a function of the game goes through ours (`hook_f_OFFSET`), direct calls too. A function reached only by a
  virtual table can be replaced at start in `g_ftab` without translating again (`greatwar_install`).
- `call()` / `vcall()` in `hle_greatwar.cpp`: call the game's functions from ours. `Scratch`: a piece of its stack.
- `INKSPLASH_TEST_CREW=N`: the shift is filled with dummies. `INKSPLASH_TEST_SWAP=5`: the second real player takes slot six in both
  games, so two machines are enough to try a high slot.
- Bench, outside the repository: `/mnt/jew/game/gw/` (`gen.sh` translate and build, `mk.sh` runtime only, `go.sh` / `try.sh` one game,
  `two.sh` / `run2.sh` two games, `both.py` what each game knows of every player, `move2.sh` keeps both active).

## How the game does it (main 5.5.2, offset = address - 0x7100000000)

**Slots.** Ten player sheets: `*(*0x7102cfcf88 + 0x38) + 8 + slot * 8`, 0x1a0 bytes (+0x14 present, +0x38 team, 2 = watches). They
must follow each other without a hole. `1b3ec8(scene)`: scene 1 is a shift; it keeps the first four and makes the others watch. Hooked.

**Numbers of a player.** CoopPlayerDirector (`*0x7102da2248`): four entries of 0x114 bytes at +0x36c. Slots 4 to 9 are at the end of
the enlarged object. +0 state (1 plays, 2 down), +4 power eggs, +8 carried, +0xc / +0x10 golden eggs, +0xfc the frame of the last word
heard from this player (a wave ends when everybody's has passed the end), +0x100 weapon.

**Start.** `SeqCoopBeforeGame` waits for a state of each remote player (`73d6a8`). Maps have four start places: the others go between
them (`a1ed9c` replaced). **The five maps are not all checked.**

**Network.** The Pia library opens *clones* (channels), each tied to the machine of a slot. Every mode has ten of each general kind
(position, shots, damage). A shift adds groups of {host, four players}: numbers (`748788`), objects of the map (`7165ec`), items
(`7047d8`), made by `64b140`, opened by `64b2d4`. We make six more a group, numbered after all of the game's, only when the crew is
larger than four: a normal shift stays compatible with every published version. The enemies are the host's and need nothing more.

- numbers: slots 4 to 9 send their own two golden counts at place `slot & 3` of the same 0x16 byte message; read by `recv_more`
- `7003e8` items (host: ten players' requests), `715974` objects of the map
- a slot is the number of a machine (`19f2c30` own, `19f2bec` machine of a slot, `19f2bd0` has it left, `19f2c74` how many)

**Not a fault.** A player who does nothing for about 45 s is thrown out by the game (error 0x494a8, asked at 75b10c).

## Known limits, still at four

- top of the screen: four icons; results: four players; arrows to players who are down: the first four
- a golden egg remembers the last request of each of four players (`705150`, +0x768); slots above share the first place. Only used to
  drop repeated requests; two players asking for the same egg at the same moment may see one request ignored
- enemies' per-player tables (`6b9de4`, `6e9f24`, `6ea3d4`): slots above four count as the first
- weapons of a wave: four columns, shared (`slot & 3`)

## Next

1. A crew of more than four made by the server: Session MinP / MaxP in `matchmaking.go` for its own game mode, and the game's own
   limits (sequence object +0x7c / +0x80, set in `36aa74`; waiting screen with four lines).
2. Golden eggs with a high slot, seen in two games. Then a real test with friends: five or more machines.
3. Icons, results, arrows. Then the button and its texts.
4. setup.py (`--patch`, the hooks, the stamp), Windows, phone (`game_lib_load`: the `f_*_orig` pointers).

## Beyond ten

Ten is everywhere in the engine (sheets, clones, player lists, colours). Two ways, to choose after step 2:

- **widen the tables to 12 or 16**, as was done here for four to ten: the same work on many more places, a higher cost for each machine
- **nearest players**: each machine shows ten at most, chosen by distance; the others are known by their numbers only. It costs a layer
  between the slot and the machine, and then the number of players no longer depends on the engine. Fits "more complicated modes later".

Cost: the host sends the enemies to everybody and everybody sends to everybody: about n x (n - 1) flows, 12 for four players, 90 for
ten, 132 for twelve. This is the players' connections, not the server; it must be measured before promising 12.
