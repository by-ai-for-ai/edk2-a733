// arcade.c - A733 Arcade: games folders, screen state, key handling and drawing. See arcade.h.
//
// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "arcade.h"

// One row per console the image has a core for: name, short tag, core, the core's own name, file types (without
// archives), and the folder names under roms/ that belong to it. The same table as a733-retro-playlists.
typedef struct {
  const char *Name, *Tag, *Core, *CoreName, *Exts, *Folders;
} CONSOLE_DEF;

static const CONSOLE_DEF CONSOLES[] = {
  { "Nintendo Entertainment System", "NES",  "nestopia",               "Nestopia",            "nes fds unf unif", "nes famicom fds" },
  { "Super Nintendo",                "SNES", "bsnes_mercury_balanced", "bsnes-mercury",       "sfc smc bs st",    "snes sfc superfamicom" },
  { "Game Boy",                      "GB",   "gambatte",               "Gambatte",            "gb dmg",           "gb gameboy" },
  { "Game Boy Color",                "GBC",  "gambatte",               "Gambatte",            "gbc",              "gbc" },
  { "Game Boy Advance",              "GBA",  "mgba",                   "mGBA",                "gba",              "gba" },
  { "Nintendo DS",                   "NDS",  "desmume",                "DeSmuME",             "nds",              "nds ds" },
  { "Virtual Boy",                   "VB",   "mednafen_vb",            "Beetle VB",           "vb vboy",          "vb virtualboy" },
  { "WonderSwan",                    "WS",   "mednafen_wswan",         "Beetle WonderSwan",   "ws",               "ws wonderswan" },
  { "WonderSwan Color",              "WSC",  "mednafen_wswan",         "Beetle WonderSwan",   "wsc",              "wsc wonderswancolor" },
};
#define NCONS  ((int)(sizeof (CONSOLES) / sizeof (CONSOLES[0])))
#define ROWS   7                       // game rows on screen

typedef enum { SCREEN_HOME, SCREEN_GAMES, SCREEN_ABOUT } SCREEN;

static ARCADE_CONSOLE  mCons[NCONS];
static SCREEN          mScreen;
static int             mHomeSel, mGameSel;
static ARCADE_CONSOLE  *mCur;                       // console whose games are listed
static char            mRoms[256], mCoreDir[256], mState[256];
static char            mLastPath[1024], mLastLabel[256], mLastConsole[64];
static BYAI_UI_CHROME  mChrome;
static char            mText[ROWS + 8][160];         // strings built for the screen being drawn

static int HasWord (const char *List, const char *Word) {
  size_t n = strlen (Word);
  for (const char *p = List; *p;) {
    const char *e = strchr (p, ' ');
    size_t l = e ? (size_t)(e - p) : strlen (p);
    if (l == n && strncasecmp (p, Word, n) == 0) return 1;
    p += l; while (*p == ' ') p++;
  }
  return 0;
}

static int ByLabel (const void *a, const void *b) {
  return strcasecmp (((const ARCADE_GAME *)a)->Label, ((const ARCADE_GAME *)b)->Label);
}

// Add the games of one folder (and its sub-folders) to C. A game that exists unpacked and as an archive is listed
// once; the unpacked file wins.
static void ScanFolder (ARCADE_CONSOLE *C, const CONSOLE_DEF *D, const char *Dir, int Depth) {
  DIR *d = opendir (Dir);
  if (!d) return;
  for (struct dirent *e; (e = readdir (d));) {
    char path[1024]; struct stat st;
    if (e->d_name[0] == '.') continue;
    snprintf (path, sizeof path, "%s/%s", Dir, e->d_name);
    if (stat (path, &st) != 0) continue;
    if (S_ISDIR (st.st_mode)) { if (Depth < 3) ScanFolder (C, D, path, Depth + 1); continue; }
    const char *dot = strrchr (e->d_name, '.');
    if (!dot || dot == e->d_name) continue;
    int native = HasWord (D->Exts, dot + 1), archive = HasWord ("zip 7z", dot + 1);
    if (!native && !archive) continue;
    char label[256]; snprintf (label, sizeof label, "%.*s", (int)(dot - e->d_name), e->d_name);
    int dup = -1;
    for (int i = 0; i < C->Count; i++) if (strcmp (C->Games[i].Label, label) == 0) { dup = i; break; }
    if (dup >= 0) { if (native) { free (C->Games[dup].Path); C->Games[dup].Path = strdup (path); } continue; }
    if (C->Count % 256 == 0) C->Games = realloc (C->Games, (C->Count + 256) * sizeof (ARCADE_GAME));
    C->Games[C->Count].Label = strdup (label); C->Games[C->Count].Path = strdup (path); C->Count++;
  }
  closedir (d);
}

