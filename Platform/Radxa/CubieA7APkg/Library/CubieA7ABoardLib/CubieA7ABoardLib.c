/** @file
  Radxa Cubie A7A board description - every action checked against the board's live evidence (2026-12-06).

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
  A733_PIN_DEF ('E', 11, 1),  // PciePower: Radxa live DT power-gpios = PE11 active-high (slot 3V3 = dcdc1, 1V8 = bldo1)
  A733_PIN_DEF ('E', 13, 0),  // PciePerst: Radxa live DT reset-gpios = PE13, asserted low; live gpio-141 'reset' out hi
  A733_PIN_DEF ('E', 12, 1),  // PcieWake: Radxa live DT wake-gpios = PE12; live gpio-140 'wake' out hi
  A733_PIN_DEF ('M', 5, 1),  // UsbVbus1: usb1-vbus PM5 active-high - live under Radxa 5.15: gpio-389 out hi
  A733_PIN_DEF ('L', 2, 1),  // UsbVbus0: usb0-vbus PL2 active-high - live: gpio-354 out hi. Host-only USB-A ports;
                             //           without these the ports are unpowered under EDK2 (no keyboard, 2026-12-06)
  TRUE,              // EnableDc1Sw1: gmac0 phy3v3-supply = dc1sw1 (Radxa live DT, only consumer); OFF at EDK2 hand-off
                     //               (AXP 0x11 = 0x17) - Radxa U-Boot turns it on, so do we, for the OS's Ethernet PHY
  FALSE,             // HasSpiNor: 25Q64JW fitted (mtd0 8 MB, photo); kept FALSE until the SD soak
  TRUE,              // HasEthernet: gmac0 RGMII
  0x00011146,        // GmacGlue: live under Linux (rx-delay 10, internal transmit clock)
  A733_PIN_DEF ('H', 16, 0), // GmacPhyReset: PH16, active low (10 ms low, 150 ms settle)
  FALSE,             // HasWifiAic8800: no SDIO chip here; the Wi-Fi module is on USB (below)
  A733_PIN_NONE,     // WifiReset
  A733_PIN_DEF ('M', 0, 1),  // UsbWifiPower: PM0 USB_WIFI_PWR switches 3.3 V to the FCU760K (schematic p13; DT wifi_power_en)
  A733_PIN_DEF ('M', 1, 1),  // UsbWifiEnable: PM1 WL-REG-ON = the module's CHIP_EN (DT wifi_chip_en). Both were left
                             //                undriven by the firmware until 2026-12-12: the module was off and
                             //                nothing showed on hub port 4. With them on it enumerates there.
  TRUE               // Usb3Gen1Only: Radxa specifies the USB 3 port for 5 Gb/s. At 10 Gb/s a UAS drive failed writes under
                     //               Linux and stalled the firmware's start for 35 minutes (issue #12)
};

CONST A733_BOARD_DESC *
EFIAPI
A733GetBoardDesc (
  VOID
  )
{
  return &mCubieA7A;
}
