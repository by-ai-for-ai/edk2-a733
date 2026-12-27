// arcade.h - A733 Arcade: the game front end of the retro image.
//
// It draws with the firmware's own UI library (Silicon/Allwinner/A733Pkg/Library/ByaiGfxLib), so the console
// looks like the firmware menu it was started from. This file is the part with no display or controller code:
// it reads the games folders, keeps the state of the screens, takes key presses and draws into a surface.
// platform_sdl.c shows that surface and reads the controller; test_render.c writes it to image files.
//
// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef A733_ARCADE_H
#define A733_ARCADE_H

#include <Library/ByaiUi.h>

#define A733_ARCADE_VERSION  "0.2"

typedef enum {
  KEY_NONE, KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT,   // Left/Right: previous/next letter in a game list
  KEY_OK, KEY_BACK, KEY_CONTINUE, KEY_FAVOURITE, KEY_MENU
} ARCADE_KEY;

typedef struct {
  char  *Label;            // file name without its extension
  char  *Path;
} ARCADE_GAME;

typedef struct {
  const char   *Name;      // "Nintendo Entertainment System"
  const char   *Tag;       // "NES"
  const char   *Core;      // libretro core file name without "_libretro.so"
  const char   *CoreName;  // shown to the player
  const char   *Folder;    // the first folder name that is recognised, for the "copy games here" text
  ARCADE_GAME  *Games;
  int           Count;
  char          FolderShown[64];
} ARCADE_CONSOLE;

typedef struct {
  // What the platform layer must do after ArcadeKey returns: start this game, or leave the program.
  const ARCADE_CONSOLE  *RunConsole;
  const ARCADE_GAME     *RunGame;
  int                    Quit;
} ARCADE_ACTION;

// Read the games folders under Roms (one folder per console, see CONSOLES in arcade.c). State is where the last
// game is remembered (a small text file); it may not exist yet. Board and Version go into the header.
void ArcadeInit (const char *Roms, const char *CoreDir, const char *State, const char *Board, const char *Version);

// Apply one key press. Returns 1 if the screen changed. Act is filled when a game should start or the program end.
int ArcadeKey (ARCADE_KEY Key, ARCADE_ACTION *Act);

// Draw the current screen.
void ArcadeDraw (BYAI_SURFACE *S);

// Called by the platform layer after a game has ended (remembers it as the last game).
void ArcadeGameEnded (const ARCADE_CONSOLE *C, const ARCADE_GAME *G);

#endif
