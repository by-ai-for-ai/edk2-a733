/** @file
  InstallOs screens.

  Two presentations of the same flow:
   - Serial port: plain coloured text, always. Every phrase the serial test harnesses match ("Installing",
     "Type ERASE", numbered list lines) is printed unchanged, and typed numbers and ERASE work as before.
   - Display: graphical screens from ByaiGfxLib when the board has a usable display (pickers with a details pane,
     the ERASE confirmation, the progress chip, the closing screen), and a log panel for everything else (Wi-Fi,
     notices, errors), so nothing ever falls back to the raw text console in the middle of the screen.
  A display exists on these boards even with no monitor attached, so both always run side by side.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "InstallOs.h"

#undef Print

STATIC CONST UINTN  mAttr[] = {
  EFI_TEXT_ATTR (EFI_LIGHTGRAY,  EFI_BLACK),    // UiNormal
  EFI_TEXT_ATTR (EFI_WHITE,      EFI_RED),      // UiTitle
  EFI_TEXT_ATTR (EFI_WHITE,      EFI_BLACK),    // UiStrong: headings, choice numbers
  EFI_TEXT_ATTR (EFI_LIGHTGREEN, EFI_BLACK),    // UiGood
  EFI_TEXT_ATTR (EFI_YELLOW,     EFI_BLACK),    // UiWarn
  EFI_TEXT_ATTR (EFI_LIGHTRED,   EFI_BLACK),    // UiBad
  EFI_TEXT_ATTR (EFI_DARKGRAY,   EFI_BLACK),    // UiDim: unusable drives, details
  EFI_TEXT_ATTR (EFI_LIGHTCYAN,  EFI_BLACK)     // UiAccent: names the user picked
};

STATIC CONST UINT8  mLineKind[] = {
  BYAI_UI_KIND_NORMAL, BYAI_UI_KIND_STRONG, BYAI_UI_KIND_STRONG, BYAI_UI_KIND_GOOD,
  BYAI_UI_KIND_WARN,   BYAI_UI_KIND_BAD,    BYAI_UI_KIND_DIM,    BYAI_UI_KIND_ACCENT
};

#define LOG_LINES  160

STATIC BOOLEAN         mTextOnly;
STATIC BOOLEAN         mShots;
STATIC UINTN           mShotNo;
STATIC EFI_HANDLE      mImage;
STATIC BOOLEAN         mGfx;           // graphical mode is on
STATIC BOOLEAN         mWidget;        // a graphical screen is up: log lines are kept but not drawn
STATIC BYAI_SURFACE    *mS;
STATIC BYAI_UI_CHROME  mChrome;
STATIC UINTN           mStep = BYAI_UI_STEP_NETWORK;
STATIC BYAI_UI_LINE    mLines[LOG_LINES];
STATIC UINTN           mLineCount;      // lines in use; the last one is the line being written
STATIC UINTN           mPen;            // write position in the last line
STATIC UI_KIND         mKind;
STATIC CHAR8           mProgressTitle[160];
STATIC BOOLEAN         mProgressUp;
STATIC UINT64          mProgressAt;

STATIC CONST BYAI_UI_HINT  mHintEsc[]  = { { "Esc", "Back" } };

STATIC
VOID
Shot (
  IN CONST CHAR8  *What
  )
{
  CHAR16  Name[48];

  if (mShots && mGfx && (mShotNo < 24)) {
    UnicodeSPrint (Name, sizeof (Name), L"shot-%02u-%a.bmp", (UINT32)++mShotNo, What);
    ByaiGfxScreenshot (mImage, Name);
  }
}

STATIC
VOID
DrawLog (
  VOID
  )
{
  if (mGfx && !mWidget) {
    UiDrawConsole (mS, &mChrome, mStep, mLines, mLineCount, mHintEsc, ARRAY_SIZE (mHintEsc));
    ByaiGfxPresent ();
  }
}

/**
  Add printed text to the on-screen log: '\n' starts a line, '\r' goes back to the start of the line (the progress
  line), '\b' steps back one character (the "\b \b" of an erased key).
**/
STATIC
VOID
LogAdd (
  IN CONST CHAR16  *Text
  )
{
  BYAI_UI_LINE  *L;

  for ( ; *Text != L'\0'; Text++) {
    if (mLineCount == 0) {
      mLineCount = 1;
      mPen       = 0;
      ZeroMem (&mLines[0], sizeof (mLines[0]));
    }

    L = &mLines[mLineCount - 1];
    if (*Text == L'\n') {
      if (mLineCount == LOG_LINES) {
        CopyMem (&mLines[0], &mLines[40], (LOG_LINES - 40) * sizeof (mLines[0]));
        mLineCount -= 40;
      }

      ZeroMem (&mLines[mLineCount], sizeof (mLines[0]));
      mLineCount++;
      mPen = 0;
    } else if (*Text == L'\r') {
      mPen = 0;
    } else if (*Text == CHAR_BACKSPACE) {
      if (mPen > 0) {
        L->Text[--mPen] = '\0';
      }
    } else if (mPen + 1 < BYAI_UI_LINE_MAX) {
      if (mPen == 0) {
        L->Kind = mLineKind[mKind];
      }

      L->Text[mPen++] = ((*Text >= 0x20) && (*Text < 0x7F)) ? (CHAR8)*Text : '?';
      L->Text[mPen]   = '\0';
    }
  }
}

