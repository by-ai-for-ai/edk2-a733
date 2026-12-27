/** @file
  ByaiUi screens (see ByaiUi.h). The look follows the boot artwork: navy ground with the artwork ghosted behind,
  cut-corner panels, traces that run cyan to magenta and end in dots, small monospace tables, and the glowing chip.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/ByaiUi.h>

#define MARGIN  72
#define ALL_CUTS  (BYAI_CUT_TL | BYAI_CUT_TR | BYAI_CUT_BL | BYAI_CUT_BR)

STATIC CONST CHAR8  *mStepName[4] = { "Network", "Operating system", "Storage", "Install" };

STATIC
UINT32
KindColor (
  IN UINT8  Kind
  )
{
  switch (Kind) {
    case BYAI_UI_KIND_STRONG: return BYAI_WHITE;
    case BYAI_UI_KIND_GOOD:   return BYAI_GREEN;
    case BYAI_UI_KIND_WARN:   return BYAI_AMBER;
    case BYAI_UI_KIND_BAD:    return BYAI_RED;
    case BYAI_UI_KIND_DIM:    return BYAI_TEAL;
    case BYAI_UI_KIND_ACCENT: return BYAI_CYAN;
    default:                  return 0xC4E4EE;
  }
}

STATIC
VOID
RightText (
  IN OUT BYAI_SURFACE  *S,
  IN CONST BYAI_FONT   *F,
  IN INT32             Right,
  IN INT32             Y,
  IN CONST CHAR8       *Text,
  IN UINT32            Color
  )
{
  GfxText (S, F, Right - GfxTextWidth (F, Text), Y, Text, Color);
}

VOID
UiBuildBase (
  IN OUT BYAI_SURFACE      *S,
  IN CONST BYAI_UI_CHROME  *C
  )
{
  GfxBackdrop (S, C->Art, C->ArtW, C->ArtH, 46);
  //
  // The artwork is busy; lay a navy veil over it so panels sit on a calm ground, and a firmer one under the
  // header text (the artwork has a wordmark of its own up there).
  //
  GfxFill (S, 0, 0, S->W, S->H, BYAI_NAVY, 96);
  GfxFill (S, 48, 40, S->W - 96, 84, BYAI_NAVY, 150);
}

/**
  Background, header (chip mark, "A733 EDK2", board and firmware version), the trace under it, the step rail, and
  the key hints along the bottom. Returns the Y where the screen's own content starts.
**/
STATIC
INT32
Chrome (
  IN OUT BYAI_SURFACE      *S,
  IN CONST BYAI_UI_CHROME  *C,
  IN UINTN                 Step,
  IN CONST BYAI_UI_HINT    *Hints,
  IN UINTN                 HintCount
  )
{
  INT32  X;
  INT32  Y;
  INT32  W;
  INT32  I;
  INT32  Seg;
  INT32  Kw;

  if (C->Base != NULL) {
    for (I = 0; I < S->W * S->H; I++) {
      S->Px[I] = C->Base[I];
    }

    S->Dx0 = 0;
    S->Dy0 = 0;
    S->Dx1 = S->W;
    S->Dy1 = S->H;
  } else {
    UiBuildBase (S, C);
  }

  GfxChip (S, MARGIN + 34, 76, 68, 256);
  GfxText (S, &gByaiFontDisplay, MARGIN + 92, 38, C->Title != NULL ? C->Title : "A733 EDK2", BYAI_WHITE);
  RightText (S, &gByaiFontBody, S->W - MARGIN, 44, C->Board, BYAI_CYAN_HI);
  X = S->W - MARGIN - GfxTextWidth (&gByaiFontMono, C->Version) - GfxTextWidth (&gByaiFontMono, (C->VersionWord != NULL ? C->VersionWord : "firmware "));
  X = GfxText (S, &gByaiFontMono, X, 82, (C->VersionWord != NULL ? C->VersionWord : "firmware "), BYAI_TEAL);
  GfxText (S, &gByaiFontMono, X, 82, C->Version, BYAI_MAGENTA);

  GfxGlowLineH (S, MARGIN, 132, S->W - 2 * MARGIN, BYAI_CYAN, BYAI_MAGENTA);
  GfxDot (S, MARGIN, 133, 6, BYAI_CYAN, TRUE);
  GfxDot (S, S->W - MARGIN, 133, 6, BYAI_MAGENTA, TRUE);
  Y = 168;

  if (Step != BYAI_UI_STEP_NONE) {
    //
    // Step rail: four nodes on one trace. Done steps are magenta, the current one glows cyan, the rest are dim.
    //
    W   = S->W - 2 * MARGIN;
    Seg = W / 4;
    for (I = 0; I < 4; I++) {
      X  = MARGIN + I * Seg;
      Kw = X + 22 + GfxTextWidth (&gByaiFontBody, mStepName[I]) + 14;
      if (I < 3) {
        GfxFill (S, Kw, Y + 13, X + Seg - 16 - Kw, 2, ((UINTN)I < Step) ? BYAI_MAGENTA : BYAI_GRID, 255);
      }

      if ((UINTN)I < Step) {
        GfxDot (S, X + 2, Y + 14, 8, BYAI_MAGENTA, TRUE);
        GfxText (S, &gByaiFontBody, X + 22, Y - 4, mStepName[I], BYAI_VIOLET);
      } else if ((UINTN)I == Step) {
        GfxDot (S, X + 2, Y + 14, 10, BYAI_CYAN_HI, TRUE);
        GfxText (S, &gByaiFontBody, X + 22, Y - 4, mStepName[I], BYAI_CYAN_HI);
      } else {
        GfxDot (S, X + 2, Y + 14, 8, BYAI_GRID, FALSE);
        GfxText (S, &gByaiFontBody, X + 22, Y - 4, mStepName[I], BYAI_GRID + 0x202020);
      }
    }

    Y += 64;
  }

  //
  // Key hints: a key cap, then what it does.
  //
  GfxFill (S, MARGIN, S->H - 92, S->W - 2 * MARGIN, 1, BYAI_GRID, 255);
  X = MARGIN;
  for (I = 0; I < (INT32)HintCount; I++) {
    Kw = GfxTextWidth (&gByaiFontMono, Hints[I].Key) + 20;
    GfxPanel (S, X, S->H - 72, Kw, 34, 5, BYAI_CUT_TL | BYAI_CUT_BR, BYAI_PANEL_HI, 255, BYAI_CYAN, BYAI_CYAN, 1, FALSE);
    GfxText (S, &gByaiFontMono, X + 10, S->H - 68, Hints[I].Key, BYAI_CYAN_HI);
    X = GfxText (S, &gByaiFontBody, X + Kw + 12, S->H - 73, Hints[I].Label, BYAI_TEAL) + 36;
  }

  RightText (S, &gByaiFontMono, S->W - MARGIN, S->H - 66, "by-ai-for-ai.com", BYAI_VIOLET);
  return Y;
}

