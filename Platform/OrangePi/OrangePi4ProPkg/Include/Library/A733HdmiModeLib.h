/** @file
  Display-mode arithmetic for the Allwinner A733 HDMI path (Synopsys DesignWare TX + Allwinner top PHY + TCON-TV).

  Pure logic: no register access, no protocols, so it builds and is tested on a development host.

  Where each part comes from:
  - Top-PHY PLL limits (VCO 1.26 to 2.52 GHz, pre-divider 1 or 2, post-divider 1 to 128): A733 User Manual V1.00,
    table 4-2, PLL_HDMI. The manual gives no register layout for this PLL: the field positions are a register fact from
    the vendor BSP (phy_top.c), and two settings read live from a board (148.5 and 85.5 MHz) agree with them.
  - The PLL solver: written for this library from output = reference * N / (M * P). It uses no vendor table or search.
  - Synopsys PHY values: register values from the vendor BSP (phy_snps.c), kept as data. The 148.5 MHz row was also read
    live. The division into clock bands is ours.
  - Frame composer: register offsets and bits of the Synopsys DesignWare HDMI TX, as named in mainline Linux
    (drivers/gpu/drm/bridge/synopsys/dw-hdmi.h); AVI fields from CEA-861; fixed values read live at 1080p60.
  - TCON-TV: A733 User Manual V1.00, chapter 15.2 (register list and the 2D progressive table), checked against the
    values read live at 1080p60. What the manual leaves open (start delay, fill lines) is said at A733HdmiTconRegs.
  - Reference clock: A733 User Manual V1.00, XO_CTRL0_REG, DCXO_ST.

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
  UINT32    Basic1;      ///< +0x098 vertical total * 2
  UINT32    Basic2;      ///< +0x09C active size
  UINT32    Basic3;      ///< +0x0A0 HT / HBP
  UINT32    Basic4;      ///< +0x0A4 VT * 2 / VBP
  UINT32    Basic5;      ///< +0x0A8 HSPW / VSPW
  UINT32    FillStart;   ///< +0x304
  UINT32    FillEnd;     ///< +0x308
  UINT32    Ctl;         ///< +0x090 enable | start delay
} A733_HDMI_TCON;

#define A733_HDMI_FC_MAX_REGS    40

/**
  Reference clock in kHz from XO_CTRL0_REG (RTC 0x07090160) bits 15:14: 0 and 3 = 24 MHz, 1 = 19.2 MHz, 2 = 26 MHz.
**/
UINT32
EFIAPI
A733HdmiXoRefKhz (
  IN UINT32  XoCtrl
  );

/**
  Top-PHY PLL setting for a pixel (TMDS, 8 bit) clock in kHz: the N/M/P with the smallest error whose VCO is in range.
  148.5 MHz from 26 MHz is the one exception, the fractional setting read live from the board. FALSE when no setting is
  within 0.5 percent; Pll is then not to be used.
**/
BOOLEAN
EFIAPI
A733HdmiSelectPll (
  IN  UINT32         RefKhz,
  IN  UINT32         ClockKhz,
  OUT A733_HDMI_PLL  *Pll
  );

/**
  Synopsys PHY PLL and output-drive values for the clock band that holds ClockKhz, 8-bit colour. FALSE below 25 MHz or
  above 340 MHz.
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

/**
  TCON-TV registers for a progressive timing.

  START_DELAY: the manual gives the field and its unit (lines) but no rule for the value. The value read live at 1080p60
  is 31 of 45 blanking lines; other modes get the same share of their own blanking, never more than 31.

  Fill lines: the manual says the 2D modes need none. The live 1080p60 values are the lines Vt + 1 and Vt, from bit 12 up;
  the same relation is kept for other modes. The upper half of +0x0A4 (Vt * 2) is also a live value the manual omits.
**/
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