UINTN
EFIAPI
UiPrint (
  IN CONST CHAR16  *Format,
  ...
  )
{
  STATIC CHAR16  Buf[1024];
  VA_LIST        Marker;
  UINTN          Len;

  VA_START (Marker, Format);
  Len = UnicodeVSPrint (Buf, sizeof (Buf), Format, Marker);
  VA_END (Marker);
  if (!mGfx) {
    gST->ConOut->OutputString (gST->ConOut, Buf);
    return Len;
  }

  ByaiGfxSerialWrite (Buf);
  LogAdd (Buf);
  DrawLog ();
  return Len;
}

VOID
UiColor (
  IN UI_KIND  Kind
  )
{
  if ((UINTN)Kind >= ARRAY_SIZE (mAttr)) {
    return;
  }

  mKind = Kind;
  if (mGfx) {
    ByaiGfxSerialAttribute (mAttr[Kind]);
  } else {
    gST->ConOut->SetAttribute (gST->ConOut, mAttr[Kind]);
  }
}

VOID
UiOptions (
  IN EFI_HANDLE  ImageHandle,
  IN BOOLEAN     TextOnly,
  IN BOOLEAN     Shots
  )
{
  mImage    = ImageHandle;
  mTextOnly = TextOnly;
  mShots    = Shots;
}

BOOLEAN
UiGraphical (
  VOID
  )
{
  return mGfx;
}

VOID
UiShowLog (
  VOID
  )
{
  if (mGfx) {
    mWidget = FALSE;
    DrawLog ();
  }
}

VOID
UiStep (
  IN UINTN  Step
  )
{
  mStep = Step;
}

/**
  Start the screens: graphical mode if the display allows it, and the title lines on the text side.
**/
VOID
UiBanner (
  VOID
  )
{
  UINTN         Cols;
  CONST CHAR16  *Vendor;
  CONST CHAR16  *Version;
  CHAR16        Board[64];
  CHAR16        Right[128];
  CHAR16        Line[256];
  UINTN         Len;
  UINTN         Pad;

  if (!mTextOnly && !mGfx && !EFI_ERROR (ByaiGfxOpen (&mS, &mChrome))) {
    mGfx    = TRUE;
    mWidget = FALSE;
  }

  Cols = UiCols ();
  if (Cols > ARRAY_SIZE (Line) - 1) {
    Cols = ARRAY_SIZE (Line) - 1;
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
  Pad = (Cols > Len + StrLen (Right) + 1) ? (Cols - 1 - Len - StrLen (Right)) : 1;
  while ((Pad-- > 0) && (StrLen (Line) < ARRAY_SIZE (Line) - 1)) {
    StrCatS (Line, ARRAY_SIZE (Line), L" ");
  }

  StrnCatS (Line, ARRAY_SIZE (Line), Right, ARRAY_SIZE (Line) - 1 - StrLen (Line));

  if (mGfx) {
    //
    // The display shows the graphical header; the serial side gets the same title lines as text.
    //
    ByaiGfxSerialAttribute (mAttr[UiTitle]);
    ByaiGfxSerialWrite (L"\n");
    ByaiGfxSerialWrite (Line);
    ByaiGfxSerialAttribute (mAttr[UiDim]);
    ByaiGfxSerialWrite (L"\n  Built by AI, for AI  -  https://by-ai-for-ai.com\n\n");
    ByaiGfxSerialAttribute (mAttr[UiNormal]);
    mKind = UiNormal;
    DrawLog ();
    return;
  }

  UiColor (UiNormal);
  gST->ConOut->ClearScreen (gST->ConOut);
  UiColor (UiTitle);
  UiPrint (L"%s", Line);
  UiColor (UiNormal);
  UiPrint (L"\n");
  UiColor (UiDim);
  UiPrint (L"  Built by AI, for AI  -  https://by-ai-for-ai.com\n\n");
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

VOID
UiHeading (
  IN CONST CHAR16  *Text
  )
{
  UiColor (UiStrong);
  UiPrint (L"\n  %s\n", Text);
  UiColor (UiNormal);
}

/**
  "[=========>          ]" in colour, Width characters between the brackets (text side only).
**/
VOID
UiBar (
  IN UINT64  Done,
  IN UINT64  Total,
  IN UINTN   Width
  )
{
  CHAR16  Bar[64];
  UINTN   Fill;
  UINTN   I;

  if (Width > ARRAY_SIZE (Bar) - 1) {
    Width = ARRAY_SIZE (Bar) - 1;
  }

  Fill = (Total == 0) ? 0 : (UINTN)DivU64x64Remainder (MultU64x32 (Done, (UINT32)Width), Total, NULL);
  if (Fill > Width) {
    Fill = Width;
  }

  for (I = 0; I < Width; I++) {
    Bar[I] = (I < Fill) ? L'=' : (I == Fill) ? L'>' : L' ';
  }

  Bar[Width] = L'\0';
  if (mGfx && mWidget) {
    //
    // Serial only, and outside the log (the progress screen is up).
    //
    ByaiGfxSerialAttribute (mAttr[UiDim]);
    ByaiGfxSerialWrite (L"[");
    ByaiGfxSerialAttribute (mAttr[UiGood]);
    ByaiGfxSerialWrite (Bar);
    ByaiGfxSerialAttribute (mAttr[UiDim]);
    ByaiGfxSerialWrite (L"]");
    ByaiGfxSerialAttribute (mAttr[UiNormal]);
    return;
  }

  UiColor (UiDim);
  UiPrint (L"[");
  UiColor (UiGood);
  UiPrint (L"%s", Bar);
  UiColor (UiDim);
  UiPrint (L"]");
  UiColor (UiNormal);
}

//
// Keys come through the extended input protocol when the console has one, because that is where a keyboard
// reports its lock keys. mToggle is the last lock state a keyboard reported (a serial terminal reports none).
// With mPartialKeys set, a lock key pressed by itself is returned too, as a key with no character.
//
STATIC EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *mInEx;
STATIC BOOLEAN                            mInExTried;
STATIC EFI_KEY_TOGGLE_STATE               mToggle;
STATIC BOOLEAN                            mPartialKeys;

STATIC
VOID
ReadKey (
  OUT EFI_INPUT_KEY  *Key
  )
{
  UINTN         Which;
  EFI_KEY_DATA  Data;

  if (!mInExTried) {
    mInExTried = TRUE;
    if (EFI_ERROR (gBS->HandleProtocol (gST->ConsoleInHandle, &gEfiSimpleTextInputExProtocolGuid, (VOID **)&mInEx))) {
      mInEx = NULL;
    }
  }

  for ( ; ; ) {
    if (mInEx == NULL) {
      gBS->WaitForEvent (1, &gST->ConIn->WaitForKey, &Which);
      if (!EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, Key))) {
        return;
      }

      continue;
    }

    gBS->WaitForEvent (1, &mInEx->WaitForKeyEx, &Which);
    ZeroMem (&Data, sizeof (Data));
    if (EFI_ERROR (mInEx->ReadKeyStrokeEx (mInEx, &Data))) {
      continue;
    }

    if ((Data.KeyState.KeyToggleState & EFI_TOGGLE_STATE_VALID) != 0) {
      mToggle = Data.KeyState.KeyToggleState;
    }

    if ((Data.Key.ScanCode == SCAN_NULL) && (Data.Key.UnicodeChar == 0) && !mPartialKeys) {
      continue;
    }

    *Key = Data.Key;
    return;
  }
}