/**
  One list row. Selected: brighter fill, glowing cyan-to-magenta edge and three pin ticks on the left, like a chip
  pin row. Returns nothing; the caller advances Y by H + gap.
**/
STATIC
VOID
Row (
  IN OUT BYAI_SURFACE     *S,
  IN CONST BYAI_UI_ITEM   *It,
  IN UINTN                Number,
  IN INT32                X,
  IN INT32                Y,
  IN INT32                W,
  IN INT32                H,
  IN BOOLEAN              Selected,
  IN BOOLEAN              Hero
  )
{
  CONST BYAI_FONT  *Tf;
  CHAR8            Num[4];
  INT32            Tx;
  INT32            Ty;
  INT32            TagW;
  INT32            I;
  UINT32           TitleC;

  Tf = Hero ? &gByaiFontHead : &gByaiFontBody;
  if (Selected) {
    GfxPanel (S, X, Y, W, H, 14, BYAI_CUT_TL | BYAI_CUT_BR, BYAI_PANEL_HI, 236, BYAI_CYAN, BYAI_MAGENTA, 2, TRUE);
    for (I = 0; I < 3; I++) {
      GfxFill (S, X - 14, Y + H / 2 - 13 + I * 11, 12, 4, BYAI_CYAN_HI, 255);
    }
  } else {
    GfxPanel (S, X, Y, W, H, 14, BYAI_CUT_TL | BYAI_CUT_BR, BYAI_PANEL, 214, BYAI_GRID, BYAI_GRID, 1, FALSE);
  }

  TitleC = It->Disabled ? (BYAI_GRID + 0x282828) : Selected ? BYAI_WHITE : 0xC4E4EE;
  Tx     = X + 28;
  if (Number != 0) {
    Num[0] = (CHAR8)('0' + (Number % 10));
    Num[1] = '\0';
    if (It->Disabled) {
      Num[0] = '-';
    } else if (Number >= 10) {
      Num[0] = (CHAR8)('0' + (Number / 10) % 10);
      Num[1] = (CHAR8)('0' + (Number % 10));
      Num[2] = '\0';
    }

    GfxText (S, &gByaiFontMono, Tx, Y + (H - gByaiFontMono.Height) / 2, Num, Selected ? BYAI_MAGENTA : BYAI_TEAL);
    Tx += 34;
  }

  TagW = (It->Tag != NULL) ? GfxTextWidth (&gByaiFontMono, It->Tag) + 28 : 0;
  if (It->Bars != 0) {
    //
    // Signal meter: four bars of rising height, lit from the left.
    //
    for (I = 0; I < 4; I++) {
      GfxFill (
        S,
        X + W - 28 - TagW - 44 + I * 11,
        Y + H / 2 + 12 - (8 + I * 6),
        7,
        8 + I * 6,
        (I + 1 < (INT32)It->Bars) ? (It->Disabled ? BYAI_TEAL : BYAI_CYAN_HI) : BYAI_GRID,
        255
        );
    }

    TagW += 60;
  }

  if (It->Detail != NULL) {
    Ty = Y + (H - Tf->Height - gByaiFontMono.Height - 2) / 2;
    GfxTextClip (S, Tf, Tx, Ty, W - (Tx - X) - TagW - 20, It->Title, TitleC);
    GfxTextClip (S, &gByaiFontMono, Tx, Ty + Tf->Height + 2, W - (Tx - X) - TagW - 20, It->Detail, It->Disabled ? BYAI_GRID + 0x202020 : BYAI_TEAL);
  } else {
    GfxTextClip (S, Tf, Tx, Y + (H - Tf->Height) / 2, W - (Tx - X) - TagW - 20, It->Title, TitleC);
  }

  if (It->Tag != NULL) {
    RightText (S, &gByaiFontMono, X + W - 28, Y + (H - gByaiFontMono.Height) / 2, It->Tag, Selected ? BYAI_CYAN_HI : BYAI_TEAL);
  }
}

