/** @file
  ByaiMenu - the firmware's graphical main menu, in the look of the boot artwork.

  Install an OS (the hero row), start from a drive, continue starting, the classic settings pages, the UEFI Shell,
  restart and power off. Arrows and Enter on a keyboard; on the serial port the same menu is printed as a numbered
  list and a digit chooses, so a headless board and the test harnesses can drive it too.

  Programs that live in the firmware (the installer, the settings pages, the Shell) are loaded by file GUID from
  whichever firmware volume holds them.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/ByaiGfxLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/FirmwareVolume2.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/ShellParameters.h>
#include <Protocol/SimpleNetwork.h>

STATIC CONST EFI_GUID  mInstallOsFile = {
  0xa733e7e0, 0x6d2b, 0x4f5c, { 0x9a, 0x41, 0x0c, 0x0d, 0x00, 0x00, 0x00, 0x10 }
};
STATIC CONST EFI_GUID  mSetupFile = {
  0x462CAA21, 0x7614, 0x4503, { 0x83, 0x6E, 0x8A, 0xB6, 0xF4, 0x66, 0x23, 0x31 }
};
STATIC CONST EFI_GUID  mShellFile = {
  0x7C04A583, 0x9E3E, 0x4F1C, { 0xAD, 0x65, 0xE0, 0x52, 0x68, 0xD0, 0xB4, 0xD1 }
};

typedef enum {
  ActInstall,
  ActDrive,
  ActContinue,
  ActSetup,
  ActShell,
  ActRestart,
  ActPowerOff
} MENU_ACTION;

#define MENU_MAX   8
#define DRIVE_MAX  12

STATIC EFI_GUID        mFxGuid = BYAI_FX_VARIABLE_GUID;
STATIC BOOLEAN         mFromShell;

STATIC BYAI_SURFACE    *mS;
STATIC BYAI_UI_CHROME  mChrome;
STATIC EFI_HANDLE      mImage;
STATIC BOOLEAN         mShots;
STATIC CONST CHAR16    *mInstallerFile;      // Shell option --installer <file>: this file, next to the menu program
STATIC UINTN           mShotNo;

STATIC BYAI_UI_ITEM  mItem[MENU_MAX];
STATIC MENU_ACTION   mAction[MENU_MAX];
STATIC UINTN         mCount;

STATIC CHAR8         mFactValue[6][96];
STATIC BYAI_UI_FACT  mFact[6];
STATIC UINTN         mFactCount;

STATIC CONST BYAI_UI_HINT  mHint[] = {
  { "Up/Down", "Select" }, { "Enter", "Open" }, { "1-7", "Open by number" }, { "Esc", "Continue starting" }
};

STATIC
VOID
Shot (
  IN CONST CHAR8  *What
  )
{
  STATIC CONST CHAR8  *Last;
  CHAR16              Name[48];

  if (What == Last) {
    return;                                        // one picture per screen, not one per key
  }

  Last = What;
  if (mShots && (mShotNo < 12)) {
    UnicodeSPrint (Name, sizeof (Name), L"menu-%02u-%a.bmp", (UINT32)++mShotNo, What);
    ByaiGfxScreenshot (mImage, Name);
  }
}

/**
  Set (or clear) one of the volatile flags shared with the boot manager.
**/
STATIC
VOID
Flag (
  IN CHAR16   *Name,
  IN BOOLEAN  On
  )
{
  UINT8  One;

  One = 1;
  gRT->SetVariable (Name, &mFxGuid, EFI_VARIABLE_BOOTSERVICE_ACCESS, On ? sizeof (One) : 0, On ? &One : NULL);
}

STATIC
BOOLEAN
FlagIsSet (
  IN CHAR16  *Name
  )
{
  UINT8  One;
  UINTN  Size;

  Size = sizeof (One);
  return (BOOLEAN)!EFI_ERROR (gRT->GetVariable (Name, &mFxGuid, NULL, &Size, &One));
}

