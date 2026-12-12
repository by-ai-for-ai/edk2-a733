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

STATIC
CONST CHAR16 *
SignalBars (
  IN INT8  Rssi
  )
{
  return (Rssi >= -55) ? L"[####]" : (Rssi >= -67) ? L"[### ]" : (Rssi >= -75) ? L"[##  ]" : L"[#   ]";
}

//
// The rows of the network list for the graphical picker (a details pane per network).
//
typedef struct {
  CHAR8           Detail[72];
  CHAR8           Value[4][48];
  BYAI_UI_FACT    Fact[4];
} WIFI_ROW;

STATIC WIFI_ROW      mWifiRow[WIFI_LIST_MAX];
STATIC BYAI_UI_ITEM  mWifiItem[WIFI_LIST_MAX];

STATIC
VOID
WifiRow (
  IN CONST A733_WIFI_NETWORK  *Net,
  IN UINTN                    Index
  )
{
  WIFI_ROW      *R;
  BYAI_UI_ITEM  *It;
  UINTN         Channel;
  CONST CHAR8   *Band;
  CONST CHAR8   *Sec;

  R  = &mWifiRow[Index];
  It = &mWifiItem[Index];
  ZeroMem (R, sizeof (*R));
  ZeroMem (It, sizeof (*It));
  if (Net->FreqMhz >= 5000) {
    Band    = "5 GHz";
    Channel = (UINTN)(Net->FreqMhz - 5000) / 5;
  } else {
    Band    = "2.4 GHz";
    Channel = (Net->FreqMhz == 2484) ? 14 : (UINTN)(Net->FreqMhz - 2407) / 5;
  }

  Sec = (Net->Security == A733_WIFI_SECURITY_OPEN) ? "Open" :
        (Net->Security == A733_WIFI_SECURITY_WPA2_PSK) ? "WPA2" : "WPA3 only, enterprise or WEP";
  It->Title  = Net->Ssid;
  It->Number = Index + 1;
  It->Bars   = (UINT8)((Net->Rssi >= -55) ? 5 : (Net->Rssi >= -67) ? 4 : (Net->Rssi >= -75) ? 3 : 2);
  if (Net->Security == A733_WIFI_SECURITY_UNSUPPORTED) {
    AsciiSPrint (R->Detail, sizeof (R->Detail), "%a: the firmware cannot join it", Sec);
    It->Info = "This network uses a kind of security the firmware cannot join. It joins WPA2 and WPA2/WPA3 networks, and open ones.";
  } else if (Net->Security == A733_WIFI_SECURITY_OPEN) {
    AsciiSPrint (R->Detail, sizeof (R->Detail), "Open, %a", Band);
    It->Info = "An open network: no password, and nothing sent over it is private. The download is still checked against the signed list.";
  } else {
    AsciiSPrint (R->Detail, sizeof (R->Detail), "WPA2, %a", Band);
    It->Info = "Secured with WPA2. You type the password on the next screen.";
  }

  It->Detail = R->Detail;
  It->Facts  = R->Fact;
  AsciiSPrint (
    R->Value[0],
    sizeof (R->Value[0]),
    "%d dBm, %a",
    (INT32)Net->Rssi,
    (Net->Rssi >= -55) ? "strong" : (Net->Rssi >= -67) ? "good" : (Net->Rssi >= -75) ? "fair" : "weak"
    );
  AsciiSPrint (R->Value[1], sizeof (R->Value[1]), "%a, channel %u", Band, (UINT32)Channel);
  AsciiSPrint (R->Value[2], sizeof (R->Value[2]), "%a", Sec);
  AsciiSPrint (
    R->Value[3],
    sizeof (R->Value[3]),
    "%02x:%02x:%02x:%02x:%02x:%02x",
    Net->Bssid[0],
    Net->Bssid[1],
    Net->Bssid[2],
    Net->Bssid[3],
    Net->Bssid[4],
    Net->Bssid[5]
    );
  R->Fact[0].Label = "Signal";
  R->Fact[1].Label = "Band";
  R->Fact[2].Label = "Security";
  R->Fact[3].Label = "Access point";
  for (It->FactCount = 0; It->FactCount < 4; It->FactCount++) {
    R->Fact[It->FactCount].Value = R->Value[It->FactCount];
  }
}