/**
  A two-column table in the style of the artwork's ADDRESS | NAME listings. Returns the Y below it.
**/
STATIC
INT32
FactTable (
  IN OUT BYAI_SURFACE     *S,
  IN CONST BYAI_UI_FACT   *Facts,
  IN UINTN                Count,
  IN INT32                X,
  IN INT32                Y,
  IN INT32                W,
  IN INT32                LabelW
  )
{
  UINTN  I;

  for (I = 0; I < Count; I++) {
    GfxText (S, &gByaiFontMono, X, Y, Facts[I].Label, BYAI_TEAL);
    GfxTextClip (S, &gByaiFontMono, X + LabelW, Y, W - LabelW, Facts[I].Value, BYAI_WHITE);
    Y += gByaiFontMono.Height + 9;
    GfxFill (S, X, Y - 5, W, 1, BYAI_GRID, 120);
  }

  return Y;
}

STATIC
VOID
SidePane (
  IN OUT BYAI_SURFACE     *S,
  IN INT32                X,
  IN INT32                Y,
  IN INT32                W,
  IN INT32                H,
  IN CONST CHAR8          *Title,
  IN CONST CHAR8          *Info       OPTIONAL,
  IN CONST BYAI_UI_FACT   *Facts,
  IN UINTN                FactCount
  )
{
  INT32  Ty;

  GfxPanel (S, X, Y, W, H, 26, BYAI_CUT_TR | BYAI_CUT_BL, BYAI_PANEL, 222, BYAI_VIOLET, BYAI_MAGENTA, 1, FALSE);
  Ty = Y + 26;
  GfxTextClip (S, &gByaiFontHead, X + 32, Ty, W - 64, Title, BYAI_CYAN_HI);
  Ty += gByaiFontHead.Height + 8;
  GfxGradH (S, X + 32, Ty, W - 64, 2, BYAI_CYAN, BYAI_MAGENTA, 255);
  Ty += 22;
  if ((Info != NULL) && (Info[0] != '\0')) {
    Ty = GfxTextWrap (S, &gByaiFontBody, X + 32, Ty, W - 64, 9, Info, 0xC4E4EE) + 22;
  }

  if (FactCount > 0) {
    FactTable (S, Facts, FactCount, X + 32, Ty, W - 64, 200);
  }
}

