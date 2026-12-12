// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  SunxiAic8800Dxe: Wi-Fi for A733 boards with an AIC8800D80 on SMHC1 (Orange Pi Zero 3W).

  At entry the driver only installs A733_WIFI_PROTOCOL; nothing touches the chip until the first Scan() or
  Connect(), because its firmware is read from \aicfw\ on a FAT volume that is only reachable once the boot
  manager has connected the storage. The first call then brings the chip up, installs EFI_SIMPLE_NETWORK_PROTOCOL
  and a MAC device path on a new handle, connects the network stack to it and starts a 10 ms poll timer that
  drains the chip (EAPOL, data, events) whether or not anything above is reading.

  At ExitBootServices the chip is put back into its boot ROM state (reset pulsed, then released), because the OS
  driver does no power sequencing and expects exactly that.
**/

#include "Aic8800Dxe.h"

#define AIC_WIFI_DEVICE_PATH_GUID \
  { 0x5e2a9c41, 0x7b3d, 0x4f08, { 0x9a, 0x61, 0xa7, 0x33, 0x0d, 0x0c, 0x00, 0x03 } }

#pragma pack(1)
typedef struct {
  VENDOR_DEVICE_PATH        Vendor;
  MAC_ADDR_DEVICE_PATH      Mac;
  EFI_DEVICE_PATH_PROTOCOL  End;
} AIC_DEVICE_PATH;
#pragma pack()

BOOLEAN                gAicChipUp;
UINT8                  gAicMac[6];
UINT8                  gAicVif;
UINT8                  gAicStaIdx = 0xFF;
UINT8                  gAicApMac[6];
BOOLEAN                gAicLinkUp;
EFI_HANDLE             gAicNicHandle;
CONST A733_BOARD_DESC  *gAicBoard;
CONST AIC_TRANSPORT    *gAicBus = &gAicSdioBus;    // the entry point picks the board's bus before anything runs

