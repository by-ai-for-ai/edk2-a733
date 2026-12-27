# A733 Arcade

The game front end of the retro image: pick a console, pick a game, play. It starts RetroArch for the game and
comes back when the game is left.

It is drawn with the firmware's own UI library (`Silicon/Allwinner/A733Pkg/Library/ByaiGfxLib`), so the console looks
like the firmware menu it was started from. There is no theme engine and no third-party artwork.

| File | What it is |
|---|---|
| `arcade.c`, `arcade.h` | games folders, screens, key handling, drawing; no display or controller code |
| `platform_sdl.c` | SDL2 window, controller and keyboard, starting RetroArch |
| `test_render.c` | drives the screens with scripted key presses and writes them as images (`make test_render`) |

Games are found under `/home/retro/roms`, one folder per console (the table at the top of `arcade.c`). The image
ships no games and downloads none.

Controls: D-pad moves, A opens or plays, B goes back, Left/Right jump by first letter in a game list, X continues
the last game, Start opens "About this console". In a game, Start + Select opens RetroArch's menu.

Status: version 0.1. The screens and their logic are tested on a PC through `test_render`; `platform_sdl.c` has not
run on a board yet.
