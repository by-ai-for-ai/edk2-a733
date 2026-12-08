/** @file
  SunxiCeTrngDxe - EFI_RNG_PROTOCOL backed by the Allwinner A733 Crypto Engine TRNG.

  Written from research/a733-ce-trng-facts.md (register facts only, no vendor
  code). The CE runs one hash/RBG task per request: TRNG method with SHA-256
  conditioning, output DMA'd to a buffer below 4 GiB. The driver polls with a
  bounded timeout and never asserts: a failed draw returns EFI_DEVICE_ERROR
  after one CE reset and retry, so a hardware fault cannot hang the boot or the
  Linux EFI stub (which calls GetRNG for its seed and KASLR).

  Algorithms: gEfiRngAlgorithmRaw (also the default, NULL). DxeNetLib accepts
  Raw with PcdEnforceSecureRngAlgorithms = TRUE.

  Health checks on every draw: CE error status, untouched/all-zero output, and
  a continuous test that rejects any 32-byte block equal to the one before it.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/Rng.h>

//
// Main CCU (A733_CCU_BASE) - CE clock, gates and reset.
//
#define CCU_BASE         0x02002000UL
#define CCU_CE_CLK       (CCU_BASE + 0x0AC0)
#define CCU_CE_CLK_ON    (BIT31 | (1U << 24))          // gate, PLL_PERI0 400 MHz, M = 1
#define CCU_CE_BGR       (CCU_BASE + 0x0AC4)
#define CCU_CE_BGR_ON    (BIT0 | BIT1 | BIT16 | BIT17) // bus + sys gates, both resets released
#define CCU_CE_RST       BIT16
#define CCU_MBUS_GATE    (CCU_BASE + 0x05E4)
#define CCU_MBUS_KEY     0x00040302U
#define CCU_MBUS_CE      BIT2

//
// Crypto Engine, non-secure register space.
//
#define CE_BASE          0x04603000UL
#define CE_TSK0          (CE_BASE + 0x00)
#define CE_TSK1          (CE_BASE + 0x04)
#define CE_ICR           (CE_BASE + 0x08)
#define CE_ISR           (CE_BASE + 0x0C)
#define CE_TLR           (CE_BASE + 0x10)
#define CE_ERR           (CE_BASE + 0x18)
#define CE_VER           (CE_BASE + 0x90)
#define CE_LPC           (CE_BASE + 0xD0)
#define CE_LPC_DBL_ENT   BIT1

#define CE_TLR_HASH_RBG  BIT10
#define CE_ISR_FLOW0     0x3U
#define CE_ERR_FLOW0     0xFFU
#define CE_CTL_LPKG      BIT12
#define CE_CTL_IE        BIT16
#define CE_CMD_SHA256    3U
#define CE_CMD_TRNG      (2U << 8)

#define CE_BLOCK         32U        // output granule, and continuous-test block
#define CE_CHUNK         4096U      // bytes per CE task (vendor maximum is 8 KiB)
#define CE_POLL_US       100000U    // one 4 KiB task takes ~12 ms; 100 ms is a hard fault

#pragma pack(1)
typedef struct {
  UINT8     SrcAddr[5];
  UINT8     DstAddr[5];
  UINT8     Pad[2];
  UINT32    SrcLen;
  UINT32    DstLen;               // bytes, multiple of 32
} CE_SG;

typedef struct {
  UINT32    CommCtl;
  UINT32    MainCmd;
  UINT8     DataLen[5];
  UINT8     KeyAddr[5];
  UINT8     IvAddr[5];
  UINT8     Pad;
  CE_SG     Sg[8];
  UINT8     NextSgAddr[5];
  UINT8     NextTaskAddr[5];
  UINT8     Pad2[2];
  UINT32    Reserved[3];
} CE_TASK;
#pragma pack()

STATIC_ASSERT (sizeof (CE_SG) == 20, "CE scatter entry is 20 bytes");
STATIC_ASSERT (sizeof (CE_TASK) == 208, "CE task descriptor is 208 bytes");
STATIC_ASSERT (OFFSET_OF (CE_TASK, Sg) == 24, "scatter list starts at 24");
STATIC_ASSERT (OFFSET_OF (CE_TASK, NextSgAddr) == 184, "next_sg_addr at 184");
STATIC_ASSERT (CE_CHUNK % CE_BLOCK == 0, "chunk is whole blocks");

STATIC CE_TASK  *mTask;          // page below 4 GiB
STATIC UINT8    *mBuf;           // CE_CHUNK bytes below 4 GiB, page aligned
STATIC UINT8    mLastBlock[CE_BLOCK];
STATIC BOOLEAN  mHaveLastBlock;

STATIC
VOID
CeTrngPutAddr40 (
  OUT UINT8   *Dst,
  IN  UINT64  Addr
  )
{
  UINTN  Index;

  for (Index = 0; Index < 5; Index++) {
    Dst[Index] = (UINT8)RShiftU64 (Addr, 8 * Index);
  }
}

/**
  Make sure the CE is clocked and out of reset, and the double entropy source
  is on. Only sets bits; the boot chain normally leaves the CE running.
**/
STATIC
VOID
CeTrngHwOn (
  VOID
  )
{
  if ((MmioRead32 (CCU_CE_CLK) & BIT31) == 0) {
    MmioWrite32 (CCU_CE_CLK, CCU_CE_CLK_ON);
  }

  MmioOr32 (CCU_CE_BGR, CCU_CE_BGR_ON);
  if ((MmioRead32 (CCU_MBUS_GATE) & CCU_MBUS_CE) == 0) {
    MmioWrite32 (CCU_MBUS_GATE, MmioRead32 (CCU_MBUS_GATE) | CCU_MBUS_KEY | CCU_MBUS_CE);
  }

  MmioOr32 (CE_LPC, CE_LPC_DBL_ENT);
}

