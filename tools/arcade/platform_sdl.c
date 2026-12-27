// platform_sdl.c - A733 Arcade on a real screen: an SDL2 window (full screen under the kiosk compositor), the game
// controller and keyboard, and starting RetroArch for the chosen game.
//
// Everything about what is on the screen lives in arcade.c; this file only shows its surface and feeds it keys.
//
// Environment (all optional):
//   A733_ROMS       games folders            (default /home/retro/roms)
//   A733_CORES      libretro cores           (default /usr/lib/aarch64-linux-gnu/libretro)
//   A733_RETROARCH  RetroArch program        (default retroarch)
//   A733_RA_CONFIG  RetroArch settings file  (default ~/.config/retroarch/retroarch.cfg)
//   A733_RA_FIXED   settings applied on top  (default /etc/a733-retro/fixed.cfg, skipped if missing)
//
// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
#include <SDL.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "arcade.h"

#define SCR_W  1920
#define SCR_H  1080
#define REPEAT_FIRST_MS  380
#define REPEAT_NEXT_MS   75

static SDL_Window    *mWin;
static SDL_Renderer  *mRen;
static SDL_Texture   *mTex;
static BYAI_SURFACE   mSurf;
static const char    *mRoms, *mCores, *mState;
static char           mBoard[96] = "A733 board";

static const char *Env (const char *Name, const char *Default) {
  const char *v = getenv (Name);
  return (v && *v) ? v : Default;
}

static void Present (void) {
  ArcadeDraw (&mSurf);
  SDL_UpdateTexture (mTex, NULL, mSurf.Px, SCR_W * 4);
  SDL_RenderClear (mRen);
  SDL_RenderCopy (mRen, mTex, NULL, NULL);
  SDL_RenderPresent (mRen);
  if (getenv ("A733_DEBUG")) { const uint32_t *px = mSurf.Px; fprintf (stderr, "a733-arcade: presented, pixel(100,100)=%08x pixel(960,540)=%08x\n", px[100*SCR_W+100], px[540*SCR_W+960]); }
}

static void OpenControllers (void) {
  for (int i = 0; i < SDL_NumJoysticks (); i++) {
    if (SDL_GameControllerFromInstanceID (SDL_JoystickGetDeviceInstanceID (i))) continue;   // already open
    if (SDL_IsGameController (i)) {
      SDL_GameController *c = SDL_GameControllerOpen (i);
      if (c) fprintf (stderr, "a733-arcade: controller %d: %s\n", i, SDL_GameControllerName (c));
    } else fprintf (stderr, "a733-arcade: joystick %d (%s) has no button layout SDL knows: not used\n", i, SDL_JoystickNameForIndex (i));
  }
}

static ARCADE_KEY FromButton (Uint8 b) {
  switch (b) {
    case SDL_CONTROLLER_BUTTON_DPAD_UP:    return KEY_UP;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:  return KEY_DOWN;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:  return KEY_LEFT;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return KEY_RIGHT;
    case SDL_CONTROLLER_BUTTON_A:          return KEY_OK;         // bottom face button
    case SDL_CONTROLLER_BUTTON_B:          return KEY_BACK;       // right face button
    case SDL_CONTROLLER_BUTTON_X:          return KEY_CONTINUE;
    case SDL_CONTROLLER_BUTTON_Y:          return KEY_FAVOURITE;
    case SDL_CONTROLLER_BUTTON_START:      return KEY_MENU;
    default:                               return KEY_NONE;
  }
}

static ARCADE_KEY FromKeyboard (SDL_Keycode k) {
  switch (k) {
    case SDLK_UP:     return KEY_UP;
    case SDLK_DOWN:   return KEY_DOWN;
    case SDLK_LEFT:   return KEY_LEFT;
    case SDLK_RIGHT:  return KEY_RIGHT;
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: return KEY_OK;
    case SDLK_ESCAPE: case SDLK_BACKSPACE: return KEY_BACK;
    case SDLK_x:      return KEY_CONTINUE;
    case SDLK_F1:     case SDLK_TAB: return KEY_MENU;
    default:          return KEY_NONE;
  }
}