STATIC EFI_HANDLE       mWifiHandle;
STATIC EFI_EVENT        mPollTimer;
STATIC EFI_EVENT        mExitBs;
STATIC BOOLEAN          mChipTouched;
STATIC CHAR8            mJoinedSsid[33];
STATIC BOOLEAN          mWant;               // stay joined to mJoinedSsid (until Disconnect or ExitBootServices)
STATIC BOOLEAN          mWantOpen;
STATIC UINT8            mWantPmk[32];        // kept only while mWant, wiped on Disconnect / ExitBootServices
STATIC UINT64           mNextRejoin;
STATIC UINTN            mRejoinTries;
STATIC AIC_DEVICE_PATH  mDevicePath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 } },
    AIC_WIFI_DEVICE_PATH_GUID
  },
  {
    { MESSAGING_DEVICE_PATH, MSG_MAC_ADDR_DP, { sizeof (MAC_ADDR_DEVICE_PATH), 0 } },
    { { 0 } },
    1                                         // NET_IFTYPE_ETHERNET
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

STATIC INTN  AicBandScore (IN CONST AIC_BSS *B);
STATIC UINT8 AicSecurity (IN CONST AIC_BSS *B);

/**
  The access point dropped us while we want to stay joined: rejoin, from the poll timer, every 2 s; every third try
  scans first (it may have moved channel). Rare, and short (~0.5 s), so it runs in the timer.
**/
STATIC VOID
AicRejoin (
  VOID
  )
{
  UINT64  Now;
  UINTN   I;
  INTN    Best;

  Now = GetTimeInNanoSecond (GetPerformanceCounter ());
  if (Now < mNextRejoin) {
    return;
  }

  mNextRejoin = Now + 2000000000ULL;
  if ((++mRejoinTries % 3) == 0) {
    AicScan ();
  }

  Best = -1;
  for (I = 0; I < gAicBssCount; I++) {
    if ((AsciiStrCmp (gAicBss[I].Net.Ssid, mJoinedSsid) == 0) &&
        (AicSecurity (&gAicBss[I]) == (mWantOpen ? A733_WIFI_SECURITY_OPEN : A733_WIFI_SECURITY_WPA2_PSK)) &&
        ((Best < 0) || (AicBandScore (&gAicBss[I]) > AicBandScore (&gAicBss[Best]))))
    {
      Best = (INTN)I;
    }
  }

  if ((Best >= 0) && !EFI_ERROR (AicJoin (&gAicBss[Best], mWantOpen ? NULL : mWantPmk))) {
    DEBUG ((DEBUG_ERROR, "Aic8800: rejoined after a drop (try %u)\n", mRejoinTries));
    mRejoinTries = 0;
  }
}

STATIC
VOID
EFIAPI
AicPollTimer (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  AicPoll ();
  if (mWant && gAicChipUp && !gAicLinkUp) {
    AicRejoin ();
  }
}

STATIC
VOID
EFIAPI
AicWaitForPacket (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  AicPoll ();
  if (AicRxPending ()) {
    gBS->SignalEvent (Event);
  }
}

/**
  Bring the chip up once and publish the network interface.
**/
STATIC EFI_STATUS
AicEnsureUp (
  VOID
  )
{
  EFI_STATUS  Status;

  if (gAicChipUp) {
    return EFI_SUCCESS;
  }

  if (!AicCryptoInit ()) {
    return EFI_DEVICE_ERROR;
  }

  mChipTouched = TRUE;
  Status       = AicChipBringUp ();
  if (EFI_ERROR (Status)) {
    AicChipResetPulse ();
    return Status;
  }

  gAicChipUp = TRUE;
  AicSnpInitMode ();
  CopyMem (&mDevicePath.Mac.MacAddress, gAicMac, 6);
  Status = gBS->CreateEvent (EVT_NOTIFY_WAIT, TPL_CALLBACK, AicWaitForPacket, NULL, &gAicSnp.WaitForPacket);
  if (!EFI_ERROR (Status)) {
    Status = gBS->InstallMultipleProtocolInterfaces (
                    &gAicNicHandle,
                    &gEfiDevicePathProtocolGuid,
                    &mDevicePath,
                    &gEfiSimpleNetworkProtocolGuid,
                    &gAicSnp,
                    NULL
                    );
  }

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Aic8800: network interface install failed: %r\n", Status));
    return Status;
  }

  gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, AicPollTimer, NULL, &mPollTimer);
  gBS->SetTimer (mPollTimer, TimerPeriodic, EFI_TIMER_PERIOD_MILLISECONDS (10));
  gBS->ConnectController (gAicNicHandle, NULL, NULL, TRUE);
  return EFI_SUCCESS;
}

/**
  On USB the chip leaves the bus when its firmware starts and comes back as a new device; the USB bus driver sees
  that from a timer at TPL_CALLBACK. So a USB chip is brought up before this driver raises the TPL (and only by a
  caller below TPL_CALLBACK). SDIO keeps bringing up under the raised TPL, as before.
**/
STATIC EFI_STATUS
AicEnsureUpEarly (
  VOID
  )
{
  if (gAicChipUp || gAicBus->BlockFramed) {
    return EFI_SUCCESS;
  }

  if (EfiGetCurrentTpl () >= TPL_CALLBACK) {
    return EFI_NOT_READY;
  }

  return AicEnsureUp ();
}

