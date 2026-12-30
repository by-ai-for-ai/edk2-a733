/** @file
  Host-based unit tests for the power-loss recovery of SunxiNorFvbDxe, on a simulated SPI-NOR.

  The simulation cuts the power at every step: inside every erase, inside every 256-byte page and, for writes shorter
  than a page, at every byte. The erase or write that is cut leaves random intermediate bits.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/UnitTestLib.h>
#include <Guid/SystemNvDataGuid.h>
#include "../../../Drivers/SunxiNorFvbDxe/NvWindow.h"

#define SUITE_NAME      "SunxiNorFvbDxe power-loss recovery"
#define BLOCK           0x1000
#define VARIABLE_SIZE   0x40000
#define WORKING_SIZE    0x2000
#define WINDOW_SIZE     0x82000
#define SPARE_OFF       (VARIABLE_SIZE + WORKING_SIZE)
#define NEVER           MAX_UINT32

STATIC UINT8   mFlash[WINDOW_SIZE];
STATIC UINT8   mShadow[WINDOW_SIZE];
STATIC UINT8   mStart[WINDOW_SIZE];
STATIC UINT8   mAfterCut[WINDOW_SIZE];
STATIC UINT8   mVolume[VARIABLE_SIZE];
STATIC UINT32  mStepsLeft;               // power is lost when this runs out
STATIC UINT32  mSeed;

STATIC
UINT8
Random8 (
  VOID
  )
{
  mSeed = mSeed * 1103515245 + 12345;
  return (UINT8)(mSeed >> 16);
}

STATIC
BOOLEAN
PowerLost (
  VOID
  )
{
  if (mStepsLeft == 0) {
    return TRUE;
  }
  if (mStepsLeft != NEVER) {
    mStepsLeft--;
  }
  return FALSE;
}

STATIC
EFI_STATUS
FakeErase (
  IN EFI_LBA  Lba
  )
{
  UINTN  Off;
  UINTN  I;

  Off = (UINTN)Lba * BLOCK;
  for (I = 0; (I < BLOCK) && (mShadow[Off + I] == 0xFF); I++) {
  }
  if (I == BLOCK) {
    return EFI_SUCCESS;
  }
  if (PowerLost ()) {
    for (I = 0; I < BLOCK; I++) {
      mFlash[Off + I] |= Random8 ();
    }
    return EFI_ABORTED;
  }
  SetMem (mFlash + Off, BLOCK, 0xFF);
  SetMem (mShadow + Off, BLOCK, 0xFF);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
FakeProgram (
  IN UINTN        Off,
  IN CONST UINT8  *Data,
  IN UINTN        Len
  )
{
  UINTN  Step;
  UINTN  N;
  UINTN  I;

  Step = (Len <= 256) ? 1 : 256;
  while (Len > 0) {
    N = MIN (Len, Step);
    if (PowerLost ()) {
      for (I = 0; I < N; I++) {
        mFlash[Off + I] &= Data[I] | Random8 ();
      }
      return EFI_ABORTED;
    }
    for (I = 0; I < N; I++) {
      mFlash[Off + I]  &= Data[I];
      mShadow[Off + I] &= Data[I];
    }
    Off  += N;
    Data += N;
    Len  -= N;
  }
  return EFI_SUCCESS;
}

STATIC CONST NV_WINDOW  mWindow = {
  mShadow, BLOCK, WINDOW_SIZE / BLOCK, VARIABLE_SIZE, WORKING_SIZE, 0x0004FEFF, FakeErase, FakeProgram
};

/**
  One start of the firmware: load the flash, then do what the driver does. EFI_ABORTED when the power was lost.
**/
STATIC
EFI_STATUS
Start (
  IN UINT32  Steps
  )
{
  mStepsLeft = Steps;
  CopyMem (mShadow, mFlash, WINDOW_SIZE);
  switch (NvWindowClassify (&mWindow)) {
    case NvWindowGood:
      return EFI_SUCCESS;
    case NvWindowRestore:
      return NvWindowDoRestore (&mWindow);
    case NvWindowFormat:
      return NvWindowDoFormat (&mWindow);
    default:
      return EFI_ACCESS_DENIED;
  }
}