STATIC
BOOLEAN
CapsLockOn (
  VOID
  )
{
  return (BOOLEAN)(((mToggle & EFI_TOGGLE_STATE_VALID) != 0) && ((mToggle & EFI_CAPS_LOCK_ACTIVE) != 0));
}

//
// Ask the keyboard to report lock keys as they are pressed (On), or stop (Off). Only when its lock state is
// known, because the same call sets that state and must not change it.
//
STATIC
VOID
LockKeyReports (
  IN BOOLEAN  On
  )
{
  EFI_KEY_TOGGLE_STATE  State;

  if ((mInEx == NULL) || ((mToggle & EFI_TOGGLE_STATE_VALID) == 0)) {
    return;
  }

  State = (EFI_KEY_TOGGLE_STATE)((mToggle & ~EFI_KEY_STATE_EXPOSED) | (On ? EFI_KEY_STATE_EXPOSED : 0));
  if (!EFI_ERROR (mInEx->SetState (mInEx, &State))) {
    mPartialKeys = On;
  }
}

BOOLEAN
UiReadLine (
  OUT CHAR16  *Buf,
  IN  UINTN   Max
  )
{
  EFI_INPUT_KEY  Key;
  UINTN          Len;

  if (mGfx && mWidget) {
    mWidget = FALSE;
    DrawLog ();
  }

  Shot ("log");
  Len    = 0;
  Buf[0] = L'\0';
  for ( ; ; ) {
    ReadKey (&Key);
    if (Key.ScanCode == SCAN_ESC) {
      UiPrint (L"\n");
      return FALSE;
    }

    if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN) {
      UiPrint (L"\n");
      return TRUE;
    }

    if (Key.UnicodeChar == CHAR_BACKSPACE) {
      if (Len > 0) {
        Buf[--Len] = L'\0';
        UiPrint (L"\b \b");
      }

      continue;
    }

    if ((Key.UnicodeChar >= 0x20) && (Key.UnicodeChar < 0x7F) && (Len + 1 < Max)) {
      Buf[Len++] = Key.UnicodeChar;
      Buf[Len]   = L'\0';
      UiPrint (L"%c", Key.UnicodeChar);
    }
  }
}

VOID
UiWaitKey (
  IN UINTN  Seconds
  )
{
  EFI_EVENT      Events[2];
  EFI_INPUT_KEY  Key;
  UINTN          Which;

  Events[0] = gST->ConIn->WaitForKey;
  if (EFI_ERROR (gBS->CreateEvent (EVT_TIMER, TPL_CALLBACK, NULL, NULL, &Events[1]))) {
    return;
  }

  gBS->SetTimer (Events[1], TimerRelative, EFI_TIMER_PERIOD_SECONDS (Seconds));
  gST->ConIn->Reset (gST->ConIn, FALSE);
  gBS->WaitForEvent (2, Events, &Which);
  gST->ConIn->ReadKeyStroke (gST->ConIn, &Key);
  gBS->CloseEvent (Events[1]);
}

