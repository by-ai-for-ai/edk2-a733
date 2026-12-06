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
  // DRAM (cached, normal memory). Length is set at boot to the verified size (ArmPlatformGetVirtualMemoryMap)
  {
    .PhysicalBase = A733_DRAM_BASE,
    .VirtualBase  = A733_DRAM_BASE,
    .Length       = 0x40000000UL,                 // 1 GB boot window (PcdSystemMemorySize), replaced at boot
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
// Is all the DRAM boot0 reported real, or does the physical map wrap? Radxa's
// boot0 on a 4 GB Cubie A7A (V0.601) reports 6144 MB, and the "extra" 2 GB is
// the first 2 GB again: 0x140000000 reads and writes 0x40000000 (proven under
// Linux with mem=4G + /dev/mem, 2026-12-06). Handing that to the OS makes it
// overwrite itself. A board with S bytes of DRAM decodes the address bits below
// S only, so the map wraps every S bytes, and S is a power of two (2/4/8/16 GB
// parts; a 6 GB board is real above 4 GB and simply ends at 6 GB).
//
// Test, for Window = 1 GB, 2 GB, 4 GB, ... below the reported size: a grid of
// words below Window and the words exactly Window above them
// (A733DramNotRealAt). If a high write lands on a low word the map wraps or
// folds; if a high word does not read back there is no memory there; either
// way only Window is real. The first (smallest) such window is the real size;
// if none fails, boot0's number stands. Runs before InitMmu: MMU and data cache
// are off, so every access goes straight to DRAM (no cache aliasing).
// The probe words sit 32 MB into each 64 MB block and are saved and restored
// around the test; only this core runs and nothing else touches memory this
// early. TF-A + SCP (0x48000000, 16 MB, secure) is skipped. With the MMU
// already on we cannot test safely, so only the boot window is used.
//
#define A733_PROBE_STEP       SIZE_64MB
#define A733_PROBE_OFFSET     (SIZE_32MB + 0x40)          // inside each 64 MB block
#define A733_PROBE_MAX_WORDS  (SIZE_8GB / SIZE_64MB)      // largest window tested: 8 GB (boards up to 16 GB)
#define A733_TFA_BASE         0x48000000                  // TF-A + SCP (secure, 16 MB): never touched
#define A733_TFA_SIZE         SIZE_16MB

STATIC UINT32  mProbeSavedLo[A733_PROBE_MAX_WORDS];
STATIC UINT32  mProbeSavedHi[A733_PROBE_MAX_WORDS];

//
// Is memory from Window upward NOT real? One word per 64 MB block below Window
// (Lo, all already verified by the smaller windows) and the word exactly Window
// above each (Hi), all with distinct values; then everything is read back.
// A Lo word that changed: a high write landed in low memory - the map wraps or
// folds (memory controllers fold by dropping or swapping high address bits,
// which keeps the offset inside a 64 MB block, so the grid catches any fold).
// A Hi word that does not read back: nothing is there. Either way only Window
// is real. Every word is saved first and restored, Hi before Lo (when the map
// folds they are the same words). Hi words past the reported end are skipped.
//
STATIC
BOOLEAN
A733DramNotRealAt (
  IN  UINT64   Window,
  IN  UINT64   Dram,
  OUT BOOLEAN  *Folded
  )
{
  UINT64           Base   = PcdGet64 (PcdSystemMemoryBase);
  UINTN            Words  = (UINTN)(Window / A733_PROBE_STEP);
  BOOLEAN          LoBad  = FALSE;
  BOOLEAN          HiBad  = FALSE;
  UINTN            K;
  UINTN            Pass;
  UINTN            Drain;

  if (Words > A733_PROBE_MAX_WORDS) {
    Words = A733_PROBE_MAX_WORDS;
  }
#define LO(K)    ((volatile UINT32 *)(UINTN)(Base + (K) * A733_PROBE_STEP + A733_PROBE_OFFSET))
#define HI(K)    ((volatile UINT32 *)((UINTN)LO (K) + (UINTN)Window))
#define SKIP(K)  ((((UINT64)(UINTN)LO (K) >= A733_TFA_BASE) && ((UINT64)(UINTN)LO (K) < A733_TFA_BASE + A733_TFA_SIZE)) || \
                  ((UINT64)(UINTN)HI (K) + sizeof (UINT32) > Base + Dram))
  for (K = 0; K < Words; K++) {
    if (!SKIP (K)) {
      mProbeSavedLo[K] = *LO (K);
      mProbeSavedHi[K] = *HI (K);
    }
  }
  for (K = 0; K < Words; K++) {
    if (!SKIP (K)) {
      *LO (K) = 0xA7330000 + (UINT32)K;
    }
  }
  ArmDataSynchronizationBarrier ();
  for (K = 0; K < Words; K++) {
    if (!SKIP (K)) {
      *HI (K) = 0xA733F000 + (UINT32)K;
    }
  }
  ArmDataSynchronizationBarrier ();
  //
  // A barrier is not enough: the DRAM controller orders a read behind a queued
  // write only when both carry the same address, and an aliased Hi/Lo pair does
  // not. Reading Lo straight after writing Hi has returned the old value while
  // the Hi write was still queued (Cubie A7A, 1 boot in 3; the same word read
  // the new value microseconds later). So read the Hi words back many times to
  // drain the queue, and take the verdict from two passes.
  //
  for (Pass = 0; Pass < 2; Pass++) {
    for (Drain = 0; Drain < 64; Drain++) {
      for (K = 0; K < Words; K++) {
        if (!SKIP (K)) {
          (VOID)*HI (K);
        }
      }
    }
    ArmDataSynchronizationBarrier ();
    for (K = 0; K < Words; K++) {
      if (!SKIP (K)) {
        LoBad |= (*LO (K) != 0xA7330000 + (UINT32)K);
        HiBad |= (*HI (K) != 0xA733F000 + (UINT32)K);
      }
    }
  }
  for (K = 0; K < Words; K++) {
    if (!SKIP (K)) {
      *HI (K) = mProbeSavedHi[K];
    }
  }
  ArmDataSynchronizationBarrier ();
  for (K = 0; K < Words; K++) {
    if (!SKIP (K)) {
      *LO (K) = mProbeSavedLo[K];
    }
  }
  ArmDataSynchronizationBarrier ();
#undef LO
#undef HI
#undef SKIP
  *Folded = LoBad;
  return LoBad || HiBad;
}