static void LoadState (void) {
  FILE *f = fopen (mState, "r");
  if (!f) return;
  char line[1100];
  while (fgets (line, sizeof line, f)) {
    line[strcspn (line, "\n")] = 0;
    if (strncmp (line, "console=", 8) == 0) snprintf (mLastConsole, sizeof mLastConsole, "%s", line + 8);
    else if (strncmp (line, "label=", 6) == 0) snprintf (mLastLabel, sizeof mLastLabel, "%s", line + 6);
    else if (strncmp (line, "path=", 5) == 0) snprintf (mLastPath, sizeof mLastPath, "%s", line + 5);
  }
  fclose (f);
}

void ArcadeGameEnded (const ARCADE_CONSOLE *C, const ARCADE_GAME *G) {
  snprintf (mLastConsole, sizeof mLastConsole, "%s", C->Tag);
  snprintf (mLastLabel, sizeof mLastLabel, "%s", G->Label);
  snprintf (mLastPath, sizeof mLastPath, "%s", G->Path);
  FILE *f = fopen (mState, "w");
  if (!f) return;
  fprintf (f, "console=%s\nlabel=%s\npath=%s\n", mLastConsole, mLastLabel, mLastPath);
  fclose (f);
}

void ArcadeInit (const char *Roms, const char *CoreDir, const char *State, const char *Board, const char *Version) {
  snprintf (mRoms, sizeof mRoms, "%s", Roms); snprintf (mCoreDir, sizeof mCoreDir, "%s", CoreDir);
  snprintf (mState, sizeof mState, "%s", State);
  mChrome.Board = Board; mChrome.Version = Version; mChrome.Title = "A733 Arcade"; mChrome.VersionWord = "system ";
  for (int i = 0; i < NCONS; i++) {
    ARCADE_CONSOLE *C = &mCons[i]; const CONSOLE_DEF *D = &CONSOLES[i];
    for (int g = 0; g < C->Count; g++) { free (C->Games[g].Label); free (C->Games[g].Path); }
    free (C->Games); memset (C, 0, sizeof *C);
    C->Name = D->Name; C->Tag = D->Tag; C->Core = D->Core; C->CoreName = D->CoreName;
    snprintf (C->FolderShown, sizeof C->FolderShown, "roms/%.*s", (int)strcspn (D->Folders, " "), D->Folders);
    C->Folder = C->FolderShown;
    DIR *d = opendir (mRoms);
    if (!d) continue;
    for (struct dirent *e; (e = readdir (d));) {
      if (e->d_name[0] != '.' && HasWord (D->Folders, e->d_name)) {
        char path[512]; snprintf (path, sizeof path, "%s/%s", mRoms, e->d_name);
        snprintf (C->FolderShown, sizeof C->FolderShown, "roms/%s", e->d_name);
        ScanFolder (C, D, path, 0);
      }
    }
    closedir (d);
    if (C->Count) qsort (C->Games, C->Count, sizeof (ARCADE_GAME), ByLabel);
  }
  LoadState ();
  mScreen = SCREEN_HOME; mHomeSel = 0; mGameSel = 0; mCur = NULL;
}

// The home list: consoles that have games first, then the ones still empty, then the last entry (About).
static int HomeOrder (ARCADE_CONSOLE **Out) {
  int n = 0;
  for (int i = 0; i < NCONS; i++) if (mCons[i].Count) Out[n++] = &mCons[i];
  int with = n;
  for (int i = 0; i < NCONS; i++) if (!mCons[i].Count) Out[n++] = &mCons[i];
  return with;
}

static const ARCADE_GAME *FindLast (const ARCADE_CONSOLE **C) {
  for (int i = 0; i < NCONS; i++)
    if (strcmp (mCons[i].Tag, mLastConsole) == 0)
      for (int g = 0; g < mCons[i].Count; g++)
        if (strcmp (mCons[i].Games[g].Path, mLastPath) == 0) { *C = &mCons[i]; return &mCons[i].Games[g]; }
  return NULL;
}

