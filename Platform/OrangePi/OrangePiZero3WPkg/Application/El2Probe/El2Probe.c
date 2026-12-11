/** @file
  El2Probe: does the vendor BL31's SiP call 0x8000ff40 ("run OS at EL2") enter a given address at EL2?

  Copies a 172-byte position-independent routine to memory below 4 GB, cleans it to the point of coherency (the
  routine runs with the MMU and caches off), and asks BL31 to enter it (SMC32 0x8000ff40: x1 = entry, x2 = x0 at the
  entry, x3 = 1 = AArch64). The routine prints "EL2PROBE: routine entered at EL<n>" on UART0 and resets the board
  through PSCI SYSTEM_RESET, so nothing is left in a half state. If the SMC returns, the call is not there.

  Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/UefiLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/ArmSmcLib.h>
#include <Library/ArmLib.h>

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

  Print (L"El2Probe: firmware runs at EL%u\n", (UINT32)(ArmReadCurrentEL () >> 2));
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
