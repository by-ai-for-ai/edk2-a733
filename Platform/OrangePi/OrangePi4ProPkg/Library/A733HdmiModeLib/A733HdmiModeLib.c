/** @file
  Display-mode arithmetic for the A733 HDMI path. See A733HdmiModeLib.h.

  Copyright (c) 2026, carpi-os contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/A733HdmiModeLib.h>

//
// A733 User Manual V1.00, table 4-2, PLL_HDMI.
//
#define PLL_VCO_MIN_KHZ   1260000
#define PLL_VCO_MAX_KHZ   2520000
#define PLL_M_MAX         2
#define PLL_P_MAX         128
#define PLL_N_MAX         255          // 8-bit field
#define PLL_MAX_ERROR     200          // 1/200 = 0.5 percent, the HDMI pixel clock tolerance

//
// Register image: enables in the top byte as read live, (P - 1) << 16, (N - 1) << 8, (M - 1) << 1.
//
#define PLL_VALUE(n, m, p)  (0xE8000000 | (((p) - 1) << 16) | (((n) - 1) << 8) | (((m) - 1) << 1))
#define PLL_LDO             0x00035000
#define PLL_PATTERN1        0x30000000

STATIC
UINT64
Diff64 (
  IN UINT64  A,
  IN UINT64  B
  )
{
  return (A > B) ? (A - B) : (B - A);
}

UINT32
EFIAPI
A733HdmiXoRefKhz (
  IN UINT32  XoCtrl
  )
{
  switch ((XoCtrl >> 14) & 3) {
    case 1:
      return 19200;
    case 2:
      return 26000;
    default:
      return 24000;
  }
}

BOOLEAN
EFIAPI
A733HdmiSelectPll (
  IN  UINT32         RefKhz,
  IN  UINT32         ClockKhz,
  OUT A733_HDMI_PLL  *Pll
  )
{
  UINT32  M;
  UINT32  P;
  UINT32  N;
  UINT32  Div;
  UINT32  BestDiv;
  UINT64  Vco;
  UINT64  Err;
  UINT64  BestErr;

  if ((Pll == NULL) || (RefKhz == 0) || (ClockKhz == 0)) {
    return FALSE;
  }

  Pll->Ldo      = PLL_LDO;
  Pll->Pattern1 = PLL_PATTERN1;

  //
  // 148.5 MHz from 26 MHz: the setting read live from the board. It is fractional (Pattern0), so the integer solver
  // below cannot produce it. Exact match only: no other clock may take it.
  //
  if ((RefKhz == 26000) && (ClockKhz == 148500)) {
    Pll->Value    = PLL_VALUE (91, 1, 16);
    Pll->Pattern0 = 0x80000000;
    return TRUE;
  }

  //
  // Solve  clock = ref * N / (M * P)  for N at every divider pair, with ref * N / M inside the VCO range.
  // The error of a candidate is |ref * N - clock * M * P| / (M * P); fractions are compared by cross-multiplying.
  // On equal errors the first candidate stays: M = 1 before M = 2 (faster phase comparison), then the largest P,
  // which is the highest VCO.
  //
  BestDiv = 0;
  BestErr = 0;
  for (M = 1; M <= PLL_M_MAX; M++) {
    for (P = PLL_P_MAX; P >= 1; P--) {
      Div = M * P;
      N   = (UINT32)(((UINT64)ClockKhz * Div + RefKhz / 2) / RefKhz);
      if ((N == 0) || (N > PLL_N_MAX)) {
        continue;
      }
      Vco = (UINT64)RefKhz * N / M;
      if ((Vco < PLL_VCO_MIN_KHZ) || (Vco > PLL_VCO_MAX_KHZ)) {
        continue;
      }
      Err = Diff64 ((UINT64)RefKhz * N, (UINT64)ClockKhz * Div);
      if ((BestDiv == 0) || (Err * BestDiv < BestErr * Div)) {
        BestDiv    = Div;
        BestErr    = Err;
        Pll->Value = PLL_VALUE (N, M, P);
      }
    }
  }
  Pll->Pattern0 = 0;
  return (BOOLEAN)((BestDiv != 0) && (BestErr * PLL_MAX_ERROR <= (UINT64)ClockKhz * BestDiv));
}

//
// Synopsys PHY values for 8-bit colour: registers 0x06, 0x10, 0x11 (PLL) and 0x19, 0x0E, 0x09 (output drive).
// Register values from the vendor BSP (phy_snps.c), kept as data. They are the same over a band of pixel clocks, so
// each row holds up to MaxKhz; the limit lies midway between the last clock known for a band and the first of the next.
//
STATIC CONST struct {
  UINT32    MaxKhz;
  UINT16    Mpll[3];
} mPhyPll[] = {
  {  35750, { 0x0003, 0x0283, 0x0628 } },
  {  47200, { 0x0003, 0x0285, 0x0228 } },
  {  52175, { 0x0002, 0x1183, 0x0614 } },
  {  55125, { 0x0002, 0x1183, 0x0694 } },
  {  71500, { 0x0002, 0x1183, 0x0614 } },
  {  94500, { 0x0002, 0x1142, 0x0214 } },
  { 131000, { 0x0001, 0x20C0, 0x060A } },
  { 182812, { 0x0001, 0x2080, 0x020A } },
  { 262800, { 0x0000, 0x3040, 0x0605 } },
  { 340000, { 0x0000, 0x3041, 0x0205 } },
};

#define PHY_MIN_KHZ         25000
#define PHY_DRIVE_STEP_KHZ  165000

BOOLEAN
EFIAPI
A733HdmiSelectPhy (
  IN  UINT32         ClockKhz,
  OUT A733_HDMI_PHY  *Phy
  )
{
  STATIC CONST UINT16  DriveLow[3]  = { 0x0007, 0x8160, 0x8188 };   // read live at 148.5 MHz
  STATIC CONST UINT16  DriveHigh[3] = { 0x0004, 0x8040, 0x8E85 };
  UINTN                Row;
  UINTN                I;

  if ((Phy == NULL) || (ClockKhz < PHY_MIN_KHZ)) {
    return FALSE;
  }

  for (Row = 0; Row < ARRAY_SIZE (mPhyPll); Row++) {
    if (ClockKhz <= mPhyPll[Row].MaxKhz) {
      for (I = 0; I < 3; I++) {
        Phy->Mpll[I]  = mPhyPll[Row].Mpll[I];
        Phy->Drive[I] = (ClockKhz < PHY_DRIVE_STEP_KHZ) ? DriveLow[I] : DriveHigh[I];
      }
      return TRUE;
    }
  }
  return FALSE;
}

typedef struct {
  UINT8     Vic;
  UINT16    H;
  UINT16    V;
  UINT16    HTotal;
  UINT16    VTotal;
  UINT32    ClockKhz;
  BOOLEAN   HPos;
  BOOLEAN   VPos;
} VIC_ROW;

//
// CEA-861 progressive modes. 720x480 and 720x576 have a 4:3 and a 16:9 VIC with the same timing; the 16:9 one is used.
//
STATIC CONST VIC_ROW  mVic[] = {
  { 1,   640,  480,  800,  525,  25175, FALSE, FALSE },
  { 3,   720,  480,  858,  525,  27000, FALSE, FALSE },
  { 4,  1280,  720, 1650,  750,  74250, TRUE,  TRUE  },
  { 16, 1920, 1080, 2200, 1125, 148500, TRUE,  TRUE  },
  { 18,  720,  576,  864,  625,  27000, FALSE, FALSE },
  { 19, 1280,  720, 1980,  750,  74250, TRUE,  TRUE  },
  { 31, 1920, 1080, 2640, 1125, 148500, TRUE,  TRUE  },
  { 32, 1920, 1080, 2750, 1125,  74250, TRUE,  TRUE  },
  { 33, 1920, 1080, 2640, 1125,  74250, TRUE,  TRUE  },
  { 34, 1920, 1080, 2200, 1125,  74250, TRUE,  TRUE  },
};

UINT8
EFIAPI
A733HdmiVicFor (
  IN CONST A733_DISPLAY_TIMING  *Timing
  )
{
  UINTN   I;
  UINT32  Khz;

  if ((Timing == NULL) || Timing->Interlaced) {
    return 0;
  }
  Khz = Timing->PixelClockHz / 1000;
  for (I = 0; I < ARRAY_SIZE (mVic); I++) {
    if ((Timing->HActive == mVic[I].H) && (Timing->VActive == mVic[I].V) &&
        ((UINT32)Timing->HActive + Timing->HBlank == mVic[I].HTotal) &&
        ((UINT32)Timing->VActive + Timing->VBlank == mVic[I].VTotal) &&
        (Timing->HSyncPositive == mVic[I].HPos) && (Timing->VSyncPositive == mVic[I].VPos) &&
        (Diff64 (Khz, mVic[I].ClockKhz) <= (mVic[I].ClockKhz / 200)))
    {
      return mVic[I].Vic;
    }
  }
  return 0;
}

STATIC
VOID
Put (
  IN OUT A733_HDMI_REG8  *Regs,
  IN OUT UINTN           *Count,
  IN     UINTN           Max,
  IN     UINT16          Off,
  IN     UINT8           Val
  )
{
  if (*Count < Max) {
    Regs[*Count].Off = Off;
    Regs[*Count].Val = Val;
    (*Count)++;
  }
}

UINTN
EFIAPI
A733HdmiFcRegs (
  IN  CONST A733_DISPLAY_TIMING  *Timing,
  IN  UINT8                      Vic,
  OUT A733_HDMI_REG8             *Regs,
  IN  UINTN                      MaxRegs
  )
{
  UINTN   N;
  UINT8   Inv;
  UINT8   Avi1;
  BOOLEAN Wide;
  BOOLEAN Hd;

  N = 0;
  if ((Timing == NULL) || (Regs == NULL)) {
    return 0;
  }

  // INVIDCONF: b6 vsync+, b5 hsync+, b4 DE high, b3 HDMI mode
  Inv = 0x18;
  if (Timing->VSyncPositive) {
    Inv |= 0x40;
  }
  if (Timing->HSyncPositive) {
    Inv |= 0x20;
  }

  // AVI: colorimetry (b7:6) 709 for HD, 601 for SD; picture aspect (b5:4); active format same as picture (b3:0 = 8)
  Hd   = (BOOLEAN)(Timing->VActive >= 720);
  Wide = (Vic == 1 || Vic == 2 || Vic == 17) ? FALSE : (BOOLEAN)((UINT32)Timing->HActive * 9 >= (UINT32)Timing->VActive * 15);
  Avi1 = (UINT8)((Hd ? 0x80 : 0x40) | (Wide ? 0x20 : 0x10) | 0x08);

  Put (Regs, &N, MaxRegs, 0x0200, 0x01);
  Put (Regs, &N, MaxRegs, 0x0201, 0x07);
  Put (Regs, &N, MaxRegs, 0x0802, 0x07);
  Put (Regs, &N, MaxRegs, 0x0804, 0x47);
  Put (Regs, &N, MaxRegs, 0x1000, Inv);
  Put (Regs, &N, MaxRegs, 0x1001, (UINT8)Timing->HActive);
  Put (Regs, &N, MaxRegs, 0x1002, (UINT8)(Timing->HActive >> 8));
  Put (Regs, &N, MaxRegs, 0x1003, (UINT8)Timing->HBlank);
  Put (Regs, &N, MaxRegs, 0x1004, (UINT8)(Timing->HBlank >> 8));
  Put (Regs, &N, MaxRegs, 0x1005, (UINT8)Timing->VActive);
  Put (Regs, &N, MaxRegs, 0x1006, (UINT8)(Timing->VActive >> 8));
  Put (Regs, &N, MaxRegs, 0x1007, (UINT8)Timing->VBlank);
  Put (Regs, &N, MaxRegs, 0x1008, (UINT8)Timing->HSyncOffset);
  Put (Regs, &N, MaxRegs, 0x1009, (UINT8)(Timing->HSyncOffset >> 8));
  Put (Regs, &N, MaxRegs, 0x100A, (UINT8)Timing->HSyncWidth);
  Put (Regs, &N, MaxRegs, 0x100B, (UINT8)(Timing->HSyncWidth >> 8));
  Put (Regs, &N, MaxRegs, 0x100C, (UINT8)Timing->VSyncOffset);
  Put (Regs, &N, MaxRegs, 0x100D, (UINT8)Timing->VSyncWidth);
  Put (Regs, &N, MaxRegs, 0x1011, 0x0C);
  Put (Regs, &N, MaxRegs, 0x1012, 0x20);
  Put (Regs, &N, MaxRegs, 0x1013, 0x01);
  Put (Regs, &N, MaxRegs, 0x1014, 0x0B);
  Put (Regs, &N, MaxRegs, 0x1015, 0x16);
  Put (Regs, &N, MaxRegs, 0x1016, 0x21);
  Put (Regs, &N, MaxRegs, 0x1018, 0x01);
  Put (Regs, &N, MaxRegs, 0x1019, 0x4C);
  Put (Regs, &N, MaxRegs, 0x101A, Avi1);
  Put (Regs, &N, MaxRegs, 0x101B, 0x08);
  Put (Regs, &N, MaxRegs, 0x101C, Vic);
  Put (Regs, &N, MaxRegs, 0x1025, 0x10);
  Put (Regs, &N, MaxRegs, 0x1029, 0x03);
  Put (Regs, &N, MaxRegs, 0x102A, 0x1B);
  Put (Regs, &N, MaxRegs, 0x1030, 0x0C);
  return N;
}

//
// Read live at 1080p60: start delay 31 lines, with 45 blanking lines.
//
#define TCON_LIVE_DELAY   31
#define TCON_LIVE_VBLANK  45

VOID
EFIAPI
A733HdmiTconRegs (
  IN  CONST A733_DISPLAY_TIMING  *Timing,
  OUT A733_HDMI_TCON             *Tcon
  )
{
  UINT32  Ht;
  UINT32  Vt;
  UINT32  Hbp;
  UINT32  Vbp;
  UINT32  Delay;

  Ht  = (UINT32)Timing->HActive + Timing->HBlank;
  Vt  = (UINT32)Timing->VActive + Timing->VBlank;
  Hbp = (UINT32)Timing->HBlank - Timing->HSyncOffset - Timing->HSyncWidth;
  Vbp = (UINT32)Timing->VBlank - Timing->VSyncOffset - Timing->VSyncWidth;

  Delay = MIN (((UINT32)Timing->VBlank * TCON_LIVE_DELAY) / TCON_LIVE_VBLANK, TCON_LIVE_DELAY);

  Tcon->IoPol     = (Timing->VSyncPositive ? BIT24 : 0) | (Timing->HSyncPositive ? BIT25 : 0) | BIT26;
  Tcon->Basic1    = Vt * 2;
  Tcon->Basic2    = ((UINT32)(Timing->HActive - 1) << 16) | (UINT32)(Timing->VActive - 1);
  Tcon->Basic3    = ((Ht - 1) << 16) | (Timing->HSyncWidth + Hbp - 1);
  Tcon->Basic4    = ((Vt * 2) << 16) | (Timing->VSyncWidth + Vbp - 1);
  Tcon->Basic5    = ((UINT32)(Timing->HSyncWidth - 1) << 16) | (UINT32)(Timing->VSyncWidth - 1);
  Tcon->FillStart = (Vt + 1) << 12;
  Tcon->FillEnd   = Vt << 12;
  Tcon->Ctl       = 0x80000000 | (Delay << 4);
}

VOID
EFIAPI
A733HdmiFallbackTiming (
  OUT A733_DISPLAY_TIMING  *Timing
  )
{
  Timing->PixelClockHz = 148500000;
  Timing->HActive      = 1920;
  Timing->HBlank       = 280;
  Timing->HSyncOffset  = 88;
  Timing->HSyncWidth   = 44;
  Timing->VActive      = 1080;
  Timing->VBlank       = 45;
  Timing->VSyncOffset  = 4;
  Timing->VSyncWidth   = 5;
  Timing->Interlaced   = FALSE;
  Timing->HSyncPositive = TRUE;
  Timing->VSyncPositive = TRUE;
}

STATIC
BOOLEAN
Usable (
  IN CONST A733_DISPLAY_TIMING  *T,
  IN UINT32                     FbBytes
  )
{
  UINT32  Khz;

  if (T->Interlaced || (T->HActive == 0) || (T->VActive == 0) || (T->HSyncWidth == 0) || (T->VSyncWidth == 0)) {
    return FALSE;
  }
  if ((UINT32)T->HBlank < (UINT32)T->HSyncOffset + T->HSyncWidth || (UINT32)T->VBlank < (UINT32)T->VSyncOffset + T->VSyncWidth) {
    return FALSE;
  }
  if ((T->HActive > 4096) || (T->VActive > 4096) || (T->HBlank > 4095) || (T->VBlank > 255)) {
    return FALSE;
  }
  Khz = T->PixelClockHz / 1000;
  if ((Khz < 13500) || (Khz > 300000)) {
    return FALSE;
  }
  if (((UINT64)T->HActive * T->VActive * 4) > FbBytes) {
    return FALSE;
  }
  return TRUE;
}

STATIC
UINT32
RefreshMilliHz (
  IN CONST A733_DISPLAY_TIMING  *T
  )
{
  UINT64  Total;

  Total = (UINT64)((UINT32)T->HActive + T->HBlank) * ((UINT32)T->VActive + T->VBlank);
  return (Total == 0) ? 0 : (UINT32)(((UINT64)T->PixelClockHz * 1000) / Total);
}

VOID
EFIAPI
A733HdmiChooseMode (
  IN  CONST A733_EDID_INFO  *Info,
  IN  UINT32                FbBytes,
  OUT A733_DISPLAY_TIMING   *Timing
  )
{
  UINTN   I;
  UINT32  R;
  INTN    Any1080;

  if (Info != NULL) {
    // 1. 1920x1080 at 60 Hz, non-interlaced
    for (I = 0; (I < Info->ModeCount) && (I < A733_EDID_MAX_MODES); I++) {
      R = RefreshMilliHz (&Info->Modes[I]);
      if (Usable (&Info->Modes[I], FbBytes) && (Info->Modes[I].HActive == 1920) && (Info->Modes[I].VActive == 1080) &&
          (R >= 59000) && (R <= 61000))
      {
        *Timing = Info->Modes[I];
        return;
      }
    }
    // 2. any 1920x1080 non-interlaced
    Any1080 = -1;
    for (I = 0; (I < Info->ModeCount) && (I < A733_EDID_MAX_MODES); I++) {
      if (Usable (&Info->Modes[I], FbBytes) && (Info->Modes[I].HActive == 1920) && (Info->Modes[I].VActive == 1080)) {
        Any1080 = (INTN)I;
        break;
      }
    }
    if (Any1080 >= 0) {
      *Timing = Info->Modes[Any1080];
      return;
    }
    // 3. the preferred mode of the sink
    if (Info->PreferredValid && (Info->PreferredIndex < Info->ModeCount) && (Info->PreferredIndex < A733_EDID_MAX_MODES) &&
        Usable (&Info->Modes[Info->PreferredIndex], FbBytes))
    {
      *Timing = Info->Modes[Info->PreferredIndex];
      return;
    }
    // 4. the first usable mode
    for (I = 0; (I < Info->ModeCount) && (I < A733_EDID_MAX_MODES); I++) {
      if (Usable (&Info->Modes[I], FbBytes)) {
        *Timing = Info->Modes[I];
        return;
      }
    }
  }
  A733HdmiFallbackTiming (Timing);
}
