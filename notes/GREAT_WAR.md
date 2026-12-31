# Great War: a Salmon Run with more than four players in one game

Started and published on 2026-12-30, for up to ten players; up to twelve since 2026-12-31. A crew of five was played by real players.

Goal: the "Online Lounge" button of Grizzco becomes "Great War", a shift with up to 12 players **in one game**, and the parts made
for it can be used again for other modes. The server must not carry the matches: they stay between the players' machines, as in the
rest of the game.

## Where it stands

Everything below was seen on one PC (NVIDIA), with a local server.

| | |
|---|---|
| Ten players in one shift, nine of them dummies | works to the results and "Work another shift?" (60 fps) |
| Two real games in one shift, the second in **slot six**, four dummies between | works: a whole shift, three waves, won; both games agree on positions, state, power and golden eggs, quota |
| **Ten real games** in one shift | works: a whole shift won, a shift lost, pay, "Again!"; the ten agree on players, eggs, quota and enemies (places within 0-56 units) |
| Golden eggs taken / brought by any of the ten | works. Slots above four shared one "already asked" place in the egg: the second to ask got no answer and waited for ever. They have their own now (`gw_item_asked`, `gw_item_new`) |
| "Great War" button in the Salmon Run menu, texts in the 8 languages | works (seen in English); the search asks for 1 to 12 players |
| "Again!" after a shift | works: both games form a crew again (tried with the usual search) |
| Pay of a player above slot four | works |
| Bar of the players, waiting screen, results | twelve, with the game's own pages made several times (see "Pages") |
| Cost of a host with nine others | about 303 kbit/s and 147 packets/s sent (measured on one PC, not on the Internet) |
| **Twelve real games** in one shift (2026-12-31) | works: a whole shift won, the results page and the server have all twelve, the recording, "Again!"; the twelve agree on players, eggs and quota, places within 0-6 units, enemies within 0-51 (see "Eleven and twelve") |
| Arrows to players who are down, line-up of the crew before the results | still four |
| Windows | the Windows game under Wine and four Linux games in one shift: works. **Not seen on a real Windows PC** |
| Installer | the update of an installation translates again and compiles 12 of the game's files, then the runtime |
| Phone | builds; the app plays a game library from before the Great War as it did (`greatwar_lib`: no Great War then). **Not run there** |
| Real Internet | **not done** |

## The tools made for it (for any later mode)

- `gen.py --patch FILE` (`tools/recomp/patches_main.txt`): changes to the game's own code while it is translated.
  `imm OLD NEW` a number in an instruction (checked), `far SLOT DST N EXTRA` a table entry that moved for the slots from N on,
  `before` / `after` C++ around an instruction. Nothing is changed in the player's files.
- `gen.py --hook OFFSET`: a function of the game goes through ours (`hook_f_OFFSET`), direct calls too. A function reached only by a
  virtual table can be replaced at start in `g_ftab` without translating again (`greatwar_install`).
- `call()` / `vcall()` in `hle_greatwar.cpp`: call the game's functions from ours. `Scratch`: a piece of its stack.
- `INKSPLASH_TEST_CREW=N`: the shift is filled with dummies. `INKSPLASH_TEST_SWAP=5`: the second real player takes slot six in both
  games, so two machines are enough to try a high slot.
