# The Square online: the other players live in Inkopolis Square

Started on 2027-01-01, branch `online-town`; first published on 2027-01-02, off by default. Since the fixes to movement and animations of
the same day it is **on** unless the player turns it off ("Online Square" in the game's own menu, Settings > Online in the launcher,
`INKSPLASH_TOWN=0`). A player who had switched it off themselves keeps it off.

Goal: up to 12 players in the same Square, seen live: clothes, name, drawing, walking, jumping, squid. No fighting. The A button opens the
game's own card, on a player who goes on walking.

## How it works

- **A player is one of the game's own fake players.** The Square has 25 (`NpcPlaza`). For each online player we take one, dress it with
  the player's sheet (the record the game already has for them, 0x1a0 bytes) and move it at every picture. So the name, the drawing, the
  card, the clothes and the shadows are the game's.
- **Nobody is there twice**: a fake player with the same account number (sheet +0x138) or the same save key (+0x140, the one on the
  drawings) as somebody online becomes that player, or is hidden.
- **Nothing is translated again**: only functions reached through virtual tables are replaced, in `g_ftab` (`town_install`).
- **The server** (`server/cmd/inksplash2-server/town.go`) passes it on: `GET /api/town`, one WebSocket per game, format at the top of the
  file. 33 ms beat, every move since the last one is passed on (several per player). A game sends each change of animation or shape at
  once and its place every 30 ms, in batches of 45 ms, nothing while standing still. Others are shown late by what their connection needs
  (the longest wait of the last 8 s; about 0.3 s on the Internet), between two known places. A place is kept 15 minutes for who is in a shop or a match.
- The server writes each sheet again from values within bounds, under the account's own number. The game then checks hair and gear against
  its own tables (`only_known`): an unknown number there stops the game.

## What was learnt the hard way

- The gear in a sheet is in this order: **shoes (+0x64), clothes (+0x84), headgear (+0xa4)**.
- Dressing a character again needs a new wardrobe (`0xdc870`); with the old one, the clothes stay on the old body.
- The old sound user (+0x7e0) must be freed first (`0x1991e3c`): the game frees only the last one, and the next loading crashes.
- When the Square is loaded again its characters are often at the **same addresses**: ours are forgotten in `leave` (0xf426b4).
- The game dresses its 25 itself, in steps: nothing of ours before `NpcMgr+0x8b04` is 8.
- **A match has an `NpcMgr` too**, with no characters: "in the Square" means that the characters are there.
- The card opens again only if the state after it resets the talk (`0xf514b0`).
- The X menu stops the Square: the player is still there, standing.

- Animations are started with our own blend (`0x9ffa5c`): the fake players' 20 pictures hide a jump's start, and the form changes last 2 to 5.
- A running jump is `Jump01`/`Jump02`, not `Jump00`. `kAnims` numbers go over the network: **only add at the end**.
- The game's collision (`0xf347d8`) pushes a fake player off posts and walls where a real one fits: their place is put back after it.
- Between human and squid the game shows a third model, made of ink (`Player0X_Hlf`, 5 pictures going, 28 coming back). It is only drawn
  for a fake player when hung in the slot of what they hold (+0xae8 and +0xaf0), like the squid.
- The Square's simulation runs at irregular moments (12 then 20 ms): both sides use a smoothed clock (`next_picture`).
- On the card they turn to the screen only after standing for half a second, else the turn fights with the jump or the run.
- The A button goes to the nearest of the characters one can talk to and the middles of the action areas (`0xf32c44`): somebody at the
  mailbox took it away from who came to draw. In an area (`PlazaActionArea`, its calc `0xdc04b0` is ours) the online players are taken off
  the list of who can be talked to, at every picture, just before the choice (`mind_places`). Same for the food truck, Judd and the others.
- Our mark on a sheet is at **+4**, always empty there. At +0x30, its first place, it wrote over letters 13 and 14 of the name.

## Nicknames (2027-01-02)

- At most **16 characters and 32 bytes** (10 in Japanese): the game's own fields, seen whole on the tag, the card, the lobby, the start
  and the results of a match. Limit in `playername.go`; a name in fancy letters becomes plain ones, what the game's font lacks is dropped.
- It follows Discord (at sign-in, when the server starts, every hour) until the player writes their own: website (profile, account
  settings) or launcher (profile, pencil). "Use my Discord name again" goes back. The game takes it when it starts.
- A game from before that day shows two wrong letters in the Square in names longer than 12.

## Where it stands

Seen on one PC (Linux, NVIDIA), with a local server. "Dummy": a script that speaks to the server like a game.

| | |
|---|---|
| Two real games: walk, run, jump, squid, swim, names, clothes | works |
| Eleven dummies at once | 30 fps, about 160 MB of the Square's memory left; a change of clothes does not show in the picture times |
| Changed headgear in the equipment screen, then back | works, the other game shows it; five trips in a row |
| The four shops | works: hidden meanwhile, shown again after |
| A whole Turf War between the two games, option on in both, then back | works: hidden during the match, both see each other after it, with the new ink colours |
| Server from before the option | works: "no town: answer 404", the game goes on, the lobby opens |
| Going into Grizzco | NOT checked (the script had gone into matchmaking instead) |
| Card open while the player changes clothes, leaves, goes into a shop, swims, walks | works: it stays as it was until closed |
| Card with a drawing | works |
| Somebody using the mailbox, or nearer to it than the player | "Draw" opens all the same. Food truck, Judd: same code, not tried |
| Option turned off and on while playing | works on both sides |
| 348 random events in 50 s with 11 dummies and four reloads, three times | works |
| Impossible numbers in a sheet (hair, gear, weapon, abilities, eyes, trousers, level) | no crash, card open |
| Movement seen through a simulated Internet (holes of 250 ms) | 0.2-0.4 % of pictures frozen, no wrong leap, every animation shown; 0.3-0.4 s late |
| The same through a bad phone connection (holes of 500 ms) | 0.2 % frozen, no wrong leap, 0.6 s late |
| Card open while the other jumps, runs, turns to ink and swims | the right animations, turned to the screen once stopped |
| No server at all, option on | the Square as before, no message |
| The Windows game under Wine, with a Linux one | works both ways, 30 fps once its shaders are compiled. **Not tried by us on real Windows** |
| Phone | compiles. **Not tried by us** |
| Real Internet, several real players | the user says the first version works; hours of play **not done** |

## Known limits

- Everyone arrives at the same spot, so players who have just arrived stand inside each other.
- Drawings are fetched when the Square is loaded (20 at most, those of the players present first): one posted later shows after a reload.
- Two games on one 8 GB card fall to 14-16 fps, option on or off: it is the card. One game: 30.
- A new look costs about 4 MB of the Square's memory, given back when it is left. Below 64 MB the clothes stop changing until then.
- An older server takes `/api/town` for a match connection: the game hangs up after 10 s and plays as before. **Server first** when publishing.