UI_PICK
UiPick (
  IN  UINTN               Step,
  IN  CONST CHAR8         *Heading,
  IN  CONST CHAR8         *Sub,
  IN  CONST BYAI_UI_ITEM  *Items,
  IN  UINTN               Count,
  IN  BOOLEAN             Rescan,
  IN  CONST CHAR8         *Notice   OPTIONAL,
  OUT UINTN               *Number
  )
{
  STATIC CONST BYAI_UI_HINT  HintPick[]   = { { "Up/Down", "Select" }, { "Enter", "Choose" }, { "1-9", "Choose by number" }, { "Esc", "Back" } };
  STATIC CONST BYAI_UI_HINT  HintRescan[] = { { "Up/Down", "Select" }, { "Enter", "Choose" }, { "R", "Look again" }, { "Esc", "Back" } };
  EFI_INPUT_KEY              Key;
  CHAR16                     Line[16];
  CHAR8                      Typed[16];
  UINTN                      Len;
  UINTN                      Sel;
  UINTN                      Usable;
  UINTN                      I;
  UINTN                      N;
  BOOLEAN                    First;

  Usable = 0;
  Sel    = Count;
  for (I = 0; I < Count; I++) {
    if (!Items[I].Disabled) {
      Usable++;
      if (Sel == Count) {
        Sel = I;
      }
    }
  }

  if (Sel == Count) {
    Sel = 0;
  }

  mStep = Step;
  if (!mGfx) {
    if (!UiReadLine (Line, ARRAY_SIZE (Line))) {
      return UiPickEsc;
    }
  } else {
    if (!mWidget) {
      Shot ("log");                                // the log panel, before the first picker replaces it
    }

    mWidget = TRUE;
    Len     = 0;
    Line[0] = L'\0';
    First   = TRUE;
    for ( ; ; ) {
      UnicodeStrToAsciiStrS (Line, Typed, sizeof (Typed));
      UiDrawPicker (
        mS,
        &mChrome,
        Step,
        Heading,
        Sub,
        Items,
        Count,
        Sel,
        Typed,
        Notice,
        Rescan ? HintRescan : HintPick,
        Rescan ? ARRAY_SIZE (HintRescan) : ARRAY_SIZE (HintPick)
        );
      ByaiGfxPresent ();
      if (First) {
        Shot ((Step == BYAI_UI_STEP_OS) ? "os" : "storage");
        First = FALSE;
      }

      ReadKey (&Key);
      if (Key.ScanCode == SCAN_ESC) {
        UiPrint (L"\n");
        return UiPickEsc;
      }

      if ((Key.ScanCode == SCAN_UP) || (Key.ScanCode == SCAN_DOWN)) {
        //
        // Move to the next row that can be chosen (rows that cannot are skipped, but still shown).
        //
        for (N = 0; N < Count; N++) {
          Sel = (Key.ScanCode == SCAN_DOWN) ? (Sel + 1) % Count : (Sel + Count - 1) % Count;
          if (!Items[Sel].Disabled || (Usable == 0)) {
            break;
          }
        }

        continue;
      }

      if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN) {
        UiPrint (L"\n");
        if (Len == 0) {
          if (Usable == 0) {
            return UiPickRescan;
          }

          *Number = 0;
          for (I = 0; I <= Sel; I++) {
            *Number += Items[I].Disabled ? 0 : 1;
          }

          return UiPickChosen;
        }

        break;
      }

      if (Key.UnicodeChar == CHAR_BACKSPACE) {
        if (Len > 0) {
          Line[--Len] = L'\0';
          UiPrint (L"\b \b");
        }

        continue;
      }

      if ((Key.UnicodeChar >= 0x20) && (Key.UnicodeChar < 0x7F) && (Len + 1 < ARRAY_SIZE (Line))) {
        Line[Len++] = Key.UnicodeChar;
        Line[Len]   = L'\0';
        UiPrint (L"%c", Key.UnicodeChar);
      }
    }
  }

  if (Rescan && ((Line[0] == L'r') || (Line[0] == L'R') || (Usable == 0))) {
    return UiPickRescan;
  }

  *Number = StrDecimalToUintn (Line);
  return ((*Number >= 1) && (*Number <= Usable)) ? UiPickChosen : UiPickInvalid;
}

/**
  Wait up to Ms milliseconds for a key. TRUE and the key if one came.
**/
STATIC
BOOLEAN
ReadKeyTimeout (
  OUT EFI_INPUT_KEY  *Key,
  IN  UINTN          Ms
  )
{
  UINTN  Waited;

  for (Waited = 0; Waited < Ms; Waited += 20) {
    if (!EFI_ERROR (gBS->CheckEvent (gST->ConIn->WaitForKey)) && !EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, Key))) {
      return TRUE;
    }

    gBS->Stall (20000);
  }

  return FALSE;
}

