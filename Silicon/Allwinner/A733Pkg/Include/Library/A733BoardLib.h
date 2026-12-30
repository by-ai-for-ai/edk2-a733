/** @file
  Board description for A733 boards: every board-specific pin or switch the shared
  drivers touch lives in one table per board (Platform/<Vendor>/<Board>Pkg/Library/
  <Board>BoardLib). Rules:
    - No voltages here. Drivers only ever flip single, already-verified switches.
    - Each entry is checked line by line against that board's live pin/PMIC dump
      before it is set Present; unknown = A733_PIN_NONE / FALSE.

  Copyright (c) 2026, by-ai-for-ai contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef A733_BOARD_LIB_H_
#define A733_BOARD_LIB_H_

#include <Library/A733GpioLib.h>

typedef struct {
  CONST CHAR8  *Name;           ///< e.g. "Orange Pi 4 Pro"
  CONST CHAR8  *Vendor;         ///< e.g. "Orange Pi"
  CONST CHAR8  *Manufacturer;   ///< SMBIOS Type 1/2 manufacturer, e.g. "Xunlong"
  CONST CHAR8  *Compatible;     ///< DT compatible, for logs/assertions only (never to select a board)

  // PCIe slot / FPC (SunxiPcieDxe). Level = the level that means "on"/"asserted".
  A733_PIN     PciePower;       ///< slot power enable
  A733_PIN     PciePerst;       ///< PERST#: Level = asserted level; released by driving !Level
  A733_PIN     PcieWake;        ///< WAKE#: driven to Level as an output (Orange Pi 4 Pro behaviour)

  // USB (SunxiUsbDxe)
  A733_PIN     UsbVbus1;        ///< VBUS enable for EHCI1/OHCI1 (Orange Pi 4 Pro PB7; Cubie A7A usb1-vbus PM5)
  A733_PIN     UsbVbus0;        ///< second host VBUS switch (Cubie A7A usb0-vbus PL2). Never a dual-role USB-C
                                ///< port: there VBUS belongs to the Type-C controller (Zero 3W PL8 stays NONE)

  // PMIC (SunxiPmicDxe): only single switches, never voltages.
  BOOLEAN      EnableDc1Sw1;    ///< DC1SW1 feeds the Ethernet PHY 3.3 V on boards with Ethernet

  // Capabilities
  BOOLEAN      HasSpiNor;
  BOOLEAN      HasEthernet;

  // Ethernet (SunxiGmacPlatformDxe). Only read when HasEthernet is TRUE.
  UINT32       GmacGlue;        ///< GMAC0 glue register (0x04508000) value Linux programs on this board, read live.
                                ///< Bits 1:0 = transmit clock (1 = from the PHY, aw,rgmii-clk-ext; 2 = internal),
                                ///< bit 2 = RGMII. 0 = not measured yet: the driver then does not register.
  A733_PIN     GmacPhyReset;    ///< PHY reset line, Level = asserted level. NONE = the board has no PHY reset pin.

  // Wi-Fi (SunxiAic8800Dxe). Only read when HasWifiAic8800 is TRUE.
  BOOLEAN      HasWifiAic8800;  ///< an AIC8800D80 on SMHC1 (SDIO on PG0-PG5, function 2)
  A733_PIN     WifiReset;       ///< the chip's reset/enable line, Level = asserted (reset) level

  // A Wi-Fi module on USB (SunxiUsbDxe switches it on so it enumerates like any other USB device).
  // Level = the level that means "on". NONE on boards without one.
  A733_PIN     UsbWifiPower;    ///< the module's supply switch (Cubie A7A PM0: 3.3 V to the FCU760K)
  A733_PIN     UsbWifiEnable;   ///< the module's chip-enable (Cubie A7A PM1), driven after the supply

  // Behaviour switched on per board, after it was proven on that board. The fields come last, so a board table that
  // does not name them keeps the shared default (FALSE).
  BOOLEAN      PcieColdStart;     ///< SunxiPcieDxe: TRUE = wait for the link to drop under PERST#, settle and retry, and
                                  ///< shut the NVMe controller down at ExitBootServices. FALSE = one link attempt.
  BOOLEAN      HdmiModeFromEdid;  ///< SunxiHdmiDxe: TRUE = read the sink's EDID and choose the mode from it.
                                  ///< FALSE = fixed CEA 1920x1080p60, no DDC access and no hot-plug wait.
} A733_BOARD_DESC;

/**
  @return This board's description. Never NULL.
**/
CONST A733_BOARD_DESC *
EFIAPI
A733GetBoardDesc (
  VOID
  );

#endif
