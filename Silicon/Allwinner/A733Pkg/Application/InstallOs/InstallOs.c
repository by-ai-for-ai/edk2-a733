/** @file
  InstallOs - "Install an OS" from the firmware.

  Flow: disarm the boot watchdog -> network up (NIC, link, DHCP) -> GET manifest.json and
  manifest.json.sig -> verify the RSA-PSS signature over the exact bytes BEFORE any parsing ->
  parse (strict, bounded) -> list the OSes for this board -> the user picks an OS and a drive and
  types ERASE -> every image block is fetched, verified, decoded, verified and written; the drive is
  read back and checked; the partition table is written last (InstallOsImage.c, InstallOsTarget.c).
  Every step is one "BYAI-LOG {json}" line on the serial port; the log is also saved to the new ESP.

  Usage: from the boot menu (URL = PcdInstallOsManifestUrl), or from the Shell:
         InstallOs.efi [manifest-url]                       (the .sig is fetched from <url>.sig)
         InstallOs.efi <manifest-url> --install <os-id>     (preselects the OS; still asks for the drive and ERASE)
         InstallOs.efi <manifest-url> --dry-run <os-id>     (fetch, verify and decode only; writes nothing)
         InstallOs.efi [manifest-url] [...] --override      (also offer the drive holding this board's boot0/firmware)

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Protocol/LoadedImage.h>
#include "InstallOs.h"
#include <Protocol/ShellParameters.h>
#include <Protocol/Rng.h>
#include <Library/UefiRuntimeServicesTableLib.h>

#define MAX_TOKENS  32768        // ~21 tokens per image block; two 300-block images fit
#define MAX_ENTRIES 32

STATIC
VOID
PrintSize (
  IN UINT64  Bytes
  )
{
  Print (L"%lu.%lu GB", DivU64x32 (Bytes, 1000000000), DivU64x32 (Bytes % 1000000000, 100000000));
}

STATIC
VOID
ToAscii (
  OUT CHAR8         *Dst,
  IN  UINTN         DstSize,
  IN  CONST CHAR16  *Src
  )
{
  UINTN  I;

  for (I = 0; (I + 1 < DstSize) && (Src != NULL) && (Src[I] != L'\0'); I++) {
    Dst[I] = ((Src[I] >= 0x20) && (Src[I] < 0x7F)) ? (CHAR8)Src[I] : '?';
  }

  Dst[I] = '\0';
}

STATIC
VOID
EntryStrings (
  IN  CONST CHAR8            *Js,
  IN  CONST BYAI_JSON_TOKEN  *Tok,
  IN  INTN                   Count,
  IN  INTN                   E,
  OUT CHAR8                  *Id,
  IN  UINTN                  IdSize,
  OUT CHAR8                  *Name,
  IN  UINTN                  NameSize
  )
{
  INTN  T;

  Id[0]   = '\0';
  Name[0] = '\0';
  T       = ByaiJsonObjectGet (Js, Tok, Count, E, "id");
  if (T >= 0) {
    ByaiJsonCopyString (Js, Tok, T, Id, IdSize);
  }

  T = ByaiJsonObjectGet (Js, Tok, Count, E, "name");
  if (T >= 0) {
    ByaiJsonCopyString (Js, Tok, T, Name, NameSize);
  }
}

STATIC
VOID
Fail (
  IN CONST CHAR16  *Message,
  IN BOOLEAN       FromShell
  )
{
  UiColor (UiBad);
  Print (L"\n  %s\n", Message);
  UiColor (UiNormal);
  UiResult (FALSE, Message, L"Nothing was written to any drive.", NULL, NULL, FromShell ? NULL : "Back to the boot menu");
  if (!FromShell) {
    Print (L"\n  Press any key to return to the boot menu.\n");
    UiWaitKey (300);
  }
}

STATIC
VOID
SizeText (
  OUT CHAR8   *Dst,
  IN  UINTN   DstSize,
  IN  UINT64  Bytes
  )
{
  if (Bytes >= 1000000000ULL) {
    AsciiSPrint (Dst, DstSize, "%lu.%lu GB", DivU64x32 (Bytes, 1000000000), DivU64x32 (Bytes % 1000000000, 100000000));
  } else {
    AsciiSPrint (Dst, DstSize, "%lu MB", DivU64x32 (Bytes, 1000000));
  }
}

//
// The rows of the two pickers (graphical mode shows them with a details pane; text mode prints the list).
//
typedef struct {
  CHAR8           Title[128];
  CHAR8           Detail[112];
  CHAR8           Tag[20];
  CHAR8           Info[420];
  CHAR8           Value[5][160];
  BYAI_UI_FACT    Fact[5];
} PICK_ROW;

STATIC PICK_ROW      mRow[MAX_ENTRIES];            // the OS list
STATIC BYAI_UI_ITEM  mItem[MAX_ENTRIES];
STATIC PICK_ROW      mDriveRow[TARGET_MAX];        // the drive list (its own table: the OS list is shown again on "back")
STATIC BYAI_UI_ITEM  mDriveItem[TARGET_MAX];
STATIC CHAR8         mNotice[400];

//
// The catalogue: one tab per operating system family. Entries from the signed list are grouped by their "family"
// string (or, without one, the first word of their name). Families we mean to offer but have no image for yet
// get a tab with one placeholder row, so the screen already has its final shape.
//
#define TAB_MAX  8

STATIC CHAR8         mTabName[TAB_MAX][32];
STATIC BYAI_UI_ITEM  mTabItem[TAB_MAX][MAX_ENTRIES];
STATIC UI_TAB        mTab[TAB_MAX];
STATIC UINTN         mTabCount;

//
// Placeholder rows: { family (the tab), title }. A placeholder is dropped as soon as the signed list has an entry
// in that family, so the tab then shows only what can really be installed.
//
STATIC CONST CHAR8 *CONST  mComing[][2] = {
  { "Ubuntu",  "Ubuntu"         },
  { "Debian",  "Debian"         },
  { "OpenWrt", "OpenWrt"        },
  { "Android", "Android"        },
  { "Gaming",  "Batocera Linux" },
  { "Gaming",  "RetroPie"       },
  { "Gaming",  "Lakka"          }
};

STATIC
UINTN
TabFor (
  IN CONST CHAR8  *Family
  )
{
  UINTN  I;

  for (I = 0; I < mTabCount; I++) {
    if (AsciiStriCmp (mTabName[I], Family) == 0) {
      return I;
    }
  }

  if (mTabCount == TAB_MAX) {
    return TAB_MAX - 1;                            // more families than tabs: they share the last one
  }

  AsciiStrCpyS (mTabName[mTabCount], sizeof (mTabName[0]), Family);
  mTab[mTabCount].Name  = mTabName[mTabCount];
  mTab[mTabCount].Items = mTabItem[mTabCount];
  mTab[mTabCount].Count = 0;
  return mTabCount++;
}

STATIC
VOID
BuildCatalog (
  IN CONST CHAR8            *Js,
  IN CONST BYAI_JSON_TOKEN  *Tok,
  IN INTN                   Count,
  IN CONST INTN             *Entries,
  IN UINTN                  Listed
  )
{
  CHAR8  Family[32];
  UINTN  I;
  UINTN  J;
  UINTN  T;
  INTN   F;

  mTabCount = 0;
  for (I = 0; I < Listed; I++) {
    F = ByaiJsonObjectGet (Js, Tok, Count, Entries[I], "family");
    if ((F < 0) || !ByaiJsonCopyString (Js, Tok, F, Family, sizeof (Family)) || (Family[0] == '\0')) {
      for (J = 0; (mRow[I].Title[J] != '\0') && (mRow[I].Title[J] != ' ') && (J + 1 < sizeof (Family)); J++) {
        Family[J] = mRow[I].Title[J];
      }

      Family[J] = '\0';
    }

    for (J = 0; Family[J] != '\0'; J++) {
      if ((Family[J] < 0x20) || (Family[J] > 0x7E)) {
        Family[J] = '?';
      }
    }

    T               = TabFor (Family);
    mItem[I].Number = I + 1;
    if (mTab[T].Count < MAX_ENTRIES) {
      mTabItem[T][mTab[T].Count++] = mItem[I];
    }
  }

  {
    BOOLEAN  Real[TAB_MAX];

    //
    // Tabs that already hold entries from the list get no placeholders.
    //
    for (T = 0; T < TAB_MAX; T++) {
      Real[T] = (BOOLEAN)((T < mTabCount) && (mTab[T].Count > 0));
    }

    for (I = 0; I < ARRAY_SIZE (mComing); I++) {
      T = TabFor (mComing[I][0]);
      if (Real[T] || (mTab[T].Count >= MAX_ENTRIES)) {
        continue;
      }

      J = mTab[T].Count++;
      ZeroMem (&mTabItem[T][J], sizeof (mTabItem[T][J]));
      mTabItem[T][J].Title    = mComing[I][1];
      mTabItem[T][J].Detail   = "Coming soon";
      mTabItem[T][J].Info     = "Not available for this board yet. It will appear here when an image is ready and has been added to the signed list.";
      mTabItem[T][J].Disabled = TRUE;
    }
  }
}

STATIC
VOID
RowFact (
  IN OUT BYAI_UI_ITEM  *It,
  IN OUT PICK_ROW      *R,
  IN CONST CHAR8       *Label
  )
{
  R->Fact[It->FactCount].Label = Label;
  R->Fact[It->FactCount].Value = R->Value[It->FactCount];
  It->FactCount++;
}

/**
  The picker row of OS entry E: name, a one-line summary and a longer description from the signed list (optional
  "summary" and "description" strings; printable ASCII only), and the sizes.
**/
STATIC
VOID
OsRow (
  IN  CONST CHAR8            *Js,
  IN  CONST BYAI_JSON_TOKEN  *Tok,
  IN  INTN                   Count,
  IN  INTN                   E,
  IN  UINTN                  Index
  )
{
  PICK_ROW      *R;
  BYAI_UI_ITEM  *It;
  CHAR8         Id[96];
  INTN          T;
  UINT64        V;
  UINTN         J;

  R  = &mRow[Index];
  It = &mItem[Index];
  ZeroMem (R, sizeof (*R));
  ZeroMem (It, sizeof (*It));
  EntryStrings (Js, Tok, Count, E, Id, sizeof (Id), R->Title, sizeof (R->Title));
  It->Title = R->Title;
  It->Facts = R->Fact;
  T         = ByaiJsonObjectGet (Js, Tok, Count, E, "summary");
  if ((T < 0) || !ByaiJsonCopyString (Js, Tok, T, R->Detail, sizeof (R->Detail))) {
    AsciiStrCpyS (R->Detail, sizeof (R->Detail), Id);
  }

  T = ByaiJsonObjectGet (Js, Tok, Count, E, "description");
  if ((T < 0) || !ByaiJsonCopyString (Js, Tok, T, R->Info, sizeof (R->Info))) {
    AsciiStrCpyS (R->Info, sizeof (R->Info), "Downloaded from the mirror, checked block by block against the signed list, then written to the drive you choose.");
  }

  for (J = 0; R->Detail[J] != '\0'; J++) {
    if ((R->Detail[J] < 0x20) || (R->Detail[J] > 0x7E)) {
      R->Detail[J] = '?';
    }
  }

  for (J = 0; R->Info[J] != '\0'; J++) {
    if ((R->Info[J] != '\n') && ((R->Info[J] < 0x20) || (R->Info[J] > 0x7E))) {
      R->Info[J] = '?';
    }
  }

  It->Detail = R->Detail;
  It->Info   = R->Info;
  T          = ByaiJsonObjectGet (Js, Tok, Count, E, "xz_size");
  if ((T >= 0) && ByaiJsonToU64 (Js, Tok, T, &V)) {
    SizeText (R->Value[It->FactCount], sizeof (R->Value[0]), V);
    AsciiStrCpyS (R->Tag, sizeof (R->Tag), R->Value[It->FactCount]);
    It->Tag = R->Tag;
    RowFact (It, R, "Download");
  }

  T = ByaiJsonObjectGet (Js, Tok, Count, E, "raw_size");
  if ((T >= 0) && ByaiJsonToU64 (Js, Tok, T, &V)) {
    SizeText (R->Value[It->FactCount], sizeof (R->Value[0]), V);
    RowFact (It, R, "On the drive");
  }

  AsciiStrCpyS (R->Value[It->FactCount], sizeof (R->Value[0]), Id);
  RowFact (It, R, "Listed as");
}