static char Initial (const char *Label) {
  char c = (char)toupper ((unsigned char)Label[0]);
  return (c >= 'A' && c <= 'Z') ? c : '#';
}

int ArcadeKey (ARCADE_KEY Key, ARCADE_ACTION *Act) {
  ARCADE_CONSOLE *order[NCONS]; int with = HomeOrder (order);
  int homeCount = with + 1;                           // consoles with games, then About
  memset (Act, 0, sizeof *Act);
  if (Key == KEY_NONE) return 0;

  if (Key == KEY_CONTINUE) {                          // start the last game again, from any screen
    const ARCADE_CONSOLE *c; const ARCADE_GAME *g = FindLast (&c);
    if (g) { Act->RunConsole = c; Act->RunGame = g; }
    return 0;
  }
  switch (mScreen) {
    case SCREEN_HOME:
      if (Key == KEY_UP)   { mHomeSel = (mHomeSel + homeCount - 1) % homeCount; return 1; }
      if (Key == KEY_DOWN) { mHomeSel = (mHomeSel + 1) % homeCount; return 1; }
      if (Key == KEY_MENU) { mScreen = SCREEN_ABOUT; return 1; }
      if (Key == KEY_OK) {
        if (mHomeSel < with) { mCur = order[mHomeSel]; mGameSel = 0; mScreen = SCREEN_GAMES; }
        else mScreen = SCREEN_ABOUT;
        return 1;
      }
      return 0;
    case SCREEN_GAMES:
      if (Key == KEY_BACK) { mScreen = SCREEN_HOME; return 1; }
      if (Key == KEY_UP)   { mGameSel = (mGameSel + mCur->Count - 1) % mCur->Count; return 1; }
      if (Key == KEY_DOWN) { mGameSel = (mGameSel + 1) % mCur->Count; return 1; }
      if (Key == KEY_RIGHT || Key == KEY_LEFT) {      // next / previous first letter
        char here = Initial (mCur->Games[mGameSel].Label); int i = mGameSel;
        if (Key == KEY_RIGHT) {
          while (i < mCur->Count && Initial (mCur->Games[i].Label) == here) i++;
          if (i >= mCur->Count) i = 0;
        } else {
          while (i > 0 && Initial (mCur->Games[i].Label) == here) i--;          // last game of the letter before
          if (Initial (mCur->Games[i].Label) == here) i = mCur->Count - 1;       // was at the first letter: wrap
          char prev = Initial (mCur->Games[i].Label);
          while (i > 0 && Initial (mCur->Games[i - 1].Label) == prev) i--;       // back to that letter's first game
        }
        mGameSel = i; return 1;
      }
      if (Key == KEY_OK) { Act->RunConsole = mCur; Act->RunGame = &mCur->Games[mGameSel]; return 0; }
      return 0;
    case SCREEN_ABOUT:
      if (Key == KEY_BACK || Key == KEY_OK || Key == KEY_MENU) { mScreen = SCREEN_HOME; return 1; }
      return 0;
  }
  return 0;
}

static const char *Plural (int n, const char *One, const char *Many, char *Buf, size_t Len) {
  if (n >= 1000) snprintf (Buf, Len, "%d,%03d %s", n / 1000, n % 1000, Many);
  else snprintf (Buf, Len, "%d %s", n, n == 1 ? One : Many);
  return Buf;
}