VOID
UiDrawMenu (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *C,
  IN CONST BYAI_UI_ITEM        *Items,
  IN UINTN                     Count,
  IN UINTN                     Sel,
  IN CONST BYAI_UI_FACT        *Facts,
  IN UINTN                     FactCount,
  IN CONST BYAI_UI_HINT        *Hints,
  IN UINTN                     HintCount
  )
{
  INT32  Y;
  INT32  ListW;
  INT32  H;
  UINTN  I;

  Y     = Chrome (S, C, BYAI_UI_STEP_NONE, Hints, HintCount) + 16;
  ListW = S->W * 50 / 100;
  SidePane (
    S,
    MARGIN + ListW + 56,
    Y,
    S->W - 2 * MARGIN - ListW - 56,
    S->H - Y - 124,
    (Sel < Count) ? Items[Sel].Title : "",
    (Sel < Count) ? Items[Sel].Info : NULL,
    Facts,
    FactCount
    );
  for (I = 0; I < Count; I++) {
    H = (I == 0) ? 132 : 78;
    Row (S, &Items[I], 0, MARGIN + 16, Y, ListW, H, (BOOLEAN)(I == Sel), (BOOLEAN)(I == 0));
    Y += H + 16;
  }
}

VOID
UiDrawCatalog (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *C,
  IN UINTN                     Step,
  IN CONST CHAR8               *Heading,
  IN CONST CHAR8               *Sub,
  IN CONST CHAR8 *CONST        *Tabs,
  IN UINTN                     TabCount,
  IN UINTN                     TabSel,
  IN CONST BYAI_UI_ITEM        *Items,
  IN UINTN                     Count,
  IN UINTN                     Sel,
  IN CONST CHAR8               *Typed       OPTIONAL,
  IN CONST CHAR8               *Notice      OPTIONAL,
  IN CONST BYAI_UI_HINT        *Hints,
  IN UINTN                     HintCount
  )
{
  INT32  Y;
  INT32  Top;
  INT32  ListW;
  INT32  Bottom;
  INT32  Tx;
  INT32  Tw;
  UINTN  I;
  UINTN  First;
  UINTN  Fit;
  UINTN  N;

  Y   = Chrome (S, C, Step, Hints, HintCount);
  Top = Y;
  GfxText (S, &gByaiFontHead, MARGIN + 16, Y, Heading, BYAI_WHITE);
  Y += gByaiFontHead.Height + 2;
  if (Sub != NULL) {
    GfxTextClip (S, &gByaiFontMono, MARGIN + 16, Y, S->W / 2, Sub, BYAI_TEAL);
  }

  Y    += 44;
  ListW = S->W * 50 / 100;
  if (TabCount > 0) {
    //
    // The tab row: names on one trace; the open tab is bright, sits in a cut-corner chip and lights its piece
    // of the trace.
    //
    Tx = MARGIN + 16;
    GfxFill (S, Tx, Y + 50, ListW, 2, BYAI_GRID, 255);
    for (I = 0; I < TabCount; I++) {
      Tw = GfxTextWidth (&gByaiFontBody, Tabs[I]) + 44;
      if (I == TabSel) {
        GfxPanel (S, Tx, Y, Tw, 50, 10, BYAI_CUT_TL | BYAI_CUT_TR, BYAI_PANEL_HI, 236, BYAI_CYAN, BYAI_MAGENTA, 2, FALSE);
        GfxGlowLineH (S, Tx, Y + 50, Tw, BYAI_CYAN, BYAI_MAGENTA);
        GfxText (S, &gByaiFontBody, Tx + 22, Y + 8, Tabs[I], BYAI_WHITE);
      } else {
        GfxText (S, &gByaiFontBody, Tx + 22, Y + 8, Tabs[I], BYAI_TEAL);
      }

      Tx += Tw + 6;
    }

    Y += 78;
  }

  Bottom = S->H - 124 - (((Notice != NULL) && (Notice[0] != '\0')) ? 150 : 0);
  Fit    = (UINTN)((Bottom - Y) / 100);
  First  = (Sel >= Fit) ? Sel - Fit + 1 : 0;
  N      = 0;
  for (I = 0; I < First; I++) {
    N += Items[I].Disabled ? 0 : 1;
  }

  for (I = First; (I < Count) && (I < First + Fit); I++) {
    N += Items[I].Disabled ? 0 : 1;
    Row (S, &Items[I], Items[I].Disabled ? 10 : (Items[I].Number != 0) ? Items[I].Number : N, MARGIN + 16, Y, ListW, 86, (BOOLEAN)(I == Sel), FALSE);
    Y += 100;
  }

  if ((Notice != NULL) && (Notice[0] != '\0')) {
    //
    // A notice from the publisher of the list (signed with it), under the list.
    //
    GfxPanel (S, MARGIN + 16, Bottom + 14, ListW, 136, 14, BYAI_CUT_TL | BYAI_CUT_BR, BYAI_PANEL, 214, BYAI_AMBER, BYAI_CORAL, 1, FALSE);
    GfxText (S, &gByaiFontMono, MARGIN + 44, Bottom + 24, "NOTICE", BYAI_AMBER);
    GfxTextWrap (S, &gByaiFontMono, MARGIN + 44, Bottom + 52, ListW - 56, 3, Notice, 0xC4E4EE);
  }

  if (First + Fit < Count) {
    GfxText (S, &gByaiFontMono, MARGIN + 44, Y - 8, "more below", BYAI_TEAL);
  }

  if ((Typed != NULL) && (Typed[0] != '\0')) {
    GfxText (S, &gByaiFontMono, MARGIN + ListW - 160, Top + 48, "typed:", BYAI_TEAL);
    GfxText (S, &gByaiFontMono, MARGIN + ListW - 90, Top + 48, Typed, BYAI_MAGENTA);
  }

  if (Sel < Count) {
    SidePane (
      S,
      MARGIN + ListW + 56,
      Top,
      S->W - 2 * MARGIN - ListW - 56,
      S->H - Top - 124,
      Items[Sel].Title,
      Items[Sel].Info,
      Items[Sel].Facts,
      Items[Sel].FactCount
      );
  }
}

