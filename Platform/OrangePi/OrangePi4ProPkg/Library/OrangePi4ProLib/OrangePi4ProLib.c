/** @file
  Minimal ArmPlatformLib for Orange Pi 4 Pro (A733).

  Provides the board-specific callbacks required by ArmPlatformPkg/PrePi.
  Most values come from PCDs; this file only handles the few that must be
  coded in C (MPIDR parsing, memory descriptor table).

  Copyright (c) 2024, carpi-os contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/ArmLib.h>
#include <Library/ArmPlatformLib.h>
#include <Library/DebugLib.h>
#include <Library/PcdLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>

#include <A733.h>

// ---------------------------------------------------------------------------
// Core presence
// A733 DynamIQ FLAT topology (confirmed from live DTB, cpu@N nodes):
//   Each core is the sole member of its own Aff1 group (DynamIQ style).
//   cpu@0   → A55, MPIDR Aff1=0, Aff0=0 → position 0
//   cpu@100 → A55, MPIDR Aff1=1, Aff0=0 → position 1
//   cpu@200 → A55, MPIDR Aff1=2, Aff0=0 → position 2
//   cpu@300 → A55, MPIDR Aff1=3, Aff0=0 → position 3
//   cpu@400 → A55, MPIDR Aff1=4, Aff0=0 → position 4
//   cpu@500 → A55, MPIDR Aff1=5, Aff0=0 → position 5
//   cpu@600 → A76, MPIDR Aff1=6, Aff0=0 → position 6
//   cpu@700 → A76, MPIDR Aff1=7, Aff0=0 → position 7
// Aff0 is always 0.  Position == Aff1.
// Boot core: A55 core 0 (MPIDR = 0x00000000)
// ---------------------------------------------------------------------------
UINTN
ArmPlatformGetCorePosition (
  IN UINTN MpId
  )
{
  // In the flat DynamIQ layout the position is simply the Aff1 field.
  return (MpId >> 8) & 0xFF;
}

UINTN
ArmPlatformGetPrimaryCoreMpId (VOID)
{
  // Boot on A55 core 0 (Aff1=0, Aff0=0) — confirmed from DTS topology
  return 0x00000000;
}

UINTN
ArmPlatformIsPrimaryCore (
  IN UINTN MpId
  )
{
  return (UINTN)((MpId & 0xFFFFFF) == ArmPlatformGetPrimaryCoreMpId ());
}

// ---------------------------------------------------------------------------
// Called from PrePi SEC before memory is initialized.
// TF-A / U-Boot SPL already initialized DRAM; nothing to do here.
// ---------------------------------------------------------------------------
RETURN_STATUS
ArmPlatformInitialize (
  IN UINTN MpId
  )
{
  return RETURN_SUCCESS;
}

// ---------------------------------------------------------------------------
// Virtual memory map passed to ArmConfigureMmu() in SEC.
// ---------------------------------------------------------------------------
ARM_MEMORY_REGION_DESCRIPTOR  gVirtualMemoryTable[] = {
  // DRAM (cached, normal memory) — 4 GB on this Orange Pi 4 Pro (boot0: 4096 M)
  {
    .PhysicalBase = A733_DRAM_BASE,
    .VirtualBase  = A733_DRAM_BASE,
    .Length       = 0x100000000UL,                // 4 GB (matches PcdSystemMemorySize)
    .Attributes   = ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK,
  },
  // Device registers (UART, GIC, CCU, PIO …)
  {
    .PhysicalBase = 0x00000000UL,
    .VirtualBase  = 0x00000000UL,
    .Length       = 0x40000000UL,                 // 1 GB device space
    .Attributes   = ARM_MEMORY_REGION_ATTRIBUTE_DEVICE,
  },
  // End of table
  { 0, 0, 0, 0 },
};

//
// DRAM size as measured by boot0 at this power-on.
//
// boot0 trains the DRAM and writes its parameter block into the header of
// the image it loads at 0x4A000000 (our SPI-release item, or vendor U-Boot):
// +0x04 "uboot" magic, +0x30 DRAM clock (MHz), +0x34 DRAM type
// (8 = LPDDR4, 9 = LPDDR5), +0x48 para1, +0x4C para2, whose bits [31:16]
// are the size in MB (boot0 prints "DRAM SIZE =4096 MBytes ...
// para2 = 10001001"). Verified on hardware by dumping the item header.
//
// Only trusted when the header is clearly boot0's. Anything else (e.g. an
// image copied to 0x4A000000 after boot0 ran) falls back to the
// PcdSystemMemorySize boot window, which every variant has (4 GB).
//
UINT64
A733DramSizeFromBoot0 (
  VOID
  )
{
  volatile UINT32  *Hdr = (volatile UINT32 *)(UINTN)0x4A000000;
  UINT32           Type;
  UINT32           Mb;

  if ((Hdr[1] != 0x6F6F6275) || ((Hdr[2] & 0xFF) != 0x74)) {      // "uboo" "t"
    return PcdGet64 (PcdSystemMemorySize);
  }
  Type = Hdr[0x34 / 4];
  Mb   = Hdr[0x4C / 4] >> 16;
  if ((Type < 3) || (Type > 9) || (Mb < 1024) || (Mb > 16384) || ((Mb % 512) != 0)) {
    return PcdGet64 (PcdSystemMemorySize);
  }
  return (UINT64)Mb << 20;
}

//
// Is the DRAM boot0 reported above the boot window real, or does the physical
// map wrap? Radxa's boot0 on a 4 GB Cubie A7A (V0.601) reports 6144 MB, and the
// "extra" 2 GB is the first 2 GB again: 0x140000000 reads and writes 0x40000000
// (proven under Linux with mem=4G + /dev/mem, 2026-12-06). Handing that to the
// OS makes it overwrite itself.
//
// Test: one word LoAddr inside the window and the word exactly one window
// (4 GB) above it. Write different values to both; if the high write lands on
// the low word, the memory wraps and only the window is real. Both words are
// saved and restored. Runs before InitMmu: MMU and data cache are off, so every
// access goes straight to DRAM (no cache aliasing) and only this core runs.
// LoAddr = base + 512 MB (0x60000000): nothing lives there this early (FD at
// 0x41000000, TF-A 0x48000000, boot0 header 0x4A000000, PrePi stack and HOBs at
// the top of the window). With the MMU already on we cannot test safely, so the
// window size is used.
//
STATIC
BOOLEAN
A733DramAboveWindowIsReal (
  IN UINT64  Dram
  )
{
  UINT64            Window = PcdGet64 (PcdSystemMemorySize);
  UINTN             LoAddr = (UINTN)(PcdGet64 (PcdSystemMemoryBase) + SIZE_512MB);
  UINTN             HiAddr = LoAddr + (UINTN)Window;
  volatile UINT32   *Lo;
  volatile UINT32   *Hi;
  UINT32            SavedLo;
  UINT32            SavedHi;
  BOOLEAN           Wraps;

  if (ArmMmuEnabled ()) {
    DEBUG ((DEBUG_ERROR, "DRAM: MMU already on, cannot test memory above %lu MB - using %lu MB\n",
            Window >> 20, Window >> 20));
    return FALSE;
  }
  if ((UINT64)HiAddr + sizeof (UINT32) > PcdGet64 (PcdSystemMemoryBase) + Dram) {
    return FALSE;                 // reported extra RAM too small to hold the probe word: do not trust it
  }

  Lo      = (volatile UINT32 *)LoAddr;
  Hi      = (volatile UINT32 *)HiAddr;
  SavedLo = *Lo;
  SavedHi = *Hi;
  *Lo     = 0xA7330F00;
  ArmDataSynchronizationBarrier ();
  *Hi     = 0xA7330FFF;
  ArmDataSynchronizationBarrier ();
  Wraps   = (*Lo != 0xA7330F00);
  if (!Wraps) {
    *Hi = SavedHi;
  }
  *Lo = SavedLo;                  // restore last: when the map wraps, Lo and Hi are the same word
  ArmDataSynchronizationBarrier ();

  if (Wraps) {
    DEBUG ((DEBUG_ERROR, "DRAM: boot0 reported %lu MB, but 0x%lx is 0x%lx again (map wraps every %lu MB) - "
            "using %lu MB\n", Dram >> 20, (UINT64)HiAddr, (UINT64)LoAddr, Window >> 20, Window >> 20));
  }
  return !Wraps;
}

VOID
ArmPlatformGetVirtualMemoryMap (
  OUT ARM_MEMORY_REGION_DESCRIPTOR  **VirtualMemoryMap
  )
{
  //
  // Map all the DRAM boot0 found (8/16 GB boards extend past 0x140000000).
  // EDK2 itself stays inside the PcdSystemMemorySize window; the extra RAM
  // is handed to the OS by MemoryInitPeiLib - but only after checking that
  // it is real (see A733DramAboveWindowIsReal).
  //
  UINT64  Dram = A733DramSizeFromBoot0 ();

  if ((Dram > PcdGet64 (PcdSystemMemorySize)) && !A733DramAboveWindowIsReal (Dram)) {
    Dram = PcdGet64 (PcdSystemMemorySize);
  }

  if (Dram > gVirtualMemoryTable[0].Length) {
    gVirtualMemoryTable[0].Length = Dram;
  }
  *VirtualMemoryMap = gVirtualMemoryTable;
}
