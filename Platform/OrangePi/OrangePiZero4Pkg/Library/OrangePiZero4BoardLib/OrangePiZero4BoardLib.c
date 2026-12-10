/** @file
  Orange Pi Zero 4 board description.

  Every value was read live on our Zero 4 (6 GB, schematic V1.0) under Orange Pi's own Ubuntu (Linux 6.6.98-sun60iw2,
  image 1.0.0, 2026-12-09) or taken from Orange Pi's Zero 4 schematic V1.0/V1.5. The live device tree, register dumps
  and pin tables are kept with the board's research notes.

  Copyright (c) 2026, by-ai-for-ai contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/A733BoardLib.h>

STATIC CONST A733_BOARD_DESC  mOrangePiZero4 = {
  "Orange Pi Zero 4",
  "Orange Pi",
  "Xunlong",
  "xunlong,orangepi-zero4",   // the vendor DT carries the 4 Pro tree's compatible
  A733_PIN_NONE,     // PciePower: 16-pin PCIe/USB 3 FPC - not mapped yet, PCIe stays off
  A733_PIN_NONE,     // PciePerst
  A733_PIN_NONE,     // PcieWake
  A733_PIN_NONE,     // UsbVbus1: none - the 13-pin header's USB (EHCI1/OHCI1) takes 5 V straight from pin 1
  A733_PIN_NONE,     // UsbVbus0: none - PL8 (usb0-vbus) is the USB-C source switch, owned by the Type-C driver
  TRUE,              // EnableDc1Sw1: gmac0 phy3v3-supply = axp8191-dc1sw1 (live regulator summary); 0x11 = 0x1F
                     //               under vendor Linux. The driver only sets bit 3 if it is off.
  FALSE,             // HasSpiNor: none fitted
  TRUE,              // HasEthernet: gmac0 RGMII, Motorcomm YT8531 (PHY id 0x4f51e91b) at MDIO address 1
  0x00011145,        // GmacGlue: live under vendor Linux = RGMII, transmit clock from the PHY (aw,rgmii-clk-ext)
  A733_PIN_NONE,     // GmacPhyReset: none - DT reset-gpios is empty, PH16 is unclaimed (live pinmux)
  TRUE,              // HasWifiAic8800: same AIC8800D80 module and wiring as the Zero 3W (SDIO on SMHC1 PG0-PG5,
                     //                 vendor DT wlan_busnum 1, rails bldo5 + cldo1 at 1.8 V)
  A733_PIN_DEF ('M', 1, 0)  // WifiReset: PM1 (vendor DT wlan_regon, WL_REG_ON), active low
};

CONST A733_BOARD_DESC *
EFIAPI
A733GetBoardDesc (
  VOID
  )
{
  return &mOrangePiZero4;
}