STATIC A733_WIFI_NETWORK  mList[WIFI_LIST_MAX];
STATIC UINTN              mListCount;

UINTN
WifiScanList (
  OUT CONST BYAI_UI_ITEM  **Items,
  OUT EFI_STATUS          *Status
  )
{
  A733_WIFI_PROTOCOL  *Wifi;
  UINTN               I;
  UINT64              Start;
  INSTALLOS_CTX       Ctx;

  *Items     = mWifiItem;
  mListCount = 0;
  *Status    = gBS->LocateProtocol (&gA733WifiProtocolGuid, NULL, (VOID **)&Wifi);
  if (EFI_ERROR (*Status)) {
    return 0;
  }

  UiHeading (L"Connect to Wi-Fi");
  UiColor (UiDim);
  Print (L"  Looking for Wi-Fi networks...\n\n");
  UiColor (UiNormal);
  Start      = ElapsedMs ();
  mListCount = WIFI_LIST_MAX;
  *Status    = Wifi->Scan (Wifi, mList, &mListCount);
  CtxBegin (&Ctx);
  CtxU64 (&Ctx, "networks", EFI_ERROR (*Status) ? 0 : mListCount);
  CtxU64 (&Ctx, "ms", ElapsedMs () - Start);
  LogEvent ("WIFI_SCAN", EFI_ERROR (*Status) ? "SCAN_FAILED" : NULL, *Status, &Ctx);
  if (EFI_ERROR (*Status)) {
    mListCount = 0;
    UiColor (UiBad);
    Print (L"  The Wi-Fi did not start (%r).\n", *Status);
    if (*Status == EFI_NOT_FOUND) {
      Print (L"  Its firmware files are missing from the card (folder \\aic8800d80). Remake the card with the\n");
      Print (L"  card maker (version 1.0.0 or newer), or connect an Ethernet cable and press Esc.\n");
    }

    UiColor (UiNormal);
  }

  for (I = 0; I < mListCount; I++) {
    UiColor ((mList[I].Security == A733_WIFI_SECURITY_UNSUPPORTED) ? UiDim : UiStrong);
    Print (L"    %2u.", (UINT32)(I + 1));
    UiColor ((mList[I].Security == A733_WIFI_SECURITY_UNSUPPORTED) ? UiDim : UiAccent);
    Print (L" %-32a", mList[I].Ssid);
    UiColor (UiDim);
    Print (
      L" %s %a\n",
      SignalBars (mList[I].Rssi),
      (mList[I].Security == A733_WIFI_SECURITY_OPEN) ? "open" :
      (mList[I].Security == A733_WIFI_SECURITY_WPA2_PSK) ? "" : "not supported"
      );
    UiColor (UiNormal);
    WifiRow (&mList[I], I);
  }

  if (mListCount == 0) {
    Print (L"    (no networks found)\n");
  }

  return mListCount;
}