VOID
UiDrawPicker (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *C,
  IN UINTN                     Step,
  IN CONST CHAR8               *Heading,
  IN CONST CHAR8               *Sub,
  IN CONST BYAI_UI_ITEM        *Items,
  IN UINTN                     Count,
  IN UINTN                     Sel,
  IN CONST CHAR8               *Typed       OPTIONAL,
  IN CONST CHAR8               *Notice      OPTIONAL,
  IN CONST BYAI_UI_HINT        *Hints,
  IN UINTN                     HintCount
  )
{
  UiDrawCatalog (S, C, Step, Heading, Sub, NULL, 0, 0, Items, Count, Sel, Typed, Notice, Hints, HintCount);
}

VOID
UiDrawInput (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *C,
  IN UINTN                     Step,
  IN CONST CHAR8               *Heading,
  IN CONST CHAR8               *Sub,
  IN CONST CHAR8               *Label,
  IN CONST CHAR8               *Value,
  IN CONST CHAR8               *Status      OPTIONAL,
  IN UINT8                     StatusKind,
  IN CONST CHAR8               *PaneTitle,
  IN CONST CHAR8               *PaneInfo    OPTIONAL,
  IN CONST BYAI_UI_FACT        *Facts,
  IN UINTN                     FactCount,
  IN CONST BYAI_UI_HINT        *Hints,
  IN UINTN                     HintCount
  )
{
  INT32  Y;
  INT32  Top;
  INT32  ListW;
  INT32  Pen;

  Y   = Chrome (S, C, Step, Hints, HintCount);
  Top = Y;
  GfxText (S, &gByaiFontHead, MARGIN + 16, Y, Heading, BYAI_WHITE);
  Y += gByaiFontHead.Height + 2;
  GfxTextClip (S, &gByaiFontMono, MARGIN + 16, Y, S->W / 2, Sub, BYAI_TEAL);
  Y    += 64;
  ListW = S->W * 50 / 100;
  GfxPanel (S, MARGIN + 16, Y, ListW, 230, 22, BYAI_CUT_TL | BYAI_CUT_BR, BYAI_PANEL, 228, BYAI_CYAN, BYAI_MAGENTA, 2, TRUE);
  GfxText (S, &gByaiFontMono, MARGIN + 52, Y + 30, Label, BYAI_CYAN);
  GfxPanel (S, MARGIN + 52, Y + 66, ListW - 72, 64, 10, BYAI_CUT_TL | BYAI_CUT_BR, BYAI_NAVY, 255, BYAI_CYAN, BYAI_MAGENTA, 2, FALSE);
  Pen = GfxTextClip (S, &gByaiFontHead, MARGIN + 74, Y + 75, ListW - 130, Value, BYAI_WHITE);
  GfxFill (S, Pen + 3, Y + 80, 3, 36, BYAI_CYAN_HI, 255);
  if ((Status != NULL) && (Status[0] != '\0')) {
    GfxTextClip (S, &gByaiFontBody, MARGIN + 52, Y + 156, ListW - 72, Status, KindColor (StatusKind));
  }

  SidePane (S, MARGIN + ListW + 56, Top, S->W - 2 * MARGIN - ListW - 56, S->H - Top - 124, PaneTitle, PaneInfo, Facts, FactCount);
}

