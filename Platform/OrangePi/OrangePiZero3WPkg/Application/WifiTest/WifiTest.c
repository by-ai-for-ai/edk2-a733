// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  WifiTest: scan with A733_WIFI_PROTOCOL, join the network named in \aicfw\wifi.bin with its PMK, print the
  network handle's MAC and link state. The key is never printed.
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/A733Wifi.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/SimpleNetwork.h>
#include <Guid/FileInfo.h>

STATIC UINT64
Ms (
  VOID
  )
{
  return DivU64x32 (GetTimeInNanoSecond (GetPerformanceCounter ()), 1000000);
}

STATIC EFI_STATUS
ReadKeyFile (
  IN  EFI_HANDLE  Image,
  OUT CHAR8       *Ssid,
  OUT UINT8       *Pmk
  )
{
  EFI_LOADED_IMAGE_PROTOCOL        *Li;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  UINT8                            Buf[65];
  UINTN                            Size;
  EFI_STATUS                       Status;

  Status = gBS->HandleProtocol (Image, &gEfiLoadedImageProtocolGuid, (VOID **)&Li);
  if (!EFI_ERROR (Status)) {
    Status = gBS->HandleProtocol (Li->DeviceHandle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
  }

  if (!EFI_ERROR (Status)) {
    Status = Fs->OpenVolume (Fs, &Root);
  }

  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = Root->Open (Root, &File, L"\\aicfw\\wifi.bin", EFI_FILE_MODE_READ, 0);
  Root->Close (Root);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Size   = sizeof (Buf);
  Status = File->Read (File, &Size, Buf);
  File->Close (File);
  if (EFI_ERROR (Status) || (Size != 65) || (Buf[0] < 1) || (Buf[0] > 32)) {
    return EFI_VOLUME_CORRUPTED;
  }

  CopyMem (Ssid, Buf + 1, Buf[0]);
  Ssid[Buf[0]] = 0;
  CopyMem (Pmk, Buf + 33, 32);
  ZeroMem (Buf, sizeof (Buf));
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
WifiTestMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  A733_WIFI_PROTOCOL           *Wifi;
  STATIC A733_WIFI_NETWORK     List[32];
  UINTN                        Count;
  UINTN                        I;
  CHAR8                        Ssid[33];
  UINT8                        Pmk[32];
  EFI_STATUS                   Status;
  UINT64                       T0;
  BOOLEAN                      Up;
  EFI_HANDLE                   Nic;
  EFI_SIMPLE_NETWORK_PROTOCOL  *Snp;
  STATIC CONST CHAR8           *Sec[] = { "open", "WPA2", "unsupported" };

  Status = gBS->LocateProtocol (&gA733WifiProtocolGuid, NULL, (VOID **)&Wifi);
  if (EFI_ERROR (Status)) {
    Print (L"WifiTest: no A733 Wi-Fi protocol: %r\n", Status);
    return Status;
  }

  T0     = Ms ();
  Count  = ARRAY_SIZE (List);
  Status = Wifi->Scan (Wifi, List, &Count);
  Print (L"WifiTest: scan %r in %lu ms (first call includes chip bring-up), %u networks\n", Status, Ms () - T0, Count);
  for (I = 0; I < Count; I++) {
    Print (L"  %4d dBm %4u MHz  %-11a %a\n", List[I].Rssi, List[I].FreqMhz, Sec[List[I].Security % 3], List[I].Ssid);
  }

  Status = ReadKeyFile (ImageHandle, Ssid, Pmk);
  if (EFI_ERROR (Status)) {
    Print (L"WifiTest: no \\aicfw\\wifi.bin (%r): scan only\n", Status);
    return EFI_SUCCESS;
  }

  T0     = Ms ();
  Status = Wifi->Connect (Wifi, Ssid, NULL, Pmk);
  ZeroMem (Pmk, sizeof (Pmk));
  Print (L"WifiTest: connect \"%a\": %r in %lu ms\n", Ssid, Status, Ms () - T0);
  Wifi->GetStatus (Wifi, &Up, &Nic, NULL);
  if ((Nic != NULL) && !EFI_ERROR (gBS->HandleProtocol (Nic, &gEfiSimpleNetworkProtocolGuid, (VOID **)&Snp))) {
    Print (L"WifiTest: link %a, interface MAC %02x:%02x:%02x:%02x:%02x:%02x, MediaPresent %u, SNP state %u\n",
           Up ? "up" : "down", Snp->Mode->CurrentAddress.Addr[0], Snp->Mode->CurrentAddress.Addr[1],
           Snp->Mode->CurrentAddress.Addr[2], Snp->Mode->CurrentAddress.Addr[3], Snp->Mode->CurrentAddress.Addr[4],
           Snp->Mode->CurrentAddress.Addr[5], Snp->Mode->MediaPresent, Snp->Mode->State);
  }

  return Status;
}
