/** @file
  InstallOs Wi-Fi step: on boards whose firmware has a Wi-Fi driver (A733_WIFI_PROTOCOL) and no Ethernet link, list
  the networks, ask for the password and join, so NetBringUp then finds a linked interface and runs DHCP on it.

  The password is read masked, handed to the driver (which only derives the key from it), wiped, and never shown
  or logged. The log records counts, signal and timings, not network names.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "InstallOs.h"
#include <Protocol/A733Wifi.h>

#define WIFI_LIST_MAX  20

BOOLEAN
WifiAvailable (
  VOID
  )
{
  A733_WIFI_PROTOCOL  *Wifi;

  return (BOOLEAN)!EFI_ERROR (gBS->LocateProtocol (&gA733WifiProtocolGuid, NULL, (VOID **)&Wifi));
}

/**
  Read a password: printable ASCII, shown as '*', Backspace edits. FALSE if Esc was pressed.
**/
STATIC
BOOLEAN
ReadSecret (
  OUT CHAR8  *Buf,
  IN  UINTN  Max
  )
{
  EFI_INPUT_KEY  Key;
  UINTN          Which;
  UINTN          Len;

  Len    = 0;
  Buf[0] = '\0';
  for ( ; ; ) {
    gBS->WaitForEvent (1, &gST->ConIn->WaitForKey, &Which);
    if (EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
      continue;
    }

    if (Key.ScanCode == SCAN_ESC) {
      ZeroMem (Buf, Max);
      Print (L"\n");
      return FALSE;
    }

    if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN) {
      Print (L"\n");
      return TRUE;
    }

    if (Key.UnicodeChar == CHAR_BACKSPACE) {
      if (Len > 0) {
        Buf[--Len] = '\0';
        Print (L"\b \b");
      }

      continue;
    }

    if ((Key.UnicodeChar >= 0x20) && (Key.UnicodeChar < 0x7F) && (Len + 1 < Max)) {
      Buf[Len++] = (CHAR8)Key.UnicodeChar;
      Buf[Len]   = '\0';
      Print (L"*");
    }

    Key.UnicodeChar = 0;
  }
}

STATIC
BOOLEAN
ReadLineA (
  OUT CHAR16  *Buf,
  IN  UINTN   Max
  )
{
  EFI_INPUT_KEY  Key;
  UINTN          Which;
  UINTN          Len;

  Len    = 0;
  Buf[0] = L'\0';
  for ( ; ; ) {
    gBS->WaitForEvent (1, &gST->ConIn->WaitForKey, &Which);
    if (EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
      continue;
    }

    if (Key.ScanCode == SCAN_ESC) {
      Print (L"\n");
      return FALSE;
    }

    if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN) {
      Print (L"\n");
      return TRUE;
    }

    if (Key.UnicodeChar == CHAR_BACKSPACE) {
      if (Len > 0) {
        Buf[--Len] = L'\0';
        Print (L"\b \b");
      }

      continue;
    }

    if ((Key.UnicodeChar >= 0x20) && (Key.UnicodeChar < 0x7F) && (Len + 1 < Max)) {
      Buf[Len++] = Key.UnicodeChar;
      Buf[Len]   = L'\0';
      Print (L"%c", Key.UnicodeChar);
    }
  }
}

STATIC
CONST CHAR16 *
SignalBars (
  IN INT8  Rssi
  )
{
  return (Rssi >= -55) ? L"[####]" : (Rssi >= -67) ? L"[### ]" : (Rssi >= -75) ? L"[##  ]" : L"[#   ]";
}