VOID
UiDrawForm (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *C,
  IN UINTN                     Step,
  IN CONST CHAR8               *Heading,
  IN CONST CHAR8               *Sub,
  IN CONST BYAI_UI_FIELD       *Fields,
  IN UINTN                     Count,
  IN UINTN                     Sel,
  IN CONST CHAR8               *PaneTitle,
  IN CONST CHAR8               *PaneInfo    OPTIONAL,
  IN CONST BYAI_UI_FACT        *Facts,
  IN UINTN                     FactCount,
  IN CONST BYAI_UI_HINT        *Hints,
  IN UINTN                     HintCount
  )
{
  INT32   Y;
  INT32   Top;
  INT32   ListW;
  INT32   Pen;
  INT32   Bx;
  UINTN   I;
  UINT32  Text;

  Y   = Chrome (S, C, Step, Hints, HintCount);
  Top = Y;
  GfxText (S, &gByaiFontHead, MARGIN + 16, Y, Heading, BYAI_WHITE);
  Y += gByaiFontHead.Height + 2;
  GfxTextClip (S, &gByaiFontMono, MARGIN + 16, Y, S->W / 2, Sub, BYAI_TEAL);
  Y    += 56;
  ListW = S->W * 50 / 100;
  Bx    = MARGIN + 16 + 300;
  for (I = 0; I < Count; I++) {
    Text = Fields[I].ReadOnly ? (BYAI_GRID + 0x303030) : (I == Sel) ? BYAI_WHITE : 0xC4E4EE;
    GfxText (S, &gByaiFontBody, MARGIN + 30, Y + 14, Fields[I].Label, Fields[I].ReadOnly ? (BYAI_GRID + 0x303030) : BYAI_TEAL);
    if (I == Sel) {
      GfxPanel (S, Bx, Y, ListW - 300, 60, 10, BYAI_CUT_TL | BYAI_CUT_BR, BYAI_PANEL_HI, 240, BYAI_CYAN, BYAI_MAGENTA, 2, TRUE);
    } else {
      GfxPanel (S, Bx, Y, ListW - 300, 60, 10, BYAI_CUT_TL | BYAI_CUT_BR, BYAI_PANEL, 214, BYAI_GRID, BYAI_GRID, 1, FALSE);
    }

    Pen = GfxTextClip (S, &gByaiFontBody, Bx + 22, Y + 13, ListW - 300 - 220, Fields[I].Value, Text);
    if ((I == Sel) && !Fields[I].ReadOnly) {
      GfxFill (S, Pen + 3, Y + 15, 3, 30, BYAI_CYAN_HI, 255);
    }

    if (Fields[I].Hint != NULL) {
      RightText (S, &gByaiFontMono, Bx + ListW - 300 - 20, Y + 18, Fields[I].Hint, BYAI_TEAL);
    }

    Y += 74;
  }

  SidePane (S, MARGIN + ListW + 56, Top, S->W - 2 * MARGIN - ListW - 56, S->H - Top - 124, PaneTitle, PaneInfo, Facts, FactCount);
}