STATIC
UINT64
A733DramVerifiedSize (
  IN UINT64  Dram
  )
{
  UINT64   BootSize = PcdGet64 (PcdSystemMemorySize);
  UINT64   Window;
  BOOLEAN  Wrapped;

  if (Dram <= BootSize) {
    return Dram;
  }
  if (ArmMmuEnabled ()) {
    DEBUG ((DEBUG_ERROR, "DRAM: MMU already on, cannot test memory above %lu MB - using %lu MB\n",
            BootSize >> 20, BootSize >> 20));
    return BootSize;
  }
  for (Window = BootSize; Window < Dram; Window <<= 1) {
    if (A733DramNotRealAt (Window, Dram, &Wrapped)) {
      DEBUG ((DEBUG_ERROR, "DRAM: boot0 reported %lu MB, but memory from %lu MB up %a - using %lu MB\n",
              Dram >> 20, Window >> 20, Wrapped ? "lands in low memory (the map wraps or folds)" : "does not read back",
              Window >> 20));
      return Window;
    }
  }
  DEBUG ((DEBUG_ERROR, "DRAM: %lu MB (boot0), verified: no wrap and every probe read back above %lu MB\n", Dram >> 20, BootSize >> 20));
  return Dram;
}

VOID
ArmPlatformGetVirtualMemoryMap (
  OUT ARM_MEMORY_REGION_DESCRIPTOR  **VirtualMemoryMap
  )
{
  //
  // Map all the DRAM boot0 found, once verified (1 GB to 16 GB boards).
  // EDK2 itself stays inside the PcdSystemMemorySize window; the extra RAM
  // is handed to the OS by MemoryInitPeiLib - but only after checking that
  // it is real (see A733DramVerifiedSize).
  //
  UINT64  Dram = A733DramVerifiedSize (A733DramSizeFromBoot0 ());

  gVirtualMemoryTable[0].Length = Dram;   // exactly the verified DRAM: never map memory that is not there
  *VirtualMemoryMap = gVirtualMemoryTable;
}
