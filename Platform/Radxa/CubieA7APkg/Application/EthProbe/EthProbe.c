/** @file
  EthProbe - development harness for the Cubie A7A Ethernet (GMAC0, Synopsys DWMAC 5.20 / EQoS) in the firmware.
  Not part of the FD: chainloaded from GRUB. Brings up clocks, pins and the PHY, then reads the PHY over MDIO and the
  MAC's RGMII in-band link status. Every value below is a register fact measured on our A7A (Linux vs firmware dump,
  research/boards/radxa-cubie-a7a/) or read from the CCU register table; no vendor code.

  Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

#define CCU              0x02002000UL
#define CCU_GMAC_PTP     (CCU + 0x1400)   // gate 31, mux 26:24 (0 = 24 MHz), M 4:0
#define CCU_GMAC0_PHY    (CCU + 0x1410)   // gate 31, M 4:0, parent pll-peri0-150m: M=5 -> 25 MHz to the PHY
#define CCU_GMAC0_BGR    (CCU + 0x141C)   // bit 0 bus gate, bit 16 reset, bit 17 AXI reset
#define CCU_MBUS_GATE    (CCU + 0x05E4)   // bit 11 = GMAC0 MBUS gate (already set by boot0 on our board)

#define PIO              0x02000000UL
#define PH_CFG0          (PIO + 0x400)    // PH0..PH7, 4 bits each
#define PH_CFG1          (PIO + 0x404)    // PH8..PH15
#define PH_CFG2          (PIO + 0x408)    // PH16.. (PH16 = PHY reset, output)
#define PH_DAT           (PIO + 0x410)
#define PH_DRV0          (PIO + 0x430)

#define GMAC             0x04500000UL
#define GMAC_PHYIF       (GMAC + 0x0F8)
#define GMAC_VERSION     (GMAC + 0x110)
#define GMAC_MDIO_ADDR   (GMAC + 0x200)
#define GMAC_MDIO_DATA   (GMAC + 0x204)
#define GMAC_GLUE        0x04508000UL     // Allwinner glue: +0 = RGMII mode / clock source / delays

#define PHY_ADDR         1
#define MDIO_CR          (4U << 8)        // CSR clock 150-250 MHz (the value Linux uses)

STATIC VOID
Dump (CONST CHAR16 *Tag)
{
  Print (L"EthProbe: %s: ptp %08x phy %08x bgr %08x mbus %08x | PH cfg %08x %08x %08x dat %08x drv %08x | glue %08x\n",
    Tag, MmioRead32 (CCU_GMAC_PTP), MmioRead32 (CCU_GMAC0_PHY), MmioRead32 (CCU_GMAC0_BGR), MmioRead32 (CCU_MBUS_GATE),
    MmioRead32 (PH_CFG0), MmioRead32 (PH_CFG1), MmioRead32 (PH_CFG2), MmioRead32 (PH_DAT), MmioRead32 (PH_DRV0),
    MmioRead32 (GMAC_GLUE));
}

STATIC INTN
MdioRead (UINT32 Reg)
{
  UINTN  Us;

  MmioWrite32 (GMAC_MDIO_ADDR, ((UINT32)PHY_ADDR << 21) | (Reg << 16) | MDIO_CR | (3U << 2) | BIT0);
  for (Us = 0; Us < 100000; Us += 10) {
    MicroSecondDelay (10);
    if ((MmioRead32 (GMAC_MDIO_ADDR) & BIT0) == 0) {
      return (INTN)(MmioRead32 (GMAC_MDIO_DATA) & 0xFFFF);
    }
  }
  return -1;
}

EFI_STATUS
EFIAPI
EthProbeMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  UINTN   Ms;
  INTN    Bmsr;
  UINT32  PhyIf;

  Dump (L"before");

  // Clocks: PTP 24 MHz, 25 MHz to the PHY, then the bus gate, then release both resets.
  MmioWrite32 (CCU_GMAC_PTP, 0x80000000);
  MmioWrite32 (CCU_GMAC0_PHY, 0x80000005);
  MmioOr32 (CCU_GMAC0_BGR, BIT0);
  MicroSecondDelay (10);
  MmioOr32 (CCU_GMAC0_BGR, BIT16 | BIT17);
  MicroSecondDelay (100);

  // Pins: PH0..PH15 = function 5 (RGMII0), drive level 1; PH16 = output (PHY reset, active low).
  MmioWrite32 (PH_CFG0, 0x55555555);
  MmioWrite32 (PH_CFG1, 0x55555555);
  MmioWrite32 (PH_DRV0, 0x55555555);
  MmioAndThenOr32 (PH_CFG2, ~0xFU, 0x1);

  // Glue: RGMII, internal TX clock, RX delay 10 (value measured under Linux).
  MmioWrite32 (GMAC_GLUE, 0x00011146);

  // PHY reset pulse: low 10 ms, then high and 150 ms settle (the device-tree timings).
  MmioAnd32 (PH_DAT, ~BIT16);
  MicroSecondDelay (10000);
  MmioOr32 (PH_DAT, BIT16);
  MicroSecondDelay (150000);

  Dump (L"after ");
  Print (L"EthProbe: MAC version %08x (expect ..53)\n", MmioRead32 (GMAC_VERSION));
  Print (L"EthProbe: PHY id %04x %04x (expect 7b74 4412), BMCR %04x, BMSR %04x\n",
    MdioRead (2), MdioRead (3), MdioRead (0), MdioRead (1));

  // Wait for autonegotiation (BMSR bit 5) and the link, up to 6 s.
  for (Ms = 0; Ms < 6000; Ms += 100) {
    Bmsr = MdioRead (1);
    if (Bmsr >= 0 && (Bmsr & BIT5) && (Bmsr & BIT2)) {
      break;
    }
    MicroSecondDelay (100000);
  }
  PhyIf = MmioRead32 (GMAC_PHYIF);
  Print (L"EthProbe: after %d ms BMSR %04x (aneg %d link %d), ANLPAR %04x, 1000T-STAT %04x\n",
    Ms, Bmsr, (Bmsr >> 5) & 1, (Bmsr >> 2) & 1, MdioRead (5), MdioRead (10));
  Print (L"EthProbe: MAC in-band status %08x: link %d, speed code %d, full duplex %d (MAC_CONFIG %08x)\n",
    PhyIf, (PhyIf >> 19) & 1, (PhyIf >> 17) & 3, (PhyIf >> 16) & 1, MmioRead32 (GMAC));

  // Does the MAC only sample RGMII in-band status with its receiver enabled? Linux runs with RE|TE set.
  MmioOr32 (GMAC, BIT0);
  MicroSecondDelay (50000);
  PhyIf = MmioRead32 (GMAC_PHYIF);
  Print (L"EthProbe: with RE: in-band status %08x: link %d, speed code %d, full duplex %d (MAC_CONFIG %08x)\n",
    PhyIf, (PhyIf >> 19) & 1, (PhyIf >> 17) & 3, (PhyIf >> 16) & 1, MmioRead32 (GMAC));
  MmioAnd32 (GMAC, ~BIT0);

  // DMA software reset with the PHY's RX clock running (what the SNP driver does on Start), then RE again.
  MmioOr32 (GMAC + 0x1000, BIT0);
  for (Ms = 0; Ms < 1000 && (MmioRead32 (GMAC + 0x1000) & BIT0); Ms++) {
    MicroSecondDelay (1000);
  }
  MmioOr32 (GMAC, BIT0 | BIT1);
  MicroSecondDelay (50000);
  PhyIf = MmioRead32 (GMAC_PHYIF);
  Print (L"EthProbe: after SWR (%d ms) + RE/TE: in-band status %08x: link %d, speed code %d, full duplex %d\n",
    Ms, PhyIf, (PhyIf >> 19) & 1, (PhyIf >> 17) & 3, (PhyIf >> 16) & 1);
  Print (L"EthProbe: glue regs 40 %08x 48 %08x 84 %08x 8c %08x 90 %08x c0 %08x\n",
    MmioRead32 (GMAC_GLUE + 0x40), MmioRead32 (GMAC_GLUE + 0x48), MmioRead32 (GMAC_GLUE + 0x84),
    MmioRead32 (GMAC_GLUE + 0x8C), MmioRead32 (GMAC_GLUE + 0x90), MmioRead32 (GMAC_GLUE + 0xC0));
  MmioAnd32 (GMAC, ~(BIT0 | BIT1));
  Print (L"EthProbe . Done.\n");
  return EFI_SUCCESS;
}