VOID
UiDrawConfirm (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *C,
  IN CONST CHAR8               *Drive,
  IN CONST CHAR8               *DriveDetail,
  IN CONST CHAR8               *Os,
  IN CONST CHAR8               *Note        OPTIONAL,
  IN CONST CHAR8               *Typed,
  IN CONST BYAI_UI_HINT        *Hints,
  IN UINTN                     HintCount
  )
{
  INT32  Y;
  INT32  X;
  INT32  W;
  INT32  Bx;
  INT32  Pen;

  Y = Chrome (S, C, BYAI_UI_STEP_INSTALL, Hints, HintCount) + 12;
  W = 1180;
  if (W > S->W - 2 * MARGIN) {
    W = S->W - 2 * MARGIN;
  }

  X = (S->W - W) / 2;
  GfxPanel (S, X, Y, W, 560, 30, BYAI_CUT_TL | BYAI_CUT_BR, BYAI_PANEL, 236, BYAI_AMBER, BYAI_CORAL, 2, TRUE);
  Y += 36;
  GfxText (S, &gByaiFontMono, X + 48, Y, "THIS ERASES EVERYTHING ON", BYAI_AMBER);
  Y += 34;
  GfxTextClip (S, &gByaiFontHead, X + 48, Y, W - 96, Drive, BYAI_WHITE);
  Y += gByaiFontHead.Height + 2;
  GfxTextClip (S, &gByaiFontMono, X + 48, Y, W - 96, DriveDetail, BYAI_TEAL);
  Y += 52;
  GfxGradH (S, X + 48, Y, W - 96, 1, BYAI_AMBER, BYAI_CORAL, 160);
  Y += 26;
  GfxText (S, &gByaiFontMono, X + 48, Y, "AND INSTALLS", BYAI_CYAN);
  Y += 34;
  GfxTextClip (S, &gByaiFontHead, X + 48, Y, W - 96, Os, BYAI_WHITE);
  Y += gByaiFontHead.Height + 8;
  if (Note != NULL) {
    GfxTextWrap (S, &gByaiFontBody, X + 48, Y, W - 96, 2, Note, BYAI_TEAL);
  }

  Y += 92;
  GfxText (S, &gByaiFontBody, X + 48, Y + 12, "Type ERASE, then press Enter", 0xC4E4EE);
  Bx = X + W - 48 - 360;
  GfxPanel (S, Bx, Y, 360, 60, 10, BYAI_CUT_TL | BYAI_CUT_BR, BYAI_NAVY, 255, BYAI_AMBER, BYAI_CORAL, 2, FALSE);
  Pen = GfxText (S, &gByaiFontHead, Bx + 22, Y + 7, Typed, BYAI_WHITE);
  GfxFill (S, Pen + 3, Y + 14, 3, 34, BYAI_AMBER, 255);
}

VOID
UiDrawProgress (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *C,
  IN CONST CHAR8               *Title,
  IN CONST CHAR8               *Phase,
  IN UINT32                    Permille,
  IN CONST BYAI_UI_FACT        *Facts,
  IN UINTN                     FactCount,
  IN CONST CHAR8               *Note,
  IN BOOLEAN                   Full
  )
{
  STATIC INT32  mTop;
  INT32         Y;
  INT32         Cx;
  INT32         Cy;
  INT32         X;
  INT32         W;
  INT32         Fill;
  INT32         I;
  CHAR8         Pct[8];
  UINT32        P;

  if (Permille > 1000) {
    Permille = 1000;
  }

  if (Full) {
    mTop = Chrome (S, C, BYAI_UI_STEP_INSTALL, NULL, 0) + 30;
  }

  Y  = mTop;
  Cx = MARGIN + 230;
  Cy = Y + 250;
  X  = MARGIN + 520;
  W  = S->W - MARGIN - X;

  //
  // Everything below is redrawn on each update, over its own cleared ground, so only these boxes get copied out.
  //
  GfxFill (S, Cx - 224, Cy - 224, 448, 448, BYAI_NAVY, 255);      // covers the chip and its whole halo
  GfxChip (S, Cx, Cy, 330, 96 + Permille * 160 / 1000);
  P      = Permille / 10;
  I      = 0;
  if (P >= 100) {
    Pct[I++] = '1';
  }

  if (P >= 10) {
    Pct[I++] = (CHAR8)('0' + (P / 10) % 10);
  }

  Pct[I++] = (CHAR8)('0' + P % 10);
  Pct[I++] = '%';
  Pct[I]   = '\0';
  GfxText (S, &gByaiFontDisplay, Cx - GfxTextWidth (&gByaiFontDisplay, Pct) / 2, Cy - gByaiFontDisplay.Height / 2, Pct, BYAI_NAVY);

  GfxPanel (S, X, Y, W, 500, 26, BYAI_CUT_TR | BYAI_CUT_BL, BYAI_PANEL, 255, BYAI_VIOLET, BYAI_MAGENTA, 1, FALSE);
  GfxTextClip (S, &gByaiFontHead, X + 36, Y + 28, W - 72, Title, BYAI_WHITE);
  GfxTextClip (S, &gByaiFontBody, X + 36, Y + 82, W - 72, Phase, BYAI_CYAN);

  //
  // The bar: a trace that fills from cyan to magenta, with a bright node at its head.
  //
  Fill = (INT32)((UINT32)(W - 72) * Permille / 1000);
  GfxFill (S, X + 36, Y + 142, W - 72, 14, BYAI_NAVY, 255);
  GfxFill (S, X + 36, Y + 148, W - 72, 2, BYAI_GRID, 255);
  if (Fill > 0) {
    GfxGradH (S, X + 36, Y + 144, Fill, 10, BYAI_CYAN, GfxMix (BYAI_CYAN, BYAI_MAGENTA, Permille * 256 / 1000), 255);
    GfxDot (S, X + 36 + Fill, Y + 149, 8, BYAI_CYAN_HI, TRUE);
  }

  FactTable (S, Facts, FactCount, X + 36, Y + 196, W - 72, 260);
  if (Full) {
    GfxTextClip (S, &gByaiFontMono, X, Y + 524, W, Note, BYAI_TEAL);
  }
}