//
// The security a network can be joined with, from its RSN IE and privacy bit.
//
STATIC UINT8
AicSecurity (
  IN CONST AIC_BSS  *B
  )
{
  CONST UINT8  *Ie;
  UINTN        Len;
  UINTN        O;
  UINTN        N;
  UINTN        I;
  BOOLEAN      PairCcmp;
  BOOLEAN      Psk;
  UINT16       Caps;

  if (B->RsnLen == 0) {
    return B->Privacy ? A733_WIFI_SECURITY_UNSUPPORTED : A733_WIFI_SECURITY_OPEN;     // WEP or WPA1-only
  }

  Ie  = B->Rsn;
  Len = B->RsnLen;
  if (Len < 10) {
    return A733_WIFI_SECURITY_UNSUPPORTED;
  }

  O        = 8;
  N        = Ie[O] | (Ie[O + 1] << 8);
  PairCcmp = FALSE;
  Psk      = FALSE;
  for (I = 0, O += 2; (I < N) && (O + 4 <= Len); I++, O += 4) {
    PairCcmp |= (BOOLEAN)(Ie[O + 3] == 4);
  }

  N = (O + 2 <= Len) ? (Ie[O] | (Ie[O + 1] << 8)) : 0;
  for (I = 0, O += 2; (I < N) && (O + 4 <= Len); I++, O += 4) {
    Psk |= (BOOLEAN)(Ie[O + 3] == 2);
  }

  Caps = (O + 2 <= Len) ? (UINT16)(Ie[O] | (Ie[O + 1] << 8)) : 0;
  return ((Ie[7] == 4) && PairCcmp && Psk && ((Caps & BIT6) == 0)) ? A733_WIFI_SECURITY_WPA2_PSK :
         A733_WIFI_SECURITY_UNSUPPORTED;
}