UI_PICK
UiPickCatalog (
  IN     UINTN         Step,
  IN     CONST CHAR8   *Heading,
  IN     CONST CHAR8   *Sub,
  IN     CONST UI_TAB  *Tabs,
  IN     UINTN         TabCount,
  IN     UINTN         Total,
  IN     CONST CHAR8   *Notice      OPTIONAL,
  IN     BOOLEAN       Rescan,
  IN OUT UINTN         *Tab         OPTIONAL,
  IN     UINTN         AutoSeconds,
  IN     UINTN         AutoNumber,
  OUT    UINTN         *Number
  )
{
  STATIC CONST BYAI_UI_HINT  Hint[]       = { { "Left/Right", "Tab" }, { "Up/Down", "Select" }, { "Enter", "Choose" }, { "Esc", "Back" } };
  STATIC CONST BYAI_UI_HINT  HintRescan[] = { { "Left/Right", "Tab" }, { "Up/Down", "Select" }, { "Enter", "Choose" }, { "R", "Look again" }, { "Esc", "Back" } };
  STATIC UINTN               OsTab;                // the OS list's tab stays where it was when the user comes back
  CONST CHAR8                *Names[8];
  EFI_INPUT_KEY              Key;
  CHAR16                     Line[16];
  CHAR8                      Typed[16];
  CHAR8                      Auto[120];
  UINTN                      Len;
  UINTN                      Sel;
  UINTN                      I;
  UINTN                      Left;
  BOOLEAN                    First;

  if (Tab == NULL) {
    Tab = &OsTab;
  }

  mStep = Step;
  if (!mGfx) {
    if (!UiReadLine (Line, ARRAY_SIZE (Line))) {
      return UiPickEsc;
    }
  } else {
    if (TabCount > ARRAY_SIZE (Names)) {
      TabCount = ARRAY_SIZE (Names);
    }

    for (I = 0; I < TabCount; I++) {
      Names[I] = Tabs[I].Name;
    }

    if (*Tab >= TabCount) {
      *Tab = 0;
    }

    if (!mWidget) {
      Shot ("log");
    }

    mWidget = TRUE;
    Len     = 0;
    Line[0] = L'\0';
    Sel     = 0;
    First   = TRUE;
    Left    = AutoSeconds * 10;                    // tenths of a second until the automatic choice (0: none)
    for ( ; ; ) {
      UnicodeStrToAsciiStrS (Line, Typed, sizeof (Typed));
      if (Left > 0) {
        AsciiSPrint (Auto, sizeof (Auto), "Carrying on by itself in %u s. Press any key to choose something else.", (UINT32)((Left + 9) / 10));
      }

      UiDrawCatalog (
        mS,
        &mChrome,
        Step,
        Heading,
        Sub,
        Names,
        TabCount,
        *Tab,
        Tabs[*Tab].Items,
        Tabs[*Tab].Count,
        Sel,
        Typed,
        (Left > 0) ? Auto : Notice,
        Rescan ? HintRescan : Hint,
        Rescan ? ARRAY_SIZE (HintRescan) : ARRAY_SIZE (Hint)
        );
      ByaiGfxPresent ();
      if (First) {
        Shot ((Step == BYAI_UI_STEP_OS) ? "os" : "network");
        First = FALSE;
      }

      if (Left > 0) {
        //
        // The countdown: redraw once a second; any key stops it (and is used up).
        //
        for (I = 0; (I < 10) && (Left > 0); I++) {
          if (ReadKeyTimeout (&Key, 100)) {
            Left = 0;
            break;
          }

          Left--;
        }

        if ((Left == 0) && (I == 10)) {
          UiPrint (L"\n");
          *Number = AutoNumber;
          return UiPickChosen;
        }

        continue;
      }

      ReadKey (&Key);
      if (Key.ScanCode == SCAN_ESC) {
        UiPrint (L"\n");
        return UiPickEsc;
      }

      if ((Key.ScanCode == SCAN_RIGHT) || (Key.ScanCode == SCAN_LEFT)) {
        *Tab = (Key.ScanCode == SCAN_RIGHT) ? (*Tab + 1) % TabCount : (*Tab + TabCount - 1) % TabCount;
        Sel  = 0;
        continue;
      }

      if ((Key.ScanCode == SCAN_UP) || (Key.ScanCode == SCAN_DOWN)) {
        if (Tabs[*Tab].Count > 0) {
          Sel = (Key.ScanCode == SCAN_DOWN) ? (Sel + 1) % Tabs[*Tab].Count : (Sel + Tabs[*Tab].Count - 1) % Tabs[*Tab].Count;
        }

        continue;
      }

      if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN) {
        if (Len == 0) {
          if ((Sel >= Tabs[*Tab].Count) || Tabs[*Tab].Items[Sel].Disabled) {
            continue;                              // a row that cannot be chosen
          }

          UiPrint (L"\n");
          *Number = Tabs[*Tab].Items[Sel].Number;
          return UiPickChosen;
        }

        UiPrint (L"\n");
        break;
      }

      if (Key.UnicodeChar == CHAR_BACKSPACE) {
        if (Len > 0) {
          Line[--Len] = L'\0';
          UiPrint (L"\b \b");
        }

        continue;
      }

      if (Rescan && (Len == 0) && ((Key.UnicodeChar == L'r') || (Key.UnicodeChar == L'R'))) {
        UiPrint (L"\n");
        return UiPickRescan;                       // one key on the graphical screen
      }

      if ((Key.UnicodeChar >= 0x20) && (Key.UnicodeChar < 0x7F) && (Len + 1 < ARRAY_SIZE (Line))) {
        Line[Len++] = Key.UnicodeChar;
        Line[Len]   = L'\0';
        UiPrint (L"%c", Key.UnicodeChar);
      }
    }
  }

  if (Rescan && ((Line[0] == L'r') || (Line[0] == L'R'))) {
    return UiPickRescan;
  }

  *Number = StrDecimalToUintn (Line);
  return ((*Number >= 1) && (*Number <= Total)) ? UiPickChosen : UiPickInvalid;
}

