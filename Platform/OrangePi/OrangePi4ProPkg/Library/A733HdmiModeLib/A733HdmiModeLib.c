/** @file
  Display-mode arithmetic for the A733 HDMI path. See A733HdmiModeLib.h.

  Copyright (c) 2026, carpi-os contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/A733HdmiModeLib.h>

typedef struct {
  UINT32    ClockKhz;
  UINT32    Value;
  UINT32    Ldo;
  UINT32    Pattern0;
  UINT32    Pattern1;
} PLL_ROW;

//
// phy_top.c, sun60i_phypll_26m / sun60i_phypll_24m. The 85.5 MHz row of the 26 MHz table is the one added by the
// project's U-Boot series patch 0012 (measured on the board with the BSP driver: 0xE819AA02).
//
STATIC CONST PLL_ROW  mPll26[] = {
  { 13500, 0xE8673500, 0x00035000, 0x00000000, 0x30000000 },
  { 27000, 0xE8595C00, 0x00035000, 0x80000000, 0x30000000 },
  { 54000, 0xE80C1A00, 0x00035000, 0x80000000, 0x30000000 },
  { 65000, 0xE8235A00, 0x00035000, 0x80000000, 0x30000000 },
  { 74250, 0xE81F5A00, 0x00035000, 0x80000000, 0x30000000 },
  { 85500, 0xE819AA02, 0x00035000, 0x00000000, 0x30000000 },
  { 108000, 0xE80C3500, 0x00035000, 0x00000000, 0x30000000 },
  { 148500, 0xE80F5A00, 0x00035000, 0x80000000, 0x30000000 },
  { 185625, 0xE80F5A00, 0x00035000, 0x80000000, 0x30000000 },
  { 297000, 0xE807B602, 0x00035000, 0x00000000, 0x30000000 },
  { 371250, 0xE807B602, 0x00035000, 0x00000000, 0x30000000 },
  { 594000, 0xE803B602, 0x00035000, 0x00000000, 0x30000000 },
};

STATIC CONST PLL_ROW  mPll24[] = {
  { 13500, 0xE85F3500, 0x00035000, 0x00000000, 0x30000000 },
  { 27000, 0xE8576200, 0x00035000, 0x80000000, 0x30000000 },
  { 54000, 0xE82B6200, 0x00035000, 0x80000000, 0x30000000 },
  { 65000, 0xE8246200, 0x00035000, 0x80000000, 0x30000000 },
  { 74250, 0xE81F6200, 0x00035000, 0x80000000, 0x30000000 },
  { 148500, 0xE80F6200, 0x00035000, 0x80000000, 0x30000000 },
  { 185625, 0xE80F6200, 0x00035000, 0x80000000, 0x30000000 },
  { 297000, 0xE8076200, 0x00035000, 0x00000000, 0x30000000 },
  { 371250, 0xE8076200, 0x00035000, 0x00000000, 0x30000000 },
  { 594000, 0xE8036200, 0x00035000, 0x00000000, 0x30000000 },
};

#define PLLVCO_MIN_KHZ  1260000
#define PLLVCO_MAX_KHZ  2250000
#define PLL_N_MAX       255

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

//
// _top_phy_pll_auto_cal of the vendor driver: smallest difference to the exact clock over M1 in 1..2, N in 1..255,
// P0 in 1..128 with the VCO in 1.26..2.25 GHz; among the equals prefer M1 = 1, then the highest VCO (first found).
//
STATIC
BOOLEAN
PllAutoCal (
  IN  UINT32         RefKhz,
  IN  UINT32         ClockKhz,
  OUT A733_HDMI_PLL  *Pll
  )
{
  UINT64  Min;
  UINT64  Vco;
  UINT64  Diff;
  UINT64  BestVco;
  UINT32  M;
  UINT32  N;
  UINT32  P;
  UINT32  BestM;
  UINT32  BestN;
  UINT32  BestP;
  BOOLEAN HasM1;
  BOOLEAN Found;
  UINT32  Pass;

  Min = ~(UINT64)0;
  for (M = 1; M <= 2; M++) {
    for (N = 1; N <= PLL_N_MAX; N++) {
      Vco = ((UINT64)RefKhz * N) / M;
      if ((Vco < PLLVCO_MIN_KHZ) || (Vco > PLLVCO_MAX_KHZ)) {
        continue;
      }
      for (P = 1; P <= 128; P++) {
        Diff = Diff64 (Vco / P, ClockKhz);
        if (Diff < Min) {
          Min = Diff;
        }
      }
    }
  }
  if (Min == ~(UINT64)0) {
    return FALSE;
  }

  //
  // The vendor driver keeps the first five equal results, then prefers M1 = 1 and the highest RefKhz*N. Walking in the
  // same order and keeping the first strictly better candidate gives the same pick as long as fewer than six results tie.
  //
  HasM1 = FALSE;
  for (Pass = 0; Pass < 2; Pass++) {
    BestVco = 0;
    BestM   = 0;
    BestN   = 0;
    BestP   = 0;
    Found   = FALSE;
    for (M = 1; M <= 2; M++) {
      if ((Pass == 1) && HasM1 && (M != 1)) {
        continue;
      }
      for (N = 1; N <= PLL_N_MAX; N++) {
        Vco = ((UINT64)RefKhz * N) / M;
        if ((Vco < PLLVCO_MIN_KHZ) || (Vco > PLLVCO_MAX_KHZ)) {
          continue;
        }
        for (P = 1; P <= 128; P++) {
          if (Diff64 (Vco / P, ClockKhz) != Min) {
            continue;
          }
          if (Pass == 0) {
            if (M == 1) {
              HasM1 = TRUE;
            }
          } else if (((UINT64)RefKhz * N) > BestVco) {
            BestVco = (UINT64)RefKhz * N;
            BestM   = M;
            BestN   = N;
            BestP   = P;
            Found   = TRUE;
          }
        }
      }
    }
    if ((Pass == 1) && Found) {
      Pll->Value    = 0xE8000000 | ((BestM - 1) << 1) | ((BestN - 1) << 8) | ((BestP - 1) << 16);
      Pll->Ldo      = 0x00035000;
      Pll->Pattern0 = 0x00000000;
      Pll->Pattern1 = 0x30000000;
      return TRUE;
    }
  }
  return FALSE;
}

BOOLEAN
EFIAPI
A733HdmiSelectPll (
  IN  UINT32         RefKhz,
  IN  UINT32         ClockKhz,
  OUT A733_HDMI_PLL  *Pll
  )
{
  CONST PLL_ROW  *Table;
  UINTN          Size;
  UINTN          I;
  UINTN          Index;

  if (Pll == NULL) {
    return FALSE;
  }

  Table = NULL;
  Size  = 0;
  if (RefKhz == 26000) {
    Table = mPll26;
    Size  = ARRAY_SIZE (mPll26);
  } else if (RefKhz == 24000) {
    Table = mPll24;
    Size  = ARRAY_SIZE (mPll24);
  }

  // 1. a table row within 0.1 percent of the clock
  for (I = 0; I < Size; I++) {
    if (Diff64 (ClockKhz, Table[I].ClockKhz) <= (ClockKhz / 1000)) {
      Pll->Value    = Table[I].Value;
      Pll->Ldo      = Table[I].Ldo;
      Pll->Pattern0 = Table[I].Pattern0;
      Pll->Pattern1 = Table[I].Pattern1;
      return TRUE;
    }
  }

  // 2. the exact clock
  if (PllAutoCal (RefKhz, ClockKhz, Pll)) {
    return TRUE;
  }

  // 3. last resort, as the vendor driver: the nearest row
  if (Size == 0) {
    return FALSE;
  }
  Index = 0;
  if (ClockKhz > Table[Size - 1].ClockKhz) {
    Index = Size - 1;
  } else {
    for (I = 0; I + 1 < Size; I++) {
      if ((ClockKhz > Table[I].ClockKhz) && (ClockKhz < Table[I + 1].ClockKhz)) {
        Index = ((Table[I + 1].ClockKhz - ClockKhz) > (ClockKhz - Table[I].ClockKhz)) ? I : I + 1;
        break;
      }
    }
  }
  Pll->Value    = Table[Index].Value;
  Pll->Ldo      = Table[Index].Ldo;
  Pll->Pattern0 = Table[Index].Pattern0;
  Pll->Pattern1 = Table[Index].Pattern1;
  return TRUE;
}

//
// phy_snps.c sun60i_mpll_rep0[], 8-bit column (opmode pll cfg, pll curr gmp ctrl, pll div ctrl).
//
typedef struct {
  UINT32    ClockKhz;
  UINT16    D1;
  UINT16    D2;
  UINT16    D3;
} MPLL_ROW;

STATIC CONST MPLL_ROW  mMpll[] = {
  { 25175, 0x0003, 0x0283, 0x0628 },
  { 27000, 0x0003, 0x0283, 0x0628 },
  { 33750, 0x0003, 0x0283, 0x0628 },
  { 35500, 0x0003, 0x0283, 0x0628 },
  { 36000, 0x0003, 0x0285, 0x0228 },
  { 40000, 0x0003, 0x0285, 0x0228 },
  { 44900, 0x0003, 0x0285, 0x0228 },
  { 49500, 0x0002, 0x1183, 0x0614 },
  { 50000, 0x0002, 0x1183, 0x0614 },
  { 50350, 0x0002, 0x1183, 0x0614 },
  { 54000, 0x0002, 0x1183, 0x0694 },
  { 56250, 0x0002, 0x1183, 0x0614 },
  { 59400, 0x0002, 0x1183, 0x0614 },
  { 65000, 0x0002, 0x1183, 0x0614 },
  { 68250, 0x0002, 0x1183, 0x0614 },
  { 71000, 0x0002, 0x1183, 0x0614 },
  { 72000, 0x0002, 0x1142, 0x0214 },
  { 73250, 0x0002, 0x1142, 0x0214 },
  { 74250, 0x0002, 0x1142, 0x0214 },
  { 82500, 0x0002, 0x1142, 0x0214 },
  { 90000, 0x0002, 0x1142, 0x0214 },
  { 99000, 0x0001, 0x20C0, 0x060A },
  { 100700, 0x0001, 0x20C0, 0x060A },
  { 108000, 0x0001, 0x20C0, 0x060A },
  { 118000, 0x0001, 0x20C0, 0x060A },
  { 144000, 0x0001, 0x2080, 0x020A },
  { 148500, 0x0001, 0x2080, 0x020A },
  { 165000, 0x0001, 0x2080, 0x020A },
  { 180000, 0x0001, 0x2080, 0x020A },
  { 185625, 0x0000, 0x3040, 0x0605 },
  { 198000, 0x0000, 0x3040, 0x0605 },
  { 216000, 0x0000, 0x3040, 0x0605 },
  { 237600, 0x0000, 0x3040, 0x0605 },
  { 288000, 0x0000, 0x3041, 0x0205 },
  { 297000, 0x0000, 0x3041, 0x0205 },
  { 330000, 0x0000, 0x3041, 0x0205 },
  { 360000, 0x0640, 0x3041, 0x0205 },
  { 371250, 0x0640, 0x3041, 0x0205 },
  { 396000, 0x0640, 0x3041, 0x0205 },
  { 432000, 0x0640, 0x3041, 0x0205 },
  { 495000, 0x0640, 0x3080, 0x0005 },
  { 505250, 0x0640, 0x3080, 0x0005 },
  { 552750, 0x0640, 0x3080, 0x0005 },
  { 594000, 0x0640, 0x3080, 0x0005 },
};

STATIC CONST struct {
  UINT32    Min;
  UINT32    Max;
  UINT16    D1;
  UINT16    D2;
  UINT16    D3;
} mDrive[] = {
  { 25000, 165000, 0x0007, 0x8160, 0x8188 },
  { 165000, 340000, 0x0004, 0x8040, 0x8E85 },
  { 340000, 600000, 0x0000, 0x80C0, 0x82F6 },
};

BOOLEAN
EFIAPI
A733HdmiSelectPhy (
  IN  UINT32         ClockKhz,
  OUT A733_HDMI_PHY  *Phy
  )
{
  UINTN   I;
  UINTN   Row;
  UINTN   Size;

  if (Phy == NULL) {
    return FALSE;
  }

  Size = ARRAY_SIZE (mMpll);
  Row  = 0;
  if (ClockKhz < mMpll[0].ClockKhz) {
    Row = 0;
  } else if (ClockKhz > mMpll[Size - 1].ClockKhz) {
    Row = Size - 1;
  } else {
    for (I = 0; I < Size; I++) {
      if (ClockKhz == mMpll[I].ClockKhz) {
        Row = I;
        break;
      }
    }
    if (I == Size) {
      for (I = 0; I + 1 < Size; I++) {
        if ((ClockKhz < mMpll[I].ClockKhz) || (ClockKhz > mMpll[I + 1].ClockKhz)) {
          continue;
        }
        Row = ((ClockKhz - mMpll[I].ClockKhz) > (mMpll[I + 1].ClockKhz - ClockKhz)) ? I + 1 : I;
        break;
      }
    }
  }
  Phy->Mpll[0] = mMpll[Row].D1;
  Phy->Mpll[1] = mMpll[Row].D2;
  Phy->Mpll[2] = mMpll[Row].D3;

  for (I = 0; I < ARRAY_SIZE (mDrive); I++) {
    if ((ClockKhz >= mDrive[I].Min) && (ClockKhz < mDrive[I].Max)) {
      Phy->Drive[0] = mDrive[I].D1;
      Phy->Drive[1] = mDrive[I].D2;
      Phy->Drive[2] = mDrive[I].D3;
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

  Delay = (Vt > (UINT32)Timing->VActive + 5) ? (Vt - Timing->VActive - 5) : 0;
  if (Delay > 31) {
    Delay = 31;
  }

  Tcon->IoPol     = (Timing->VSyncPositive ? BIT24 : 0) | (Timing->HSyncPositive ? BIT25 : 0) | BIT26;
  Tcon->Basic4    = Vt * 2;
  Tcon->Basic0    = ((UINT32)(Timing->HActive - 1) << 16) | (UINT32)(Timing->VActive - 1);
  Tcon->Basic3    = ((Ht - 1) << 16) | (Timing->HSyncWidth + Hbp - 1);
  Tcon->Basic4B   = ((Vt * 2) << 16) | (Timing->VSyncWidth + Vbp - 1);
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
