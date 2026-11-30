/** @file
  A733BootDescriptionLib - give the A733 SD slot a real name in every boot menu.

  SunxiMmcDxe publishes the SD slot under a vendor hardware device path, which the generic boot manager can only call
  "UEFI Misc Device". This NULL-class library registers a description handler that names it "SD card (<size> GB)".

  It is linked into every module that builds boot-option names with its own copy of UefiBootManagerLib (BdsDxe, the
  F11 BootManagerMenuApp and the Setup app): a handler registered in one module is invisible to the others, which is
  why the F11 menu still showed "UEFI Misc Device" while BdsDxe had already named the option "SD card".

  Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/BlockIo.h>

STATIC CONST EFI_GUID  mSunxiMmcDpGuid = {
  0x7b9c3e1a, 0x2d4f, 0x4a6b, { 0x9c, 0x8e, 0x1f, 0x0a, 0x3b, 0x5c, 0x7d, 0x9e }
};

STATIC
CHAR16 *
EFIAPI
A733BootDescription (
  IN EFI_HANDLE    Handle,
  IN CONST CHAR16  *DefaultDescription
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *Dp;
  EFI_BLOCK_IO_PROTOCOL     *BlockIo;
  UINT64                    Gb;
  CHAR16                    *Desc;

  Gb = 0;
  Dp = DevicePathFromHandle (Handle);
  if ((Dp == NULL) || (DevicePathType (Dp) != HARDWARE_DEVICE_PATH) ||
      (DevicePathSubType (Dp) != HW_VENDOR_DP) ||
      !CompareGuid (&((VENDOR_DEVICE_PATH *)Dp)->Guid, &mSunxiMmcDpGuid))
  {
    return NULL;                                  // not ours: keep the default
  }
  if (!EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo))) {
    Gb = DivU64x32 (MultU64x32 (BlockIo->Media->LastBlock + 1, BlockIo->Media->BlockSize), 1024 * 1024 * 1024);
  }
  Desc = AllocateZeroPool (64 * sizeof (CHAR16));
  if (Desc != NULL) {
    UnicodeSPrint (Desc, 64 * sizeof (CHAR16), L"SD card (%lu GB)", Gb);
  }
  return Desc;
}

EFI_STATUS
EFIAPI
A733BootDescriptionLibConstructor (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EfiBootManagerRegisterBootDescriptionHandler (A733BootDescription);
  return EFI_SUCCESS;
}