// Start RetroArch with the game and wait for it to end. The window stays open underneath; the compositor shows the
// newest window on top, so RetroArch covers this program until it quits.
static void RunGame (const ARCADE_CONSOLE *C, const ARCADE_GAME *G) {
  char core[512], cfg[512];
  snprintf (core, sizeof core, "%s/%s_libretro.so", mCores, C->Core);
  snprintf (cfg, sizeof cfg, "%s/.config/retroarch/retroarch.cfg", Env ("HOME", "/home/retro"));
  const char *fixed = Env ("A733_RA_FIXED", "/etc/a733-retro/fixed.cfg");
  const char *argv[12]; int n = 0;
  argv[n++] = Env ("A733_RETROARCH", "retroarch");
  argv[n++] = "--verbose";
  argv[n++] = "--config"; argv[n++] = Env ("A733_RA_CONFIG", cfg);
  if (access (fixed, R_OK) == 0) { argv[n++] = "--appendconfig"; argv[n++] = fixed; }
  argv[n++] = "-L"; argv[n++] = core;
  argv[n++] = G->Path; argv[n] = NULL;

  fprintf (stderr, "a733-arcade: starting %s with %s\n", G->Path, core);
  pid_t pid = fork ();
  if (pid == 0) { execvp (argv[0], (char *const *)argv); fprintf (stderr, "a733-arcade: cannot start %s: %s\n", argv[0], strerror (errno)); _exit (127); }
  if (pid < 0) { fprintf (stderr, "a733-arcade: fork failed: %s\n", strerror (errno)); return; }
  int status = 0;
  for (;;) {                                           // keep answering the compositor while the game runs
    pid_t r = waitpid (pid, &status, WNOHANG);
    if (r == pid || (r < 0 && errno != EINTR)) break;
    SDL_Event e;
    while (SDL_PollEvent (&e)) if (e.type == SDL_QUIT) { kill (pid, SIGTERM); }
    SDL_Delay (100);
  }
  fprintf (stderr, "a733-arcade: game ended (status %d)\n", WIFEXITED (status) ? WEXITSTATUS (status) : -1);
  ArcadeGameEnded (C, G);
  ArcadeInit (mRoms, mCores, mState, mBoard, A733_ARCADE_VERSION);   // games may have been added meanwhile
  SDL_FlushEvents (SDL_FIRSTEVENT, SDL_LASTEVENT);     // buttons pressed in the game are not for this menu
  SDL_RaiseWindow (mWin);
}

