/** @file
  Orange Pi Zero 3W board description - DRAFT, every action disabled.

  Values in the comments come from the vendor device tree (orangepi-xunlong
  linux-orangepi orange-pi-6.6-sun60iw2, sun60i-a733-orangepi-zero3w.dts) and the
  vendor spec sheet. Each pin is switched on only after it has been checked against
  the board's live PIO / R_PIO / PMIC dump (see docs/ports/SATURDAY.md).

  Copyright (c) 2026, by-ai-for-ai contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/A733BoardLib.h>

STATIC CONST A733_BOARD_DESC  mOrangePiZero3W = {
  "Orange Pi Zero 3W",
  "Orange Pi",
  "Xunlong",
  "xunlong,orangepi-zero3w",   // Armbian patch 0006; the vendor DT still says orangepi-4-pro
  A733_PIN_NONE,     // PciePower: not in DT (FPC socket) - find on the board
  A733_PIN_NONE,     // PciePerst: NOT in DT -> PCIe stays off until found
  A733_PIN_NONE,     // PcieWake:  DT wake-gpios = PD21
  A733_PIN_NONE,     // UsbVbus1: none. PL8 (usb0-vbus) is the SOURCE switch of the dual-role USB-C/DP port, owned by
                     // an FUSB302 (i2c 0x22, try-power-role sink). Driving it blindly would back-feed a host or
                     // charger on that port; it was high in the evidence only because the glasses (a sink) were attached.
  A733_PIN_NONE,     // UsbVbus0: none (see above; PL8 belongs to the Type-C controller)
  FALSE,             // EnableDc1Sw1: gmac0 disabled, no Ethernet -> leave off
  FALSE,             // HasSpiNor: spi0 disabled in DT, none in the spec sheet
  FALSE,             // HasEthernet
  0,                 // GmacGlue: no Ethernet
  A733_PIN_NONE,     // GmacPhyReset
  TRUE,              // HasWifiAic8800: AIC8800D80 on SMHC1 (sdio vendor c8a1:0082, CCCR 3.0, two functions)
  A733_PIN_DEF ('M', 1, 0)  // WifiReset: PM1 (DT pwrseq reset-gpios, WL_REG_ON), active low
};

CONST A733_BOARD_DESC *
EFIAPI
A733GetBoardDesc (
  VOID
  )
{
  return &mOrangePiZero3W;
}