/**
  The device path of firmware file File if some firmware volume holds it (caller frees), else NULL.
**/
STATIC
EFI_DEVICE_PATH_PROTOCOL *
FvFilePath (
  IN CONST EFI_GUID  *File
  )
{
  EFI_HANDLE                         *Handles;
  UINTN                              Count;
  UINTN                              I;
  EFI_FIRMWARE_VOLUME2_PROTOCOL      *Fv;
  MEDIA_FW_VOL_FILEPATH_DEVICE_PATH  Node;
  EFI_DEVICE_PATH_PROTOCOL           *Path;
  EFI_FV_FILETYPE                    Type;
  EFI_FV_FILE_ATTRIBUTES             Attributes;
  UINT32                             Auth;
  UINTN                              Size;

  Path = NULL;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiFirmwareVolume2ProtocolGuid, NULL, &Count, &Handles))) {
    return NULL;
  }

  for (I = 0; (I < Count) && (Path == NULL); I++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiFirmwareVolume2ProtocolGuid, (VOID **)&Fv)) ||
        EFI_ERROR (Fv->ReadFile (Fv, File, NULL, &Size, &Type, &Attributes, &Auth)))
    {
      continue;
    }

    EfiInitializeFwVolDevicepathNode (&Node, File);
    Path = AppendDevicePathNode (DevicePathFromHandle (Handles[I]), (EFI_DEVICE_PATH_PROTOCOL *)&Node);
  }

  FreePool (Handles);
  return Path;
}

STATIC
BOOLEAN
FvHas (
  IN CONST EFI_GUID  *File
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *Path;

  Path = FvFilePath (File);
  if (Path == NULL) {
    return FALSE;
  }

  FreePool (Path);
  return TRUE;
}

/**
  Run a program that lives in the firmware. The display is handed over first: cleared for a text program, left as
  it is for a graphical one.
**/
STATIC
VOID
RunFvFile (
  IN CONST EFI_GUID  *File,
  IN BOOLEAN         Graphical
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *Path;
  EFI_HANDLE                Child;

  Path = FvFilePath (File);
  if (Path == NULL) {
    return;
  }

  ByaiGfxClose ((BOOLEAN)!Graphical);
  if (!EFI_ERROR (gBS->LoadImage (FALSE, gImageHandle, Path, NULL, 0, &Child))) {
    gBS->StartImage (Child, NULL, NULL);
  }

  FreePool (Path);
}

/**
  Development aid (Shell option --installer <file>): run an installer build that sits next to this program instead
  of the one inside the firmware, so a new installer can be tried from the menu without flashing the board.
**/
STATIC
VOID
RunInstallerFile (
  VOID
  )
{
  EFI_LOADED_IMAGE_PROTOCOL  *Li;
  EFI_LOADED_IMAGE_PROTOCOL  *ChildLi;
  EFI_DEVICE_PATH_PROTOCOL   *Path;
  EFI_HANDLE                 Child;

  if (EFI_ERROR (gBS->HandleProtocol (mImage, &gEfiLoadedImageProtocolGuid, (VOID **)&Li))) {
    return;
  }

  Path = FileDevicePath (Li->DeviceHandle, mInstallerFile);
  if (Path == NULL) {
    return;
  }

  ByaiGfxClose (FALSE);
  if (!EFI_ERROR (gBS->LoadImage (FALSE, gImageHandle, Path, NULL, 0, &Child))) {
    if (mShots && !EFI_ERROR (gBS->HandleProtocol (Child, &gEfiLoadedImageProtocolGuid, (VOID **)&ChildLi))) {
      ChildLi->LoadOptions     = L"--shots";
      ChildLi->LoadOptionsSize = sizeof (L"--shots");
    }

    gBS->StartImage (Child, NULL, NULL);
  }

  FreePool (Path);
}

STATIC
VOID
AddItem (
  IN MENU_ACTION  Action,
  IN CONST CHAR8  *Title,
  IN CONST CHAR8  *Detail,
  IN CONST CHAR8  *Tag,
  IN CONST CHAR8  *Info
  )
{
  mItem[mCount].Title  = Title;
  mItem[mCount].Detail = Detail;
  mItem[mCount].Tag    = Tag;
  mItem[mCount].Info   = Info;
  mAction[mCount]      = Action;
  mCount++;
}