int main (void) {
  static char state[512];
  mRoms = Env ("A733_ROMS", "/home/retro/roms");
  mCores = Env ("A733_CORES", "/usr/lib/aarch64-linux-gnu/libretro");
  snprintf (state, sizeof state, "%s/.config/a733-arcade", Env ("HOME", "/home/retro"));
  mkdir (state, 0755);
  strncat (state, "/state", sizeof state - strlen (state) - 1);
  mState = state;
  FILE *f = fopen ("/proc/device-tree/model", "r");
  if (f) { size_t n = fread (mBoard, 1, sizeof mBoard - 1, f); mBoard[n] = 0; fclose (f); }

  // A kiosk window has no title bar, so SDL need not load libdecor and, through its plugin, all of GTK.
  SDL_SetHint ("SDL_VIDEO_WAYLAND_ALLOW_LIBDECOR", "0");
  // Left to choose, SDL tries desktop OpenGL first, and on the A733's PowerVR GPU that never returns: the program
  // sits there with a black screen (Cubie A7A, 2026-12-27). GLES 2 works, and so does the software renderer.
  // SDL_RENDER_DRIVER in the environment still wins.
  if (!getenv ("SDL_RENDER_DRIVER")) SDL_SetHint (SDL_HINT_RENDER_DRIVER, "opengles2");
  if (SDL_Init (SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) { fprintf (stderr, "a733-arcade: SDL: %s\n", SDL_GetError ()); return 1; }
  mWin = SDL_CreateWindow ("A733 Arcade", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, SCR_W, SCR_H, SDL_WINDOW_FULLSCREEN_DESKTOP);
  if (!mWin) { fprintf (stderr, "a733-arcade: window: %s\n", SDL_GetError ()); return 1; }
  mRen = SDL_CreateRenderer (mWin, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
  if (!mRen) { SDL_SetHint (SDL_HINT_RENDER_DRIVER, "software"); mRen = SDL_CreateRenderer (mWin, -1, SDL_RENDERER_SOFTWARE); }
  if (!mRen) { fprintf (stderr, "a733-arcade: renderer: %s\n", SDL_GetError ()); return 1; }
  { SDL_RendererInfo ri; int ww = 0, wh = 0; SDL_GetRendererInfo (mRen, &ri); SDL_GetWindowSize (mWin, &ww, &wh);
    fprintf (stderr, "a733-arcade %s: video %s, renderer %s, window %dx%d\n", A733_ARCADE_VERSION, SDL_GetCurrentVideoDriver (), ri.name, ww, wh); }
  SDL_RenderSetLogicalSize (mRen, SCR_W, SCR_H);               // any screen size: scaled, proportions kept
  SDL_SetHint (SDL_HINT_RENDER_SCALE_QUALITY, "1");
  mTex = SDL_CreateTexture (mRen, SDL_PIXELFORMAT_RGB888, SDL_TEXTUREACCESS_STREAMING, SCR_W, SCR_H);
  SDL_ShowCursor (SDL_DISABLE);
  mSurf.W = SCR_W; mSurf.H = SCR_H; mSurf.Px = malloc ((size_t)SCR_W * SCR_H * 4); GfxDirtyReset (&mSurf);
  OpenControllers ();
  ArcadeInit (mRoms, mCores, mState, mBoard, A733_ARCADE_VERSION);
  Present ();

  ARCADE_KEY held = KEY_NONE; Uint32 next = 0;
  for (;;) {
    SDL_Event e; ARCADE_KEY key = KEY_NONE; int redraw = 0;
    if (SDL_WaitEventTimeout (&e, 40)) {
      switch (e.type) {
        case SDL_QUIT: return 0;
        case SDL_CONTROLLERDEVICEADDED: OpenControllers (); break;
        case SDL_WINDOWEVENT: redraw = 1; if (getenv ("A733_DEBUG")) fprintf (stderr, "a733-arcade: window event %d (%d, %d)\n", e.window.event, e.window.data1, e.window.data2); break;
        case SDL_CONTROLLERBUTTONDOWN:
          key = FromButton (e.cbutton.button);
          if (key >= KEY_UP && key <= KEY_RIGHT) { held = key; next = SDL_GetTicks () + REPEAT_FIRST_MS; }
          break;
        case SDL_CONTROLLERBUTTONUP:
          if (FromButton (e.cbutton.button) == held) held = KEY_NONE;
          break;
        case SDL_KEYDOWN: key = FromKeyboard (e.key.keysym.sym); break;   // the keyboard repeats by itself
      }
    }
    if (key == KEY_NONE && held != KEY_NONE && SDL_TICKS_PASSED (SDL_GetTicks (), next)) { key = held; next = SDL_GetTicks () + REPEAT_NEXT_MS; }
    if (key != KEY_NONE) {
      ARCADE_ACTION act;
      redraw |= ArcadeKey (key, &act);
      if (act.RunGame) { held = KEY_NONE; RunGame (act.RunConsole, act.RunGame); redraw = 1; }
      if (act.Quit) return 0;
    }
    if (redraw) Present ();
  }
}
