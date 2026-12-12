/** @file
  ByaiGfx core renderer: fills, gradients, glowing lines, chamfered panels, anti-aliased text, the chip mark.
  Plain C, no firmware calls (see ByaiGfxCore.h).

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/ByaiGfxCore.h>

VOID
GfxDirtyReset (
  IN OUT BYAI_SURFACE  *S
  )
{
  S->Dx0 = S->W;
  S->Dy0 = S->H;
  S->Dx1 = 0;
  S->Dy1 = 0;
}

STATIC
BOOLEAN
Clip (
  IN OUT BYAI_SURFACE  *S,
  IN OUT INT32         *X,
  IN OUT INT32         *Y,
  IN OUT INT32         *W,
  IN OUT INT32         *H
  )
{
  if (*X < 0) {
    *W += *X;
    *X  = 0;
  }

  if (*Y < 0) {
    *H += *Y;
    *Y  = 0;
  }

  if (*X + *W > S->W) {
    *W = S->W - *X;
  }

  if (*Y + *H > S->H) {
    *H = S->H - *Y;
  }

  if ((*W <= 0) || (*H <= 0)) {
    return FALSE;
  }

  if (*X < S->Dx0) {
    S->Dx0 = *X;
  }

  if (*Y < S->Dy0) {
    S->Dy0 = *Y;
  }

  if (*X + *W > S->Dx1) {
    S->Dx1 = *X + *W;
  }

  if (*Y + *H > S->Dy1) {
    S->Dy1 = *Y + *H;
  }

  return TRUE;
}

/**
  A + (B - A) * T/256 per channel.
**/
UINT32
GfxMix (
  IN UINT32  A,
  IN UINT32  B,
  IN UINT32  T256
  )
{
  UINT32  Rb;
  UINT32  G;

  if (T256 >= 256) {
    return B;
  }

  Rb = ((A & 0xFF00FF) * (256 - T256) + (B & 0xFF00FF) * T256) >> 8;
  G  = ((A & 0x00FF00) * (256 - T256) + (B & 0x00FF00) * T256) >> 8;
  return (Rb & 0xFF00FF) | (G & 0x00FF00);
}

VOID
GfxFill (
  IN OUT BYAI_SURFACE  *S,
  IN INT32             X,
  IN INT32             Y,
  IN INT32             W,
  IN INT32             H,
  IN UINT32            Color,
  IN UINT32            Alpha
  )
{
  INT32   I;
  INT32   J;
  UINT32  *P;

  if (!Clip (S, &X, &Y, &W, &H)) {
    return;
  }

  for (J = 0; J < H; J++) {
    P = S->Px + (Y + J) * S->W + X;
    if (Alpha >= 255) {
      for (I = 0; I < W; I++) {
        P[I] = Color;
      }
    } else {
      for (I = 0; I < W; I++) {
        P[I] = GfxMix (P[I], Color, Alpha);
      }
    }
  }
}

VOID
GfxGradH (
  IN OUT BYAI_SURFACE  *S,
  IN INT32             X,
  IN INT32             Y,
  IN INT32             W,
  IN INT32             H,
  IN UINT32            C0,
  IN UINT32            C1,
  IN UINT32            Alpha
  )
{
  INT32   X0;
  INT32   W0;
  INT32   I;
  INT32   J;
  UINT32  C;
  UINT32  *P;

  X0 = X;
  W0 = (W > 1) ? W - 1 : 1;
  if (!Clip (S, &X, &Y, &W, &H)) {
    return;
  }

  for (I = 0; I < W; I++) {
    C = GfxMix (C0, C1, (UINT32)((X + I - X0) * 256 / W0));
    for (J = 0; J < H; J++) {
      P  = S->Px + (Y + J) * S->W + X + I;
      *P = (Alpha >= 255) ? C : GfxMix (*P, C, Alpha);
    }
  }
}

/**
  A 2-pixel line with a soft halo, like the traces in the boot artwork.
**/
VOID
GfxGlowLineH (
  IN OUT BYAI_SURFACE  *S,
  IN INT32             X,
  IN INT32             Y,
  IN INT32             W,
  IN UINT32            C0,
  IN UINT32            C1
  )
{
  GfxGradH (S, X, Y - 3, W, 8, C0, C1, 22);
  GfxGradH (S, X, Y - 1, W, 4, C0, C1, 60);
  GfxGradH (S, X, Y, W, 2, C0, C1, 255);
}