STATIC
VOID
CeTrngReset (
  VOID
  )
{
  MmioAnd32 (CCU_CE_BGR, ~(UINT32)CCU_CE_RST);
  MicroSecondDelay (10);
  MmioOr32 (CCU_CE_BGR, CCU_CE_RST);
  MicroSecondDelay (10);
  CeTrngHwOn ();           // the entropy-source bit does not survive a reset
}

/**
  One CE TRNG task: Len bytes (multiple of CE_BLOCK, <= CE_CHUNK) into mBuf.
**/
STATIC
EFI_STATUS
CeTrngTask (
  IN UINT32  Len
  )
{
  UINT32  Waited;
  UINT32  Isr;
  UINT32  Err;
  UINT32  Index;
  UINT8   Or;
  UINT8   And;

  ZeroMem (mTask, sizeof (*mTask));
  mTask->CommCtl = CE_CTL_LPKG | CE_CTL_IE;          // flow 0, last package
  mTask->MainCmd = CE_CMD_TRNG | CE_CMD_SHA256;
  CeTrngPutAddr40 (mTask->Sg[0].DstAddr, (UINT64)(UINTN)mBuf);
  mTask->Sg[0].DstLen = Len;

  SetMem (mBuf, Len, 0xA5);
  WriteBackInvalidateDataCacheRange (mBuf, Len);
  WriteBackDataCacheRange (mTask, sizeof (*mTask));

  MmioWrite32 (CE_ISR, CE_ISR_FLOW0);
  MmioWrite32 (CE_TSK0, (UINT32)(UINTN)mTask);
  MmioWrite32 (CE_TSK1, (UINT32)RShiftU64 ((UINT64)(UINTN)mTask, 32));
  MmioWrite32 (CE_TLR, CE_TLR_HASH_RBG);

  for (Waited = 0; Waited < CE_POLL_US; Waited += 5) {
    if ((MmioRead32 (CE_ISR) & CE_ISR_FLOW0) != 0) {
      break;
    }

    MicroSecondDelay (5);
  }

  Isr = MmioRead32 (CE_ISR);
  Err = MmioRead32 (CE_ERR);
  MmioWrite32 (CE_ISR, CE_ISR_FLOW0);
  InvalidateDataCacheRange (mBuf, Len);

  if ((Isr & CE_ISR_FLOW0) == 0) {
    DEBUG ((DEBUG_ERROR, "SunxiCeTrng: task timed out (ISR 0x%x ERR 0x%x)\n", Isr, Err));
    return EFI_TIMEOUT;
  }

  if ((Err & CE_ERR_FLOW0) != 0) {
    DEBUG ((DEBUG_ERROR, "SunxiCeTrng: CE error 0x%x\n", Err));
    return EFI_DEVICE_ERROR;
  }

  //
  // Untouched (still 0xA5 everywhere) or stuck at all-zero / all-one output.
  //
  Or  = 0x00;
  And = 0xFF;
  for (Index = 0; Index < Len; Index++) {
    Or  |= (UINT8)(mBuf[Index] ^ 0xA5);
    And &= mBuf[Index];
  }

  if ((Or == 0) || (And == 0xFF)) {
    DEBUG ((DEBUG_ERROR, "SunxiCeTrng: output not written or stuck\n"));
    return EFI_DEVICE_ERROR;
  }

  Or = 0;
  for (Index = 0; Index < Len; Index++) {
    Or |= mBuf[Index];
  }

  if (Or == 0) {
    DEBUG ((DEBUG_ERROR, "SunxiCeTrng: all-zero output\n"));
    return EFI_DEVICE_ERROR;
  }

  //
  // Continuous test: no 32-byte block may repeat the block before it.
  //
  for (Index = 0; Index < Len; Index += CE_BLOCK) {
    if (mHaveLastBlock && (CompareMem (mLastBlock, mBuf + Index, CE_BLOCK) == 0)) {
      DEBUG ((DEBUG_ERROR, "SunxiCeTrng: continuous test failed (repeated block)\n"));
      return EFI_DEVICE_ERROR;
    }

    CopyMem (mLastBlock, mBuf + Index, CE_BLOCK);
    mHaveLastBlock = TRUE;
  }

  return EFI_SUCCESS;
}

