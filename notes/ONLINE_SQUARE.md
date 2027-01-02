# The Square online: the other players live in Inkopolis Square

Started on 2027-01-01, branch `online-town`. **Not published.** Off unless the player turns it on ("Online Square" in the game's own
menu, Settings > Online in the launcher, `INKSPLASH_TOWN=1`).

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
  file. 50 ms beat; a game sends at most every 60 ms and nothing while standing still; others are shown 0.2 s late, between two known
  places. A place is kept 15 minutes for who is in a shop or a match.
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
| Option turned off and on while playing | works on both sides |
| 348 random events in 50 s with 11 dummies and four reloads | works |
| Impossible numbers in a sheet (hair, gear, weapon, abilities, eyes, trousers, level) | no crash, card open |
| Windows, phone | the changed files compile. **Not run there** |
| Real Internet, several real players, hours of play | **not done** |

## Known limits

- Everyone arrives at the same spot, so players who have just arrived stand inside each other.
- Drawings are fetched when the Square is loaded (20 at most, those of the players present first): one posted later shows after a reload.
- Two games on one 8 GB card fall to 14-16 fps, option on or off: it is the card. One game: 30.
- A new look costs about 4 MB of the Square's memory, given back when it is left. Below 64 MB the clothes stop changing until then.
- An older server takes `/api/town` for a match connection: the game hangs up after 10 s and plays as before. **Server first** when publishing.