VOID
GfxDot (
  IN OUT BYAI_SURFACE  *S,
  IN INT32             Cx,
  IN INT32             Cy,
  IN INT32             R,
  IN UINT32            Color,
  IN BOOLEAN           Filled
  )
{
  INT32  X;
  INT32  Y;
  INT32  D;
  INT32  R2;
  INT32  In2;

  R2  = R * R;
  In2 = (R - 2) * (R - 2);
  for (Y = -R - 3; Y <= R + 3; Y++) {
    for (X = -R - 3; X <= R + 3; X++) {
      D = X * X + Y * Y;
      if (D <= R2) {
        if (Filled || (D >= In2)) {
          GfxFill (S, Cx + X, Cy + Y, 1, 1, Color, 255);
        }
      } else if (D <= (R + 3) * (R + 3)) {
        GfxFill (S, Cx + X, Cy + Y, 1, 1, Color, 40);
      }
    }
  }
}

/**
  A panel with chamfered corners (the cut-corner frames of the boot artwork): translucent fill, an edge whose colour
  runs from Edge0 on the left to Edge1 on the right, and optionally a halo outside the edge.
**/
VOID
GfxPanel (
  IN OUT BYAI_SURFACE  *S,
  IN INT32             X,
  IN INT32             Y,
  IN INT32             W,
  IN INT32             H,
  IN INT32             Cut,
  IN UINT32            Cuts,
  IN UINT32            Fill,
  IN UINT32            FillAlpha,
  IN UINT32            Edge0,
  IN UINT32            Edge1,
  IN INT32             EdgeW,
  IN BOOLEAN           Glow
  )
{
  INT32  J;
  INT32  L;
  INT32  R;
  INT32  E;
  INT32  Pass;
  INT32  Grow;
  INT32  A;

  if ((W <= 2 * Cut) || (H <= 2 * Cut)) {
    Cut = 0;
  }

  //
  // Pass 0/1: halo rings (the same outline grown by 3 and 1 pixels, faint); pass 2: the panel itself.
  //
  for (Pass = Glow ? 0 : 2; Pass < 3; Pass++) {
    Grow = (Pass == 0) ? 4 : (Pass == 1) ? 2 : 0;
    A    = (Pass == 0) ? 26 : 64;
    for (J = -Grow; J < H + Grow; J++) {
      L = 0;
      R = 0;
      if (J < Cut) {
        L = (Cuts & BYAI_CUT_TL) ? Cut - J : 0;
        R = (Cuts & BYAI_CUT_TR) ? Cut - J : 0;
      }

      if (J >= H - Cut) {
        L = (Cuts & BYAI_CUT_BL) ? J - (H - Cut) + 1 : L;
        R = (Cuts & BYAI_CUT_BR) ? J - (H - Cut) + 1 : R;
      }

      if (L > Cut + Grow) {
        L = Cut + Grow;
      }

      if (R > Cut + Grow) {
        R = Cut + Grow;
      }

      L -= Grow;
      R -= Grow;
      if (Pass < 2) {
        //
        // Halo: only outside the panel outline.
        //
        if ((J < 0) || (J >= H)) {
          GfxGradH (S, X + L, Y + J, W - L - R, 1, Edge0, Edge1, (UINT32)A);
        } else {
          GfxFill (S, X + L, Y + J, Grow, 1, Edge0, (UINT32)A);
          GfxFill (S, X + W - R - Grow, Y + J, Grow, 1, Edge1, (UINT32)A);
        }

        continue;
      }

      GfxFill (S, X + L, Y + J, W - L - R, 1, Fill, FillAlpha);
      if (EdgeW <= 0) {
        continue;
      }

      if ((J < EdgeW) || (J >= H - EdgeW)) {
        GfxGradH (S, X + L, Y + J, W - L - R, 1, GfxMix (Edge0, Edge1, (UINT32)(L * 256 / W)), GfxMix (Edge0, Edge1, (UINT32)((W - R) * 256 / W)), 255);
      } else {
        E = EdgeW + (((J < Cut) || (J >= H - Cut)) ? 1 : 0);
        GfxFill (S, X + L, Y + J, (L > 0) ? E : EdgeW, 1, GfxMix (Edge0, Edge1, (UINT32)(L * 256 / W)), 255);
        GfxFill (S, X + W - R - ((R > 0) ? E : EdgeW), Y + J, (R > 0) ? E : EdgeW, 1, GfxMix (Edge0, Edge1, (UINT32)((W - R) * 256 / W)), 255);
      }
    }
  }
}

