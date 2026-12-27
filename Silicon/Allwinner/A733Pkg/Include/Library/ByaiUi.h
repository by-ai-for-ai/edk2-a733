/** @file
  ByaiUi: the firmware's graphical screens, composed from ByaiGfxCore. Each function redraws one whole screen into
  the surface from plain data; the caller (main menu, Install an OS) owns the state and the keys.
  Plain C, no firmware calls: tools/gfx/sim renders the same screens on a PC.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef BYAI_UI_H_
#define BYAI_UI_H_

#include <Library/ByaiGfxCore.h>

typedef struct {
  CONST CHAR8     *Board;       // "Radxa Cubie A7A"
  CONST CHAR8     *Version;     // "v1.2.0"
  CONST UINT32    *Art;         // boot artwork pixels (optional)
  INT32           ArtW;
  INT32           ArtH;
  CONST UINT32    *Base;        // the finished background, one pixel per screen pixel (optional; see UiBuildBase)
  CONST CHAR8     *Title;       // header title (NULL: "A733 EDK2"); A733 Arcade uses the same screens
  CONST CHAR8     *VersionWord; // the word before Version (NULL: "firmware ")
} BYAI_UI_CHROME;

typedef struct {
  CONST CHAR8    *Label;
  CONST CHAR8    *Value;
} BYAI_UI_FACT;

typedef struct {
  CONST CHAR8           *Title;
  CONST CHAR8           *Detail;       // one line under the title (optional)
  CONST CHAR8           *Tag;          // short text at the right edge (optional)
  CONST CHAR8           *Info;         // paragraph for the side pane when this row is selected (optional)
  CONST BYAI_UI_FACT    *Facts;        // table for the side pane (optional)
  UINTN                 FactCount;
  BOOLEAN               Disabled;      // shown, cannot be chosen
  UINTN                 Number;        // the number shown and typed for this row (0: count the rows that can be chosen)
  UINT8                 Bars;          // 1..5: a four-bar signal meter (1 = no bars lit) at the right edge, left of Tag
} BYAI_UI_ITEM;

//
// One field of a form (network settings): a label and its text. ReadOnly fields are shown dim and skipped.
//
typedef struct {
  CONST CHAR8    *Label;
  CONST CHAR8    *Value;
  CONST CHAR8    *Hint;          // shown at the right of the field (optional)
  BOOLEAN        ReadOnly;
} BYAI_UI_FIELD;

typedef struct {
  CONST CHAR8    *Key;
  CONST CHAR8    *Label;
} BYAI_UI_HINT;

#define BYAI_UI_LINE_MAX  112

typedef struct {
  CHAR8    Text[BYAI_UI_LINE_MAX];
  UINT8    Kind;                // BYAI_UI_KIND_*
} BYAI_UI_LINE;

#define BYAI_UI_KIND_NORMAL  0
#define BYAI_UI_KIND_STRONG  1
#define BYAI_UI_KIND_GOOD    2
#define BYAI_UI_KIND_WARN    3
#define BYAI_UI_KIND_BAD     4
#define BYAI_UI_KIND_DIM     5
#define BYAI_UI_KIND_ACCENT  6

//
// Installer steps shown on the rail under the header. BYAI_UI_STEP_NONE hides the rail (main menu).
//
#define BYAI_UI_STEP_NETWORK  0
#define BYAI_UI_STEP_OS       1
#define BYAI_UI_STEP_STORAGE  2
#define BYAI_UI_STEP_INSTALL  3
#define BYAI_UI_STEP_NONE     0xFF

/**
  Draw the background every screen shares (the dimmed artwork and its veils) into S. Done once into a buffer of
  its own, which then goes into Chrome->Base, so a redraw copies it instead of blending the whole screen again.
**/
VOID
UiBuildBase (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *Chrome
  );

VOID
UiDrawMenu (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *Chrome,
  IN CONST BYAI_UI_ITEM        *Items,
  IN UINTN                     Count,
  IN UINTN                     Sel,
  IN CONST BYAI_UI_FACT        *Facts,
  IN UINTN                     FactCount,
  IN CONST BYAI_UI_HINT        *Hints,
  IN UINTN                     HintCount
  );

VOID
UiDrawPicker (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *Chrome,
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
  );

/**
  A picker with a row of tabs above the list (operating system families: Left/Right changes the tab, Up/Down the
  row). Tabs holds TabCount names; TabSel is the one whose rows are in Items.
**/
VOID
UiDrawCatalog (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *Chrome,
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
  );

/**
  One question with one answer box (the Wi-Fi password): a heading, a line under it, the box with Value and a
  caret, and a status line under the box (StatusKind is a BYAI_UI_KIND_*). Facts go in a pane on the right.
**/
VOID
UiDrawInput (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *Chrome,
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
  );

/**
  A form: fields one under another, the selected one with a caret. Facts and Info go in a pane on the right.
**/
VOID
UiDrawForm (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *Chrome,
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
  );

VOID
UiDrawConfirm (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *Chrome,
  IN CONST CHAR8               *Drive,
  IN CONST CHAR8               *DriveDetail,
  IN CONST CHAR8               *Os,
  IN CONST CHAR8               *Note        OPTIONAL,
  IN CONST CHAR8               *Typed,
  IN CONST BYAI_UI_HINT        *Hints,
  IN UINTN                     HintCount
  );

VOID
UiDrawProgress (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *Chrome,
  IN CONST CHAR8               *Title,
  IN CONST CHAR8               *Phase,
  IN UINT32                    Permille,
  IN CONST BYAI_UI_FACT        *Facts,
  IN UINTN                     FactCount,
  IN CONST CHAR8               *Note,
  IN BOOLEAN                   Full
  );

VOID
UiDrawConsole (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *Chrome,
  IN UINTN                     Step,
  IN CONST BYAI_UI_LINE        *Lines,
  IN UINTN                     Count,
  IN CONST BYAI_UI_HINT        *Hints,
  IN UINTN                     HintCount
  );

VOID
UiDrawResult (
  IN OUT BYAI_SURFACE          *S,
  IN CONST BYAI_UI_CHROME      *Chrome,
  IN BOOLEAN                   Good,
  IN CONST CHAR8               *Title,
  IN CONST BYAI_UI_LINE        *Lines,
  IN UINTN                     Count,
  IN CONST BYAI_UI_HINT        *Hints,
  IN UINTN                     HintCount
  );

#endif