VOID
UiDrawConsole (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *C,
  IN UINTN                     Step,
  IN CONST BYAI_UI_LINE        *Lines,
  IN UINTN                     Count,
  IN CONST BYAI_UI_HINT        *Hints,
  IN UINTN                     HintCount
  )
{
  INT32  Y;
  INT32  H;
  UINTN  Fit;
  UINTN  I;

  Y = Chrome (S, C, Step, Hints, HintCount);
  H = S->H - Y - 124;
  GfxPanel (S, MARGIN + 16, Y, S->W - 2 * MARGIN - 32, H, 26, BYAI_CUT_TL | BYAI_CUT_BR, BYAI_PANEL, 228, BYAI_CYAN, BYAI_MAGENTA, 1, FALSE);
  Fit = (UINTN)((H - 48) / (gByaiFontMono.Height + 5));
  I   = (Count > Fit) ? Count - Fit : 0;
  Y  += 26;
  for ( ; I < Count; I++) {
    GfxTextClip (S, &gByaiFontMono, MARGIN + 52, Y, S->W - 2 * MARGIN - 104, Lines[I].Text, KindColor (Lines[I].Kind));
    Y += gByaiFontMono.Height + 5;
  }
}

VOID
UiDrawResult (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *C,
  IN BOOLEAN                   Good,
  IN CONST CHAR8               *Title,
  IN CONST BYAI_UI_LINE        *Lines,
  IN UINTN                     Count,
  IN CONST BYAI_UI_HINT        *Hints,
  IN UINTN                     HintCount
  )
{
  INT32   Y;
  INT32   X;
  INT32   W;
  UINTN   I;
  UINT32  E0;
  UINT32  E1;

  Y  = Chrome (S, C, BYAI_UI_STEP_INSTALL, Hints, HintCount) + 30;
  E0 = Good ? BYAI_GREEN : BYAI_RED;
  E1 = Good ? BYAI_CYAN : BYAI_CORAL;
  GfxChip (S, MARGIN + 230, Y + 250, 330, Good ? 256 : 40);
  GfxText (
    S,
    &gByaiFontDisplay,
    MARGIN + 230 - GfxTextWidth (&gByaiFontDisplay, Good ? "OK" : "!") / 2,
    Y + 250 - gByaiFontDisplay.Height / 2,
    Good ? "OK" : "!",
    Good ? BYAI_NAVY : BYAI_RED
    );
  X = MARGIN + 520;
  W = S->W - MARGIN - X;
  GfxPanel (S, X, Y, W, 500, 26, BYAI_CUT_TR | BYAI_CUT_BL, BYAI_PANEL, 236, E0, E1, 2, TRUE);
  GfxTextWrap (S, &gByaiFontHead, X + 36, Y + 28, W - 72, 2, Title, Good ? BYAI_GREEN : BYAI_RED);
  Y += 28 + 2 * (gByaiFontHead.Height + 2) + 16;
  for (I = 0; I < Count; I++) {
    Y = GfxTextWrap (S, &gByaiFontBody, X + 36, Y, W - 72, 3, Lines[I].Text, KindColor (Lines[I].Kind)) + 8;
  }
}