/**
  Fill Output with Length random bytes, one reset-and-retry per failed task.
**/
STATIC
EFI_STATUS
CeTrngRead (
  OUT UINT8  *Output,
  IN  UINTN  Length
  )
{
  EFI_STATUS  Status;
  EFI_TPL     OldTpl;
  BOOLEAN     Raised;
  UINTN       Chunk;
  UINT32      TaskLen;

  //
  // Serialise CE use at TPL_NOTIFY, without ever lowering the caller's TPL
  // (RaiseTPL to a lower level asserts).
  //
  OldTpl = gBS->RaiseTPL (TPL_HIGH_LEVEL);
  gBS->RestoreTPL (OldTpl);
  Raised = (BOOLEAN)(OldTpl < TPL_NOTIFY);
  if (Raised) {
    gBS->RaiseTPL (TPL_NOTIFY);
  }

  Status = EFI_SUCCESS;
  MmioOr32 (CE_LPC, CE_LPC_DBL_ENT);   // cheap; survives anything else having reset the CE

  while (Length > 0) {
    Chunk   = MIN (Length, (UINTN)CE_CHUNK);
    TaskLen = (UINT32)ALIGN_VALUE (Chunk, CE_BLOCK);

    Status = CeTrngTask (TaskLen);
    if (EFI_ERROR (Status)) {
      CeTrngReset ();
      Status = CeTrngTask (TaskLen);
      if (EFI_ERROR (Status)) {
        break;
      }
    }

    CopyMem (Output, mBuf, Chunk);
    Output += Chunk;
    Length -= Chunk;
  }

  ZeroMem (mBuf, CE_CHUNK);                             // do not leave handed-out bytes behind
  if (Raised) {
    gBS->RestoreTPL (OldTpl);
  }

  return EFI_ERROR (Status) ? EFI_DEVICE_ERROR : EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
CeTrngGetInfo (
  IN     EFI_RNG_PROTOCOL   *This,
  IN OUT UINTN              *RNGAlgorithmListSize,
  OUT    EFI_RNG_ALGORITHM  *RNGAlgorithmList
  )
{
  if ((This == NULL) || (RNGAlgorithmListSize == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  if (*RNGAlgorithmListSize < sizeof (EFI_RNG_ALGORITHM)) {
    *RNGAlgorithmListSize = sizeof (EFI_RNG_ALGORITHM);
    return EFI_BUFFER_TOO_SMALL;
  }

  if (RNGAlgorithmList == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  CopyGuid (RNGAlgorithmList, &gEfiRngAlgorithmRaw);
  *RNGAlgorithmListSize = sizeof (EFI_RNG_ALGORITHM);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
CeTrngGetRng (
  IN EFI_RNG_PROTOCOL   *This,
  IN EFI_RNG_ALGORITHM  *RNGAlgorithm  OPTIONAL,
  IN UINTN              RNGValueLength,
  OUT UINT8             *RNGValue
  )
{
  if ((This == NULL) || (RNGValueLength == 0) || (RNGValue == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  if ((RNGAlgorithm != NULL) && !CompareGuid (RNGAlgorithm, &gEfiRngAlgorithmRaw)) {
    return EFI_UNSUPPORTED;
  }

  return CeTrngRead (RNGValue, RNGValueLength);
}

STATIC EFI_RNG_PROTOCOL  mCeTrng = { CeTrngGetInfo, CeTrngGetRng };

EFI_STATUS
EFIAPI
SunxiCeTrngDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS            Status;
  EFI_PHYSICAL_ADDRESS  Mem;
  UINT32                Version;
  UINT8                 SelfTest[CE_BLOCK];

  CeTrngHwOn ();
  Version = MmioRead32 (CE_VER);
  if ((Version == 0) || (Version == MAX_UINT32)) {
    DEBUG ((DEBUG_ERROR, "SunxiCeTrng: CE not responding (VER 0x%x), no RNG protocol\n", Version));
    return EFI_DEVICE_ERROR;
  }

  //
  // Descriptor page + output buffer, below 4 GiB for the CE's DMA.
  //
  Mem    = 0xFFFFFFFFULL;
  Status = gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, 1 + EFI_SIZE_TO_PAGES (CE_CHUNK), &Mem);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SunxiCeTrng: no memory below 4 GiB: %r\n", Status));
    return Status;
  }

  mTask = (CE_TASK *)(UINTN)Mem;
  mBuf  = (UINT8 *)(UINTN)(Mem + EFI_PAGE_SIZE);

  //
  // Power-on self test: one block must come back clean before we advertise anything.
  //
  Status = CeTrngRead (SelfTest, sizeof (SelfTest));
  ZeroMem (SelfTest, sizeof (SelfTest));
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SunxiCeTrng: self test failed: %r, no RNG protocol\n", Status));
    gBS->FreePages (Mem, 1 + EFI_SIZE_TO_PAGES (CE_CHUNK));
    return Status;
  }

  Status = gBS->InstallMultipleProtocolInterfaces (&ImageHandle, &gEfiRngProtocolGuid, &mCeTrng, NULL);
  DEBUG ((DEBUG_ERROR, "SunxiCeTrng: CE v0x%08x TRNG ready (Raw, SHA-256 conditioned): %r\n", Version, Status));
  return Status;
}
