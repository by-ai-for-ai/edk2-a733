/** @file
  CeTrngProbe - UEFI Shell test harness for the A733 Crypto Engine TRNG.

  Written from research/a733-ce-trng-facts.md. Runs one TRNG task at a time
  with a bounded poll (never hangs), prints the CE status registers, checks
  that two draws differ, times a 16 KiB draw and runs simple quality checks
  (bit balance, byte chi-square, repeated 32-byte blocks).

  Dev harness only - not part of the firmware volume.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/Rng.h>

#define CCU_BASE          0x02002000UL
#define CCU_CE_CLK        (CCU_BASE + 0x0AC0)
#define CCU_CE_BGR        (CCU_BASE + 0x0AC4)
#define CCU_MBUS_GATE     (CCU_BASE + 0x05E4)
#define CCU_MBUS_KEY      0x00040302U
#define CCU_MBUS_CE       BIT2

#define CE_BASE           0x04603000UL
#define CE_TSK0           (CE_BASE + 0x00)
#define CE_TSK1           (CE_BASE + 0x04)
#define CE_ICR            (CE_BASE + 0x08)
#define CE_ISR            (CE_BASE + 0x0C)
#define CE_TLR            (CE_BASE + 0x10)
#define CE_TSR            (CE_BASE + 0x14)
#define CE_ERR            (CE_BASE + 0x18)
#define CE_VER            (CE_BASE + 0x90)
#define CE_LPC            (CE_BASE + 0xD0)
#define CE_LPC_DBL_ENT    BIT1

#define CE_TLR_HASH_RBG   BIT10
#define CE_ISR_FLOW0      0x3U
#define CE_ERR_FLOW0      0xFFU

#define CE_CTL_LPKG       BIT12
#define CE_CTL_IE         BIT16
#define CE_CMD_SHA256     3U
#define CE_CMD_TRNG       (2U << 8)

#define CE_BLOCK          32U
#define CE_POLL_US        200000U

#pragma pack(1)
typedef struct {
  UINT8     SrcAddr[5];
  UINT8     DstAddr[5];
  UINT8     Pad[2];
  UINT32    SrcLen;
  UINT32    DstLen;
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

STATIC_ASSERT (sizeof (CE_SG) == 20, "CE_SG must be 20 bytes");
STATIC_ASSERT (sizeof (CE_TASK) == 208, "CE_TASK must be 208 bytes");
STATIC_ASSERT (OFFSET_OF (CE_TASK, Sg) == 24, "scatter list at 24");
STATIC_ASSERT (OFFSET_OF (CE_TASK, NextSgAddr) == 184, "next_sg at 184");

STATIC CE_TASK  *mTask;
STATIC UINT8    *mBuf;

STATIC
VOID
PutAddr40 (
  OUT UINT8   *Dst,
  IN  UINT64  Addr
  )
{
  UINTN  Index;

  for (Index = 0; Index < 5; Index++) {
    Dst[Index] = (UINT8)(Addr >> (8 * Index));
  }
}

STATIC
VOID
CeClocksOn (
  VOID
  )
{
  if ((MmioRead32 (CCU_CE_CLK) & BIT31) == 0) {
    MmioWrite32 (CCU_CE_CLK, BIT31 | (1U << 24));     // 400 MHz from PLL_PERI0, M = 1
  }

  MmioOr32 (CCU_CE_BGR, BIT0 | BIT1 | BIT16 | BIT17); // gates on, resets released
  if ((MmioRead32 (CCU_MBUS_GATE) & CCU_MBUS_CE) == 0) {
    MmioWrite32 (CCU_MBUS_GATE, MmioRead32 (CCU_MBUS_GATE) | CCU_MBUS_KEY | CCU_MBUS_CE);
  }

  MmioOr32 (CE_LPC, CE_LPC_DBL_ENT);
}

/**
  Run one TRNG task into mBuf. Len must be a multiple of 32 and <= 4096.
**/
STATIC
EFI_STATUS
CeTrngTask (
  IN  UINT32   Len,
  IN  BOOLEAN  EnableIrq,
  IN  BOOLEAN  Verbose,
  OUT UINT64   *ElapsedUs
  )
{
  UINT32   Isr;
  UINT32   Err;
  UINT32   Waited;
  UINT64   T0;
  UINT32   Index;
  BOOLEAN  Untouched;

  ZeroMem (mTask, sizeof (*mTask));
  mTask->CommCtl = CE_CTL_LPKG | CE_CTL_IE;            // flow 0
  mTask->MainCmd = CE_CMD_TRNG | CE_CMD_SHA256;
  PutAddr40 (mTask->Sg[0].DstAddr, (UINT64)(UINTN)mBuf);
  mTask->Sg[0].DstLen = Len;

  SetMem (mBuf, Len, 0xA5);
  WriteBackInvalidateDataCacheRange (mBuf, Len);
  WriteBackDataCacheRange (mTask, sizeof (*mTask));

  MmioWrite32 (CE_ISR, CE_ISR_FLOW0);
  if (EnableIrq) {
    MmioOr32 (CE_ICR, BIT0);
  }

  T0 = GetPerformanceCounter ();
  MmioWrite32 (CE_TSK0, (UINT32)(UINTN)mTask);
  MmioWrite32 (CE_TSK1, (UINT32)RShiftU64 ((UINT64)(UINTN)mTask, 32));
  MmioWrite32 (CE_TLR, CE_TLR_HASH_RBG);

  for (Waited = 0; Waited < CE_POLL_US; Waited += 10) {
    if ((MmioRead32 (CE_ISR) & CE_ISR_FLOW0) != 0) {
      break;
    }

    MicroSecondDelay (10);
  }

  *ElapsedUs = DivU64x32 (GetTimeInNanoSecond (GetPerformanceCounter () - T0), 1000);
  Isr        = MmioRead32 (CE_ISR);
  Err        = MmioRead32 (CE_ERR);
  InvalidateDataCacheRange (mBuf, Len);

  if (Verbose) {
    Print (
      L"CeTrngProbe: len %u irq %u -> ISR 0x%08x TSR 0x%08x ERR 0x%08x after %lu us\n",
      Len,
      EnableIrq,
      Isr,
      MmioRead32 (CE_TSR),
      Err,
      *ElapsedUs
      );
  }

  MmioWrite32 (CE_ISR, CE_ISR_FLOW0);
  MmioAnd32 (CE_ICR, ~(UINT32)BIT0);

  if ((Isr & CE_ISR_FLOW0) == 0) {
    return EFI_TIMEOUT;
  }

  if ((Err & CE_ERR_FLOW0) != 0) {
    return EFI_DEVICE_ERROR;
  }

  Untouched = TRUE;
  for (Index = 0; Index < Len; Index++) {
    if (mBuf[Index] != 0xA5) {
      Untouched = FALSE;
      break;
    }
  }

  return Untouched ? EFI_NO_RESPONSE : EFI_SUCCESS;
}