STATIC
VOID
AddFact (
  IN CONST CHAR8  *Label
  )
{
  mFact[mFactCount].Label = Label;
  mFact[mFactCount].Value = mFactValue[mFactCount];
  mFactCount++;
}

/**
  What the side pane says about this board: name, firmware, memory, drives, network, display.
**/
STATIC
VOID
BuildFacts (
  VOID
  )
{
  EFI_MEMORY_DESCRIPTOR  *Map;
  EFI_MEMORY_DESCRIPTOR  *D;
  EFI_HANDLE             *Handles;
  EFI_BLOCK_IO_PROTOCOL  *Bio;
  UINTN                  MapSize;
  UINTN                  Key;
  UINTN                  DescSize;
  UINT32                 DescVer;
  UINT64                 Pages;
  UINTN                  Count;
  UINTN                  I;
  UINTN                  Drives;
  UINT64                 Bytes;

  mFactCount = 0;
  AsciiStrCpyS (mFactValue[mFactCount], sizeof (mFactValue[0]), mChrome.Board);
  AddFact ("Board");
  AsciiSPrint (mFactValue[mFactCount], sizeof (mFactValue[0]), "%a (EDK2)", mChrome.Version);
  AddFact ("Firmware");

  //
  // Memory: every page the memory map describes as RAM, rounded to the nearest GB.
  //
  MapSize = 0;
  Map     = NULL;
  Pages   = 0;
  if (gBS->GetMemoryMap (&MapSize, NULL, &Key, &DescSize, &DescVer) == EFI_BUFFER_TOO_SMALL) {
    MapSize += 8 * DescSize;
    Map      = AllocatePool (MapSize);
    if ((Map != NULL) && !EFI_ERROR (gBS->GetMemoryMap (&MapSize, Map, &Key, &DescSize, &DescVer))) {
      for (D = Map; (UINT8 *)D < (UINT8 *)Map + MapSize; D = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)D + DescSize)) {
        if ((D->Type != EfiMemoryMappedIO) && (D->Type != EfiMemoryMappedIOPortSpace) && (D->Type != EfiUnusableMemory)) {
          Pages += D->NumberOfPages;
        }
      }
    }

    if (Map != NULL) {
      FreePool (Map);
    }
  }

  if (Pages != 0) {
    AsciiSPrint (mFactValue[mFactCount], sizeof (mFactValue[0]), "%lu GB", DivU64x32 (MultU64x32 (Pages, 4096) + SIZE_512MB, SIZE_1GB));
    AddFact ("Memory");
  }

  Drives = 0;
  Bytes  = 0;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles))) {
    for (I = 0; I < Count; I++) {
      if (!EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiBlockIoProtocolGuid, (VOID **)&Bio)) &&
          !Bio->Media->LogicalPartition && Bio->Media->MediaPresent)
      {
        Drives++;
        Bytes += MultU64x32 (Bio->Media->LastBlock + 1, Bio->Media->BlockSize);
      }
    }

    FreePool (Handles);
  }

  AsciiSPrint (mFactValue[mFactCount], sizeof (mFactValue[0]), "%u found, %lu GB in all", (UINT32)Drives, DivU64x32 (Bytes, 1000000000));
  AddFact ("Drives");

  Count = 0;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleNetworkProtocolGuid, NULL, &Count, &Handles))) {
    FreePool (Handles);
  }

  AsciiSPrint (mFactValue[mFactCount], sizeof (mFactValue[0]), (Count == 0) ? "none found" : "%u adapter%a", (UINT32)Count, (Count == 1) ? "" : "s");
  AddFact ("Network");
  AsciiSPrint (mFactValue[mFactCount], sizeof (mFactValue[0]), "%d x %d", mS->W, mS->H);
  AddFact ("Display");
}

