# Audio mods

A mod replaces sounds of the game while they are played: no game file is changed, so nothing is rebuilt and it can be turned on and off during a match.

## File
`ID.inkmod` (ID: 16 hex digits) = a zip without compression: `mod.json`, `icon.png`/`.jpg` (optional), `sounds/N.qoa`.
Folder `<data home>/mods` (game: `INKSPLASH_MODS_DIR`), with `mods.txt`: "on"/"off", then "1 ID" / "0 ID", the first one wins. Read and written by the game's
menu and by the launcher (`runtime/modpack.h`), the game looks at it every half second.

## Rules (`runtime/hle_mods.cpp`)
- A looped original stays looped (the author's loop points, or the whole file). Another one is played once, to its end (60 s at most).
- Short sounds keep the author's pitch, relative to the first one the game asks for (TwinsShot00 is played at x1.44); loops follow the game's.
- Mono originals: left and right mixed. Songs made of several tracks (STRM_World, Coop*): the mod is shared by the tracks.
- `INKSPLASH_MODS_LOG=1`: each sound in the log. `INKSPLASH_MODS_HEARD=1`: `heard.txt`, the sounds of the last game, for those who make mods.

## Launcher (`launcher/page_mods.cpp`, `modlib.cpp`)
Installed / Community / Create. WAV, MP3, FLAC, OGG (Vorbis, Opus) are turned into QOA, as loud as the original (volume slider on top). `.inkmod` files: button, drag and drop.
The sounds have clear English names (`sound_names.cpp`: song titles from the game's own texts, a list of beginnings, then word by word); the game's name is shown
beneath, and the search looks in both. One file may replace several sounds (ticked in the list): one entry in the draft, one `sounds/N.qoa` in the mod, named by each
of them with its own gain. Games and launchers from before this read such a mod too.

## Server (`server/cmd/inksplash2-server/mods.go`)
A submission waits until an administrator has listened to it on `/admin/mods`. The file is taken apart and written again from checked pieces (a file shared by several sounds is kept once); the author is the
account. 30 MB, 400 sounds, 10 a day and 30 mods for each player, 20 GB in all.