/**
  From mStart, lose the power at every step, then once more during the recovery, then start undisturbed. The volume
  must end equal to mVolume.
**/
STATIC
BOOLEAN
SurvivesEveryCut (
  OUT UINT32  *Cuts
  )
{
  STATIC CONST UINT32  Second[] = { NEVER, 0, 1, 17, 40, 101, 130, 200, 1100 };
  UINT32               Cut;
  UINTN                I;

  for (Cut = 0; ; Cut++) {
    CopyMem (mFlash, mStart, WINDOW_SIZE);
    if (!EFI_ERROR (Start (Cut))) {
      break;
    }
    CopyMem (mAfterCut, mFlash, WINDOW_SIZE);
    for (I = 0; I < ARRAY_SIZE (Second); I++) {
      CopyMem (mFlash, mAfterCut, WINDOW_SIZE);
      Start (Second[I]);
      if (EFI_ERROR (Start (NEVER)) || (CompareMem (mFlash, mVolume, VARIABLE_SIZE) != 0) ||
          (CompareMem (mFlash, mShadow, WINDOW_SIZE) != 0))
      {
        DEBUG ((DEBUG_ERROR, "not recovered: first cut at step %u, second at %u\n", Cut, Second[I]));
        return FALSE;
      }
    }
  }
  *Cuts = Cut;
  DEBUG ((DEBUG_ERROR, "recovered from %u cut points\n", Cut));
  return (BOOLEAN)(CompareMem (mFlash, mVolume, VARIABLE_SIZE) == 0);
}

/**
  mVolume = an empty volume, as a format writes it.
**/
STATIC
VOID
MakeEmptyVolume (
  VOID
  )
{
  SetMem (mFlash, WINDOW_SIZE, 0xFF);
  Start (NEVER);
  CopyMem (mVolume, mFlash, VARIABLE_SIZE);
}

/**
  mVolume = a volume with variables in it.
**/
STATIC
VOID
MakeUsedVolume (
  VOID
  )
{
  UINTN  I;

  MakeEmptyVolume ();
  for (I = 0x64; I < 0x31234; I++) {
    mVolume[I] = Random8 ();
  }
}

STATIC
VOID
SignWorkingBlock (
  VOID
  )
{
  CopyGuid ((EFI_GUID *)(mStart + VARIABLE_SIZE), &gEdkiiWorkingBlockSignatureGuid);
  SetMem (mStart + VARIABLE_SIZE + sizeof (EFI_GUID), 300, 0x3C);
}

STATIC
UNIT_TEST_STATUS
EFIAPI
TestBlank (
  IN UNIT_TEST_CONTEXT  Context
  )
{
  UINT32  Cuts;

  MakeEmptyVolume ();
  SetMem (mStart, WINDOW_SIZE, 0xFF);
  UT_ASSERT_TRUE (SurvivesEveryCut (&Cuts));
  UT_ASSERT_TRUE (Cuts > 100);
  return UNIT_TEST_PASSED;
}

STATIC
UNIT_TEST_STATUS
EFIAPI
TestFormatOwn (
  IN UNIT_TEST_CONTEXT  Context
  )
{
  UINT32  Cuts;

  // Our window with block 0 lost and nothing to restore: only the working block shows that it is ours.
  MakeEmptyVolume ();
  SetMem (mStart, WINDOW_SIZE, 0xA5);
  SignWorkingBlock ();
  UT_ASSERT_TRUE (SurvivesEveryCut (&Cuts));
  UT_ASSERT_TRUE (Cuts > WINDOW_SIZE / BLOCK);
  return UNIT_TEST_PASSED;
}