STATIC
VOID
SerialMenu (
  IN CONST CHAR16        *Title,
  IN CONST BYAI_UI_ITEM  *Items,
  IN UINTN               Count
  )
{
  CHAR16  Line[200];
  UINTN   I;

  UnicodeSPrint (Line, sizeof (Line), L"\n  %s  -  %a  -  firmware %a\n\n", Title, mChrome.Board, mChrome.Version);
  ByaiGfxSerialWrite (Line);
  for (I = 0; I < Count; I++) {
    UnicodeSPrint (Line, sizeof (Line), L"    %u. %a\n", (UINT32)(I + 1), Items[I].Title);
    ByaiGfxSerialWrite (Line);
  }

  ByaiGfxSerialWrite (L"\n  Type a number (arrows and Enter also work, Esc to leave): ");
}

STATIC
VOID
ReadKey (
  OUT EFI_INPUT_KEY  *Key
  )
{
  UINTN  Which;

  for ( ; ; ) {
    gBS->WaitForEvent (1, &gST->ConIn->WaitForKey, &Which);
    if (!EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, Key))) {
      return;
    }
  }
}

/**
  TRUE if Path names a file inside a firmware volume (the Shell, the settings pages, the installer...).
**/
STATIC
BOOLEAN
InFirmware (
  IN EFI_DEVICE_PATH_PROTOCOL  *Path
  )
{
  for ( ; !IsDevicePathEnd (Path); Path = NextDevicePathNode (Path)) {
    if ((DevicePathType (Path) == MEDIA_DEVICE_PATH) &&
        ((DevicePathSubType (Path) == MEDIA_PIWG_FW_FILE_DP) || (DevicePathSubType (Path) == MEDIA_PIWG_FW_VOL_DP)))
    {
      return TRUE;
    }
  }

  return FALSE;
}

