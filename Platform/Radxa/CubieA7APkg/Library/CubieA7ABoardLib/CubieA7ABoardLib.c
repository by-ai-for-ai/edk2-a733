/** @file
  Radxa Cubie A7A board description - DRAFT, every action disabled.

  Values in the comments come from the device tree (alexcaoys/allwinner-bsp
  configs/linux-6.18/sun60i-a733-cubie-a7a.dts). Each pin is switched to
  A733_PIN_DEF only after it has been checked against the board's live PIO /
  R_PIO / PMIC dump taken under the vendor image (see docs/ports/SATURDAY.md).

  Copyright (c) 2026, by-ai-for-ai contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/A733BoardLib.h>

STATIC CONST A733_BOARD_DESC  mCubieA7A = {
  "Radxa Cubie A7A",
  "Radxa",
  "Radxa",
  "radxa,cubie-a7a",
  A733_PIN_NONE,     // PciePower: DT power-gpios = PE11 active-high          -> A733_PIN_DEF ('E', 11, 1)
  A733_PIN_NONE,     // PciePerst: DT reset-gpios = PE13 (same notation as the
                     //            Orange Pi's PD22, asserted = low)           -> A733_PIN_DEF ('E', 13, 0)
  A733_PIN_NONE,     // PcieWake:  DT wake-gpios  = PE12                       -> A733_PIN_DEF ('E', 12, 1)
  A733_PIN_NONE,     // UsbVbus1:  DT usb1-vbus   = PM5 active-high (R_PIO)    -> A733_PIN_DEF ('M', 5, 1)
  FALSE,             // EnableDc1Sw1: DT gmac0 phy3v3-supply = dc1sw1          -> TRUE after the PMIC dump
  FALSE,             // HasSpiNor: 25Q64JW fitted (mtd0 8 MB, photo); kept FALSE until the SD soak
  TRUE               // HasEthernet: gmac0 RGMII
};

CONST A733_BOARD_DESC *
EFIAPI
A733GetBoardDesc (
  VOID
  )
{
  return &mCubieA7A;
}