/**
  The interactive Wi-Fi step.

  @retval EFI_SUCCESS    Joined; the Wi-Fi interface reports a link.
  @retval EFI_ABORTED    The user pressed Esc (to use a cable instead).
  @retval EFI_NOT_FOUND  This firmware has no Wi-Fi driver.
**/
EFI_STATUS
WifiJoinInteractive (
  VOID
  )
{
  A733_WIFI_PROTOCOL        *Wifi;
  STATIC A733_WIFI_NETWORK  List[WIFI_LIST_MAX];
  UINTN                     Count;
  UINTN                     I;
  UINTN                     Choice;
  CHAR16                    Line[16];
  CHAR8                     Pass[64];
  EFI_STATUS                Status;
  UINT64                    Start;
  INSTALLOS_CTX             Ctx;
  BOOLEAN                   Rescan;
  BOOLEAN                   BackToList;
  A733_WIFI_NETWORK         *Net;

  if (EFI_ERROR (gBS->LocateProtocol (&gA733WifiProtocolGuid, NULL, (VOID **)&Wifi))) {
    return EFI_NOT_FOUND;
  }

  for (Rescan = TRUE; ; ) {
    if (Rescan) {
      UiHeading (L"Connect to Wi-Fi");
      UiColor (UiDim);
      Print (L"  No Ethernet cable is connected. Looking for Wi-Fi networks...\n\n");
      UiColor (UiNormal);
      Start  = ElapsedMs ();
      Count  = WIFI_LIST_MAX;
      Status = Wifi->Scan (Wifi, List, &Count);
      CtxBegin (&Ctx);
      CtxU64 (&Ctx, "networks", EFI_ERROR (Status) ? 0 : Count);
      CtxU64 (&Ctx, "ms", ElapsedMs () - Start);
      LogEvent ("WIFI_SCAN", EFI_ERROR (Status) ? "SCAN_FAILED" : NULL, Status, &Ctx);
      if (EFI_ERROR (Status)) {
        Count = 0;
        UiColor (UiBad);
        Print (L"  The Wi-Fi did not start (%r).\n", Status);
        if (Status == EFI_NOT_FOUND) {
          Print (L"  Its firmware files are missing from the card (folder \\aic8800d80). Remake the card with the\n");
          Print (L"  card maker (version 1.0.0 or newer), or connect an Ethernet cable and press Esc.\n");
        }

        UiColor (UiNormal);
      }

      for (I = 0; I < Count; I++) {
        UiColor ((List[I].Security == A733_WIFI_SECURITY_UNSUPPORTED) ? UiDim : UiStrong);
        Print (L"    %2u.", (UINT32)(I + 1));
        UiColor ((List[I].Security == A733_WIFI_SECURITY_UNSUPPORTED) ? UiDim : UiAccent);
        Print (L" %-32a", List[I].Ssid);
        UiColor (UiDim);
        Print (L" %s %a\n", SignalBars (List[I].Rssi),
               (List[I].Security == A733_WIFI_SECURITY_OPEN) ? "open" :
               (List[I].Security == A733_WIFI_SECURITY_WPA2_PSK) ? "" : "not supported");
        UiColor (UiNormal);
      }

      if (Count == 0) {
        Print (L"    (no networks found)\n");
      }

      Rescan = FALSE;
    }

    Print (L"\n  Type the number of your network, R to look again, or Esc to use a cable instead: ");
    if (!ReadLineA (Line, ARRAY_SIZE (Line))) {
      LogEvent ("WIFI_JOIN", "CANCELLED", EFI_ABORTED, NULL);
      return EFI_ABORTED;
    }

    if ((Line[0] == L'R') || (Line[0] == L'r')) {
      Rescan = TRUE;
      continue;
    }

    Choice = StrDecimalToUintn (Line);
    if ((Choice < 1) || (Choice > Count)) {
      Print (L"  Please type a number from 1 to %u.\n", (UINT32)Count);
      continue;
    }

    Net = &List[Choice - 1];
    if (Net->Security == A733_WIFI_SECURITY_UNSUPPORTED) {
      Print (L"  This network uses a security type the firmware cannot join (WPA3-only, enterprise or WEP).\n");
      continue;
    }

    for (BackToList = FALSE; !BackToList; ) {
      Pass[0] = '\0';
      if (Net->Security == A733_WIFI_SECURITY_WPA2_PSK) {
        Print (L"  Password for \"%a\" (Esc to go back): ", Net->Ssid);
        if (!ReadSecret (Pass, sizeof (Pass))) {
          break;
        }

        if ((AsciiStrLen (Pass) < 8) || (AsciiStrLen (Pass) > 63)) {
          ZeroMem (Pass, sizeof (Pass));
          Print (L"  A Wi-Fi password has 8 to 63 characters.\n");
          continue;
        }
      }

      Print (L"  Connecting to \"%a\"...\n", Net->Ssid);
      Start  = ElapsedMs ();
      Status = Wifi->Connect (Wifi, Net->Ssid, (Pass[0] != '\0') ? Pass : NULL, NULL);
      ZeroMem (Pass, sizeof (Pass));
      CtxBegin (&Ctx);
      CtxStr (&Ctx, "security", (Net->Security == A733_WIFI_SECURITY_OPEN) ? "open" : "wpa2-psk");
      CtxU64 (&Ctx, "signal_dbm_neg", (UINT64)(-(INTN)Net->Rssi));
      CtxU64 (&Ctx, "ms", ElapsedMs () - Start);
      LogEvent (
        "WIFI_JOIN",
        EFI_ERROR (Status) ? ((Status == EFI_ACCESS_DENIED) ? "WRONG_PASSWORD" : "NO_ASSOCIATION") : NULL,
        Status,
        &Ctx
        );
      if (!EFI_ERROR (Status)) {
        UiColor (UiGood);
        Print (L"  Connected to \"%a\".\n", Net->Ssid);
        UiColor (UiNormal);
        return EFI_SUCCESS;
      }

      UiColor (UiBad);
      if (Status == EFI_ACCESS_DENIED) {
        Print (L"  The network did not accept that password. Please try again.\n");
        UiColor (UiNormal);
        continue;
      }

      Print (L"  Could not connect (%r). Move closer to the router, or pick the network again.\n", Status);
      UiColor (UiNormal);
      BackToList = TRUE;
    }
  }
}