BOOLEAN
UiEditFields (
  IN     CONST CHAR8         *Heading,
  IN     CONST CHAR8         *Sub,
  IN     CONST CHAR8 *CONST  *Labels,
  IN OUT CHAR8               (*Values)[20],
  IN     UINTN               Count,
  IN     CONST CHAR8 *CONST  *Choice,
  IN OUT BOOLEAN             *Second,
  IN     CONST UI_FIELD_HELP *Help
  )
{
  STATIC CONST BYAI_UI_HINT  Hint[] = { { "Up/Down", "Field" }, { "Left/Right", "Change" }, { "Enter", "Apply" }, { "Esc", "Back" } };
  BYAI_UI_FIELD              Field[8];
  EFI_INPUT_KEY              Key;
  UINTN                      Sel;
  UINTN                      I;
  UINTN                      Len;
  BOOLEAN                    First;

  if (!mGfx || (Count > ARRAY_SIZE (Field))) {
    return FALSE;
  }

  mWidget = TRUE;
  Sel     = 0;
  First   = TRUE;
  for ( ; ; ) {
    for (I = 0; I < Count; I++) {
      Field[I].Label    = Labels[I];
      Field[I].Value    = (I == 0) ? Choice[*Second ? 1 : 0] : Values[I];
      Field[I].Hint     = (I == 0) ? "Left/Right" : NULL;
      Field[I].ReadOnly = (BOOLEAN)((I != 0) && !*Second);
    }

    UiDrawForm (mS, &mChrome, BYAI_UI_STEP_NETWORK, Heading, Sub, Field, Count, Sel, Labels[Sel], Help[Sel].Help, Help[Sel].Fact, Help[Sel].FactCount, Hint, ARRAY_SIZE (Hint));
    ByaiGfxPresent ();
    if (First) {
      Shot ("address");
      First = FALSE;
    }

    ReadKey (&Key);
    if (Key.ScanCode == SCAN_ESC) {
      return FALSE;
    }

    if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN) {
      return TRUE;
    }

    if ((Sel == 0) && ((Key.ScanCode == SCAN_LEFT) || (Key.ScanCode == SCAN_RIGHT) || (Key.UnicodeChar == L' '))) {
      *Second = (BOOLEAN)!*Second;
      continue;
    }

    if ((Key.ScanCode == SCAN_DOWN) || (Key.UnicodeChar == CHAR_TAB)) {
      Sel = *Second ? (Sel + 1) % Count : 0;
      continue;
    }

    if (Key.ScanCode == SCAN_UP) {
      Sel = *Second ? (Sel + Count - 1) % Count : 0;
      continue;
    }

    if (Sel == 0) {
      continue;
    }

    Len = AsciiStrLen (Values[Sel]);
    if (Key.UnicodeChar == CHAR_BACKSPACE) {
      if (Len > 0) {
        Values[Sel][Len - 1] = '\0';
      }
    } else if ((((Key.UnicodeChar >= L'0') && (Key.UnicodeChar <= L'9')) || (Key.UnicodeChar == L'.')) && (Len < 15)) {
      Values[Sel][Len]     = (CHAR8)Key.UnicodeChar;
      Values[Sel][Len + 1] = '\0';
    }
  }
}

