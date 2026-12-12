/** @file
  ByaiGfx core: a small software renderer for the firmware's graphical screens (main menu, Install an OS).

  Everything draws into a RAM surface of 0x00RRGGBB pixels (the byte order of EFI_GRAPHICS_OUTPUT_BLT_PIXEL), and
  the surface remembers the rectangle that changed so only that part is copied to the display. The code in
  ByaiGfxCore.c and ByaiUi.c is plain C with no firmware calls: tools/gfx/sim builds the same files on a PC and
  writes the screens out as pictures, which is how the look was designed against the boot artwork.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef BYAI_GFX_CORE_H_
#define BYAI_GFX_CORE_H_

#ifdef BYAI_HOST
  #include <stdint.h>
  #include <string.h>
typedef uint8_t   UINT8;
typedef uint16_t  UINT16;
typedef uint32_t  UINT32;
typedef uint64_t  UINT64;
typedef int32_t   INT32;
typedef char      CHAR8;
typedef unsigned char BOOLEAN;
typedef unsigned long UINTN;
typedef long      INTN;
  #define STATIC  static
  #define CONST   const
  #define VOID    void
  #define IN
  #define OUT
  #define OPTIONAL
  #define TRUE    1
  #define FALSE   0
  #ifndef NULL
    #define NULL  ((void *)0)
  #endif
  #define ARRAY_SIZE(a)  (sizeof (a) / sizeof ((a)[0]))
#else
  #include <Base.h>
#endif

typedef struct {
  UINT32    Off;      // into Alpha
  UINT16    W;        // cell width
  UINT16    Adv;      // pen advance
} BYAI_GLYPH;

typedef struct {
  UINT16              Height;
  UINT16              Ascent;
  UINT16              Pad;        // pen origin inside the cell
  CONST BYAI_GLYPH    *Glyph;     // 0x20..0x7E
  CONST UINT8         *Alpha;
} BYAI_FONT;

extern CONST BYAI_FONT  gByaiFontBody;
extern CONST BYAI_FONT  gByaiFontHead;
extern CONST BYAI_FONT  gByaiFontDisplay;
extern CONST BYAI_FONT  gByaiFontMono;

typedef struct {
  UINT32    *Px;
  INT32     W;
  INT32     H;
  INT32     Dx0;      // dirty rectangle (Dx1 <= Dx0: nothing)
  INT32     Dy0;
  INT32     Dx1;
  INT32     Dy1;
} BYAI_SURFACE;

//
// The palette, sampled from the boot artwork (Logo.bmp).
//
#define BYAI_NAVY      0x01031Eu
#define BYAI_PANEL     0x071030u
#define BYAI_PANEL_HI  0x0C1C48u
#define BYAI_GRID      0x224461u
#define BYAI_CYAN      0x4EDCF5u
#define BYAI_CYAN_HI   0xB9FFFFu
#define BYAI_TEAL      0x65AFC4u
#define BYAI_MAGENTA   0xFC8CD8u
#define BYAI_VIOLET    0x9F61ADu
#define BYAI_CORAL     0xEA8C79u
#define BYAI_WHITE     0xE8FBFFu
#define BYAI_GREEN     0x7DF5B4u
#define BYAI_AMBER     0xFFD479u
#define BYAI_RED       0xFF6B81u

#define BYAI_CUT_TL  1u
#define BYAI_CUT_TR  2u
#define BYAI_CUT_BL  4u
#define BYAI_CUT_BR  8u

VOID
GfxDirtyReset (
  IN OUT BYAI_SURFACE  *S
  );

UINT32
GfxMix (
  IN UINT32  A,
  IN UINT32  B,
  IN UINT32  T256
  );

VOID
GfxFill (
  IN OUT BYAI_SURFACE  *S,
  IN INT32             X,
  IN INT32             Y,
  IN INT32             W,
  IN INT32             H,
  IN UINT32            Color,
  IN UINT32            Alpha
  );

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
  );

VOID
GfxGlowLineH (
  IN OUT BYAI_SURFACE  *S,
  IN INT32             X,
  IN INT32             Y,
  IN INT32             W,
  IN UINT32            C0,
  IN UINT32            C1
  );

VOID
GfxDot (
  IN OUT BYAI_SURFACE  *S,
  IN INT32             Cx,
  IN INT32             Cy,
  IN INT32             R,
  IN UINT32            Color,
  IN BOOLEAN           Filled
  );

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
  );

INT32
GfxTextWidth (
  IN CONST BYAI_FONT  *F,
  IN CONST CHAR8      *Text
  );

INT32
GfxText (
  IN OUT BYAI_SURFACE  *S,
  IN CONST BYAI_FONT   *F,
  IN INT32             X,
  IN INT32             Y,
  IN CONST CHAR8       *Text,
  IN UINT32            Color
  );

INT32
GfxTextClip (
  IN OUT BYAI_SURFACE  *S,
  IN CONST BYAI_FONT   *F,
  IN INT32             X,
  IN INT32             Y,
  IN INT32             MaxW,
  IN CONST CHAR8       *Text,
  IN UINT32            Color
  );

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
  );

VOID
GfxBackdrop (
  IN OUT BYAI_SURFACE  *S,
  IN CONST UINT32      *Art      OPTIONAL,
  IN INT32             ArtW,
  IN INT32             ArtH,
  IN UINT32            Keep256
  );

/**
  One frame of the bloom: inside Radius of (Cx, Cy) the surface becomes Art turned towards white, fully white at
  the centre and fading out over the last Soft pixels. Only the disc's bounding box is touched, so a growing bloom
  costs little while it is small. Art is ArtW x ArtH and is centred on the surface.
**/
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
  );

/**
  S = From turned T256/256 of the way to To, for every pixel (From NULL: white).
**/
VOID
GfxFade (
  IN OUT BYAI_SURFACE  *S,
  IN CONST UINT32      *From  OPTIONAL,
  IN CONST UINT32      *To,
  IN UINT32            T256
  );

VOID
GfxChip (
  IN OUT BYAI_SURFACE  *S,
  IN INT32             Cx,
  IN INT32             Cy,
  IN INT32             Size,
  IN UINT32            Lit256
  );

#endif