STATIC
VOID
DriveRow (
  IN CONST INSTALL_TARGET  *T,
  IN UINTN                 Index
  )
{
  PICK_ROW      *R;
  BYAI_UI_ITEM  *It;

  R  = &mDriveRow[Index];
  It = &mDriveItem[Index];
  ZeroMem (R, sizeof (*R));
  ZeroMem (It, sizeof (*It));
  ToAscii (R->Title, sizeof (R->Title), T->Name);
  SizeText (R->Tag, sizeof (R->Tag), T->Bytes);
  if (!T->Usable) {
    AsciiSPrint (R->Detail, sizeof (R->Detail), "%s", T->Why);
  } else if (T->HasFirmware) {
    AsciiStrCpyS (R->Detail, sizeof (R->Detail), "holds the board firmware (kept)");
  } else {
    AsciiSPrint (R->Detail, sizeof (R->Detail), "%s", TargetKindName (T->Kind));
  }

  It->Title    = R->Title;
  It->Tag      = R->Tag;
  It->Detail   = R->Detail;
  It->Facts    = R->Fact;
  It->Disabled = (BOOLEAN)!T->Usable;
  if (T->Usable) {
    AsciiStrCpyS (R->Info, sizeof (R->Info), "Everything on this drive will be erased. You confirm on the next screen.");
  } else {
    AsciiSPrint (R->Info, sizeof (R->Info), "This drive cannot be used: %s.", T->Why);
  }

  It->Info = R->Info;
  AsciiStrCpyS (R->Value[It->FactCount], sizeof (R->Value[0]), R->Tag);
  RowFact (It, R, "Size");
  AsciiSPrint (R->Value[It->FactCount], sizeof (R->Value[0]), "%s", TargetKindName (T->Kind));
  RowFact (It, R, "Connection");
  if (T->HasPartTable) {
    AsciiSPrint (R->Value[It->FactCount], sizeof (R->Value[0]), "%a, disk ID %08x", T->HasPartitions ? "partitions" : "empty partition table", T->DiskSig);
  } else {
    AsciiStrCpyS (R->Value[It->FactCount], sizeof (R->Value[0]), "no partition table");
  }

  RowFact (It, R, "Now on it");
  ToAscii (R->Value[It->FactCount], sizeof (R->Value[0]), (T->PathText != NULL) ? T->PathText : L"");
  RowFact (It, R, "Path");
}

/**
  TRUE if the "boards" array of OS entry E lists Board (or Board is empty).
**/
STATIC
BOOLEAN
ForThisBoard (
  IN CONST CHAR8            *Js,
  IN CONST BYAI_JSON_TOKEN  *Tok,
  IN INTN                   Count,
  IN INTN                   E,
  IN CONST CHAR8            *Board
  )
{
  INTN  Boards;
  INTN  I;

  if (Board[0] == '\0') {
    return TRUE;
  }

  Boards = ByaiJsonObjectGet (Js, Tok, Count, E, "boards");
  if ((Boards < 0) || (Tok[Boards].Type != ByaiJsonArray)) {
    return FALSE;
  }

  for (I = 0; I < Tok[Boards].Size; I++) {
    if (ByaiJsonStrEq (Js, Tok, ByaiJsonArrayGet (Tok, Count, Boards, I), Board)) {
      return TRUE;
    }
  }

  return FALSE;
}

