/** @file
  InstallOs screen helpers: colours, the title bar and the progress bar.

  Text-mode only (EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL attributes), so the same screen shows on HDMI/DisplayPort
  (GraphicsConsole) and on the serial console (TerminalDxe turns attributes into ANSI colours). Every phrase the
  serial test harnesses match ("Installing", "Type ERASE", numbered list lines) is printed unchanged.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "InstallOs.h"

STATIC UINTN  mCols = 80;

STATIC CONST UINTN  mAttr[] = {
  EFI_TEXT_ATTR (EFI_LIGHTGRAY,  EFI_BLACK),    // UiNormal
  EFI_TEXT_ATTR (EFI_WHITE,      EFI_RED),      // UiTitle: raspberry-red bar, white text
  EFI_TEXT_ATTR (EFI_WHITE,      EFI_BLACK),    // UiStrong: headings, choice numbers
  EFI_TEXT_ATTR (EFI_LIGHTGREEN, EFI_BLACK),    // UiGood
  EFI_TEXT_ATTR (EFI_YELLOW,     EFI_BLACK),    // UiWarn
  EFI_TEXT_ATTR (EFI_LIGHTRED,   EFI_BLACK),    // UiBad
  EFI_TEXT_ATTR (EFI_DARKGRAY,   EFI_BLACK),    // UiDim: unusable drives, details
  EFI_TEXT_ATTR (EFI_LIGHTCYAN,  EFI_BLACK)     // UiAccent: names the user picked
};

VOID
UiColor (
  IN UI_KIND  Kind
  )
{
  if ((UINTN)Kind < ARRAY_SIZE (mAttr)) {
    gST->ConOut->SetAttribute (gST->ConOut, mAttr[Kind]);
  }
}

/**
  Clear the screen and draw the title bar: "Install an OS" on the left, the board and firmware version on the right.
**/
VOID
UiBanner (
  VOID
  )
{
  UINTN         Rows;
  CONST CHAR16  *Vendor;
  CONST CHAR16  *Version;
  CHAR16        Board[64];
  CHAR16        Right[128];
  CHAR16        Line[256];
  UINTN         Len;
  UINTN         Pad;

  if (EFI_ERROR (gST->ConOut->QueryMode (gST->ConOut, gST->ConOut->Mode->Mode, &mCols, &Rows)) || (mCols < 40)) {
    mCols = 80;
  }

  if (mCols > ARRAY_SIZE (Line) - 1) {
    mCols = ARRAY_SIZE (Line) - 1;
  }

  //
  // Board name: PcdFirmwareVendor is "<Board> EDK2 Port (by-ai-for-ai)".
  //
  Vendor = (CONST CHAR16 *)PcdGetPtr (PcdFirmwareVendor);
  StrnCpyS (Board, ARRAY_SIZE (Board), (Vendor != NULL) ? Vendor : L"", ARRAY_SIZE (Board) - 1);
  for (Len = 0; Board[Len] != L'\0'; Len++) {
    if (StrnCmp (&Board[Len], L" EDK2", 5) == 0) {
      Board[Len] = L'\0';
      break;
    }
  }

  Version = (CONST CHAR16 *)PcdGetPtr (PcdFirmwareVersionString);
  UnicodeSPrint (Right, sizeof (Right), L"%s  |  firmware %s ", Board, (Version != NULL) ? Version : L"?");

  UnicodeSPrint (Line, sizeof (Line), L" Install an OS");
  Len = StrLen (Line);
  Pad = (mCols > Len + StrLen (Right) + 1) ? (mCols - 1 - Len - StrLen (Right)) : 1;
  while ((Pad-- > 0) && (StrLen (Line) < ARRAY_SIZE (Line) - 1)) {
    StrCatS (Line, ARRAY_SIZE (Line), L" ");
  }

  StrnCatS (Line, ARRAY_SIZE (Line), Right, ARRAY_SIZE (Line) - 1 - StrLen (Line));

  UiColor (UiNormal);
  gST->ConOut->ClearScreen (gST->ConOut);
  UiColor (UiTitle);
  Print (L"%s", Line);
  UiColor (UiNormal);
  Print (L"\n");
  UiColor (UiDim);
  Print (L"  Built by AI, for AI  -  https://by-ai-for-ai.com\n\n");
  UiColor (UiNormal);
}

/**
  Console width in columns (80 when unknown). The firmware console is the 80x25 mode shared with the serial port on
  these boards, so anything wider wraps.
**/
UINTN
UiCols (
  VOID
  )
{
  UINTN  Cols;
  UINTN  Rows;

  if (EFI_ERROR (gST->ConOut->QueryMode (gST->ConOut, gST->ConOut->Mode->Mode, &Cols, &Rows)) || (Cols < 40)) {
    return 80;
  }

  return Cols;
}

/**
  A heading for one step of the Raspberry-Pi-Imager-style flow.
**/
VOID
UiHeading (
  IN CONST CHAR16  *Text
  )
{
  UiColor (UiStrong);
  Print (L"\n  %s\n", Text);
  UiColor (UiNormal);
}

/**
  "[=========>          ]" in colour, Width characters between the brackets.
**/
VOID
UiBar (
  IN UINT64  Done,
  IN UINT64  Total,
  IN UINTN   Width
  )
{
  UINTN  Fill;
  UINTN  I;

  Fill = (Total == 0) ? 0 : (UINTN)DivU64x64Remainder (MultU64x32 (Done, (UINT32)Width), Total, NULL);
  if (Fill > Width) {
    Fill = Width;
  }

  UiColor (UiDim);
  Print (L"[");
  UiColor (UiGood);
  for (I = 0; I < Fill; I++) {
    Print (L"=");
  }

  if (Fill < Width) {
    Print (L">");
    for (I = Fill + 1; I < Width; I++) {
      Print (L" ");
    }
  }

  UiColor (UiDim);
  Print (L"]");
  UiColor (UiNormal);
}