STATIC
VOID
Hex (
  IN CONST CHAR16  *Tag,
  IN UINT8         *Data,
  IN UINTN         Len
  )
{
  UINTN  Index;

  Print (L"CeTrngProbe: %s ", Tag);
  for (Index = 0; Index < Len; Index++) {
    Print (L"%02x", Data[Index]);
  }

  Print (L"\n");
}

EFI_STATUS
EFIAPI
CeTrngProbeMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS            Status;
  EFI_PHYSICAL_ADDRESS  Mem;
  BOOLEAN               UseIrq;
  UINT64                Us;
  UINT64                TotalUs;
  UINT8                 First[64];
  STATIC UINT8          Pool[16384];
  UINT32                Hist[256];
  UINT64                Ones;
  UINT64                Chi;
  UINTN                 Index;
  UINTN                 J;
  UINTN                 Repeats;
  UINTN                 Round;
  UINT8                 Byte;
  INT64                 Delta;

  Print (
    L"CeTrngProbe: VER 0x%08x LPC 0x%08x CLK 0x%08x BGR 0x%08x MBUS 0x%08x\n",
    MmioRead32 (CE_VER),
    MmioRead32 (CE_LPC),
    MmioRead32 (CCU_CE_CLK),
    MmioRead32 (CCU_CE_BGR),
    MmioRead32 (CCU_MBUS_GATE)
    );

  Mem    = 0xFFFFFFFFULL;
  Status = gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, 2, &Mem);
  if (EFI_ERROR (Status)) {
    Print (L"CeTrngProbe: AllocatePages below 4G failed: %r\n", Status);
    return Status;
  }

  mTask = (CE_TASK *)(UINTN)Mem;
  mBuf  = (UINT8 *)(UINTN)(Mem + EFI_PAGE_SIZE);
  Print (L"CeTrngProbe: task @0x%lx buf @0x%lx\n", (UINT64)(UINTN)mTask, (UINT64)(UINTN)mBuf);

  CeClocksOn ();
  Print (L"CeTrngProbe: after enable LPC 0x%08x BGR 0x%08x\n", MmioRead32 (CE_LPC), MmioRead32 (CCU_CE_BGR));

  //
  // 1. First draw, polling with the CE interrupt disabled; retry with it enabled.
  //
  UseIrq = FALSE;
  Status = CeTrngTask (64, UseIrq, TRUE, &Us);
  if (Status == EFI_TIMEOUT) {
    UseIrq = TRUE;
    Status = CeTrngTask (64, UseIrq, TRUE, &Us);
  }

  Print (L"CeTrngProbe: draw1 %r (irq-enable needed: %u)\n", Status, UseIrq);
  if (EFI_ERROR (Status)) {
    goto Done;
  }

  Hex (L"draw1", mBuf, 64);
  CopyMem (First, mBuf, 64);

  //
  // 2. Second draw must differ.
  //
  Status = CeTrngTask (64, UseIrq, TRUE, &Us);
  Print (L"CeTrngProbe: draw2 %r\n", Status);
  if (EFI_ERROR (Status)) {
    goto Done;
  }

  Hex (L"draw2", mBuf, 64);
  Print (L"CeTrngProbe: draw1 vs draw2: %a\n", CompareMem (First, mBuf, 64) == 0 ? "IDENTICAL (BAD)" : "differ (good)");

  //
  // 3. 1 MiB in 4 KiB tasks: timing, bit balance and byte chi-square over all of it;
  //    repeated 32-byte blocks within the first 16 KiB.
  //
  TotalUs = 0;
  ZeroMem (Hist, sizeof (Hist));
  Ones = 0;
  for (Round = 0; Round < 256; Round++) {
    Status = CeTrngTask (4096, UseIrq, FALSE, &Us);
    if (EFI_ERROR (Status)) {
      Print (L"CeTrngProbe: bulk round %u failed: %r\n", (UINT32)Round, Status);
      goto Done;
    }

    TotalUs += Us;
    for (Index = 0; Index < 4096; Index++) {
      Byte = mBuf[Index];
      Hist[Byte]++;
      for (J = 0; J < 8; J++) {
        Ones += (Byte >> J) & 1;
      }
    }

    if (Round < 4) {
      CopyMem (Pool + Round * 4096, mBuf, 4096);
    }
  }

  //
  // 1 MiB: 8388608 bits, ideal 4194304 ones, sigma 1448. Byte bins expect 4096 each.
  //
  Chi = 0;
  for (Index = 0; Index < 256; Index++) {
    Delta = (INT64)Hist[Index] - 4096;
    Chi  += (UINT64)(Delta * Delta);
  }

  Repeats = 0;
  for (Index = 0; Index < sizeof (Pool) / CE_BLOCK; Index++) {
    for (J = Index + 1; J < sizeof (Pool) / CE_BLOCK; J++) {
      if (CompareMem (Pool + Index * CE_BLOCK, Pool + J * CE_BLOCK, CE_BLOCK) == 0) {
        Repeats++;
      }
    }
  }

  {
    INT64  Dev = (INT64)Ones - 4194304;

    Print (
      L"CeTrngProbe: 1 MiB in %lu us | ones %lu of 8388608 (dev %ld, sigma 1448 -> %a) | chi2 %lu.%02lu (255 df, ~200-310 ok) | repeated 32-byte blocks in first 16 KiB %u\n",
      TotalUs,
      Ones,
      Dev,
      ((Dev > 5792) || (Dev < -5792)) ? "BIASED (>4 sigma)" : "ok (<4 sigma)",
      DivU64x32 (Chi, 4096),
      DivU64x32 (MultU64x32 (Chi % 4096, 100), 4096),
      (UINT32)Repeats
      );
  }

  Hex (L"bulk-head", Pool, 32);

  //
  // 4. Reset path: does the double-entropy bit survive a CE reset, and does a draw work after re-arming?
  //
  MmioAnd32 (CCU_CE_BGR, ~(UINT32)BIT16);
  MicroSecondDelay (10);
  MmioOr32 (CCU_CE_BGR, BIT16);
  MicroSecondDelay (10);
  Print (L"CeTrngProbe: after CE reset LPC 0x%08x (vendor says the entropy bit is lost)\n", MmioRead32 (CE_LPC));
  CeClocksOn ();
  Status = CeTrngTask (64, UseIrq, TRUE, &Us);
  Print (L"CeTrngProbe: draw after reset + re-arm: %r (LPC 0x%08x)\n", Status, MmioRead32 (CE_LPC));

  //
  // 5. The driver's EFI_RNG_PROTOCOL.
  //
  {
    EFI_RNG_PROTOCOL   *Rng;
    EFI_RNG_ALGORITHM  Algs[4];
    UINTN              Size;
    STATIC UINT8       Big[5000];
    UINT8              Small[33];
    EFI_GUID           Bogus = { 0x12345678, 0x1234, 0x1234, { 1, 2, 3, 4, 5, 6, 7, 8 } };
    UINTN              NonZero;

    Status = gBS->LocateProtocol (&gEfiRngProtocolGuid, NULL, (VOID **)&Rng);
    Print (L"CeTrngProbe: LocateProtocol(RNG) %r\n", Status);
    if (!EFI_ERROR (Status)) {
      Size   = 0;
      Status = Rng->GetInfo (Rng, &Size, NULL);
      Print (L"CeTrngProbe: GetInfo(size 0) %r size %u\n", Status, (UINT32)Size);
      Size   = sizeof (Algs);
      Status = Rng->GetInfo (Rng, &Size, Algs);
      Print (L"CeTrngProbe: GetInfo %r count %u first %g (Raw %a)\n", Status, (UINT32)(Size / sizeof (EFI_RNG_ALGORITHM)), &Algs[0],
        CompareGuid (&Algs[0], &gEfiRngAlgorithmRaw) ? "yes" : "NO");

      Status = Rng->GetRNG (Rng, NULL, 1, Small);
      Print (L"CeTrngProbe: GetRNG(NULL, 1) %r -> %02x\n", Status, Small[0]);
      Status = Rng->GetRNG (Rng, &gEfiRngAlgorithmRaw, 33, Small);
      Print (L"CeTrngProbe: GetRNG(Raw, 33) %r\n", Status);
      Hex (L"rng33", Small, 33);
      Status = Rng->GetRNG (Rng, NULL, sizeof (Big), Big);
      NonZero = 0;
      for (Index = 0; Index < sizeof (Big); Index++) {
        NonZero += (Big[Index] != 0);
      }

      Print (L"CeTrngProbe: GetRNG(NULL, 5000) %r nonzero %u/5000 head-vs-tail %a\n", Status, (UINT32)NonZero,
        CompareMem (Big, Big + 4968, 32) == 0 ? "IDENTICAL (BAD)" : "differ (good)");
      Hex (L"rng5000-tail", Big + 4968, 32);
      Status = Rng->GetRNG (Rng, &Bogus, 16, Small);
      Print (L"CeTrngProbe: GetRNG(bogus guid) %r (want Unsupported)\n", Status);
      Status = EFI_SUCCESS;
    }
  }

Done:
  gBS->FreePages (Mem, 2);
  Print (L"CeTrngProbe: finished (%r)\n", Status);
  return EFI_SUCCESS;
}
