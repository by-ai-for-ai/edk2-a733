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
  A733_PIN_NONE,     // UsbVbus1:  DT usb0-vbus = PL8 active-high (usb0, not usb1 - check the port map)
  FALSE,             // EnableDc1Sw1: gmac0 disabled, no Ethernet -> leave off
  FALSE,             // HasSpiNor: spi0 disabled in DT, none in the spec sheet
  FALSE              // HasEthernet
};

CONST A733_BOARD_DESC *
EFIAPI
A733GetBoardDesc (
  VOID
  )
{
  return &mOrangePiZero3W;
}