STATIC
EFI_STATUS
EFIAPI
AicWifiScan (
  IN     A733_WIFI_PROTOCOL  *This,
  OUT    A733_WIFI_NETWORK   *List,
  IN OUT UINTN               *Count
  )
{
  EFI_TPL            OldTpl;
  EFI_STATUS         Status;
  UINTN              I;
  UINTN              J;
  UINTN              N;
  A733_WIFI_NETWORK  T;
  UINT8              Sec;

  if ((List == NULL) || (Count == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Status = AicEnsureUpEarly ();
  if (EFI_ERROR (Status)) {
    *Count = 0;
    return Status;
  }

  OldTpl = gBS->RaiseTPL (TPL_CALLBACK);
  Status = AicEnsureUp ();
  if (!EFI_ERROR (Status)) {
    Status = AicScan ();
  }

  N = 0;
  if (!EFI_ERROR (Status)) {
    for (I = 0; I < gAicBssCount; I++) {
      if (gAicBss[I].Net.Ssid[0] == 0) {
        continue;                             // hidden
      }

      for (J = 0; J < N; J++) {
        if (AsciiStrCmp (List[J].Ssid, gAicBss[I].Net.Ssid) == 0) {
          break;
        }
      }

      if (J < N) {
        //
        // One entry per name: its strongest access point that can be joined (a mesh can mix WPA2 and WPA3-only
        // radios under one name); "unsupported" only when none of them can.
        //
        Sec = AicSecurity (&gAicBss[I]);
        if (((Sec != A733_WIFI_SECURITY_UNSUPPORTED) && (List[J].Security == A733_WIFI_SECURITY_UNSUPPORTED)) ||
            (((Sec == A733_WIFI_SECURITY_UNSUPPORTED) == (List[J].Security == A733_WIFI_SECURITY_UNSUPPORTED)) &&
             (gAicBss[I].Net.Rssi > List[J].Rssi)))
        {
          CopyMem (&List[J], &gAicBss[I].Net, sizeof (T));
          List[J].Security = Sec;
        }

        continue;
      }

      if (N < *Count) {
        CopyMem (&List[N], &gAicBss[I].Net, sizeof (T));
        List[N].Security = AicSecurity (&gAicBss[I]);
        N++;
      }
    }

    for (I = 1; I < N; I++) {                 // strongest first
      CopyMem (&T, &List[I], sizeof (T));
      for (J = I; (J > 0) && (List[J - 1].Rssi < T.Rssi); J--) {
        CopyMem (&List[J], &List[J - 1], sizeof (T));
      }

      CopyMem (&List[J], &T, sizeof (T));
    }
  }

  *Count = N;
  gBS->RestoreTPL (OldTpl);
  return Status;
}

//
// Which access point of a name to join: 5 GHz when its signal is decent (above -72 dBm), as phones and Linux do.
// 2.4 GHz is usually crowded (here a dozen networks share one channel) and the firmware's own radio link is HT20
// either way, so the cleaner band wins even when it is somewhat weaker.
//
STATIC INTN
AicBandScore (
  IN CONST AIC_BSS  *B
  )
{
  return (INTN)B->Net.Rssi + (((B->Net.FreqMhz >= 5000) && (B->Net.Rssi > -72)) ? 20 : 0);
}

STATIC
EFI_STATUS
EFIAPI
AicWifiConnect (
  IN A733_WIFI_PROTOCOL  *This,
  IN CONST CHAR8         *Ssid,
  IN CONST CHAR8         *Passphrase  OPTIONAL,
  IN CONST UINT8         *Pmk         OPTIONAL
  )
{
  EFI_TPL     OldTpl;
  EFI_STATUS  Status;
  UINT8       Key[32];
  UINTN       I;
  UINTN       Pass;
  INTN        Best;
  BOOLEAN     Tried[AIC_MAX_NETWORKS];
  BOOLEAN     Seen;
  UINT8       Sec;

  if ((Ssid == NULL) || (Ssid[0] == 0) || (AsciiStrLen (Ssid) > 32)) {
    return EFI_INVALID_PARAMETER;
  }

  Status = AicEnsureUpEarly ();
  if (EFI_ERROR (Status)) {
    return Status;
  }

  OldTpl = gBS->RaiseTPL (TPL_CALLBACK);
  Status = AicEnsureUp ();
  if (EFI_ERROR (Status)) {
    goto Done;
  }

  mWant = FALSE;
  ZeroMem (mWantPmk, sizeof (mWantPmk));
  if (gAicLinkUp) {
    AicLeave ();
    mJoinedSsid[0] = 0;
  }

  ZeroMem (Tried, sizeof (Tried));
  Status = EFI_NOT_FOUND;
  for (Pass = 0; Pass < 3; Pass++) {
    //
    // Pass 0 uses the last scan if it saw the network; otherwise, and after a failed attempt, scan again. Each pass
    // tries the strongest access point of that name not tried yet.
    //
    Best = -1;
    Seen = FALSE;
    for (I = 0; I < gAicBssCount; I++) {
      if (Tried[I] || (AsciiStrCmp (gAicBss[I].Net.Ssid, Ssid) != 0)) {
        continue;
      }

      Seen = TRUE;
      if (AicSecurity (&gAicBss[I]) == A733_WIFI_SECURITY_UNSUPPORTED) {
        continue;                            // e.g. a WPA3-only radio in a mesh that also has WPA2 radios
      }

      if ((Best < 0) || (AicBandScore (&gAicBss[I]) > AicBandScore (&gAicBss[Best]))) {
        Best = (INTN)I;
      }
    }

    if (Best < 0) {
      if (Seen && (Status == EFI_NOT_FOUND)) {
        Status = EFI_UNSUPPORTED;            // the name exists, but only with security this firmware cannot join
      }

      if (Pass == 2) {
        break;
      }

      ZeroMem (Tried, sizeof (Tried));
      if (EFI_ERROR (AicScan ())) {
        Status = EFI_TIMEOUT;
        break;
      }

      continue;
    }

    Tried[Best] = TRUE;
    Sec         = AicSecurity (&gAicBss[Best]);

    if (Sec == A733_WIFI_SECURITY_WPA2_PSK) {
      if (Pmk != NULL) {
        CopyMem (Key, Pmk, 32);
      } else if ((Passphrase == NULL) || !AicDerivePmk (Passphrase, Ssid, Key)) {
        DEBUG ((DEBUG_ERROR, "Aic8800: no key could be made from the password (%u characters)\n", (Passphrase == NULL) ? 0 : (UINT32)AsciiStrLen (Passphrase)));
        Status = EFI_INVALID_PARAMETER;      // a WPA2 network needs a passphrase of 8-63 characters
        break;
      }
    }

    Status = AicJoin (&gAicBss[Best], (Sec == A733_WIFI_SECURITY_WPA2_PSK) ? Key : NULL);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "Aic8800: join attempt %u via %02x:%02x:%02x:%02x:%02x:%02x (%u MHz, %d dBm, %a): %r\n",
              (UINT32)Pass + 1, gAicBss[Best].Net.Bssid[0], gAicBss[Best].Net.Bssid[1], gAicBss[Best].Net.Bssid[2],
              gAicBss[Best].Net.Bssid[3], gAicBss[Best].Net.Bssid[4], gAicBss[Best].Net.Bssid[5],
              gAicBss[Best].Net.FreqMhz, (INT32)gAicBss[Best].Net.Rssi, (Pmk != NULL) ? "key given" : "password typed", Status));
    }
    if (EFI_ERROR (Status)) {
      ZeroMem (Key, sizeof (Key));
    }

    if ((Status != EFI_TIMEOUT) && (Status != EFI_DEVICE_ERROR)) {
      break;                                 // success, or a wrong key (trying elsewhere will not help)
    }
  }

  if (!EFI_ERROR (Status)) {
    AsciiStrCpyS (mJoinedSsid, sizeof (mJoinedSsid), Ssid);
    mWantOpen    = (BOOLEAN)(AicSecurity (&gAicBss[Best]) == A733_WIFI_SECURITY_OPEN);
    mWant        = TRUE;
    mRejoinTries = 0;
    mNextRejoin  = 0;
    if (!mWantOpen) {
      CopyMem (mWantPmk, Key, 32);
    }
  }