/**
  "Start from a drive": the boot options that are not programs inside the firmware, as a picker. Starts the chosen
  one; comes back here only if it returns or fails.
**/
STATIC
VOID
StartFromDrive (
  VOID
  )
{
  STATIC CONST BYAI_UI_HINT     Hint[] = { { "Up/Down", "Select" }, { "Enter", "Start" }, { "Esc", "Back" } };
  STATIC CHAR8                  Title[DRIVE_MAX][96];
  STATIC CHAR8                  Detail[DRIVE_MAX][112];
  STATIC BYAI_UI_ITEM           Item[DRIVE_MAX];
  EFI_BOOT_MANAGER_LOAD_OPTION  *Options;
  UINTN                         OptionCount;
  UINTN                         Map[DRIVE_MAX];
  UINTN                         Count;
  UINTN                         I;
  UINTN                         J;
  UINTN                         Sel;
  CHAR16                        *Text;
  EFI_INPUT_KEY                 Key;

  Options = EfiBootManagerGetLoadOptions (&OptionCount, LoadOptionTypeBoot);
  Count   = 0;
  ZeroMem (Item, sizeof (Item));
  for (I = 0; (I < OptionCount) && (Count < DRIVE_MAX); I++) {
    if (InFirmware (Options[I].FilePath)) {
      continue;                                    // a program inside the firmware, not a drive
    }

    for (J = 0; (Options[I].Description[J] != L'\0') && (J + 1 < sizeof (Title[0])); J++) {
      Title[Count][J] = ((Options[I].Description[J] >= 0x20) && (Options[I].Description[J] < 0x7F)) ? (CHAR8)Options[I].Description[J] : '?';
    }

    Title[Count][J] = '\0';
    Text            = ConvertDevicePathToText (Options[I].FilePath, TRUE, TRUE);
    for (J = 0; (Text != NULL) && (Text[J] != L'\0') && (J + 1 < sizeof (Detail[0])); J++) {
      Detail[Count][J] = ((Text[J] >= 0x20) && (Text[J] < 0x7F)) ? (CHAR8)Text[J] : '?';
    }

    Detail[Count][J] = '\0';
    if (Text != NULL) {
      FreePool (Text);
    }

    Item[Count].Title  = Title[Count];
    Item[Count].Detail = Detail[Count];
    Item[Count].Info   = "Start the operating system on this drive now. The start order is not changed.";
    Map[Count]         = I;
    Count++;
  }

  if (Count == 0) {
    ZeroMem (&Item[0], sizeof (Item[0]));
    Item[0].Title    = "No drive with an operating system was found";
    Item[0].Detail   = "Install one first, or plug the drive in and come back";
    Item[0].Disabled = TRUE;
  }

  SerialMenu (L"Start from a drive", Item, (Count == 0) ? 1 : Count);
  Sel = 0;
  for ( ; ; ) {
    UiDrawPicker (mS, &mChrome, BYAI_UI_STEP_NONE, "Start from a drive", "Drives the firmware can start an operating system from", Item, (Count == 0) ? 1 : Count, Sel, NULL, NULL, Hint, ARRAY_SIZE (Hint));
    ByaiGfxPresent ();
    Shot ("drives");
    ReadKey (&Key);
    if (Key.ScanCode == SCAN_ESC) {
      break;
    }

    if ((Key.ScanCode == SCAN_DOWN) && (Count > 0)) {
      Sel = (Sel + 1) % Count;
    } else if ((Key.ScanCode == SCAN_UP) && (Count > 0)) {
      Sel = (Sel + Count - 1) % Count;
    } else if ((Key.UnicodeChar >= L'1') && (Key.UnicodeChar < (CHAR16)(L'1' + Count))) {
      Sel             = (UINTN)(Key.UnicodeChar - L'1');
      Key.UnicodeChar = CHAR_CARRIAGE_RETURN;
    }

    if ((Key.UnicodeChar == CHAR_CARRIAGE_RETURN) && (Count > 0)) {
      ByaiGfxSerialWrite (L"\n");
      ByaiGfxOutro ();                             // fade through white, then hand the display over
      Flag (BYAI_FX_DONE_NAME, TRUE);              // so the boot manager does not play its own transition as well
      EfiBootManagerBoot (&Options[Map[Sel]]);
      Flag (BYAI_FX_DONE_NAME, FALSE);
      ByaiGfxOpen (&mS, &mChrome);                 // it came back: the option failed or returned
    }
  }

  ByaiGfxSerialWrite (L"\n");
  EfiBootManagerFreeLoadOptions (Options, OptionCount);
}

