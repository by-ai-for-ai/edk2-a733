/** @file
  Orange Pi 4 Pro board description.

  Every value below is what the hardware-tested drivers hardcoded up to v0.6.5
  (PCIe slot PL3/PD22/PD21, USB1 VBUS PB7 active-low, DC1SW1 for the YT8531 PHY),
  cross-checked against the vendor DT (orangepi-xunlong linux-orangepi
  orange-pi-6.6-sun60iw2, sun60i-a733-orangepi-4-pro.dts).

  Copyright (c) 2026, by-ai-for-ai contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/A733BoardLib.h>

STATIC CONST A733_BOARD_DESC  mOrangePi4Pro = {
  "Orange Pi 4 Pro",
  "Orange Pi",
  "Xunlong",
  "xunlong,orangepi-4-pro",
  A733_PIN_DEF ('L', 3, 1),        // PciePower: M.2 slot 3.3 V enable, active-high
  A733_PIN_DEF ('D', 22, 0),       // PciePerst: PERST# asserted = low
  A733_PIN_DEF ('D', 21, 1),       // PcieWake: driven high as output (as before)
  A733_PIN_DEF ('B', 7, 0),        // UsbVbus1: active-low
  A733_PIN_NONE,                   // UsbVbus0: none
  TRUE,                            // EnableDc1Sw1: YT8531 Ethernet PHY 3.3 V
  TRUE,                            // HasSpiNor: 16 MB XMC
  TRUE,                            // HasEthernet
  0,                               // GmacGlue: not measured on a 4 Pro yet (firmware Ethernet not built for it)
  A733_PIN_NONE,                   // GmacPhyReset: vendor DT reset-gpios is empty
  FALSE,                           // HasWifiAic8800: not brought up in the firmware on this board yet
  A733_PIN_NONE                    // WifiReset
};

CONST A733_BOARD_DESC *
EFIAPI
A733GetBoardDesc (
  VOID
  )
{
  return &mOrangePi4Pro;
}