/**
  Show the signed list's notices meant for this board ("notices": [{"boards": [...] optional, "text": "..."}]).
  The list is RSA-signed, so this text comes from the publisher; it is still shown as plain text only (printable
  ASCII, line breaks kept, at most 600 characters per notice and 4 notices) and never acted on.
**/
STATIC
UINTN
ShowNotices (
  IN CONST CHAR8            *Js,
  IN CONST BYAI_JSON_TOKEN  *Tok,
  IN INTN                   Count,
  IN INTN                   Root,
  IN CONST CHAR8            *Board
  )
{
  INTN   Arr;
  INTN   E;
  INTN   T;
  INTN   I;
  UINTN  Shown;
  UINTN  J;
  CHAR8  Text[601];

  Arr = ByaiJsonObjectGet (Js, Tok, Count, Root, "notices");
  if ((Arr < 0) || (Tok[Arr].Type != ByaiJsonArray)) {
    return 0;
  }

  Shown = 0;
  for (I = 0; (I < Tok[Arr].Size) && (Shown < 4); I++) {
    E = ByaiJsonArrayGet (Tok, Count, Arr, I);
    if ((E < 0) || (Tok[E].Type != ByaiJsonObject)) {
      continue;
    }

    if ((ByaiJsonObjectGet (Js, Tok, Count, E, "boards") >= 0) && !ForThisBoard (Js, Tok, Count, E, Board)) {
      continue;
    }

    T = ByaiJsonObjectGet (Js, Tok, Count, E, "text");
    if ((T < 0) || !ByaiJsonCopyString (Js, Tok, T, Text, sizeof (Text))) {
      continue;
    }

    for (J = 0; Text[J] != '\0'; J++) {
      if ((Text[J] != '\n') && ((Text[J] < 0x20) || (Text[J] > 0x7E))) {
        Text[J] = '?';
      }
    }

    if (Shown == 0) {
      Print (L"\n");
      mNotice[0] = '\0';
    }

    if (AsciiStrLen (mNotice) + AsciiStrLen (Text) + 2 < sizeof (mNotice)) {
      if (mNotice[0] != '\0') {
        AsciiStrCatS (mNotice, sizeof (mNotice), "\n");
      }

      AsciiStrCatS (mNotice, sizeof (mNotice), Text);
    }

    {
      //
      // One Print for the whole notice (line breaks indented), not one per character.
      //
      CHAR16  Wide[sizeof (Text) + 64];
      UINTN   K;

      K = 0;
      for (J = 0; (Text[J] != '\0') && (K + 6 < ARRAY_SIZE (Wide)); J++) {
        Wide[K++] = (CHAR16)Text[J];
        if (Text[J] == '\n') {
          Wide[K++] = L' ';
          Wide[K++] = L' ';
          Wide[K++] = L' ';
          Wide[K++] = L' ';
        }
      }

      Wide[K] = L'\0';
      Print (L"  * %s", Wide);
    }

    Print (L"\n");
    Shown++;
  }

  return Shown;
}

/**
  A disk ID for a new install: random, not 0, not one of the image's marker IDs (0xa733xxxx), and not the ID of any
  disk the board can see now. Uses the RNG protocol when there is one, else the performance counter (which still
  differs every time). 0 if no such value turned up (the image's ID is kept; its first boot replaces it).
**/
STATIC
UINT32
NewDiskSig (
  IN CONST INSTALL_TARGET  *All,
  IN UINTN                 AllCount
  )
{
  EFI_RNG_PROTOCOL  *Rng;
  UINT32            Sig;
  UINT64            Pc;
  UINTN             Try;
  UINTN             I;
  BOOLEAN           Used;

  if (EFI_ERROR (gBS->LocateProtocol (&gEfiRngProtocolGuid, NULL, (VOID **)&Rng))) {
    Rng = NULL;
  }

  for (Try = 0; Try < 64; Try++) {
    if ((Rng == NULL) || EFI_ERROR (Rng->GetRNG (Rng, NULL, sizeof (Sig), (UINT8 *)&Sig))) {
      Pc  = GetPerformanceCounter ();
      Sig = (UINT32)Pc ^ (UINT32)RShiftU64 (Pc, 32) ^ (UINT32)((Try + 1) * 0x9E3779B9u);
    }

    if ((Sig == 0) || ((Sig >> 16) == 0xA733)) {
      continue;
    }

    Used = FALSE;
    for (I = 0; I < AllCount; I++) {
      Used |= (All[I].DiskSig == Sig);
    }

    if (!Used) {
      return Sig;
    }
  }

  return 0;
}

//
// The Network screen (graphical mode).
//
#define NET_ROW_CABLE     101
#define NET_ROW_ADDR_ETH  102
#define NET_ROW_ADDR_WIFI 103
#define NET_ROW_SCAN      104

STATIC NET_ADDRESSING  mAddressing;
STATIC CHAR8           mAddrText[5][20] = { "", "", "255.255.255.0", "", "" };

STATIC
BOOLEAN
ParseIp4 (
  IN  CONST CHAR8  *Text,
  OUT UINT8        *Out
  )
{
  UINTN  Part;
  UINTN  V;
  UINTN  Digits;

  for (Part = 0; Part < 4; Part++) {
    V      = 0;
    Digits = 0;
    while ((*Text >= '0') && (*Text <= '9')) {
      V = V * 10 + (UINTN)(*Text - '0');
      Text++;
      if ((++Digits > 3) || (V > 255)) {
        return FALSE;
      }
    }

    if ((Digits == 0) || (*Text != ((Part < 3) ? '.' : '\0'))) {
      return FALSE;
    }

    Out[Part] = (UINT8)V;
    Text++;
  }

  return TRUE;
}

/**
  The address settings form: automatic (DHCP) or four typed values. Kept until the board restarts.
**/
STATIC
VOID
EditAddressing (
  VOID
  )
{
  STATIC CONST CHAR8 *CONST  Labels[] = { "Addressing", "Address", "Netmask", "Router", "Name server" };
  STATIC CONST CHAR8 *CONST  Choice[] = { "Automatic (DHCP)", "Manual" };
  STATIC CONST UI_FIELD_HELP  Help[] = {
    { "Automatic asks the router for an address (DHCP). That is right for almost every network. Choose Manual only when "
      "the network has no DHCP, or you were given fixed values to use. The choice applies to the cable and to Wi-Fi, "
      "until the board restarts.",
      { { "Automatic", "nothing to type" }, { "Manual", "fill in the four fields below" } }, 2 },
    { "The address this board will use. It must be in the same range as the router, and no other device may be using it.",
      { { "Example", "192.168.0.50" }, { "Written as", "four numbers from 0 to 255, with dots" } }, 2 },
    { "Says which part of the address names the network. Home and small office networks almost always use 255.255.255.0.",
      { { "Usual", "255.255.255.0" }, { "Larger networks", "255.255.0.0" } }, 2 },
    { "The router's own address, also called the gateway. Everything bound for the internet goes through it.",
      { { "Examples", "192.168.0.1 or 192.168.1.1" }, { "Where to find it", "often printed on the router" } }, 2 },
    { "Turns names such as images.by-ai-for-ai.com into addresses (DNS). The router's address usually works.",
      { { "Usual", "the same as Router" }, { "Public servers", "1.1.1.1 or 8.8.8.8" } }, 2 }
  };
  CONST CHAR8                *Sub;
  BOOLEAN                    Manual;
  NET_ADDRESSING             New;

  Manual = mAddressing.Manual;
  Sub    = "Automatic: the router gives the address. Manual: for networks without DHCP.";
  for ( ; ; ) {
    if (!UiEditFields (
           "Address settings",
           Sub,
           Labels,
           mAddrText,
           ARRAY_SIZE (Labels),
           Choice,
           &Manual,
           Help
           ))
    {
      return;                                      // Esc: nothing changes
    }

    ZeroMem (&New, sizeof (New));
    New.Manual = Manual;
    if (Manual &&
        (!ParseIp4 (mAddrText[1], New.Address) || !ParseIp4 (mAddrText[2], New.Netmask) ||
         !ParseIp4 (mAddrText[3], New.Router) || !ParseIp4 (mAddrText[4], New.NameServer)))
    {
      Sub = "Not applied: each of the four values must look like 192.168.0.10.";
      continue;
    }

    CopyMem (&mAddressing, &New, sizeof (New));
    return;
  }
}