Done:
  ZeroMem (Key, sizeof (Key));
  gBS->RestoreTPL (OldTpl);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
AicWifiDisconnect (
  IN A733_WIFI_PROTOCOL  *This
  )
{
  EFI_TPL  OldTpl;

  OldTpl = gBS->RaiseTPL (TPL_CALLBACK);
  mWant  = FALSE;
  ZeroMem (mWantPmk, sizeof (mWantPmk));
  if (gAicChipUp) {
    AicLeave ();
  }

  mJoinedSsid[0] = 0;
  gBS->RestoreTPL (OldTpl);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
AicWifiGetStatus (
  IN  A733_WIFI_PROTOCOL  *This,
  OUT BOOLEAN             *Connected,
  OUT EFI_HANDLE          *NicHandle  OPTIONAL,
  OUT CHAR8               *Ssid       OPTIONAL
  )
{
  if (Connected == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  *Connected = gAicLinkUp;
  if (NicHandle != NULL) {
    *NicHandle = gAicNicHandle;
  }

  if (Ssid != NULL) {
    AsciiStrCpyS (Ssid, 33, gAicLinkUp ? mJoinedSsid : "");
  }

  return EFI_SUCCESS;
}

STATIC A733_WIFI_PROTOCOL  mWifi = {
  1,
  AicWifiScan,
  AicWifiConnect,
  AicWifiDisconnect,
  AicWifiGetStatus
};

STATIC
VOID
EFIAPI
AicExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (mPollTimer != NULL) {
    gBS->SetTimer (mPollTimer, TimerCancel, 0);
  }

  gAicChipUp = FALSE;
  mWant      = FALSE;
  ZeroMem (mWantPmk, sizeof (mWantPmk));
  if (mChipTouched) {
    AicChipResetPulse ();
  }
}

EFI_STATUS
EFIAPI
SunxiAic8800DxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  gAicBoard = A733GetBoardDesc ();
  if (gAicBoard->HasWifiAic8800 && gAicBoard->WifiReset.Present) {
    gAicBus = &gAicSdioBus;
  } else if (gAicBoard->UsbWifiPower.Present) {
    gAicBus = &gAicUsbBus;        // the chip is a USB device (Cubie A7A); SunxiUsbDxe has powered it
  } else {
    return EFI_UNSUPPORTED;
  }

  Status = gBS->InstallMultipleProtocolInterfaces (&mWifiHandle, &gA733WifiProtocolGuid, &mWifi, NULL);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  gBS->CreateEventEx (
         EVT_NOTIFY_SIGNAL,
         TPL_NOTIFY,
         AicExitBootServices,
         NULL,
         &gEfiEventExitBootServicesGuid,
         &mExitBs
         );
  return EFI_SUCCESS;
}