INT32
GfxTextWidth (
  IN CONST BYAI_FONT  *F,
  IN CONST CHAR8      *Text
  )
{
  INT32  W;
  UINT8  C;

  W = 0;
  for ( ; *Text != '\0'; Text++) {
    C = (UINT8)*Text;
    if ((C < 0x20) || (C > 0x7E)) {
      C = '?';
    }

    W += F->Glyph[C - 0x20].Adv;
  }

  return W;
}

STATIC
INT32
DrawGlyph (
  IN OUT BYAI_SURFACE  *S,
  IN CONST BYAI_FONT   *F,
  IN INT32             X,
  IN INT32             Y,
  IN UINT8             C,
  IN UINT32            Color
  )
{
  CONST BYAI_GLYPH  *G;
  CONST UINT8       *A;
  INT32             Gx;
  INT32             Gy;
  INT32             W;
  INT32             H;
  INT32             I;
  INT32             J;
  UINT32            *P;

  if ((C < 0x20) || (C > 0x7E)) {
    C = '?';
  }

  G  = &F->Glyph[C - 0x20];
  Gx = X - F->Pad;
  Gy = Y;
  W  = G->W;
  H  = F->Height;
  if (C != ' ') {
    INT32  X0 = Gx;
    INT32  Y0 = Gy;

    if (Clip (S, &Gx, &Gy, &W, &H)) {
      for (J = 0; J < H; J++) {
        A = F->Alpha + G->Off + (UINT32)((Gy - Y0 + J) * G->W + (Gx - X0));
        P = S->Px + (Gy + J) * S->W + Gx;
        for (I = 0; I < W; I++) {
          if (A[I] != 0) {
            P[I] = (A[I] == 255) ? Color : GfxMix (P[I], Color, A[I]);
          }
        }
      }
    }
  }

  return G->Adv;
}

/**
  Draw Text with its top at Y. Returns the X after the last glyph.
**/
INT32
GfxText (
  IN OUT BYAI_SURFACE  *S,
  IN CONST BYAI_FONT   *F,
  IN INT32             X,
  IN INT32             Y,
  IN CONST CHAR8       *Text,
  IN UINT32            Color
  )
{
  for ( ; *Text != '\0'; Text++) {
    X += DrawGlyph (S, F, X, Y, (UINT8)*Text, Color);
  }

  return X;
}

/**
  Like GfxText, but stops (and ends in "...") when the text would pass MaxW pixels.
**/
INT32
GfxTextClip (
  IN OUT BYAI_SURFACE  *S,
  IN CONST BYAI_FONT   *F,
  IN INT32             X,
  IN INT32             Y,
  IN INT32             MaxW,
  IN CONST CHAR8       *Text,
  IN UINT32            Color
  )
{
  INT32  End;
  INT32  Dots;
  UINT8  C;

  if (GfxTextWidth (F, Text) <= MaxW) {
    return GfxText (S, F, X, Y, Text, Color);
  }

  Dots = 3 * F->Glyph['.' - 0x20].Adv;
  End  = X + MaxW - Dots;
  for ( ; *Text != '\0'; Text++) {
    C = (UINT8)*Text;
    if ((C < 0x20) || (C > 0x7E)) {
      C = '?';
    }

    if (X + F->Glyph[C - 0x20].Adv > End) {
      break;
    }

    X += DrawGlyph (S, F, X, Y, C, Color);
  }

  return GfxText (S, F, X, Y, "...", Color);
}

