/** @file
  El2Probe: does the vendor BL31's SiP call 0x8000ff40 ("run OS at EL2") enter a given address at EL2?

  Copies a 172-byte position-independent routine to memory below 4 GB, cleans it to the point of coherency (the
  routine runs with the MMU and caches off), and asks BL31 to enter it (SMC32 0x8000ff40: x1 = entry, x2 = x0 at the
  entry, x3 = 1 = AArch64). The routine prints "EL2PROBE: routine entered at EL<n>" on UART0 and resets the board
  through PSCI SYSTEM_RESET, so nothing is left in a half state. If the SMC returns, the call is not there.

  "El2Probe boot <fd file>" goes one step further, without writing anything to a disk: it reads a firmware image
  (the patched .fd, built for 0x41000000) from the volume it was started from, exits boot services like an OS loader
  (so USB DMA stops), and asks BL31 to enter a second routine at EL2 that copies the image to 0x41000000 and starts
  it there. The whole chain (EDK2, GRUB, Linux) then runs at EL2 from RAM; the next power-on is back at EL1.

  Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/UefiLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/ArmSmcLib.h>
#include <Library/ArmLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/ShellParameters.h>
#include <Protocol/SimpleFileSystem.h>
#include <Guid/FileInfo.h>

STATIC CONST UINT32  mRoutine[] = {
  0xd2a04a09, 0x1000030a, 0x3840154b, 0x340000ab, 0xb940152c, 0x362fffec,
  0xb900012b, 0x17fffffb, 0xd5384241, 0xd3420c21, 0x1100c02b, 0xb940152c,
  0x362fffec, 0xb900012b, 0x5000026a, 0x3840154b, 0x340000ab, 0xb940152c,
  0x362fffec, 0xb900012b, 0x17fffffb, 0x52800120, 0x72b08000, 0xd4000003,
  0x14000000, 0x4c450a0d, 0x4f525032, 0x203a4542, 0x74756f72, 0x20656e69,
  0x65746e65, 0x20646572, 0x45207461, 0x0a0d004c, 0x50324c45, 0x45424f52,
  0x6572203a, 0x74746573, 0x20676e69, 0x6f726874, 0x20686775, 0x49435350,
  0x00000a0d,
};

STATIC CONST UINT32  mBootRoutine[] = {
  0xaa0003f3, 0xd2a04a09, 0x100005aa, 0x94000021, 0xd5384241, 0xd3420c21,
  0x1100c02b, 0x94000024, 0x3000056a, 0x9400001b, 0xa9403a6d, 0xf9400a6f,
  0xaa0e03f0, 0xaa0f03f1, 0xa8c10da2, 0xa8810dc2, 0xf10041ef, 0x54ffffac,
  0xd5033f9f, 0x8b110211, 0xd5087630, 0x91010210, 0xeb11021f, 0x54ffffa3,
  0xd5033f9f, 0xd508751f, 0xd5033f9f, 0xd5033fdf, 0x1000042a, 0x94000007,
  0xf9400669, 0xaa1f03e0, 0xaa1f03e1, 0xaa1f03e2, 0xaa1f03e3, 0xd61f0120,
  0x3840154b, 0x340000ab, 0xaa1e03f2, 0x94000004, 0xaa1203fe, 0x17fffffb,
  0xd65f03c0, 0xb940152c, 0x362fffec, 0xb900012b, 0xd65f03c0, 0x4c450a0d,
  0x4f4f4232, 0x61203a54, 0x4c452074, 0x63202c00, 0x6979706f, 0x7420676e,
  0x66206568, 0x776d7269, 0x20657261, 0x30206f74, 0x30313478, 0x30303030,
  0x000a0d30, 0x42324c45, 0x3a544f4f, 0x61747320, 0x6e697472, 0x74692067,
  0x20746120, 0x0d324c45, 0x0000000a,
};

#define FD_BASE  0x41000000

/**
  Read FileName from the volume this app came from into pages below 4 GB (and above the FD's own range).
**/
STATIC
EFI_STATUS
ReadFd (
  IN  EFI_HANDLE            ImageHandle,
  IN  CONST CHAR16          *FileName,
  OUT EFI_PHYSICAL_ADDRESS  *Buf,
  OUT UINTN                 *Size
  )
{
  EFI_LOADED_IMAGE_PROTOCOL        *Li;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  UINT8                            InfoBuf[SIZE_OF_EFI_FILE_INFO + 512];
  UINTN                            InfoSize;
  EFI_STATUS                       Status;

  Status = gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Li);
  if (!EFI_ERROR (Status)) {
    Status = gBS->HandleProtocol (Li->DeviceHandle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
  }

  if (!EFI_ERROR (Status)) {
    Status = Fs->OpenVolume (Fs, &Root);
  }

  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = Root->Open (Root, &File, (CHAR16 *)FileName, EFI_FILE_MODE_READ, 0);
  Root->Close (Root);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  InfoSize = sizeof (InfoBuf);
  Status   = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, InfoBuf);
  if (!EFI_ERROR (Status)) {
    *Size  = (UINTN)((EFI_FILE_INFO *)InfoBuf)->FileSize;
    *Buf   = 0xFFFFFFFF;
    Status = gBS->AllocatePages (AllocateMaxAddress, EfiLoaderData, EFI_SIZE_TO_PAGES (*Size) + 1, Buf);
  }

  if (!EFI_ERROR (Status)) {
    ZeroMem ((VOID *)(UINTN)*Buf, EFI_PAGES_TO_SIZE (EFI_SIZE_TO_PAGES (*Size) + 1));
    Status = File->Read (File, Size, (VOID *)(UINTN)*Buf);
  }

  File->Close (File);
  return Status;
}

