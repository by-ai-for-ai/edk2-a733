/** @file
  InstallOs - "Install an OS" from the firmware (milestone 3: signed manifest + install log).

  Flow: disarm the boot watchdog -> network up (NIC, link, DHCP) -> GET manifest.json and
  manifest.json.sig -> verify the RSA-PSS signature over the exact bytes BEFORE any parsing ->
  parse (strict, bounded) -> list the OSes for this board. Writing an image comes in later
  milestones. Every step is one "BYAI-LOG {json}" line.

  Usage: from the boot menu (URL = PcdInstallOsManifestUrl), or from the Shell:
         InstallOs.efi [manifest-url]      (the .sig is fetched from <url>.sig)

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "InstallOs.h"
#include <Protocol/ShellParameters.h>

#define MAX_TOKENS  32768        // ~21 tokens per image block; two 300-block images fit

STATIC
VOID
WaitForKey (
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

STATIC
VOID
Fail (
  IN CONST CHAR16  *Message,
  IN BOOLEAN       FromShell
  )
{
  Print (L"\n  %s\n", Message);
  if (!FromShell) {
    Print (L"\n  Press any key to return to the boot menu.\n");
    WaitForKey (300);
  }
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

EFI_STATUS
EFIAPI
InstallOsMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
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

  Manifest = NULL;
  Sig      = NULL;
  Tok      = NULL;

  //
  // A boot option runs under the 5-minute UEFI watchdog; downloads must not reset the board.
  //
  gBS->SetWatchdogTimer (0, 0, 0, NULL);
  LogInit ();

  FromShell = (BOOLEAN)(!EFI_ERROR (gBS->HandleProtocol (ImageHandle, &gEfiShellParametersProtocolGuid, (VOID **)&Params)));
  Url[0]    = L'\0';
  if (FromShell && (Params->Argc >= 2)) {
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

  Print (L"\n  Install an OS  -  by-ai-for-ai\n  ------------------------------\n");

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

  Print (L"  Connecting to the network...\n");
  Status = NetBringUp (&Nic);
  if (EFI_ERROR (Status)) {
    Fail (L"The network is not available (see the log above). Check the Ethernet cable.", FromShell);
    return EFI_SUCCESS;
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
  Print (L"\n  OS list verified (serial %lu, issued %a, key %a).\n", Serial, Issued, KeyId);
  Print (L"  Available for %a:\n\n", (Board[0] != '\0') ? Board : "this board");
  Listed = 0;
  for (I = 0; I < Tok[Os].Size; I++) {
    E = ByaiJsonArrayGet (Tok, Count, Os, I);
    if ((E < 0) || (Tok[E].Type != ByaiJsonObject) || !ForThisBoard ((CONST CHAR8 *)Manifest, Tok, Count, E, Board)) {
      continue;
    }

    Id[0]   = '\0';
    Name[0] = '\0';
    {
      INTN  T;

      T = ByaiJsonObjectGet ((CONST CHAR8 *)Manifest, Tok, Count, E, "id");
      if (T >= 0) {
        ByaiJsonCopyString ((CONST CHAR8 *)Manifest, Tok, T, Id, sizeof (Id));
      }

      T = ByaiJsonObjectGet ((CONST CHAR8 *)Manifest, Tok, Count, E, "name");
      if (T >= 0) {
        ByaiJsonCopyString ((CONST CHAR8 *)Manifest, Tok, T, Name, sizeof (Name));
      }
    }

    Listed++;
    Print (L"    %u. %a   [%a]\n", (UINT32)Listed, Name, Id);
  }

  CtxBegin (&Ctx);
  CtxU64 (&Ctx, "os_listed", Listed);
  CtxStr (&Ctx, "board", Board);
  CtxStr (&Ctx, "msg", "listing only: image install arrives in milestone 5");
  LogEvent ("DONE", NULL, EFI_SUCCESS, &Ctx);

  //
  // Shell-only dry run (milestone 4/5 gate): InstallOs.efi <manifest-url> --dry-run <os-id-substring>
  // fetches, verifies and decodes every block of that image and writes nothing.
  //
  if (FromShell && (Params->Argc >= 4) && (StrCmp (Params->Argv[2], L"--dry-run") == 0)) {
    CHAR8  Want[96];

    UnicodeStrToAsciiStrS (Params->Argv[3], Want, sizeof (Want));
    for (I = 0; I < Tok[Os].Size; I++) {
      INTN  T;

      E = ByaiJsonArrayGet (Tok, Count, Os, I);
      if ((E < 0) || (Tok[E].Type != ByaiJsonObject) || !ForThisBoard ((CONST CHAR8 *)Manifest, Tok, Count, E, Board)) {
        continue;
      }

      T = ByaiJsonObjectGet ((CONST CHAR8 *)Manifest, Tok, Count, E, "id");
      if ((T >= 0) && ByaiJsonCopyString ((CONST CHAR8 *)Manifest, Tok, T, Id, sizeof (Id)) && (AsciiStrStr (Id, Want) != NULL)) {
        Print (L"\n  Dry run: %a (fetch, verify, decode; nothing is written)\n", Id);
        Status = ImageInstall ((CONST CHAR8 *)Manifest, Tok, Count, E, NULL, NULL);
        Print (L"  Dry run %a: %r\n", Id, Status);
        goto Exit;
      }
    }

    Print (L"  No OS entry for this board matches \"%a\".\n", Want);
    goto Exit;
  }

  if (Listed == 0) {
    Print (L"    (none for this board)\n");
  }

  Print (L"\n  Installing from this list is not available in this firmware build yet.\n");
  if (!FromShell) {
    Print (L"  Press any key to return to the boot menu.\n");
    WaitForKey (300);
  }

Exit:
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