EFI_STATUS
EFIAPI
ByaiMenuMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_SHELL_PARAMETERS_PROTOCOL  *Params;
  EFI_INPUT_KEY                  Key;
  UINTN                          Sel;
  UINTN                          I;
  BOOLEAN                        Go;
  BOOLEAN                        Intro;

  mImage = ImageHandle;
  if (!EFI_ERROR (gBS->HandleProtocol (ImageHandle, &gEfiShellParametersProtocolGuid, (VOID **)&Params))) {
    mFromShell = TRUE;
    for (I = 1; I < Params->Argc; I++) {
      mShots |= (BOOLEAN)(StrCmp (Params->Argv[I], L"--shots") == 0);
      if ((StrCmp (Params->Argv[I], L"--installer") == 0) && (I + 1 < Params->Argc)) {
        mInstallerFile = Params->Argv[I + 1];
      }
    }
  }

  if (EFI_ERROR (ByaiGfxOpen (&mS, &mChrome))) {
    return EFI_UNSUPPORTED;                        // no usable display: the caller falls back to the text pages
  }

  gBS->SetWatchdogTimer (0, 0, 0, NULL);
  mCount = 0;
  if (FvHas (&mInstallOsFile) || (mInstallerFile != NULL)) {
    AddItem (
      ActInstall,
      "Install an OS",
      "Download an operating system and write it to a drive",
      "key I",
      "Pick an operating system and a drive. The firmware downloads it, checks every block against a signed list, and writes it. No other computer is needed."
      );
  }

  AddItem (ActDrive, "Start from a drive", "Choose the drive to start from this time", NULL, "Start an operating system from one of the drives, without changing the start order.");
  AddItem (ActContinue, "Continue starting", "Carry on with the normal start order", NULL, "Leave this menu and start the first operating system in the start order.");
  if (FvHas (&mSetupFile)) {
    AddItem (ActSetup, "Settings", "Start order, devices, boot maintenance", NULL, "The classic setup pages: change the start order, look at devices, add or remove start entries.");
  }

  if (FvHas (&mShellFile)) {
    AddItem (ActShell, "UEFI Shell", "Command line inside the firmware", NULL, "A command line for diagnostics and scripts. Type exit to come back.");
  }

  AddItem (ActRestart, "Restart", NULL, NULL, "Restart the board.");
  AddItem (ActPowerOff, "Power off", NULL, NULL, "Switch the board off.");

  //
  // The way in: light blooms out of the chip in the boot artwork until the screen is white, and the menu fades
  // in out of the white. Once, when the menu first opens.
  //
  //
  // Opened with Esc during the boot countdown, the artwork has been on screen all along: bloom at once. Started
  // from the Shell there was no artwork before, so it is held for five seconds first (any key skips).
  //
  Intro = ByaiGfxIntroOut (mFromShell ? 5000 : 0);
  Sel   = 0;
  for ( ; ; ) {
    BuildFacts ();
    SerialMenu (L"A733 EDK2", mItem, mCount);
    Go = FALSE;
    while (!Go) {
      UiDrawMenu (mS, &mChrome, mItem, mCount, Sel, mFact, mFactCount, mHint, ARRAY_SIZE (mHint));
      if (Intro) {
        Intro = FALSE;
        ByaiGfxIntroIn ();
      }

      ByaiGfxPresent ();
      Shot ("menu");
      ReadKey (&Key);
      if (Key.ScanCode == SCAN_ESC) {
        ByaiGfxSerialWrite (L"\n");
        ByaiGfxOutro ();
        Flag (BYAI_FX_DONE_NAME, TRUE);
        return EFI_SUCCESS;
      }

      if (Key.ScanCode == SCAN_DOWN) {
        Sel = (Sel + 1) % mCount;
      } else if (Key.ScanCode == SCAN_UP) {
        Sel = (Sel + mCount - 1) % mCount;
      } else if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN) {
        Go = TRUE;
      } else if ((Key.UnicodeChar >= L'1') && (Key.UnicodeChar < (CHAR16)(L'1' + mCount))) {
        Sel = (UINTN)(Key.UnicodeChar - L'1');
        Go  = TRUE;
      } else if (((Key.UnicodeChar == L'i') || (Key.UnicodeChar == L'I')) && (mAction[0] == ActInstall)) {
        Sel = 0;
        Go  = TRUE;
      }
    }

    ByaiGfxSerialWrite (L"\n");
    switch (mAction[Sel]) {
      case ActInstall:
        if (mInstallerFile != NULL) {
          RunInstallerFile ();
        } else {
          RunFvFile (&mInstallOsFile, TRUE);
        }

        break;
      case ActDrive:
        StartFromDrive ();
        break;
      case ActContinue:
        ByaiGfxOutro ();
        Flag (BYAI_FX_DONE_NAME, TRUE);
        return EFI_SUCCESS;
      case ActSetup:
        //
        // The settings program cannot run twice at once: if this menu was itself opened from inside it (through
        // its Boot Manager page or the Shell), do nothing rather than freeze the board.
        //
        if (!FlagIsSet (BYAI_SETUP_OPEN_NAME)) {
          Flag (BYAI_SETUP_OPEN_NAME, TRUE);
          RunFvFile (&mSetupFile, FALSE);
          Flag (BYAI_SETUP_OPEN_NAME, FALSE);
        }

        break;
      case ActShell:
        RunFvFile (&mShellFile, FALSE);
        break;
      case ActRestart:
        gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
        break;
      case ActPowerOff:
        gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0, NULL);
        break;
    }

    if (EFI_ERROR (ByaiGfxOpen (&mS, &mChrome))) {
      return EFI_SUCCESS;
    }
  }
}