/**
  The Network screen. EFI_SUCCESS: the network is up on the link the user chose. EFI_ABORTED: Esc.
**/
STATIC
EFI_STATUS
NetworkStep (
  OUT EFI_HANDLE  *Nic
  )
{
  STATIC BYAI_UI_ITEM  Eth[2];
  STATIC BYAI_UI_ITEM  Wf[32];
  STATIC CHAR8         AddrLine[48];
  UI_TAB               Tabs[2];
  CONST BYAI_UI_ITEM   *Nets;
  CHAR8                Sub[140];
  CHAR8                Why[120];
  EFI_STATUS           Status;
  UI_PICK              Picked;
  UINTN                Number;
  UINTN                Tab;
  UINTN                Count;
  UINTN                I;
  UINTN                N;
  BOOLEAN              Wired;
  BOOLEAN              HaveWifi;
  BOOLEAN              Scanned;
  BOOLEAN              First;

  UiStep (BYAI_UI_STEP_NETWORK);
  Wired    = NetWiredLinkUp (3000);
  HaveWifi = WifiAvailable ();
  Scanned  = FALSE;
  Count    = 0;
  Nets     = NULL;
  Tab      = (!Wired && HaveWifi) ? 1 : 0;
  First    = TRUE;
  AsciiStrCpyS (Sub, sizeof (Sub), Wired ? "A network cable is connected." : "No network cable is connected.");
  if (Wired) {
    Print (L"  Network: a cable is connected. Using it in 5 s (press a key for other choices).\n");
  } else if (HaveWifi) {
    Count   = WifiScanList (&Nets, &Status);       // no cable: go straight to the Wi-Fi list, as before
    Scanned = TRUE;
    Print (L"\n  Type the number of your network, R to look again, or Esc to leave: ");
  }

  for ( ; ; ) {
    if (mAddressing.Manual) {
      AsciiSPrint (AddrLine, sizeof (AddrLine), "Manual: %a", mAddrText[1]);
    } else {
      AsciiStrCpyS (AddrLine, sizeof (AddrLine), "Automatic (DHCP)");
    }

    ZeroMem (Eth, sizeof (Eth));
    Eth[0].Title    = "Use the network cable";
    Eth[0].Detail   = Wired ? "Cable connected" : "No cable connected (R looks again)";
    Eth[0].Info     = Wired ? "Download over the cable. The fastest and most dependable choice." : "Plug a network cable into the board, then press R.";
    Eth[0].Disabled = (BOOLEAN)!Wired;
    Eth[0].Number   = NET_ROW_CABLE;
    Eth[1].Title    = "Address settings";
    Eth[1].Detail   = AddrLine;
    Eth[1].Info     = "Leave on automatic unless this network has no DHCP. Manual lets you type the address, netmask, router and name server.";
    Eth[1].Number   = NET_ROW_ADDR_ETH;

    ZeroMem (Wf, sizeof (Wf));
    N = 0;
    if (!Scanned) {
      Wf[N].Title  = "Look for networks";
      Wf[N].Detail = "Scan 2.4 GHz and 5 GHz";
      Wf[N].Info   = "Starts the Wi-Fi chip and lists the networks in range.";
      Wf[N].Number = NET_ROW_SCAN;
      N++;
    } else if (Count == 0) {
      Wf[N].Title    = "No networks found";
      Wf[N].Detail   = "R looks again";
      Wf[N].Info     = "No Wi-Fi network was seen, or the Wi-Fi chip did not start (the log on the serial port says which).";
      Wf[N].Disabled = TRUE;
      N++;
    } else {
      for (I = 0; (I < Count) && (N + 1 < ARRAY_SIZE (Wf)); I++) {
        Wf[N++] = Nets[I];
      }
    }

    Wf[N].Title  = "Address settings";
    Wf[N].Detail = AddrLine;
    Wf[N].Info   = Eth[1].Info;
    Wf[N].Number = NET_ROW_ADDR_WIFI;
    N++;

    Tabs[0].Name  = "Ethernet";
    Tabs[0].Items = Eth;
    Tabs[0].Count = 2;
    Tabs[1].Name  = "Wi-Fi";
    Tabs[1].Items = Wf;
    Tabs[1].Count = N;
    Picked        = UiPickCatalog (
                      BYAI_UI_STEP_NETWORK,
                      "Choose a network",
                      Sub,
                      Tabs,
                      HaveWifi ? 2 : 1,
                      Count,
                      NULL,
                      TRUE,
                      &Tab,
                      (First && Wired) ? 5 : 0,
                      NET_ROW_CABLE,
                      &Number
                      );
    First = FALSE;
    if (Picked == UiPickEsc) {
      return EFI_ABORTED;
    }

    if ((Picked == UiPickRescan) || ((Picked == UiPickChosen) && (Number == NET_ROW_SCAN))) {
      if ((Tab == 1) || (Number == NET_ROW_SCAN)) {
        UiShowLog ();
        Count   = WifiScanList (&Nets, &Status);
        Scanned = TRUE;
        AsciiSPrint (Sub, sizeof (Sub), "%u network%a found.", (UINT32)Count, (Count == 1) ? "" : "s");
      } else {
        Wired = NetWiredLinkUp (1500);
        AsciiStrCpyS (Sub, sizeof (Sub), Wired ? "A network cable is connected." : "No network cable is connected.");
      }

      continue;
    }

    if (Picked != UiPickChosen) {
      AsciiStrCpyS (Sub, sizeof (Sub), "That is not a number on the list.");
      continue;
    }

    if ((Number == NET_ROW_ADDR_ETH) || (Number == NET_ROW_ADDR_WIFI)) {
      EditAddressing ();
      continue;
    }

    if (Number == NET_ROW_CABLE) {
      NetChoose (NET_USE_CABLE, &mAddressing);
    } else {
      Status = WifiJoinNumber (Number, Why, sizeof (Why));
      if (EFI_ERROR (Status)) {
        if (Why[0] != '\0') {
          AsciiStrCpyS (Sub, sizeof (Sub), Why);
        }

        continue;
      }

      NetChoose (NET_USE_WIFI, &mAddressing);
    }

    UiShowLog ();
    Print (L"  Connecting to the network...\n");
    Status = NetBringUp (Nic);
    if (!EFI_ERROR (Status)) {
      return EFI_SUCCESS;
    }

    AsciiSPrint (
      Sub,
      sizeof (Sub),
      mAddressing.Manual ? "The manual address could not be set (%r). Check the address settings." :
      "No address came from the router (%r). Try again, or set one under Address settings.",
      Status
      );
  }
}

