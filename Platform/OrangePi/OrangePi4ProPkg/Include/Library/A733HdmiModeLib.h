/** @file
  Display-mode arithmetic for the Allwinner A733 HDMI path (Synopsys DesignWare TX + Allwinner top PHY + TCON-TV).

  Pure logic: no register access, no protocols, so it builds and is tested on a development host.
  Every table and formula is ported from the vendor BSP the board runs (sunxi_device/hardware/lowlevel_hdmi20/
  phy_top.c, phy_snps.c, dw_fc.c, lowlevel_tcon/tcon_tv_reg.c) and from the U-Boot series patch 0012
  ("calculate the PLL for clocks not in the table"). The Allwinner top-PHY PLL table is a fixed list of clocks:
  a clock outside it must be calculated, never rounded to the nearest entry.

  Copyright (c) 2026, carpi-os contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef A733_HDMI_MODE_LIB_H_
#define A733_HDMI_MODE_LIB_H_

#include <Uefi.h>
#include <Library/A733EdidLib.h>

///
/// The four top-PHY PLL registers (TPHY + 0x20, 0x28, 0x2C, 0x30).
///
typedef struct {
  UINT32    Value;
  UINT32    Ldo;
  UINT32    Pattern0;
  UINT32    Pattern1;
} A733_HDMI_PLL;

///
/// Synopsys PHY registers over its I2C: mpll (0x06, 0x10, 0x11) and drive (0x19, 0x0E, 0x09).
///
typedef struct {
  UINT16    Mpll[3];
  UINT16    Drive[3];
} A733_HDMI_PHY;

typedef struct {
  UINT16    Off;
  UINT8     Val;
} A733_HDMI_REG8;

///
/// TCON-TV registers, offsets from the TCON-TV base.
///
typedef struct {
  UINT32    IoPol;       ///< +0x088
  UINT32    Basic4;      ///< +0x098 vertical total * 2
  UINT32    Basic0;      ///< +0x09C active size
  UINT32    Basic3;      ///< +0x0A0 HT / HBP
  UINT32    Basic4B;     ///< +0x0A4 VT * 2 / VBP
  UINT32    Basic5;      ///< +0x0A8 HSPW / VSPW
  UINT32    FillStart;   ///< +0x304
  UINT32    FillEnd;     ///< +0x308
  UINT32    Ctl;         ///< +0x090 enable | start delay
} A733_HDMI_TCON;

#define A733_HDMI_FC_MAX_REGS    40

/**
  Reference clock in kHz from XO_CTRL_REG (RTC 0x07090160) bits 15:14: 0 and 3 = 24 MHz, 1 = 19.2 MHz, 2 = 26 MHz.
**/
UINT32
EFIAPI
A733HdmiXoRefKhz (
  IN UINT32  XoCtrl
  );

/**
  Select the top-PHY PLL for a pixel (TMDS, 8 bit) clock in kHz: a table row within 0.1 percent, else the exact
  N/M1/P0 search of the vendor driver, else the nearest table row. TRUE when a setting was produced.
**/
BOOLEAN
EFIAPI
A733HdmiSelectPll (
  IN  UINT32         RefKhz,
  IN  UINT32         ClockKhz,
  OUT A733_HDMI_PLL  *Pll
  );

/**
  Synopsys PHY mpll (nearest row of the 8-bit table) and drive (by TMDS clock range) values. FALSE when the drive
  table has no range for the clock (below 25 MHz or above 600 MHz).
**/
BOOLEAN
EFIAPI
A733HdmiSelectPhy (
  IN  UINT32         ClockKhz,
  OUT A733_HDMI_PHY  *Phy
  );

/**
  CEA-861 VIC of a progressive timing, 0 when the timing is not a CEA mode.
**/
UINT8
EFIAPI
A733HdmiVicFor (
  IN CONST A733_DISPLAY_TIMING  *Timing
  );

/**
  Frame-composer and video-path byte registers (offset from the DW base) for a progressive timing. Returns the count.
**/
UINTN
EFIAPI
A733HdmiFcRegs (
  IN  CONST A733_DISPLAY_TIMING  *Timing,
  IN  UINT8                      Vic,
  OUT A733_HDMI_REG8             *Regs,
  IN  UINTN                      MaxRegs
  );

VOID
EFIAPI
A733HdmiTconRegs (
  IN  CONST A733_DISPLAY_TIMING  *Timing,
  OUT A733_HDMI_TCON             *Tcon
  );

/**
  The mode used when no EDID can be read, and when the EDID has no usable progressive mode: CEA 1920x1080p60 (VIC 16).
**/
VOID
EFIAPI
A733HdmiFallbackTiming (
  OUT A733_DISPLAY_TIMING  *Timing
  );

/**
  Boot mode policy: 1080p60 non-interlaced when the sink lists it, else the EDID preferred mode when it is progressive,
  else the first progressive mode, else the fallback. A pixel clock above 300 MHz and a frame buffer larger than FbBytes are skipped.
**/
VOID
EFIAPI
A733HdmiChooseMode (
  IN  CONST A733_EDID_INFO  *Info,
  IN  UINT32                FbBytes,
  OUT A733_DISPLAY_TIMING   *Timing
  );

#endif