- Bench, outside the repository (`gen.sh` translate and build, `mk.sh` runtime only, `go.sh` / `try.sh` one game,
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

**Result sent to the server.** `740904` writes it with loops over slots 0 to 3: a player in slot 4 to 9 sent an empty one (no name, no
eggs). Five `after` patches in `patches_main.txt` send its reads to the four lines of the last wave's sheet, which always has the own
player on it. It still names four players; the server finds the others in the results they sent themselves (`coopTeam`).

**Replay.** `hle_cooprec.cpp` records ten players (slots 4 to 9 at +0xbc0). The server keeps one recording per crew, the fullest, and
names each slot from the session (`crewNow`). The golden eggs of a player restart at 0 each wave: the server adds the waves up.
A server older than this refuses a recording with a slot above 3: **put the server in place before the game**.

**Not a fault.** A player who does nothing for about 45 s is thrown out by the game (error 0x494a8, asked at 75b10c).

**Pages.** Nothing is drawn by us. A page of the game is made again (its factory), the same calls are repeated on the copies, all but the
useful block is hidden (`only`), the blocks are placed each frame (`place`). A pane: +0x18 parent, +0x20 list of children (links at +8),
+0x30 / +0x34 place, +0x48 / +0x4c scale, +0x58 flags (1 shown, 0x10 to be placed again), +0xb8 name; root `*(*(page + 0x190) + 0x120)`.
A page: `19c7574(page, layer)`, +0x3ec its place in the pile of the layer.

| | holder made by, at | factory | repeated |
|---|---|---|---|
| bar `Coop_MainTV_00` | `1299190`, +0x130 | `129956c` | `1298b08` open, `1298b1c` close, `128e57c` what is shown; filled in `73c6f4` |
| results `Coop_Result_00` | `1299190`, +0x180 | `129a264` | `1293ce4` numbers, `1294004` `1294030` `129405c` `12940a0` `12940f4` `1294120` next step; `1295b0c` each frame |
| waiting screen `Mth_CoopMatch_00` | `14cf7dc`, +0x130 | `14cf8b4` | `14cf288` open, `14cf390` `14cf3c0` close; `14cf2a4` names, each frame |

**The special and the two signals are buttons of the bar page** (flags +0x5f0 special, +0x5f1 up, +0x5f2 down; `a0a70c` then sets
player +0x4f0): the page on top of the pile takes the presses. The copies must stay **below** the original (+0x3ec, `hook_f_1299190`),
otherwise nobody can use a special in a Great War, and nothing else shows it. Player +0xc20 = specials left.

"Boss Salmonid Alert!" (holder +0x170) stands below the last bar. A hook that is not the start of a function was ignored without a word:
gen.py now stops. A new hook goes in `setup.py` (GEN_HOOKS), `exports.txt`, and the two lists of `hle_greatwar.cpp` (ORIG, `greatwar_lib`).

## Known limits, still at four

- arrows to players who are down: the first four; the line-up before the results: the own player and three others
- enemies' per-player tables (`6b9de4`, `6e9f24`, `6ea3d4`): slots above four count as the first
- arrows, ink rings and a few interface parts of slots eleven and twelve: shared with the first player's (see "Eleven and twelve")
- the host's counts of bosses beaten by each player (`745698` sends, `744fbc` reads): the first four only
- weapons of a wave: four columns, shared (`slot & 3`)

## Next

1. What the players report: five or more machines over the Internet. Nothing else tells if the connections hold.
2. Start places: read from the five maps and spread (`starts`); seen in the game on one map only.
3. The phone, a real Windows PC.

## Eleven and twelve

Ten is everywhere in the engine: sheets, clones, player lists, tables of ten in some 200 places. What was done (section "Crews of eleven
and twelve" of `patches_main.txt`, `hle_greatwar.cpp`):

- **By default** a table that nobody touched gives slots ten and eleven the place of slot zero: the game itself does it for any number out
  of range. It cannot crash, it can only share. So only what must be told apart was changed.
- **Twins** (`make_twin`, `side STEP t`): a second object like the game's, whose places 0 and 1 are slots ten and eleven (lobby list, trails).
- **Spare tables** (`side STEP z` zeros, `m` minus ones): two places beside a table, emptied when a shift is set up.
- **`lim s` / `lim c`**: a comparison with ten becomes twelve (`s` while a Great War is searched for, `c` when the crew is above ten).
- **Clones**: 74 more, made after all the others and only when the crew is above ten. A normal shift and a crew of up to ten send
  exactly what they sent before.
- **Two numberings mix players and objects of the map**, players below ten and objects from ten on: who is hit (`a17d08` to `a17e48`) and
  the author of a hit (`b53410`, `b53418`). Objects start at twelve there in a crew above ten. The second was found by a crash: a fall
  in the water is a hit by oneself, and slot eleven was looked up as an object that a shift does not have.
- The search asks for 12 players at most: it never meets the crews of ten of the versions before.
- **The number of machines a session has room for** is written once, when the game starts (`39ccfc`: 12, for every mode), and is part of
  what the machines say to each other. Said as twelve in a Turf War, the published versions refuse the player (2618-0502). So the room is
  made for twelve and the game **says ten**, and twelve only in a Great War (`say_machines`, each frame): the mesh (+0xa8) and the
  protocol of the clones (+0x2c), both made again each time the player goes online, and 76 counts of the game's two transports (lists
  numbered in rounds of 2n-1), made once. **After any change here, play a new version against a published one**, in a Turf War and a
  normal shift: two new versions together show nothing. Checked in both directions, and in one run of the game Great War, Turf War,
  Great War again.

`csel` and branches on ten were read one by one in the whole game; what is left shares slot zero's place: `371080`, ink rings `fad468`
`fad6b8` `fb7270`, `1003dbc`, `100c344`, `10e7050`, `117623c`, interface `1286904` `128691c` `1286934`, `12d84b8`, `728864` `728a28`,
lists `14d0520` `14d05cc`.

## Beyond twelve

**Nearest players**: each machine shows twelve at most, chosen by distance; the others are known by their numbers only. It costs a layer
between the slot and the machine, and then the number of players no longer depends on the engine.

Cost: the host sends the enemies to everybody and everybody sends to everybody: about n x (n - 1) flows, 12 for four players, 90 for
ten, 132 for twelve. This is the players' connections, not the server.
