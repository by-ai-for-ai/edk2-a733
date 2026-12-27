// test_render.c OUT ROMS : drive the front end with a scripted list of key presses and write each screen as a
// PPM file. No display or controller needed; this is how the screens are checked on a PC.
// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "arcade.h"

static BYAI_SURFACE S;
static void Save (const char *dir, const char *name) {
  char p[512]; snprintf (p, sizeof p, "%s/%s.ppm", dir, name);
  FILE *f = fopen (p, "wb"); fprintf (f, "P6\n%d %d\n255\n", S.W, S.H);
  for (int i = 0; i < S.W * S.H; i++) { unsigned char c[3] = { S.Px[i] >> 16, S.Px[i] >> 8, S.Px[i] }; fwrite (c, 1, 3, f); }
  fclose (f);
}
static int Press (ARCADE_KEY k, int times, ARCADE_ACTION *a) {
  int ch = 0; for (int i = 0; i < times; i++) ch |= ArcadeKey (k, a); return ch;
}
int main (int argc, char **argv) {
  if (argc < 3) { fprintf (stderr, "usage: test_render OUT ROMS\n"); return 2; }
  char state[512]; snprintf (state, sizeof state, "%s/state", argv[1]); remove (state);
  S.W = 1920; S.H = 1080; S.Px = malloc ((size_t)S.W * S.H * 4); GfxDirtyReset (&S);
  ArcadeInit (argv[2], "/nonexistent", state, "Radxa Cubie A7A", A733_ARCADE_VERSION);
  ARCADE_ACTION a;
  ArcadeDraw (&S); Save (argv[1], "1-home");
  Press (KEY_DOWN, 1, &a); ArcadeDraw (&S); Save (argv[1], "1b-home-second");
  Press (KEY_UP, 1, &a); Press (KEY_OK, 1, &a); ArcadeDraw (&S); Save (argv[1], "2-games-top");
  Press (KEY_DOWN, 9, &a); ArcadeDraw (&S); Save (argv[1], "2b-games-scrolled");
  Press (KEY_RIGHT, 3, &a); ArcadeDraw (&S); Save (argv[1], "2c-games-letter-jump");
  Press (KEY_OK, 1, &a);
  printf ("OK on a game -> run: %s | %s | %s\n", a.RunConsole ? a.RunConsole->Core : "(none)", a.RunGame ? a.RunGame->Label : "", a.RunGame ? a.RunGame->Path : "");
  if (a.RunGame) ArcadeGameEnded (a.RunConsole, a.RunGame);
  Press (KEY_BACK, 1, &a); ArcadeDraw (&S); Save (argv[1], "3-home-after-game");
  Press (KEY_CONTINUE, 1, &a); printf ("X on home -> continue: %s\n", a.RunGame ? a.RunGame->Label : "(none)");
  Press (KEY_MENU, 1, &a); ArcadeDraw (&S); Save (argv[1], "4-about");
  Press (KEY_LEFT, 1, &a); Press (KEY_BACK, 1, &a);
  // wrap-around and letter jumps must never leave the list
  Press (KEY_OK, 1, &a); for (int i = 0; i < 500; i++) { Press (i % 3 ? KEY_LEFT : KEY_UP, 1, &a); Press (KEY_RIGHT, i % 5, &a); }
  ArcadeDraw (&S); printf ("stress: survived 500 mixed moves\n");
  // 0.2: favourites. Mark two games in the first console, one in the second; the Favourites list appears first on
  // the home screen; a game started from it runs on its own console's core; unmarking the last one closes the list.
  char favs[512]; snprintf (favs, sizeof favs, "%s/favourites", argv[1]); remove (favs);
  ArcadeInit (argv[2], "/nonexistent", state, "Radxa Cubie A7A", A733_ARCADE_VERSION);
  Press (KEY_OK, 1, &a); Press (KEY_FAVOURITE, 1, &a); Press (KEY_DOWN, 2, &a); Press (KEY_FAVOURITE, 1, &a);
  ArcadeDraw (&S); Save (argv[1], "5-games-with-favourites");
  Press (KEY_BACK, 1, &a); Press (KEY_DOWN, 1, &a); Press (KEY_OK, 1, &a); Press (KEY_DOWN, 1, &a); Press (KEY_FAVOURITE, 1, &a);
  Press (KEY_BACK, 1, &a); ArcadeDraw (&S); Save (argv[1], "6-home-with-favourites");
  ArcadeInit (argv[2], "/nonexistent", state, "Radxa Cubie A7A", A733_ARCADE_VERSION);    // as after a restart
  Press (KEY_OK, 1, &a); ArcadeDraw (&S); Save (argv[1], "7-favourites-list");
  Press (KEY_OK, 1, &a);
  printf ("OK in Favourites -> run: %s | %s\n", a.RunConsole ? a.RunConsole->Core : "(none)", a.RunGame ? a.RunGame->Label : "");
  if (a.RunGame) { ArcadeGameEnded (a.RunConsole, a.RunGame); ArcadeInit (argv[2], "/nonexistent", state, "Radxa Cubie A7A", A733_ARCADE_VERSION); }
  ArcadeDraw (&S); Save (argv[1], "8-back-in-favourites-after-game");
  for (int i = 0; i < 3; i++) Press (KEY_FAVOURITE, 1, &a);
  ArcadeDraw (&S); Save (argv[1], "9-home-after-unmarking-all");
  Press (KEY_MENU, 1, &a); Press (KEY_DOWN, 1, &a); ArcadeDraw (&S); Save (argv[1], "10-about-no-downloader");
  FILE *ff = fopen (favs, "r"); int left = 0; if (ff) { int c; while ((c = fgetc (ff)) != EOF) if (c == '\n') left++; fclose (ff); }
  printf ("favourites left in the file: %d\n", left);
  return 0;
}