/**
  Word-wrap Text into at most MaxLines lines of MaxW pixels ('\n' starts a new line). Returns the Y below the text.
**/
INT32
GfxTextWrap (
  IN OUT BYAI_SURFACE  *S,
  IN CONST BYAI_FONT   *F,
  IN INT32             X,
  IN INT32             Y,
  IN INT32             MaxW,
  IN INT32             MaxLines,
  IN CONST CHAR8       *Text,
  IN UINT32            Color
  )
{
  CONST CHAR8  *P;
  CONST CHAR8  *Word;
  INT32        Pen;
  INT32        W;
  INT32        Line;
  INT32        Space;
  UINT8        C;

  P     = Text;
  Line  = 0;
  Pen   = 0;
  Space = F->Glyph[0].Adv;
  while ((*P != '\0') && (Line < MaxLines)) {
    if (*P == '\n') {
      Line++;
      Pen = 0;
      P++;
      continue;
    }

    if (*P == ' ') {
      P++;
      continue;
    }

    Word = P;
    W    = 0;
    while ((*P != '\0') && (*P != ' ') && (*P != '\n')) {
      C = (UINT8)*P;
      if ((C < 0x20) || (C > 0x7E)) {
        C = '?';
      }

      W += F->Glyph[C - 0x20].Adv;
      P++;
    }

    if ((Pen > 0) && (Pen + Space + W > MaxW)) {
      Line++;
      Pen = 0;
      if (Line >= MaxLines) {
        break;
      }
    }

    if (Pen > 0) {
      Pen += Space;
    }

    for ( ; Word < P; Word++) {
      Pen += DrawGlyph (S, F, X + Pen, Y + Line * (F->Height + 2), (UINT8)*Word, Color);
    }
  }

  return Y + ((Pen > 0) ? Line + 1 : Line) * (F->Height + 2);
}

/**
  The whole-screen background: the boot artwork, kept at Keep256/256 of its brightness over navy, so the screen
  still reads as the same place but text on top of it stays easy to read. Without artwork: navy with a faint grid.
**/
VOID
GfxBackdrop (
  IN OUT BYAI_SURFACE  *S,
  IN CONST UINT32      *Art      OPTIONAL,
  IN INT32             ArtW,
  IN INT32             ArtH,
  IN UINT32            Keep256
  )
{
  INT32   X;
  INT32   Y;
  INT32   Ox;
  INT32   Oy;
  UINT32  *P;

  GfxFill (S, 0, 0, S->W, S->H, BYAI_NAVY, 255);
  if (Art != NULL) {
    Ox = (S->W - ArtW) / 2;
    Oy = (S->H - ArtH) / 2;
    for (Y = 0; Y < S->H; Y++) {
      if ((Y - Oy < 0) || (Y - Oy >= ArtH)) {
        continue;
      }

      P = S->Px + Y * S->W;
      for (X = 0; X < S->W; X++) {
        if ((X - Ox >= 0) && (X - Ox < ArtW)) {
          P[X] = GfxMix (BYAI_NAVY, Art[(Y - Oy) * ArtW + (X - Ox)] & 0xFFFFFF, Keep256);
        }
      }
    }

    return;
  }

  for (X = 96; X < S->W; X += 192) {
    GfxFill (S, X, 0, 1, S->H, BYAI_GRID, 70);
  }

  for (Y = 60; Y < S->H; Y += 160) {
    GfxFill (S, 0, Y, S->W, 1, BYAI_GRID, 70);
  }
}

VOID
GfxBloom (
  IN OUT BYAI_SURFACE  *S,
  IN CONST UINT32      *Art,
  IN INT32             ArtW,
  IN INT32             ArtH,
  IN INT32             Cx,
  IN INT32             Cy,
  IN INT32             Radius,
  IN INT32             Soft
  )
{
  INT32   X;
  INT32   Y;
  INT32   W;
  INT32   H;
  INT32   Ox;
  INT32   Oy;
  INT32   I;
  INT32   J;
  INT32   Dx;
  INT32   Dy;
  INT32   D2;
  INT32   R2;
  INT32   In;
  INT32   In2;
  UINT32  Scale;
  UINT32  T;
  UINT32  Src;
  UINT32  *P;

  if (Soft > Radius) {
    Soft = Radius;
  }

  if (Soft < 1) {
    Soft = 1;
  }

  X = Cx - Radius;
  Y = Cy - Radius;
  W = 2 * Radius + 1;
  H = 2 * Radius + 1;
  if (!Clip (S, &X, &Y, &W, &H)) {
    return;
  }

  Ox  = (S->W - ArtW) / 2;
  Oy  = (S->H - ArtH) / 2;
  R2  = Radius * Radius;
  In  = Radius - Soft;
  In2 = In * In;
  //
  // Between the inner and the outer radius the white falls off with the squared distance: T = (R2 - D2) * Scale,
  // with Scale chosen so T is 256 at the inner radius. 16.16 fixed point, no division per pixel.
  //
  Scale = (UINT32)(((UINT64)256 << 16) / (UINT32)(R2 - In2));
  for (J = 0; J < H; J++) {
    Dy = Y + J - Cy;
    P  = S->Px + (Y + J) * S->W + X;
    for (I = 0; I < W; I++) {
      Dx = X + I - Cx;
      D2 = Dx * Dx + Dy * Dy;
      if (D2 >= R2) {
        continue;
      }

      if (D2 <= In2) {
        P[I] = 0xFFFFFF;
        continue;
      }

      Src = BYAI_NAVY;
      if ((X + I - Ox >= 0) && (X + I - Ox < ArtW) && (Y + J - Oy >= 0) && (Y + J - Oy < ArtH)) {
        Src = Art[(Y + J - Oy) * ArtW + (X + I - Ox)] & 0xFFFFFF;
      }

      T    = (UINT32)(((UINT64)(UINT32)(R2 - D2) * Scale) >> 16);
      P[I] = GfxMix (Src, 0xFFFFFF, T);
    }
  }
}