/**
  Write OS entry E to Target, check it, commit it, save the log on it, and tell the user what happened.
**/
STATIC
VOID
InstallOne (
  IN EFI_HANDLE             ImageHandle,
  IN CONST CHAR8            *Js,
  IN CONST BYAI_JSON_TOKEN  *Tok,
  IN INTN                   Count,
  IN INTN                   E,
  IN CONST CHAR8            *Id,
  IN CONST CHAR8            *Name,
  IN INSTALL_TARGET         *Target,
  IN INSTALL_TARGET         *All,
  IN UINTN                  AllCount,
  IN UINT64                 RawSize,
  IN UINT64                 FirstDataLba,
  IN BOOLEAN                FromShell
  )
{
  EFI_STATUS     Status;
  TARGET_WRITER  W;
  IMAGE_SINK     Sink;
  UINT64         T0;
  UINT64         Secs;
  UINT32         NewSig;
  UINTN          I;
  BOOLEAN        Clash;
  UINTN          WifiFw;
  CHAR8          TName[64];
  CHAR8          TPath[160];
  INSTALLOS_CTX  Ctx;

  ToAscii (TName, sizeof (TName), Target->Name);
  ToAscii (TPath, sizeof (TPath), Target->PathText);
  CtxBegin (&Ctx);
  CtxStr (&Ctx, "os", Id);
  CtxStr (&Ctx, "drive", TName);
  CtxStr (&Ctx, "kind", (Target->Kind == TargetUsb) ? "usb" : (Target->Kind == TargetSd) ? "sd" : "nvme");
  CtxU64 (&Ctx, "bytes", Target->Bytes);
  CtxU64 (&Ctx, "disk_sig_before", Target->DiskSig);
  CtxStr (&Ctx, "path", TPath);
  LogEvent ("TARGET_SELECT", NULL, EFI_SUCCESS, &Ctx);

  T0     = ElapsedMs ();
  Status = TargetBegin (Target, ImageHandle, RawSize, FirstDataLba, &W);
  if (EFI_ERROR (Status)) {
    Fail (L"The drive could not be prepared (see the log). Nothing was installed.", FromShell);
    return;
  }

  {
    CHAR8  Title[160];

    AsciiSPrint (Title, sizeof (Title), "Installing %a", Name);
    UiProgressTitle (Title);
  }

  Print (L"\n  Installing %a. The drive reads as blank until the very end.\n", Name);
  Sink.Write   = TargetWrite;
  Sink.Flush   = TargetFlush;
  Sink.Read    = TargetRead;
  Sink.Context = &W;
  Status       = ImageInstall (Js, Tok, Count, E, &Sink);
  NewSig = 0;
  if (!EFI_ERROR (Status)) {
    //
    // An image that finds its root through the boot disk's ID gets an ID of its own (see TargetCommit).
    //
    if (W.HaveSector0 && (ReadUnaligned32 ((UINT32 *)(W.Sector0 + 440)) == INSTALLOS_IMAGE_SIG_UNIQUE)) {
      W.NewDiskSig = NewDiskSig (All, AllCount);
    }

    Status = TargetCommit (&W);
    if (!EFI_ERROR (Status)) {
      NewSig = ReadUnaligned32 ((UINT32 *)(W.Sector0 + 440));
    }
  }

  TargetEnd (&W);
  Secs = DivU64x32 (ElapsedMs () - T0, 1000);

  CtxBegin (&Ctx);
  CtxStr (&Ctx, "os", Id);
  CtxU64 (&Ctx, "total_s", Secs);
  if (EFI_ERROR (Status)) {
    LogEvent ("DONE", "INSTALL_FAILED", Status, &Ctx);
    TargetSaveLog (Target);                       // only if the drive still has a FAT volume; harmless otherwise
    UiColor (UiBad);
    Print (L"\n  The install did NOT complete (%r). The drive was left without a partition table,\n", Status);
    UiColor (UiNormal);
    Print (L"  so it will not try to boot. The log above (and on the serial port) says which step failed.\n");
    UiResult (
      FALSE,
      L"The install did not complete",
      L"The drive was left without a partition table, so it will not try to start.",
      L"The log on the serial port says which step failed.",
      NULL,
      FromShell ? NULL : "Back to the boot menu"
      );
    if (!FromShell) {
      Print (L"\n  Press any key to return to the boot menu.\n");
      gST->ConIn->Reset (gST->ConIn, FALSE);
      UiWaitKey (3600);
    }

    return;
  }

  //
  // Another disk in the board with the same disk ID and partitions on it (e.g. the SD card this image was first
  // written to) would make root=PARTUUID ambiguous for Linux. A firmware-only card keeps the ID but has no
  // partitions, so it cannot clash.
  //
  Clash = FALSE;
  for (I = 0; I < AllCount; I++) {
    if ((All[I].Handle != Target->Handle) && All[I].HasPartitions && (All[I].DiskSig == NewSig)) {
      Clash = TRUE;
      CtxU64 (&Ctx, "same_disk_id_elsewhere", 1);
    }
  }

  //
  // Hand the Wi-Fi chip firmware over to the new system (best effort; logged as WIFI_FW_COPY).
  //
  WifiFw = 0;
  TargetCopyWifiFirmware (Target, &WifiFw);

  LogEvent ("DONE", NULL, EFI_SUCCESS, &Ctx);
  Status = TargetSaveLog (Target);

  UiColor (UiGood);
  Print (L"\n  Done: %a is installed on %s, checked byte for byte against the signed list.\n", Name, Target->Name);
  UiColor (UiNormal);
  Print (L"  It took %lu min %02lu s.", DivU64x32 (Secs, 60), Secs % 60);
  if (!EFI_ERROR (Status)) {
    Print (L" The install log is on the drive in \\EFI\\byai\\install-%a.jsonl.", LogSid ());
  }

  Print (L"\n");
  if (WifiFw > 0) {
    Print (L"  The Wi-Fi chip firmware was copied to the drive too (%u files): the new system sets Wi-Fi up offline.\n", WifiFw);
  }

  if (Clash) {
    for (I = 0; I < AllCount; I++) {
      if ((All[I].Handle != Target->Handle) && All[I].HasPartitions && (All[I].DiskSig == NewSig)) {
        Print (L"\n  IMPORTANT: the %s (", All[I].Name);
        PrintSize (All[I].Bytes);
        Print (L") has the same disk ID (%08x) and partitions on it. Remove it\n  (or wipe it) before starting the new system, or Linux may start from the wrong disk.\n", NewSig);
      }
    }
  }

  {
    CHAR16  L0[200];
    CHAR16  L1[160];
    CHAR16  L2[160];

    UnicodeSPrint (L0, sizeof (L0), L"%a is installed on %s", Name, Target->Name);
    UnicodeSPrint (L1, sizeof (L1), L"Checked byte for byte against the signed list. It took %lu min %02lu s.", DivU64x32 (Secs, 60), Secs % 60);
    L2[0] = L'\0';
    if (!EFI_ERROR (Status)) {
      UnicodeSPrint (L2, sizeof (L2), L"The install log is on the drive in \\EFI\\byai\\install-%a.jsonl.", LogSid ());
    }

    UiResult (
      TRUE,
      L0,
      L1,
      L2,
      Clash ? L"IMPORTANT: another drive has the same disk ID. Remove it before starting the new system." : NULL,
      FromShell ? NULL : "Restart the board"
      );
  }

  if (!FromShell) {
    Print (L"\n  Press any key to restart the board.\n");
    gST->ConIn->Reset (gST->ConIn, FALSE);
    UiWaitKey (3600);
    gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
  }
}

