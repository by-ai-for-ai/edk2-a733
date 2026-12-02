/** @file
  SunxiSocHandoffDxe - A733 SoC settings the OS expects the bootloader to have made.

  NPU SRAM ownership. After reset the NPU's 512 KB SRAM is mapped to the CPU ("boot mode"; the boot ROM
  and boot0 run from it). SYS_CFG SRAM_CTRL_REG2 (0x03000008) bit 1 = 0 hands it to the NPU. Orange Pi's
  U-Boot does this in its board init ("set sram to npu"). No Linux driver does it, so without it the NPU
  accepts jobs and never finishes them, under Allwinner's VIPLite driver and mainline etnaviv alike.
  Verified on an Orange Pi 4 Pro: with the bit set, VIPLite's ShuffleNetV2 sample times out ("FE, SH, NN
  not idle"); with it clear it runs in 2.9 ms, and etnaviv NN jobs complete.

  Nothing in this firmware uses that SRAM after boot0 (EDK2 runs from DRAM).

  Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>

#define A733_SYSCFG_SRAM_CTRL_REG2   0x03000008UL
#define SRAM_CTRL2_NPU_SRAM_TO_CPU   BIT1

EFI_STATUS
EFIAPI
SunxiSocHandoffEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  UINT32  Before;

  Before = MmioRead32 (A733_SYSCFG_SRAM_CTRL_REG2);
  MmioAnd32 (A733_SYSCFG_SRAM_CTRL_REG2, ~(UINT32)SRAM_CTRL2_NPU_SRAM_TO_CPU);
  DEBUG ((DEBUG_ERROR, "SunxiSocHandoff: NPU SRAM to NPU: SRAM_CTRL_REG2 0x%08x -> 0x%08x\n",
    Before, MmioRead32 (A733_SYSCFG_SRAM_CTRL_REG2)));

  return EFI_SUCCESS;
}