BOOLEAN
UiAskSecret (
  IN  CONST CHAR8         *Heading,
  IN  CONST CHAR8         *Sub,
  IN  CONST CHAR8         *Status     OPTIONAL,
  IN  BOOLEAN             StatusBad,
  IN  CONST CHAR8         *Busy,
  IN  CONST BYAI_UI_ITEM  *About,
  OUT CHAR8               *Buf,
  IN  UINTN               Max
  )
{
  STATIC CONST BYAI_UI_HINT  Hint[] = { { "Enter", "Connect" }, { "Tab", "Show or hide" }, { "Esc", "Back" } };
  EFI_INPUT_KEY              Key;
  CHAR8                      Shown[72];
  UINTN                      Len;
  UINTN                      I;
  BOOLEAN                    Reveal;
  BOOLEAN                    First;
  BOOLEAN                    Done;
  BOOLEAN                    Caps;

  Len    = 0;
  Buf[0] = '\0';
  Reveal = FALSE;
  First  = TRUE;
  Done   = FALSE;
  if (mGfx) {
    mWidget = TRUE;
  }

  LockKeyReports (TRUE);
  for ( ; ; ) {
    Caps = CapsLockOn ();
    if (mGfx) {
      for (I = 0; (I < Len) && (I + 1 < sizeof (Shown)); I++) {
        Shown[I] = Reveal ? Buf[I] : '*';
      }

      Shown[I] = '\0';
      UiDrawInput (
        mS,
        &mChrome,
        BYAI_UI_STEP_NETWORK,
        Heading,
        Sub,
        "PASSWORD",
        Shown,
        Done ? Busy : (Caps ? "Caps Lock is on." : Status),
        (UINT8)((!Done && (StatusBad || Caps)) ? BYAI_UI_KIND_BAD : BYAI_UI_KIND_ACCENT),
        About->Title,
        "The password is kept only until the board restarts. It is not saved on a drive or sent anywhere.",
        About->Facts,
        About->FactCount,
        Hint,
        ARRAY_SIZE (Hint)
        );
      ByaiGfxPresent ();
      if (First) {
        Shot ("wifi-password");
        First = FALSE;
      }
    }

    if (Done) {
      LockKeyReports (FALSE);
      return TRUE;
    }

    ReadKey (&Key);
    if (Key.ScanCode == SCAN_ESC) {
      ZeroMem (Buf, Max);
      UiPrint (L"\n");
      LockKeyReports (FALSE);
      return FALSE;
    }

    if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN) {
      UiPrint (L"\n");
      Done = TRUE;                                 // one more draw (the Busy line), then back to the caller
      continue;
    }

    if (Key.UnicodeChar == CHAR_TAB) {
      Reveal = (BOOLEAN)!Reveal;
      continue;
    }

    if (Key.UnicodeChar == CHAR_BACKSPACE) {
      if (Len > 0) {
        Buf[--Len] = '\0';
        UiPrint (L"\b \b");
      }

      continue;
    }

    if ((Key.UnicodeChar >= 0x20) && (Key.UnicodeChar < 0x7F) && (Len + 1 < Max)) {
      Buf[Len++] = (CHAR8)Key.UnicodeChar;
      Buf[Len]   = '\0';
      UiPrint (L"*");
    }
  }
}

BOOLEAN
UiConfirmErase (
  IN CONST CHAR8  *Drive,
  IN CONST CHAR8  *DriveDetail,
  IN CONST CHAR8  *Os,
  IN CONST CHAR8  *Note   OPTIONAL
  )
{
  STATIC CONST BYAI_UI_HINT  Hint[] = { { "Enter", "Erase and install" }, { "Esc", "Cancel" } };
  EFI_INPUT_KEY              Key;
  CHAR16                     Line[16];
  CHAR8                      Typed[16];
  UINTN                      Len;
  BOOLEAN                    First;

  mStep = BYAI_UI_STEP_INSTALL;
  if (!mGfx) {
    return (BOOLEAN)(UiReadLine (Line, ARRAY_SIZE (Line)) && (StrCmp (Line, L"ERASE") == 0));
  }

  mWidget = TRUE;
  Len     = 0;
  Line[0] = L'\0';
  First   = TRUE;
  for ( ; ; ) {
    UnicodeStrToAsciiStrS (Line, Typed, sizeof (Typed));
    UiDrawConfirm (mS, &mChrome, Drive, DriveDetail, Os, Note, Typed, Hint, ARRAY_SIZE (Hint));
    ByaiGfxPresent ();
    if (First) {
      Shot ("confirm");
      First = FALSE;
    }

    ReadKey (&Key);
    if (Key.ScanCode == SCAN_ESC) {
      UiPrint (L"\n");
      return FALSE;
    }

    if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN) {
      UiPrint (L"\n");
      return (BOOLEAN)(StrCmp (Line, L"ERASE") == 0);
    }

    if (Key.UnicodeChar == CHAR_BACKSPACE) {
      if (Len > 0) {
        Line[--Len] = L'\0';
        UiPrint (L"\b \b");
      }

      continue;
    }

    if ((Key.UnicodeChar >= 0x20) && (Key.UnicodeChar < 0x7F) && (Len + 1 < ARRAY_SIZE (Line))) {
      Line[Len++] = Key.UnicodeChar;
      Line[Len]   = L'\0';
      UiPrint (L"%c", Key.UnicodeChar);
    }
  }
}

VOID
UiProgressTitle (
  IN CONST CHAR8  *Title
  )
{
  AsciiStrCpyS (mProgressTitle, sizeof (mProgressTitle), Title);
  mProgressUp = FALSE;
}