VOID
GfxFade (
  IN OUT BYAI_SURFACE  *S,
  IN CONST UINT32      *From  OPTIONAL,
  IN CONST UINT32      *To,
  IN UINT32            T256
  )
{
  INT32  I;
  INT32  N;

  N = S->W * S->H;
  for (I = 0; I < N; I++) {
    S->Px[I] = GfxMix ((From != NULL) ? (From[I] & 0xFFFFFF) : 0xFFFFFF, To[I] & 0xFFFFFF, T256);
  }

  S->Dx0 = 0;
  S->Dy0 = 0;
  S->Dx1 = S->W;
  S->Dy1 = S->H;
}

/**
  The glowing chip from the centre of the boot artwork, Size pixels across (pins included), lit by Lit256/256:
  0 is a dim outline, 256 is the full glow. The caller draws any text over its face.
**/
VOID
GfxChip (
  IN OUT BYAI_SURFACE  *S,
  IN INT32             Cx,
  IN INT32             Cy,
  IN INT32             Size,
  IN UINT32            Lit256
  )
{
  INT32   Pin;
  INT32   Body;
  INT32   X0;
  INT32   Y0;
  INT32   N;
  INT32   I;
  INT32   Step;
  INT32   G;
  UINT32  Edge;
  UINT32  Face;

  Pin  = Size / 9;
  Body = Size - 2 * Pin;
  X0   = Cx - Body / 2;
  Y0   = Cy - Body / 2;
  Edge = GfxMix (BYAI_GRID, BYAI_CYAN_HI, Lit256);
  Face = GfxMix (BYAI_PANEL_HI, 0x35C9E6, Lit256 * 3 / 4);

  //
  // Halo.
  //
  for (G = 5; G >= 1; G--) {
    GfxFill (S, X0 - G * Pin / 2, Y0 - G * Pin / 2, Body + G * Pin, Body + G * Pin, BYAI_CYAN, Lit256 * 14 / 256);
  }

  //
  // Pins on all four sides.
  //
  N    = 9;
  Step = (Body - 2 * Pin) / (N - 1);
  for (I = 0; I < N; I++) {
    GfxFill (S, X0 + Pin + I * Step - 2, Y0 - Pin, 5, Pin, Edge, 255);
    GfxFill (S, X0 + Pin + I * Step - 2, Y0 + Body, 5, Pin, Edge, 255);
    GfxFill (S, X0 - Pin, Y0 + Pin + I * Step - 2, Pin, 5, Edge, 255);
    GfxFill (S, X0 + Body, Y0 + Pin + I * Step - 2, Pin, 5, Edge, 255);
  }

  GfxPanel (S, X0, Y0, Body, Body, Pin / 2 + 2, BYAI_CUT_TL | BYAI_CUT_TR | BYAI_CUT_BL | BYAI_CUT_BR, BYAI_PANEL, 255, Edge, Edge, 3, FALSE);
  GfxPanel (S, X0 + Pin, Y0 + Pin, Body - 2 * Pin, Body - 2 * Pin, 4, BYAI_CUT_TL | BYAI_CUT_TR | BYAI_CUT_BL | BYAI_CUT_BR, Face, 255, Edge, Edge, 2, FALSE);
}