EFI_STATUS
WifiJoinNumber (
  IN  UINTN  Number,
  OUT CHAR8  *Why,
  IN  UINTN  WhySize
  )
{
  A733_WIFI_PROTOCOL  *Wifi;
  A733_WIFI_NETWORK   *Net;
  CHAR8               Pass[64];
  CHAR8               Heading[80];
  CHAR8               Busy[80];
  CHAR8               Bad[120];
  EFI_STATUS          Status;
  UINT64              Start;
  INSTALLOS_CTX       Ctx;

  Why[0] = '\0';
  if (EFI_ERROR (gBS->LocateProtocol (&gA733WifiProtocolGuid, NULL, (VOID **)&Wifi)) || (Number < 1) || (Number > mListCount)) {
    return EFI_NOT_FOUND;
  }

  Net = &mList[Number - 1];
  if (Net->Security == A733_WIFI_SECURITY_UNSUPPORTED) {
    Print (L"  This network uses a security type the firmware cannot join (WPA3-only, enterprise or WEP).\n");
    AsciiSPrint (Why, WhySize, "The firmware cannot join \"%a\" (its security type). Pick another.", Net->Ssid);
    return EFI_UNSUPPORTED;
  }

  AsciiSPrint (Heading, sizeof (Heading), "Connect to %a", Net->Ssid);
  AsciiSPrint (Busy, sizeof (Busy), "Connecting to %a...", Net->Ssid);
  Bad[0] = '\0';
  for ( ; ; ) {
    Pass[0] = '\0';
    if (Net->Security == A733_WIFI_SECURITY_WPA2_PSK) {
      Print (L"  Password for \"%a\" (Esc to go back): ", Net->Ssid);
      if (!UiAskSecret (Heading, "WPA2 Personal. A password has 8 to 63 characters.", Bad, (BOOLEAN)(Bad[0] != '\0'), Busy, &mWifiItem[Number - 1], Pass, sizeof (Pass))) {
        return EFI_ABORTED;
      }

      if ((AsciiStrLen (Pass) < 8) || (AsciiStrLen (Pass) > 63)) {
        ZeroMem (Pass, sizeof (Pass));
        Print (L"  A Wi-Fi password has 8 to 63 characters.\n");
        AsciiStrCpyS (Bad, sizeof (Bad), "A Wi-Fi password has 8 to 63 characters.");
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
      AsciiStrCpyS (Bad, sizeof (Bad), "The network did not accept that password. Check it and try again.");
      continue;
    }

    Print (L"  Could not connect (%r). Move closer to the router, or pick the network again.\n", Status);
    UiColor (UiNormal);
    AsciiSPrint (Why, WhySize, "Could not connect to \"%a\". Move closer to the router, or pick it again.", Net->Ssid);
    return Status;
  }
}

/**
  The interactive Wi-Fi step (text mode; the graphical Network screen drives WifiScanList and WifiJoinNumber
  itself).

  @retval EFI_SUCCESS    Joined; the Wi-Fi interface reports a link.
  @retval EFI_ABORTED    The user pressed Esc (to use a cable instead).
  @retval EFI_NOT_FOUND  This firmware has no Wi-Fi driver.
**/
EFI_STATUS
WifiJoinInteractive (
  VOID
  )
{
  A733_WIFI_PROTOCOL  *Wifi;
  CONST BYAI_UI_ITEM  *Items;
  UINTN               Count;
  UINTN               Choice;
  CHAR8               Sub[120];
  CHAR8               Why[120];
  EFI_STATUS          Status;
  UI_PICK             Picked;
  BOOLEAN             Rescan;

  if (EFI_ERROR (gBS->LocateProtocol (&gA733WifiProtocolGuid, NULL, (VOID **)&Wifi))) {
    return EFI_NOT_FOUND;
  }

  Count = 0;
  for (Rescan = TRUE; ; ) {
    if (Rescan) {
      Count = WifiScanList (&Items, &Status);
      if (Count == 0) {
        AsciiStrCpyS (Sub, sizeof (Sub), "No networks found. Press R to look again, or Esc to use a cable.");
      } else {
        AsciiSPrint (Sub, sizeof (Sub), "No network cable is connected. %u network%a found.", (UINT32)Count, (Count == 1) ? "" : "s");
      }

      Rescan = FALSE;
    }

    Print (L"\n  Type the number of your network, R to look again, or Esc to use a cable instead: ");
    Picked = UiPick (BYAI_UI_STEP_NETWORK, "Connect to Wi-Fi", Sub, Items, Count, TRUE, NULL, &Choice);
    if (Picked == UiPickEsc) {
      LogEvent ("WIFI_JOIN", "CANCELLED", EFI_ABORTED, NULL);
      return EFI_ABORTED;
    }

    if (Picked == UiPickRescan) {
      Rescan = TRUE;
      continue;
    }

    if (Picked != UiPickChosen) {
      Print (L"  Please type a number from 1 to %u.\n", (UINT32)Count);
      continue;
    }

    Status = WifiJoinNumber (Choice, Why, sizeof (Why));
    if (!EFI_ERROR (Status)) {
      return EFI_SUCCESS;
    }

    if (Why[0] != '\0') {
      AsciiStrCpyS (Sub, sizeof (Sub), Why);
    }
  }
}