STATIC
UNIT_TEST_STATUS
EFIAPI
TestRestore (
  IN UNIT_TEST_CONTEXT  Context
  )
{
  UINT32  Cuts;

  // Power lost while the fault-tolerant write was replacing the volume: complete copy in the spare area.
  MakeUsedVolume ();
  SetMem (mStart, WINDOW_SIZE, 0xFF);
  SetMem (mStart + 5 * BLOCK, 30 * BLOCK, 0x5A);
  CopyMem (mStart + SPARE_OFF, mVolume, VARIABLE_SIZE);
  SignWorkingBlock ();
  UT_ASSERT_TRUE (SurvivesEveryCut (&Cuts));
  UT_ASSERT_TRUE (Cuts > 0x31234 / 256);         // at least every page that holds variables
  // The restore only reads the copy and the working block.
  UT_ASSERT_MEM_EQUAL (mFlash + VARIABLE_SIZE, mStart + VARIABLE_SIZE, WINDOW_SIZE - VARIABLE_SIZE);

  // The same with block 0 half erased and with the working block lost.
  SetMem (mStart, BLOCK, 0xB6);
  SetMem (mStart + VARIABLE_SIZE, WORKING_SIZE, 0xFF);
  UT_ASSERT_TRUE (SurvivesEveryCut (&Cuts));
  return UNIT_TEST_PASSED;
}

STATIC
UNIT_TEST_STATUS
EFIAPI
TestGood (
  IN UNIT_TEST_CONTEXT  Context
  )
{
  // A valid volume is left alone, also with an older copy in the spare area.
  MakeUsedVolume ();
  SetMem (mFlash, WINDOW_SIZE, 0xFF);
  CopyMem (mFlash, mVolume, VARIABLE_SIZE);
  CopyMem (mFlash + SPARE_OFF, mVolume, VARIABLE_SIZE);
  mFlash[0x2000] = 0;
  CopyMem (mStart, mFlash, WINDOW_SIZE);
  UT_ASSERT_NOT_EFI_ERROR (Start (0));
  UT_ASSERT_MEM_EQUAL (mFlash, mStart, WINDOW_SIZE);
  return UNIT_TEST_PASSED;
}

STATIC
UNIT_TEST_STATUS
EFIAPI
TestForeign (
  IN UNIT_TEST_CONTEXT  Context
  )
{
  UINTN  Len;

  // A record at the very start of an otherwise blank window, of any length up to the size of our header.
  for (Len = 1; Len <= 0x64; Len++) {
    SetMem (mFlash, WINDOW_SIZE, 0xFF);
    SetMem (mFlash, Len, 0x41);
    UT_ASSERT_EQUAL (Start (0), EFI_ACCESS_DENIED);
    SetMem (mFlash, Len, 0x00);
    UT_ASSERT_EQUAL (Start (0), EFI_ACCESS_DENIED);
  }

  // One byte in the last block, and a full window.
  SetMem (mFlash, WINDOW_SIZE, 0xFF);
  mFlash[WINDOW_SIZE - 1] = 0;
  UT_ASSERT_EQUAL (Start (0), EFI_ACCESS_DENIED);
  SetMem (mFlash, WINDOW_SIZE, 0x5A);
  UT_ASSERT_EQUAL (Start (0), EFI_ACCESS_DENIED);
  return UNIT_TEST_PASSED;
}

INT32
main (
  INT32  Argc,
  CHAR8  *Argv[]
  )
{
  EFI_STATUS                  Status;
  UNIT_TEST_FRAMEWORK_HANDLE  Fw;
  UNIT_TEST_SUITE_HANDLE      Suite;

  Fw     = NULL;
  Status = InitUnitTestFramework (&Fw, SUITE_NAME, gEfiCallerBaseName, "0.1");
  if (EFI_ERROR (Status)) {
    return 1;
  }

  Status = CreateUnitTestSuite (&Suite, Fw, "Variable window", "Nor.Window", NULL, NULL);
  if (EFI_ERROR (Status)) {
    return 1;
  }

  AddTestCase (Suite, "First format survives a power loss at every step", "Blank", TestBlank, NULL, NULL, NULL);
  AddTestCase (Suite, "Format of our own window survives a power loss at every step", "Own", TestFormatOwn, NULL, NULL, NULL);
  AddTestCase (Suite, "Variables come back from the spare area", "Restore", TestRestore, NULL, NULL, NULL);
  AddTestCase (Suite, "A valid volume is left alone", "Good", TestGood, NULL, NULL, NULL);
  AddTestCase (Suite, "Foreign data is never touched", "Foreign", TestForeign, NULL, NULL, NULL);

  Status = RunAllTestSuites (Fw);
  FreeUnitTestFramework (Fw);
  return EFI_ERROR (Status) ? 1 : 0;
}
