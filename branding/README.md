# Branding

Put the application icon here (it is not generated, it is yours):

- `app-icon.png`: the window / taskbar icon. Square, **256×256** (the Windows icon takes 256×256 at most). Transparent
  background recommended.
- `app-icon.ico` (optional, Windows): used instead of the PNG for the exe when present (several sizes in one file).

Where it is used:

- **Windows**: compiled into `inksplash2.exe` at build time (`update.bat` / `setup.py` → `mkninja_windows.py`, needs
  `llvm-windres` from llvm-mingw): the taskbar, the window and Explorer show it.
- **Linux**: `inksplash2.sh` installs it with a desktop entry (`~/.local/share/applications/inksplash2.desktop`,
  icon in `~/.local/share/icons/hicolor/256x256/apps/inksplash2.png`). The game's window has the app id `inksplash2`,
  which taskbars and docks (Wayland and X11) match with that entry.

Without an icon here, the system's default icon is used.