STATIC
EFI_STATUS
InstallOsRun (
  IN EFI_HANDLE  ImageHandle
  )
{
  EFI_STATUS                     Status;
  EFI_SHELL_PARAMETERS_PROTOCOL  *Params;
  BOOLEAN                        FromShell;
  CHAR16                         Url[INSTALLOS_URL_MAX];
  CHAR16                         SigUrl[INSTALLOS_URL_MAX + 8];
  CONST CHAR16                   *PcdUrl;
  CONST CHAR8                    *Board;
  EFI_HANDLE                     Nic;
  UINT8                          *Manifest;
  UINT8                          *Sig;
  UINTN                          ManifestSize;
  UINTN                          SigSize;
  CONST INSTALLOS_KEY            *Key;
  BYAI_JSON_TOKEN                *Tok;
  INTN                           Count;
  INTN                           Root;
  INTN                           Os;
  INTN                           E;
  INTN                           I;
  UINT64                         Schema;
  UINT64                         Serial;
  UINTN                          Listed;
  CHAR8                          Id[96];
  CHAR8                          Name[128];
  CHAR8                          Issued[40];
  CHAR8                          KeyId[17];
  INSTALLOS_CTX                  Ctx;
  INTN                           Entries[MAX_ENTRIES];
  UINTN                          Choice;
  UINTN                          Pick;
  UINTN                          Usable;
  UINTN                          UsableIdx[TARGET_MAX];
  BOOLEAN                        Preselected;
  BOOLEAN                        AllowFirmwareCard;
  UINT64                         RawSize;
  UINT64                         FirstDataLba;
  INSTALL_TARGET                 Targets[TARGET_MAX];
  UINTN                          TargetCount;
  INSTALL_TARGET                 *Target;
  UINTN                          Notices;
  BOOLEAN                        WifiTried;
  BOOLEAN                        Erase;

  Manifest    = NULL;
  Preselected = FALSE;
  TargetCount = 0;
  ZeroMem (Targets, sizeof (Targets));
  Sig      = NULL;
  Tok      = NULL;

  //
  // A boot option runs under the 5-minute UEFI watchdog; downloads must not reset the board.
  //
  gBS->SetWatchdogTimer (0, 0, 0, NULL);
  LogInit ();

  FromShell = (BOOLEAN)(!EFI_ERROR (gBS->HandleProtocol (ImageHandle, &gEfiShellParametersProtocolGuid, (VOID **)&Params)));
  //
  // --override (Shell only, anywhere on the command line): also offer a drive that holds an Allwinner boot0, i.e.
  // the card a board without SPI flash starts this firmware from. Off by default: see TargetScan.
  //
  AllowFirmwareCard = FALSE;
  if (FromShell) {
    for (I = 1; I < (INTN)Params->Argc; I++) {
      if (StrCmp (Params->Argv[I], L"--override") == 0) {
        AllowFirmwareCard = TRUE;
      }

      if (StrCmp (Params->Argv[I], L"--wifi") == 0) {
        NetChoose (NET_USE_WIFI, &mAddressing);              // bench: use the Wi-Fi link though a cable is plugged in
      }
    }

    //
    // --text: no graphical screens this run. --shots: save each screen as shot-NN-*.bmp next to this program.
    //
    {
      BOOLEAN  TextOnly;
      BOOLEAN  Shots;

      TextOnly = FALSE;
      Shots    = FALSE;
      for (I = 1; I < (INTN)Params->Argc; I++) {
        TextOnly |= (BOOLEAN)(StrCmp (Params->Argv[I], L"--text") == 0);
        Shots    |= (BOOLEAN)(StrCmp (Params->Argv[I], L"--shots") == 0);
      }

      UiOptions (ImageHandle, TextOnly, Shots);
    }
  } else {
    //
    // Started by the main menu or the boot manager: "--shots" in the load options asks for screenshots too.
    //
    EFI_LOADED_IMAGE_PROTOCOL  *Li;

    if (!EFI_ERROR (gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Li)) &&
        (Li->LoadOptions != NULL) && (Li->LoadOptionsSize == sizeof (L"--shots")) &&
        (StrnCmp ((CONST CHAR16 *)Li->LoadOptions, L"--shots", 7) == 0))
    {
      UiOptions (ImageHandle, FALSE, TRUE);
    }
  }
  Url[0]    = L'\0';
  if (FromShell && (Params->Argc >= 2) && (Params->Argv[1][0] != L'-')) {
    StrCpyS (Url, ARRAY_SIZE (Url), Params->Argv[1]);
  } else {
    PcdUrl = (CONST CHAR16 *)PcdGetPtr (PcdInstallOsManifestUrl);
    if ((PcdUrl != NULL) && (StrLen (PcdUrl) < ARRAY_SIZE (Url))) {
      StrCpyS (Url, ARRAY_SIZE (Url), PcdUrl);
    }
  }

  Board = (CONST CHAR8 *)PcdGetPtr (PcdInstallOsBoardId);
  if (Board == NULL) {
    Board = "";
  }

  UiBanner ();

  CtxBegin (&Ctx);
  {
    CHAR8  UrlA[INSTALLOS_URL_MAX];

    UnicodeStrToAsciiStrS (Url, UrlA, sizeof (UrlA));
    CtxStr (&Ctx, "url", UrlA);
  }

  CtxStr (&Ctx, "launch", FromShell ? "shell" : "boot-menu");
  CtxU64 (&Ctx, "keys", ManifestKeyCount ());
  if (Url[0] == L'\0') {
    LogEvent ("START", "NO_MIRROR", EFI_NOT_READY, &Ctx);
    Fail (L"No download location is configured in this firmware build.", FromShell);
    return EFI_SUCCESS;
  }

  if (ManifestKeyCount () == 0) {
    LogEvent ("START", "NO_KEY", EFI_NOT_READY, &Ctx);
    Fail (L"This firmware build has no trusted manifest key, so it cannot verify an OS list.", FromShell);
    return EFI_SUCCESS;
  }

  LogEvent ("START", NULL, EFI_SUCCESS, &Ctx);

  //
  // Wi-Fi boards: without an Ethernet link (3 s grace for a cable that is just negotiating), join Wi-Fi first.
  //
  if (UiGraphical ()) {
    //
    // The Network screen: the user chooses the cable or Wi-Fi (the cable is taken after five seconds when it has
    // a link), and can set a fixed address.
    //
    Status = NetworkStep (&Nic);
    if (EFI_ERROR (Status)) {
      return EFI_SUCCESS;                          // Esc: leave the installer
    }
  } else {
    WifiTried = FALSE;
    if (WifiAvailable () && !NetWiredLinkUp (3000)) {
      WifiTried = TRUE;
      if (WifiJoinInteractive () == EFI_ABORTED) {
        Print (L"  Using a network cable instead.\n");
      }
    }

    Print (L"  Connecting to the network...\n");
    Status = NetBringUp (&Nic);
    if (EFI_ERROR (Status) && WifiAvailable () && !WifiTried) {
      //
      // A cable showed a link but gave no address (a dock adapter can do that): offer Wi-Fi before giving up.
      //
      if (WifiJoinInteractive () == EFI_SUCCESS) {
        Print (L"  Connecting to the network...\n");
        Status = NetBringUp (&Nic);
      }
    }

    if (EFI_ERROR (Status)) {
      Fail (
        WifiAvailable () ? L"The network is not available (see the log above). Check the Wi-Fi password or the cable." :
        L"The network is not available (see the log above). Check the Ethernet cable.",
        FromShell
        );
      return EFI_SUCCESS;
    }

  }

  //
  // Shell-only network speed test: --net-bench <MB> [url] downloads that much of a file in 8 MiB ranged requests,
  // prints MB/s per request and overall, writes nothing and exits. Default: the XFCE image next to the manifest.
  //
  if (FromShell) {
    for (I = 1; I + 1 < (INTN)Params->Argc; I++) {
      if (StrCmp (Params->Argv[I], L"--net-bench") == 0) {
        UINTN   Mb;
        UINT64  Off;
        UINT64  T0;
        UINT64  T1;
        UINT64  Total;
        UINTN   Got;
        UINT8   *Buf;
        CHAR16  BenchUrl[INSTALLOS_URL_MAX];
        UINTN   Cut;

        Mb = StrDecimalToUintn (Params->Argv[I + 1]);
        if ((I + 2 < (INTN)Params->Argc) && (Params->Argv[I + 2][0] != L'-')) {
          StrCpyS (BenchUrl, ARRAY_SIZE (BenchUrl), Params->Argv[I + 2]);
        } else {
          StrCpyS (BenchUrl, ARRAY_SIZE (BenchUrl), Url);
          for (Cut = StrLen (BenchUrl); (Cut > 0) && (BenchUrl[Cut - 1] != L'/'); Cut--) {
          }

          BenchUrl[Cut] = L'\0';
          StrCatS (BenchUrl, ARRAY_SIZE (BenchUrl), L"ubuntu-26.04-a733-edk2-xfce-r5.4.img.xz");
        }

        Buf = AllocatePool (SIZE_8MB);
        if ((Buf == NULL) || (Mb == 0)) {
          Print (L"  --net-bench <MB> [url]\n");
          goto Exit;
        }

        Print (L"  Network speed test: %u MB of %s\n", (UINT32)Mb, BenchUrl);
        Total = 0;
        T0    = ElapsedMs ();
        for (Off = 0; Off < (UINT64)Mb * SIZE_1MB; Off += SIZE_8MB) {
          T1     = ElapsedMs ();
          Status = HttpGetToMemory (BenchUrl, Off, SIZE_8MB, Buf, SIZE_8MB, &Got, "NET_BENCH");
          if (EFI_ERROR (Status)) {
            Print (L"  request at %lu MB: %r\n", DivU64x32 (Off, SIZE_1MB), Status);
            break;
          }

          Total += Got;
          Print (L"    %3lu MB: %u KB in %lu ms = %lu KB/s\n", DivU64x32 (Off, SIZE_1MB), (UINT32)(Got / 1024),
                 ElapsedMs () - T1, DivU64x64Remainder ((UINT64)Got * 1000 / 1024, MAX (1, ElapsedMs () - T1), NULL));
        }

        T1 = MAX (1, ElapsedMs () - T0);
        Print (L"  NET_BENCH total: %lu KB in %lu ms = %lu KB/s\n", DivU64x32 (Total, 1024), T1,
               DivU64x64Remainder (Total * 1000 / 1024, T1, NULL));
        FreePool (Buf);
        goto Exit;
      }
    }
  }

  //
  // Fetch manifest + signature into bounded buffers.
  //
  Manifest = AllocatePool (INSTALLOS_MANIFEST_MAX);
  Sig      = AllocatePool (INSTALLOS_SIG_MAX);
  if ((Manifest == NULL) || (Sig == NULL)) {
    LogEvent ("MANIFEST_FETCH", "NO_MEMORY", EFI_OUT_OF_RESOURCES, NULL);
    goto Exit;
  }

  Print (L"  Downloading the list of operating systems...\n");
  Status = HttpGetToMemory (Url, 0, 0, Manifest, INSTALLOS_MANIFEST_MAX, &ManifestSize, "MANIFEST_FETCH");
  if (EFI_ERROR (Status)) {
    Fail (L"Could not download the OS list.", FromShell);
    goto Exit;
  }

  StrCpyS (SigUrl, ARRAY_SIZE (SigUrl), Url);
  StrCatS (SigUrl, ARRAY_SIZE (SigUrl), L".sig");
  Status = HttpGetToMemory (SigUrl, 0, 0, Sig, INSTALLOS_SIG_MAX, &SigSize, "MANIFEST_FETCH");
  if (EFI_ERROR (Status)) {
    Fail (L"Could not download the OS list's signature.", FromShell);
    goto Exit;
  }

  //
  // Verify first; nothing below this point runs on unverified bytes.
  //
  Status = ManifestVerify (Manifest, ManifestSize, Sig, SigSize, &Key);
  CtxBegin (&Ctx);
  CtxU64 (&Ctx, "manifest_bytes", ManifestSize);
  CtxU64 (&Ctx, "sig_bytes", SigSize);
  CtxU64 (&Ctx, "keys", ManifestKeyCount ());
  if (EFI_ERROR (Status)) {
    LogEvent ("MANIFEST_VERIFY", (Status == EFI_BAD_BUFFER_SIZE) ? "BAD_SIG_SIZE" : "BAD_SIGNATURE", Status, &Ctx);
    Fail (L"The OS list is NOT signed by a key this firmware trusts. Nothing will be installed.", FromShell);
    goto Exit;
  }

  for (I = 0; I < 8; I++) {
    AsciiSPrint (KeyId + 2 * I, 3, "%02x", Key->Id[I]);
  }

  CtxStr (&Ctx, "key_id", KeyId);
  CtxStr (&Ctx, "key", Key->Label);

  //
  // Parse (strict, bounded).
  //
  Tok = AllocatePool (MAX_TOKENS * sizeof (BYAI_JSON_TOKEN));
  if (Tok == NULL) {
    LogEvent ("MANIFEST_VERIFY", "NO_MEMORY", EFI_OUT_OF_RESOURCES, &Ctx);
    goto Exit;
  }

  Count  = ByaiJsonParse ((CONST CHAR8 *)Manifest, ManifestSize, Tok, MAX_TOKENS);
  Root   = 0;
  Schema = 0;
  Serial = 0;
  Os     = -1;
  if (Count > 0) {
    E = ByaiJsonObjectGet ((CONST CHAR8 *)Manifest, Tok, Count, Root, "schema");
    if (E >= 0) {
      ByaiJsonToU64 ((CONST CHAR8 *)Manifest, Tok, E, &Schema);
    }

    E = ByaiJsonObjectGet ((CONST CHAR8 *)Manifest, Tok, Count, Root, "serial");
    if (E >= 0) {
      ByaiJsonToU64 ((CONST CHAR8 *)Manifest, Tok, E, &Serial);
    }

    Os = ByaiJsonObjectGet ((CONST CHAR8 *)Manifest, Tok, Count, Root, "os");
  }

  if ((Count <= 0) || (Schema != 1) || (Os < 0) || (Tok[Os].Type != ByaiJsonArray)) {
    CtxU64 (&Ctx, "json_result", (UINT64)(Count < 0 ? -Count : 0));
    CtxU64 (&Ctx, "schema", Schema);
    LogEvent ("MANIFEST_VERIFY", "BAD_MANIFEST", EFI_COMPROMISED_DATA, &Ctx);
    Fail (L"The OS list is signed but not in a format this firmware understands.", FromShell);
    goto Exit;
  }

  Issued[0] = '\0';
  E         = ByaiJsonObjectGet ((CONST CHAR8 *)Manifest, Tok, Count, Root, "issued");
  if (E >= 0) {
    ByaiJsonCopyString ((CONST CHAR8 *)Manifest, Tok, E, Issued, sizeof (Issued));
  }

  CtxU64 (&Ctx, "serial", Serial);
  CtxStr (&Ctx, "issued", Issued);
  CtxU64 (&Ctx, "os_total", (UINT64)Tok[Os].Size);
  LogEvent ("MANIFEST_VERIFY", NULL, EFI_SUCCESS, &Ctx);

  //
  // List what this board can install.
  //
  UiColor (UiGood);
  Print (L"\n  OS list verified");
  UiColor (UiDim);
  Print (L" (serial %lu, issued %a, key %a)\n", Serial, Issued, KeyId);
  UiColor (UiNormal);
  mNotice[0] = '\0';
  Notices    = ShowNotices ((CONST CHAR8 *)Manifest, Tok, Count, Root, Board);
  UiStep (BYAI_UI_STEP_OS);
  UiHeading (L"Choose an operating system");
  UiColor (UiDim);
  Print (L"  Available for %a:\n\n", (Board[0] != '\0') ? Board : "this board");
  UiColor (UiNormal);
  Listed = 0;
  for (I = 0; (I < Tok[Os].Size) && (Listed < MAX_ENTRIES); I++) {
    E = ByaiJsonArrayGet (Tok, Count, Os, I);
    if ((E < 0) || (Tok[E].Type != ByaiJsonObject) || !ForThisBoard ((CONST CHAR8 *)Manifest, Tok, Count, E, Board)) {
      continue;
    }

    EntryStrings ((CONST CHAR8 *)Manifest, Tok, Count, E, Id, sizeof (Id), Name, sizeof (Name));
    OsRow ((CONST CHAR8 *)Manifest, Tok, Count, E, Listed);
    Entries[Listed++] = E;
    UiColor (UiStrong);
    Print (L"    %u.", (UINT32)Listed);
    UiColor (UiAccent);
    Print (L" %a\n", Name);
    UiColor (UiNormal);
  }

  CtxBegin (&Ctx);
  CtxU64 (&Ctx, "os_listed", Listed);
  CtxU64 (&Ctx, "notices_shown", Notices);
  CtxStr (&Ctx, "board", Board);
  LogEvent ("TARGET_SELECT", NULL, EFI_SUCCESS, &Ctx);

  if (Listed == 0) {
    Print (L"    (none for this board)\n");
    Fail (L"There is nothing to install on this board from this list.", FromShell);
    goto Exit;
  }

  //
  // Shell-only options: --dry-run <id> (fetch, verify, decode; writes nothing) and --install <id> (preselect).
  //
  Choice = 0;
  if (FromShell && (Params->Argc >= 4) &&
      ((StrCmp (Params->Argv[2], L"--dry-run") == 0) || (StrCmp (Params->Argv[2], L"--install") == 0)))
  {
    CHAR8  Want[96];

    UnicodeStrToAsciiStrS (Params->Argv[3], Want, sizeof (Want));
    for (I = 0; I < (INTN)Listed; I++) {
      EntryStrings ((CONST CHAR8 *)Manifest, Tok, Count, Entries[I], Id, sizeof (Id), Name, sizeof (Name));
      if (AsciiStrStr (Id, Want) != NULL) {
        Choice = (UINTN)I + 1;
        break;
      }
    }

    if (Choice == 0) {
      Print (L"  No OS entry for this board matches \"%a\".\n", Want);
      goto Exit;
    }

    if (StrCmp (Params->Argv[2], L"--dry-run") == 0) {
      {
        CHAR8   Title[160];
        CHAR16  L1[120];

        AsciiSPrint (Title, sizeof (Title), "Checking %a (dry run)", Name);
        UiProgressTitle (Title);
        Print (L"\n  Dry run: %a (fetch, verify, decode; nothing is written)\n", Id);
        Status = ImageInstall ((CONST CHAR8 *)Manifest, Tok, Count, Entries[Choice - 1], NULL);
        Print (L"  Dry run %a: %r\n", Id, Status);
        UnicodeSPrint (L1, sizeof (L1), L"Every block was downloaded, checked and decoded. Nothing was written (%r).", Status);
        UiResult ((BOOLEAN)!EFI_ERROR (Status), EFI_ERROR (Status) ? L"The dry run failed" : L"The dry run passed", L1, NULL, NULL, NULL);
      }

      goto Exit;
    }

    Preselected = TRUE;
  }

  for ( ; ; ) {
    //
    // 1. Which OS.
    //
    if (!Preselected) {
      CHAR8    Sub[120];
      UI_PICK  Picked;

      AsciiSPrint (Sub, sizeof (Sub), "List verified: serial %lu, issued %a, key %a", Serial, Issued, KeyId);
      Print (L"\n  Type the number of the OS to install, then Enter (Esc to leave): ");
      BuildCatalog ((CONST CHAR8 *)Manifest, Tok, Count, Entries, Listed);
      Picked = UiPickCatalog (BYAI_UI_STEP_OS, "Choose an operating system", Sub, mTab, mTabCount, Listed, mNotice, FALSE, NULL, 0, 0, &Choice);
      if (Picked == UiPickEsc) {
        break;
      }

      if (Picked != UiPickChosen) {
        Print (L"  Please type a number from 1 to %u.\n", (UINT32)Listed);
        continue;
      }
    }

    E = Entries[Choice - 1];
    EntryStrings ((CONST CHAR8 *)Manifest, Tok, Count, E, Id, sizeof (Id), Name, sizeof (Name));
    if (!ImageInfo ((CONST CHAR8 *)Manifest, Tok, Count, E, &RawSize, &FirstDataLba)) {
      CtxBegin (&Ctx);
      CtxStr (&Ctx, "os", Id);
      LogEvent ("TARGET_SELECT", "BAD_MANIFEST", EFI_COMPROMISED_DATA, &Ctx);
      Fail (L"That entry in the OS list is incomplete; it cannot be installed.", FromShell);
      break;
    }

    //
    // 2. Which drive.
    //
    Target = NULL;
    for ( ; ; ) {
      TargetFreeList (Targets, TargetCount);
      UiHeading (L"Choose storage");
      Print (L"  Looking for drives...\n");
      TargetCount = TargetScan (ImageHandle, RawSize, AllowFirmwareCard, Targets, TARGET_MAX);
      Usable      = 0;
      for (I = 0; I < (INTN)TargetCount; I++) {
        if (Targets[I].Usable) {
          UsableIdx[Usable++] = (UINTN)I;
          UiColor (UiStrong);
          Print (L"    %u.", (UINT32)Usable);
          UiColor (UiAccent);
          Print (L" %s, ", Targets[I].Name);
          UiColor (UiNormal);
        } else {
          UiColor (UiDim);
          Print (L"    -  %s, ", Targets[I].Name);
        }

        PrintSize (Targets[I].Bytes);
        Print (L" (%s)", TargetKindName (Targets[I].Kind));
        if (Targets[I].HasFirmware) {
          Print (L", holds board firmware (kept)");
        }

        if (!Targets[I].Usable) {
          Print (L": %s", Targets[I].Why);
        }

        UiColor (UiNormal);
        Print (L"\n");
      }

      if (Usable == 0) {
        Print (L"\n  No drive can take this image (it needs ");
        PrintSize (RawSize);
        Print (L"). Plug in a USB drive, then press Enter to look again (Esc to go back): ");
      } else {
        Print (L"\n  Type the number of the drive to install to, R to look again, or Esc to go back: ");
      }

      {
        CHAR8    Sub[200];
        CHAR8    Need[24];
        UI_PICK  Picked;

        for (I = 0; I < (INTN)TargetCount; I++) {
          DriveRow (&Targets[I], (UINTN)I);
        }

        SizeText (Need, sizeof (Need), RawSize);
        AsciiSPrint (Sub, sizeof (Sub), (Usable == 0) ? "No drive can take %a (it needs %a). Plug one in, then press Enter" : "%a needs %a", Name, Need);
        Picked = UiPick (BYAI_UI_STEP_STORAGE, "Choose storage", Sub, mDriveItem, TargetCount, TRUE, NULL, &Pick);
        if (Picked == UiPickEsc) {
          break;
        }

        if (Picked == UiPickRescan) {
          continue;
        }

        if (Picked != UiPickChosen) {
          Print (L"  Please type a number from 1 to %u.\n", (UINT32)Usable);
          continue;
        }
      }

      Target = &Targets[UsableIdx[Pick - 1]];
      break;
    }

    if (Target == NULL) {
      if (Preselected) {
        break;
      }

      continue;                                    // back to the OS list
    }

    //
    // 3. Confirm, by typing ERASE.
    //
    UiColor (UiWarn);
    Print (L"\n  This will ERASE everything on:  %s, ", Target->Name);
    PrintSize (Target->Bytes);
    Print (L" (%s)\n", TargetKindName (Target->Kind));
    Print (L"                                 %s\n", (Target->PathText != NULL) ? Target->PathText : L"");
    if (Target->HasPartTable) {
      Print (L"                                 disk ID now %08x\n", Target->DiskSig);
    }

    if (Target->HasFirmware) {
      Print (L"                                 (the board firmware on it is kept)\n");
    }

    Print (L"  and install:                    %a\n\n", Name);
    UiColor (UiNormal);
    Print (L"  Type ERASE and press Enter to continue (anything else cancels): ");
    {
      CHAR8  Drive[120];
      CHAR8  Detail[220];
      CHAR8  Size[24];

      SizeText (Size, sizeof (Size), Target->Bytes);
      AsciiSPrint (Drive, sizeof (Drive), "%s, %a (%s)", Target->Name, Size, TargetKindName (Target->Kind));
      if (Target->HasPartTable) {
        AsciiSPrint (Detail, sizeof (Detail), "%s   disk ID now %08x", (Target->PathText != NULL) ? Target->PathText : L"", Target->DiskSig);
      } else {
        AsciiSPrint (Detail, sizeof (Detail), "%s", (Target->PathText != NULL) ? Target->PathText : L"");
      }

      Erase = UiConfirmErase (Drive, Detail, Name, Target->HasFirmware ? "The board firmware on this drive is kept." : NULL);
    }

    if (!Erase) {
      Print (L"  Cancelled. Nothing was written.\n");
      if (Preselected) {
        break;
      }

      continue;
    }

    InstallOne (ImageHandle, (CONST CHAR8 *)Manifest, Tok, Count, E, Id, Name, Target, Targets, TargetCount, RawSize, FirstDataLba, FromShell);
    break;
  }

Exit:
  TargetFreeList (Targets, TargetCount);
  if (Tok != NULL) {
    FreePool (Tok);
  }

  if (Manifest != NULL) {
    FreePool (Manifest);
  }

  if (Sig != NULL) {
    FreePool (Sig);
  }

  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
InstallOsMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  Status = InstallOsRun (ImageHandle);
  UiEnd ();                                        // give the display back to the text console
  return Status;
}
