# Great War: a Salmon Run with more than four players in one game

Branch `great-war`, local only (started 2026-12-30). Nothing here is in a published version.

Goal: the "Online Lounge" button of Grizzco becomes "Great War", a shift with up to 12 players **in one game**, and the parts made
for it can be used again for other modes. The server must not carry the matches: they stay between the players' machines, as in the
rest of the game.

## Where it stands

Everything below was seen on one PC (Linux, NVIDIA), with a local server.

| | |
|---|---|
| Ten players in one shift, nine of them dummies | works to the results and "Work another shift?" (60 fps) |
| Two real games in one shift, the second in **slot six**, four dummies between | works: a whole shift, three waves, won; both games agree on positions, state, power and golden eggs, quota |
| Golden eggs taken / brought by a player above slot four | works (8 of 8, "Quota met!"). In **one earlier run none of 8 was picked up**, the character hardly moved: not explained |
| "Great War" button in the Salmon Run menu, texts in the 8 languages | works (seen in English); the search asks for 1 to 10 players |
| "Again!" after a shift | works: both games form a crew again (tried with the usual search) |
| Pay of a player above slot four | works |
| Results of a player above slot four | works: own line, golden eggs, pay (four lines are shown) |
| More than two real games at once | **not tried** (memory: 8.7 GB and 3 GB of video memory a game) |
| 12 players | **not done**: the engine itself stops at ten (see "Beyond ten") |
| Crew screen, icons and arrows for more than four | **not done** |
| Real Internet, Windows, phone, installer | **not done** (the hooks and the patch file must be given to gen.py by setup.py) |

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

**Sums and resets.** The totals of the crew and the resets between waves are written out for four players (`73d1f8`, `73d268`, `73d298`,
`73d5c4`, `73c398`, `73c3fc`, `73e7b4`): widened in `patches_main.txt` and `hook_f_73c3fc`.

**Menu.** `148c540` (LobbyCoop): `1491304` says which button was chosen. The third one is turned into the first one, with our flag; the flag
stays for "Again!". `36aa74` then asks for ten players. **Attribute 4 of a session (+0x770) must not be changed**: the weapons are drawn
from it, the connection fails. The server keeps crews of four and of ten apart by their MaxP (`matchmaking.go`). The texts are written
over the original's in memory when the game opens the file that holds them (`1745278`), never longer than them.
`INKSPLASH_GREAT_WAR=0` gives the original button back, `=1` makes every search a Great War, `INKSPLASH_GREAT_WAR_MAX=4..10`.

**Results.** `73f994` writes a sheet of four players at the end of each wave; a game that does not find its own player on it gives no pay
("did nothing"). `750404` lists the four players of the results. Both hooked: still four, the own player always among them.
`74f1b4` fills the page and makes the same list itself, twice: patched in `patches_main.txt` (`gw_own_in_four`).
The golden eggs of each wave are cut to the number that appeared (+0x24 / +0x28 of the sheet): the two games showed different ones in
the tests, where `finish.py` changes the counts and the host alone drops the test's eggs. To check in a real shift.

**Not a fault.** A player who does nothing for about 45 s is thrown out by the game (error 0x494a8, asked at 75b10c).

## Known limits, still at four

- top of the screen: four icons; results: four players, the own one among them; arrows to players who are down: the first four
- a golden egg remembers the last request of each of four players (`705150`, +0x768); slots above share the first place. Only used to
  drop repeated requests; two players asking for the same egg at the same moment may see one request ignored
- enemies' per-player tables (`6b9de4`, `6e9f24`, `6ea3d4`): slots above four count as the first
- the host's counts of bosses beaten by each player (`745698` sends, `744fbc` reads): the first four only
- weapons of a wave: four columns, shared (`slot & 3`)

## Next

1. A real test with friends: five or more machines, on a test server. Nothing else tells if the connections hold.
2. The crew screen with more than four lines; icons and arrows; results of ten players on two pages.
3. The five maps' start places.
4. setup.py (`--patch`, the hooks, the stamp), Windows, phone (`game_lib_load`: the `f_*_orig` pointers).
   Hooks to give to gen.py: `36e150,f4448c,1b3ec8,19f31a0,64b140,64b2d4,715974,7003e8,19f2c30,19f2bd0,19f2bec,19f2c74,19f32e0,36aa74,73c3fc,73f994,1491304,1745278,750404`
   (`19f2c30`, `19f2bd0`, `19f2bec`, `19f2c74`, `19f32e0`, `19f31a0` are for the tests only.)
5. Twelve players.

## Beyond ten

Ten is everywhere in the engine (sheets, clones, player lists, colours). Two ways, to choose after step 2:

- **widen the tables to 12 or 16**, as was done here for four to ten: the same work on many more places, a higher cost for each machine
- **nearest players**: each machine shows ten at most, chosen by distance; the others are known by their numbers only. It costs a layer
  between the slot and the machine, and then the number of players no longer depends on the engine. Fits "more complicated modes later".

Cost: the host sends the enemies to everybody and everybody sends to everybody: about n x (n - 1) flows, 12 for four players, 90 for
ten, 132 for twelve. This is the players' connections, not the server; it must be measured before promising 12.