STATIC
EFI_STATUS
BootAtEl2 (
  IN EFI_HANDLE    ImageHandle,
  IN CONST CHAR16  *FileName
  )
{
  EFI_PHYSICAL_ADDRESS   Fd;
  EFI_PHYSICAL_ADDRESS   Code;
  UINTN                  FdSize;
  UINT64                 *Params;
  EFI_MEMORY_DESCRIPTOR  *Map;
  UINTN                  MapSize;
  UINTN                  MapKey;
  UINTN                  DescSize;
  UINT32                 DescVer;
  ARM_SMC_ARGS           Args;
  EFI_STATUS             Status;
  UINTN                  Try;

  Status = ReadFd (ImageHandle, FileName, &Fd, &FdSize);
  if (EFI_ERROR (Status) || (FdSize < SIZE_1MB) || (FdSize > SIZE_16MB)) {
    Print (L"El2Probe: cannot read %s (%r, %lu bytes)\n", FileName, Status, (UINT64)FdSize);
    return EFI_LOAD_ERROR;
  }

  if ((Fd < FD_BASE + SIZE_16MB) && (Fd + FdSize > FD_BASE)) {
    Print (L"El2Probe: the buffer overlaps the firmware's own range\n");
    return EFI_OUT_OF_RESOURCES;
  }

  Code   = 0xFFFFFFFF;
  Status = gBS->AllocatePages (AllocateMaxAddress, EfiLoaderCode, 1, &Code);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  CopyMem ((VOID *)(UINTN)Code, mBootRoutine, sizeof (mBootRoutine));
  Params    = (UINT64 *)(UINTN)(Code + 0x800);              // { src, dst, size } in the same page
  Params[0] = Fd;
  Params[1] = FD_BASE;
  Params[2] = ALIGN_VALUE (FdSize, 16);
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)Code, EFI_PAGE_SIZE);
  InvalidateInstructionCacheRange ((VOID *)(UINTN)Code, EFI_PAGE_SIZE);
  WriteBackDataCacheRange ((VOID *)(UINTN)Fd, ALIGN_VALUE (FdSize, 64));
  Print (L"El2Probe: %s (%lu bytes) at 0x%lx, routine at 0x%lx; exiting boot services, then SMC 0x8000ff40\n",
         FileName, (UINT64)FdSize, Fd, Code);
  gBS->Stall (200000);

  for (Try = 0; Try < 4; Try++) {
    MapSize = 0;
    Map     = NULL;
    Status  = gBS->GetMemoryMap (&MapSize, Map, &MapKey, &DescSize, &DescVer);
    MapSize += 8 * DescSize;
    Map      = AllocatePool (MapSize);
    if (Map == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }

    Status = gBS->GetMemoryMap (&MapSize, Map, &MapKey, &DescSize, &DescVer);
    if (!EFI_ERROR (Status)) {
      Status = gBS->ExitBootServices (ImageHandle, MapKey);
    }

    if (!EFI_ERROR (Status)) {
      break;
    }

    FreePool (Map);
  }

  if (EFI_ERROR (Status)) {
    Print (L"El2Probe: ExitBootServices failed: %r\n", Status);
    return Status;
  }

  //
  // Boot services are gone: no Print from here. The routine reports on UART0.
  //
  ZeroMem (&Args, sizeof (Args));
  Args.Arg0 = 0x8000FF40;
  Args.Arg1 = (UINTN)Code;
  Args.Arg2 = (UINTN)Params;
  Args.Arg3 = 1;
  ArmCallSmc (&Args);
  CpuDeadLoop ();                                           // the call returned: nothing left to return to
  return EFI_DEVICE_ERROR;
}

EFI_STATUS
EFIAPI
El2ProbeMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_PHYSICAL_ADDRESS  Code;
  ARM_SMC_ARGS          Args;
  EFI_STATUS            Status;
  EFI_SHELL_PARAMETERS_PROTOCOL  *Sp;

  Print (L"El2Probe: firmware runs at EL%u\n", (UINT32)(ArmReadCurrentEL () >> 2));
  if (!EFI_ERROR (gBS->HandleProtocol (ImageHandle, &gEfiShellParametersProtocolGuid, (VOID **)&Sp)) &&
      (Sp->Argc == 3) && (StrCmp (Sp->Argv[1], L"boot") == 0))
  {
    return BootAtEl2 (ImageHandle, Sp->Argv[2]);
  }

  Code   = 0xFFFFFFFF;
  Status = gBS->AllocatePages (AllocateMaxAddress, EfiLoaderCode, 1, &Code);
  if (EFI_ERROR (Status)) {
    Print (L"El2Probe: no memory below 4 GB: %r\n", Status);
    return Status;
  }

  CopyMem ((VOID *)(UINTN)Code, mRoutine, sizeof (mRoutine));
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)Code, EFI_PAGE_SIZE);
  InvalidateInstructionCacheRange ((VOID *)(UINTN)Code, EFI_PAGE_SIZE);
  Print (L"El2Probe: routine at 0x%lx, calling SMC 0x8000ff40 (the board resets if it works)\n", Code);
  gBS->Stall (200000);                                   // let the console drain

  ZeroMem (&Args, sizeof (Args));
  Args.Arg0 = 0x8000FF40;
  Args.Arg1 = (UINTN)Code;
  Args.Arg2 = 0;
  Args.Arg3 = 1;
  ArmCallSmc (&Args);

  Print (L"El2Probe: the SMC returned 0x%lx: BL31 has no EL2 run-OS call\n", (UINT64)Args.Arg0);
  gBS->FreePages (Code, 1);
  return EFI_UNSUPPORTED;
}
