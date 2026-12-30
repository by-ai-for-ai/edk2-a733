/** @file
  Host-based unit tests for A733HdmiModeLib.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/UnitTestLib.h>
#include <Library/A733HdmiModeLib.h>

#define SUITE_NAME  "A733HdmiModeLib"

STATIC CONST A733_DISPLAY_TIMING  mMode720 = {
  .PixelClockHz  = 74250000,
  .HActive       = 1280,
  .HBlank        = 370,
  .HSyncOffset   = 110,
  .HSyncWidth    = 40,
  .VActive       = 720,
  .VBlank        = 30,
  .VSyncOffset   = 5,
  .VSyncWidth    = 5,
  .HSyncPositive = TRUE,
  .VSyncPositive = TRUE,
};

STATIC CONST A733_DISPLAY_TIMING  mMode480 = {
  .PixelClockHz  = 27000000,
  .HActive       = 720,
  .HBlank        = 138,
  .HSyncOffset   = 16,
  .HSyncWidth    = 62,
  .VActive       = 480,
  .VBlank        = 45,
  .VSyncOffset   = 9,
  .VSyncWidth    = 6,
  .HSyncPositive = FALSE,
  .VSyncPositive = FALSE,
};

STATIC CONST A733_DISPLAY_TIMING  mMode768 = {
  .PixelClockHz  = 85500000,
  .HActive       = 1366,
  .HBlank        = 426,
  .HSyncOffset   = 70,
  .HSyncWidth    = 143,
  .VActive       = 768,
  .VBlank        = 30,
  .VSyncOffset   = 3,
  .VSyncWidth    = 3,
  .HSyncPositive = TRUE,
  .VSyncPositive = TRUE,
};

STATIC
UNIT_TEST_STATUS
EFIAPI
TestReferenceClock (
  IN UNIT_TEST_CONTEXT  Context
  )
{
  UT_ASSERT_EQUAL (A733HdmiXoRefKhz (0x0000), 24000);
  UT_ASSERT_EQUAL (A733HdmiXoRefKhz (0x4000), 19200);
  UT_ASSERT_EQUAL (A733HdmiXoRefKhz (0x8000), 26000);
  UT_ASSERT_EQUAL (A733HdmiXoRefKhz (0xC000), 24000);

  return UNIT_TEST_PASSED;
}

STATIC
UNIT_TEST_STATUS
EFIAPI
TestPllLiveValues (
  IN UNIT_TEST_CONTEXT  Context
  )
{
  A733_HDMI_PLL  Pll;

  UT_ASSERT_TRUE (A733HdmiSelectPll (26000, 148500, &Pll));
  UT_ASSERT_EQUAL (Pll.Value, 0xE80F5A00);
  UT_ASSERT_EQUAL (Pll.Ldo, 0x00035000);
  UT_ASSERT_EQUAL (Pll.Pattern0, 0x80000000);
  UT_ASSERT_EQUAL (Pll.Pattern1, 0x30000000);

  UT_ASSERT_TRUE (A733HdmiSelectPll (26000, 85500, &Pll));
  UT_ASSERT_EQUAL (Pll.Value, 0xE819AA02);
  UT_ASSERT_EQUAL (Pll.Pattern0, 0);

  return UNIT_TEST_PASSED;
}

STATIC
UNIT_TEST_STATUS
EFIAPI
TestPllAccuracy (
  IN UNIT_TEST_CONTEXT  Context
  )
{
  STATIC CONST UINT32  Refs[] = { 19200, 24000, 26000 };
  A733_HDMI_PLL        Pll;
  UINTN                Ref;
  UINT32               Clock;
  UINT64               N;
  UINT64               M;
  UINT64               P;
  UINT64               Got;
  UINT64               Want;

  for (Ref = 0; Ref < ARRAY_SIZE (Refs); Ref++) {
    for (Clock = 25000; Clock <= 300000; Clock += 25) {
      UT_ASSERT_TRUE (A733HdmiSelectPll (Refs[Ref], Clock, &Pll));
      if (Pll.Pattern0 != 0) {
        // Fractional: only the one live setting, for exactly its own clock.
        UT_ASSERT_EQUAL (Refs[Ref], 26000);
        UT_ASSERT_EQUAL (Clock, 148500);
        continue;
      }
      M = ((Pll.Value >> 1) & 1) + 1;
      N = ((Pll.Value >> 8) & 0xFF) + 1;
      P = ((Pll.Value >> 16) & 0x7F) + 1;
      UT_ASSERT_TRUE (Refs[Ref] * N >= 1260000 * M);
      UT_ASSERT_TRUE (Refs[Ref] * N <= 2520000 * M);
      Got  = Refs[Ref] * N;
      Want = Clock * M * P;
      UT_ASSERT_TRUE (((Got > Want) ? (Got - Want) : (Want - Got)) * 200 <= Want);
    }
  }

  return UNIT_TEST_PASSED;
}

STATIC
UNIT_TEST_STATUS
EFIAPI
TestPllRefuses (
  IN UNIT_TEST_CONTEXT  Context
  )
{
  A733_HDMI_PLL  Pll;

  UT_ASSERT_FALSE (A733HdmiSelectPll (0, 148500, &Pll));
  UT_ASSERT_FALSE (A733HdmiSelectPll (26000, 0, &Pll));
  UT_ASSERT_FALSE (A733HdmiSelectPll (26000, 5000, &Pll));
  UT_ASSERT_FALSE (A733HdmiSelectPll (26000, 3000000, &Pll));

  return UNIT_TEST_PASSED;
}

STATIC
UNIT_TEST_STATUS
EFIAPI
TestPhy (
  IN UNIT_TEST_CONTEXT  Context
  )
{
  A733_HDMI_PHY  Phy;

  // 148.5 MHz: the six writes of the working driver.
  UT_ASSERT_TRUE (A733HdmiSelectPhy (148500, &Phy));
  UT_ASSERT_EQUAL (Phy.Mpll[0], 0x0001);
  UT_ASSERT_EQUAL (Phy.Mpll[1], 0x2080);
  UT_ASSERT_EQUAL (Phy.Mpll[2], 0x020A);
  UT_ASSERT_EQUAL (Phy.Drive[0], 0x0007);
  UT_ASSERT_EQUAL (Phy.Drive[1], 0x8160);
  UT_ASSERT_EQUAL (Phy.Drive[2], 0x8188);

  UT_ASSERT_TRUE (A733HdmiSelectPhy (74250, &Phy));
  UT_ASSERT_EQUAL (Phy.Mpll[0], 0x0002);
  UT_ASSERT_EQUAL (Phy.Mpll[1], 0x1142);
  UT_ASSERT_EQUAL (Phy.Mpll[2], 0x0214);

  UT_ASSERT_TRUE (A733HdmiSelectPhy (27000, &Phy));
  UT_ASSERT_EQUAL (Phy.Mpll[0], 0x0003);
  UT_ASSERT_EQUAL (Phy.Mpll[1], 0x0283);
  UT_ASSERT_EQUAL (Phy.Mpll[2], 0x0628);

  UT_ASSERT_TRUE (A733HdmiSelectPhy (297000, &Phy));
  UT_ASSERT_EQUAL (Phy.Drive[0], 0x0004);
  UT_ASSERT_EQUAL (Phy.Drive[2], 0x8E85);

  UT_ASSERT_FALSE (A733HdmiSelectPhy (20000, &Phy));
  UT_ASSERT_FALSE (A733HdmiSelectPhy (340001, &Phy));

  return UNIT_TEST_PASSED;
}

STATIC
UNIT_TEST_STATUS
EFIAPI
TestFrameComposer (
  IN UNIT_TEST_CONTEXT  Context
  )
{
  STATIC CONST A733_HDMI_REG8  Want[] = {
    { 0x0200, 0x01 }, { 0x0201, 0x07 }, { 0x0802, 0x07 }, { 0x0804, 0x47 }, { 0x1000, 0x78 },
    { 0x1001, 0x80 }, { 0x1002, 0x07 }, { 0x1003, 0x18 }, { 0x1004, 0x01 }, { 0x1005, 0x38 },
    { 0x1006, 0x04 }, { 0x1007, 0x2D }, { 0x1008, 0x58 }, { 0x100a, 0x2C }, { 0x100c, 0x04 },
    { 0x100d, 0x05 }, { 0x1011, 0x0C }, { 0x1012, 0x20 }, { 0x1013, 0x01 }, { 0x1014, 0x0B },
    { 0x1015, 0x16 }, { 0x1016, 0x21 }, { 0x1018, 0x01 }, { 0x1019, 0x4C }, { 0x101a, 0xA8 },
    { 0x101b, 0x08 }, { 0x101c, 0x10 }, { 0x1025, 0x10 }, { 0x1029, 0x03 }, { 0x102a, 0x1B },
    { 0x1030, 0x0C },
  };
  A733_DISPLAY_TIMING          Mode;
  A733_HDMI_REG8               Regs[A733_HDMI_FC_MAX_REGS];
  UINTN                        Count;
  UINTN                        I;
  UINTN                        K;

  A733HdmiFallbackTiming (&Mode);
  Count = A733HdmiFcRegs (&Mode, 16, Regs, ARRAY_SIZE (Regs));
  for (I = 0; I < ARRAY_SIZE (Want); I++) {
    for (K = 0; (K < Count) && (Regs[K].Off != Want[I].Off); K++) {
    }
    UT_ASSERT_TRUE (K < Count);
    UT_ASSERT_EQUAL (Regs[K].Val, Want[I].Val);
  }
  // Anything written beyond the proven table must be zero.
  for (K = 0; K < Count; K++) {
    for (I = 0; (I < ARRAY_SIZE (Want)) && (Regs[K].Off != Want[I].Off); I++) {
    }
    UT_ASSERT_TRUE ((I < ARRAY_SIZE (Want)) || (Regs[K].Val == 0));
  }

  return UNIT_TEST_PASSED;
}

STATIC
UNIT_TEST_STATUS
EFIAPI
TestTcon (
  IN UNIT_TEST_CONTEXT  Context
  )
{
  A733_DISPLAY_TIMING  Mode;
  A733_HDMI_TCON       Tcon;

  A733HdmiFallbackTiming (&Mode);
  A733HdmiTconRegs (&Mode, &Tcon);
  UT_ASSERT_EQUAL (Tcon.IoPol, 0x07000000);
  UT_ASSERT_EQUAL (Tcon.Basic1, 0x000008CA);
  UT_ASSERT_EQUAL (Tcon.Basic2, 0x077F0437);
  UT_ASSERT_EQUAL (Tcon.Basic3, 0x089700BF);
  UT_ASSERT_EQUAL (Tcon.Basic4, 0x08CA0028);
  UT_ASSERT_EQUAL (Tcon.Basic5, 0x002B0004);
  UT_ASSERT_EQUAL (Tcon.FillStart, 0x00466000);
  UT_ASSERT_EQUAL (Tcon.FillEnd, 0x00465000);
  UT_ASSERT_EQUAL (Tcon.Ctl, 0x800001F0);

  // The start delay always ends inside the blanking, and never exceeds the live value.
  A733HdmiTconRegs (&mMode768, &Tcon);
  UT_ASSERT_EQUAL (Tcon.Basic2, 0x055502FF);
  UT_ASSERT_EQUAL (Tcon.Ctl, 0x80000000 | (20 << 4));
  Mode.VBlank = 90;
  A733HdmiTconRegs (&Mode, &Tcon);
  UT_ASSERT_EQUAL (Tcon.Ctl, 0x800001F0);

  return UNIT_TEST_PASSED;
}

STATIC
UNIT_TEST_STATUS
EFIAPI
TestVic (
  IN UNIT_TEST_CONTEXT  Context
  )
{
  A733_DISPLAY_TIMING  Mode;

  A733HdmiFallbackTiming (&Mode);
  UT_ASSERT_EQUAL (A733HdmiVicFor (&Mode), 16);
  UT_ASSERT_EQUAL (A733HdmiVicFor (&mMode720), 4);
  UT_ASSERT_EQUAL (A733HdmiVicFor (&mMode480), 3);
  UT_ASSERT_EQUAL (A733HdmiVicFor (&mMode768), 0);

  return UNIT_TEST_PASSED;
}

STATIC
UNIT_TEST_STATUS
EFIAPI
TestChooseMode (
  IN UNIT_TEST_CONTEXT  Context
  )
{
  A733_EDID_INFO       Info;
  A733_DISPLAY_TIMING  Mode;

  ZeroMem (&Info, sizeof (Info));
  Info.Modes[0]       = mMode768;
  Info.ModeCount      = 1;
  Info.PreferredValid = TRUE;
  Info.PreferredIndex = 0;
  A733HdmiChooseMode (&Info, SIZE_8MB, &Mode);
  UT_ASSERT_EQUAL (Mode.HActive, 1366);

  // 1080p60 wins when the sink lists it.
  A733HdmiFallbackTiming (&Info.Modes[1]);
  Info.ModeCount = 2;
  A733HdmiChooseMode (&Info, SIZE_8MB, &Mode);
  UT_ASSERT_EQUAL (Mode.HActive, 1920);

  // Nothing fits, no EDID, or interlaced only: the fallback.
  A733HdmiChooseMode (&Info, SIZE_1MB, &Mode);
  UT_ASSERT_EQUAL (Mode.HActive, 1920);
  UT_ASSERT_EQUAL (Mode.PixelClockHz, 148500000);
  A733HdmiChooseMode (NULL, SIZE_8MB, &Mode);
  UT_ASSERT_EQUAL (Mode.HActive, 1920);
  Info.Modes[0].Interlaced = TRUE;
  Info.ModeCount           = 1;
  A733HdmiChooseMode (&Info, SIZE_8MB, &Mode);
  UT_ASSERT_EQUAL (Mode.HActive, 1920);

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

  Status = CreateUnitTestSuite (&Suite, Fw, "HDMI mode arithmetic", "Hdmi.Mode", NULL, NULL);
  if (EFI_ERROR (Status)) {
    return 1;
  }

  AddTestCase (Suite, "Reference clock follows XO_CTRL0 bits 15:14", "ReferenceClock", TestReferenceClock, NULL, NULL, NULL);
  AddTestCase (Suite, "PLL equals the values read live from the board", "PllLiveValues", TestPllLiveValues, NULL, NULL, NULL);
  AddTestCase (Suite, "Every clock from 25 to 300 MHz is solved within 0.5 percent, VCO in range", "PllAccuracy", TestPllAccuracy, NULL, NULL, NULL);
  AddTestCase (Suite, "A clock the PLL cannot make is refused", "PllRefuses", TestPllRefuses, NULL, NULL, NULL);
  AddTestCase (Suite, "Synopsys PHY values by clock band", "Phy", TestPhy, NULL, NULL, NULL);
  AddTestCase (Suite, "1080p60 frame composer equals the proven table", "FrameComposer", TestFrameComposer, NULL, NULL, NULL);
  AddTestCase (Suite, "1080p60 TCON-TV equals the live registers", "Tcon", TestTcon, NULL, NULL, NULL);
  AddTestCase (Suite, "CEA modes are recognised", "Vic", TestVic, NULL, NULL, NULL);
  AddTestCase (Suite, "Boot mode policy", "ChooseMode", TestChooseMode, NULL, NULL, NULL);

  Status = RunAllTestSuites (Fw);
  FreeUnitTestFramework (Fw);
  return EFI_ERROR (Status) ? 1 : 0;
}