/**
  The progress screen (graphical mode): the chip with the percentage, the bar and a small table. Redrawn at most
  four times a second, and only the parts that change are copied to the display.
**/
VOID
UiProgress (
  IN CONST CHAR16  *What,
  IN UINTN         Block,
  IN UINTN         Blocks,
  IN UINT64        Done,
  IN UINT64        Total,
  IN UINT64        Ms
  )
{
  STATIC CHAR8  V[4][48];
  BYAI_UI_FACT  Facts[4];
  CHAR8         Phase[64];
  UINT64        Now;
  UINT64        Left;
  UINT64        Rate;
  BOOLEAN       Full;
  BOOLEAN       DryRun;

  if (!mGfx || (Total == 0)) {
    return;
  }

  Now = ElapsedMs ();
  if (mProgressUp && (Done < Total) && (Now - mProgressAt < 250)) {
    return;
  }

  Full        = (BOOLEAN)(!mProgressUp || !mWidget);
  mWidget     = TRUE;
  mProgressUp = TRUE;
  mProgressAt = Now;
  Left        = ((Done == 0) || (Ms == 0)) ? 0 : DivU64x64Remainder (MultU64x64 (Ms, Total - Done), Done, NULL) / 1000;
  Rate        = (Ms == 0) ? 0 : DivU64x64Remainder (MultU64x32 (Done, 10), MultU64x32 (Ms, 1000), NULL);   // 0.1 MB/s

  AsciiSPrint (V[0], sizeof (V[0]), "%lu of %lu MB", DivU64x32 (Done, 1000000), DivU64x32 (Total, 1000000));
  AsciiSPrint (V[1], sizeof (V[1]), "%lu.%lu MB/s", DivU64x32 (Rate, 10), Rate % 10);
  if ((Done == 0) || (Ms < 3000)) {
    AsciiSPrint (V[2], sizeof (V[2]), "working it out");
  } else {
    AsciiSPrint (V[2], sizeof (V[2]), "about %lu min %02lu s", DivU64x32 (Left, 60), Left % 60);
  }

  AsciiSPrint (V[3], sizeof (V[3]), "%u of %u", (UINT32)Block, (UINT32)Blocks);
  Facts[0].Label = "Done";
  Facts[0].Value = V[0];
  Facts[1].Label = "Speed";
  Facts[1].Value = V[1];
  Facts[2].Label = "Time left";
  Facts[2].Value = V[2];
  Facts[3].Label = "Blocks checked";
  Facts[3].Value = V[3];
  UnicodeStrToAsciiStrS (What, Phase, sizeof (Phase));
  DryRun = (BOOLEAN)(StrCmp (What, L"Checking (dry run)") == 0);
  if (DryRun) {
    AsciiStrCpyS (Phase, sizeof (Phase), "Downloading and checking");
  } else if (StrCmp (What, L"Installing") == 0) {
    AsciiStrCpyS (Phase, sizeof (Phase), "Downloading, checking and writing");
  } else if (StrCmp (What, L"Checking the drive") == 0) {
    AsciiStrCpyS (Phase, sizeof (Phase), "Reading the drive back to check it");
  }

  UiDrawProgress (
    mS,
    &mChrome,
    mProgressTitle,
    Phase,
    (UINT32)DivU64x64Remainder (MultU64x32 (Done, 1000), Total, NULL),
    Facts,
    ARRAY_SIZE (Facts),
    DryRun ? "A dry run: nothing is written to any drive." : "Keep the power on. The drive reads as blank until the last step.",
    Full
    );
  ByaiGfxPresent ();
  if (Full) {
    Shot ("progress-start");
  } else if ((mShotNo < 20) && (Done * 2 >= Total) && (Done * 2 < Total + Total / 8) && (StrCmp (What, L"Checking the drive") != 0)) {
    STATIC BOOLEAN  Half;

    if (!Half) {
      Half = TRUE;
      Shot ("progress-half");
    }
  }
}

VOID
UiResult (
  IN BOOLEAN       Good,
  IN CONST CHAR16  *Title,
  IN CONST CHAR16  *Line1   OPTIONAL,
  IN CONST CHAR16  *Line2   OPTIONAL,
  IN CONST CHAR16  *Line3   OPTIONAL,
  IN CONST CHAR8   *KeyHint
  )
{
  STATIC BYAI_UI_LINE  L[3];
  BYAI_UI_HINT         Hint;
  CHAR8                TitleA[200];
  CONST CHAR16         *Src[3];
  UINTN                N;
  UINTN                I;
  UINTN                J;

  if (!mGfx) {
    return;
  }

  Src[0] = Line1;
  Src[1] = Line2;
  Src[2] = Line3;
  N      = 0;
  for (I = 0; I < 3; I++) {
    if ((Src[I] == NULL) || (Src[I][0] == L'\0')) {
      continue;
    }

    for (J = 0; (Src[I][J] != L'\0') && (J + 1 < BYAI_UI_LINE_MAX); J++) {
      L[N].Text[J] = ((Src[I][J] >= 0x20) && (Src[I][J] < 0x7F)) ? (CHAR8)Src[I][J] : '?';
    }

    L[N].Text[J] = '\0';
    L[N].Kind    = (N == 0) ? BYAI_UI_KIND_NORMAL : BYAI_UI_KIND_DIM;
    N++;
  }

  for (J = 0; (Title[J] != L'\0') && (J + 1 < sizeof (TitleA)); J++) {
    TitleA[J] = ((Title[J] >= 0x20) && (Title[J] < 0x7F)) ? (CHAR8)Title[J] : '?';
  }

  TitleA[J]  = '\0';
  Hint.Key   = "Any key";
  Hint.Label = KeyHint;
  mWidget    = TRUE;
  UiDrawResult (mS, &mChrome, Good, TitleA, L, N, &Hint, (KeyHint != NULL) ? 1 : 0);
  ByaiGfxPresent ();
  Shot (Good ? "done" : "failed");
}

VOID
UiEnd (
  VOID
  )
{
  if (mGfx) {
    mGfx = FALSE;
    ByaiGfxClose (TRUE);
  }
}
