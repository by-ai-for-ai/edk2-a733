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
  A733_PIN_NONE,                   // PciePower: the working board drives no slot-power GPIO; the slot 3.3 V is the always-on axp8191-dcdc1
                                   // (live DT pcie3v3-supply). PL3 is the S-UART pin in the vendor DT (arisc_config, function 3).
  A733_PIN_DEF ('D', 22, 0),       // PciePerst: PERST# asserted = low
  A733_PIN_DEF ('D', 21, 1),       // PcieWake: driven high as output (as before)
  A733_PIN_DEF ('B', 7, 0),        // UsbVbus1: active-low
  A733_PIN_NONE,                   // UsbVbus0: none
  TRUE,                            // EnableDc1Sw1: YT8531 Ethernet PHY 3.3 V
  TRUE,                            // HasSpiNor: 16 MB XMC
  TRUE,                            // HasEthernet
  0x00011145,                      // GmacGlue: read live at 0x04508000 under vendor Linux 6.6.98 (RGMII, transmit clock from the PHY, aw,rgmii-clk-ext)
  A733_PIN_NONE,                   // GmacPhyReset: none - vendor DT ethernet-phy@1 reset-gpios is empty
  TRUE,                            // HasWifiAic8800: vendor DT rfkill/wlan wlan_busnum 1 (SMHC1), rails bldo5 + cldo1 at 1.8 V
  A733_PIN_DEF ('M', 1, 0),        // WifiReset: vendor DT wlan_regon <R_PIO 1 1 0> = PM1, active low
  A733_PIN_NONE,                   // UsbWifiPower: the Wi-Fi is on SDIO
  A733_PIN_NONE,                   // UsbWifiEnable
  TRUE,                            // PcieColdStart: booted on this board 2026-12-16 (link up on attempt 0)
  TRUE                             // HdmiModeFromEdid: booted on this board 2026-12-16 (1366x768 sink, picture confirmed)
};

CONST A733_BOARD_DESC *
EFIAPI
A733GetBoardDesc (
  VOID
  )
{
  return &mOrangePi4Pro;
}