static void DrawHome (BYAI_SURFACE *S) {
  ARCADE_CONSOLE *order[NCONS]; int with = HomeOrder (order);
  static BYAI_UI_ITEM items[NCONS + 1]; static BYAI_UI_FACT facts[NCONS + 1][4];
  static char info[NCONS + 1][320], count[NCONS][40];
  const ARCADE_CONSOLE *lc; const ARCADE_GAME *last = FindLast (&lc);
  int n = 0;
  memset (items, 0, sizeof items);
  for (int i = 0; i < with; i++, n++) {
    ARCADE_CONSOLE *c = order[i];
    items[n].Title = c->Name; items[n].Tag = c->Tag;
    items[n].Detail = Plural (c->Count, "game", "games", count[n], sizeof count[n]);
    if (last && lc == c) snprintf (info[n], sizeof info[n], "Last played here: %s. Press X to carry on with it, or A to open the list.", last->Label);
    else snprintf (info[n], sizeof info[n], "Press A to open the list and pick a game.");
    items[n].Info = info[n];
    facts[n][0] = (BYAI_UI_FACT){ "Games", count[n] }; facts[n][1] = (BYAI_UI_FACT){ "Runs on", c->CoreName };
    facts[n][2] = (BYAI_UI_FACT){ "Folder", c->FolderShown };
    items[n].Facts = facts[n]; items[n].FactCount = 3;
  }
  items[n].Title = "About this console"; items[n].Detail = "How to add games, what it is built from";
  items[n].Info = "How to copy your own games onto the console, which consoles it can play, and the free software it is built from.";
  n++;
  static const BYAI_UI_HINT hints[] = { { "D-pad", "Select" }, { "A", "Open" }, { "X", "Continue last game" }, { "Start", "About" } };
  if (mHomeSel >= n) mHomeSel = n - 1;
  UiDrawMenu (S, &mChrome, items, (UINTN)n, (UINTN)mHomeSel, items[mHomeSel].Facts, items[mHomeSel].FactCount, hints, 4);
}

static void DrawGames (BYAI_SURFACE *S) {
  static BYAI_UI_ITEM items[ROWS]; static char sub[160], info[320];
  static BYAI_UI_FACT facts[3]; static char pos[48], total[40];
  int first = mGameSel - ROWS / 2;
  if (first > mCur->Count - ROWS) first = mCur->Count - ROWS;
  if (first < 0) first = 0;
  int shown = mCur->Count < ROWS ? mCur->Count : ROWS;
  memset (items, 0, sizeof items);
  const ARCADE_GAME *g = &mCur->Games[mGameSel];
  const char *ext = strrchr (g->Path, '.');
  snprintf (pos, sizeof pos, "%d of %s", mGameSel + 1, Plural (mCur->Count, "game", "games", total, sizeof total));
  snprintf (info, sizeof info, "Press A to play. While you play, Start and Select together open the game menu, where you can save or leave the game.");
  facts[0] = (BYAI_UI_FACT){ "Position", pos }; facts[1] = (BYAI_UI_FACT){ "Runs on", mCur->CoreName };
  facts[2] = (BYAI_UI_FACT){ "File", ext ? ext + 1 : "" };
  for (int i = 0; i < shown; i++) {
    snprintf (mText[i], sizeof mText[i], "%s", mCur->Games[first + i].Label);
    items[i].Title = mText[i]; items[i].Number = (UINTN)(first + i + 1);
    items[i].Info = info; items[i].Facts = facts; items[i].FactCount = 3;
  }
  snprintf (sub, sizeof sub, "Letter %c. Left and Right jump to the previous and next letter.", Initial (g->Label));
  static const BYAI_UI_HINT hints[] = { { "D-pad", "Select" }, { "Left/Right", "Letter" }, { "A", "Play" }, { "B", "Back" } };
  UiDrawPicker (S, &mChrome, BYAI_UI_STEP_NONE, mCur->Name, sub, items, (UINTN)shown, (UINTN)(mGameSel - first), NULL, NULL, hints, 4);
}

static void DrawAbout (BYAI_SURFACE *S) {
  static BYAI_UI_ITEM items[4]; static BYAI_UI_FACT facts[NCONS]; static char folders[NCONS][64];
  memset (items, 0, sizeof items);
  for (int i = 0; i < NCONS; i++) {
    snprintf (folders[i], sizeof folders[i], "%s", mCons[i].FolderShown);
    facts[i] = (BYAI_UI_FACT){ mCons[i].Name, folders[i] };
  }
  items[0].Title = "Adding your games";
  items[0].Detail = "One folder per console";
  items[0].Info = "This console ships with no games and downloads none. Copy your own into the folder for their console, over the network or from a USB drive. They are listed the next time this program starts.";
  items[0].Facts = facts; items[0].FactCount = NCONS;
  static const BYAI_UI_HINT hints[] = { { "B", "Back" } };
  UiDrawMenu (S, &mChrome, items, 1, 0, facts, NCONS, hints, 1);
}

void ArcadeDraw (BYAI_SURFACE *S) {
  switch (mScreen) {
    case SCREEN_HOME:  DrawHome (S); break;
    case SCREEN_GAMES: DrawGames (S); break;
    case SCREEN_ABOUT: DrawAbout (S); break;
  }
}
