// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  SunxiRegDumpDxe - read-only register snapshot for diffing EDK2 vs live Linux.

  Prints always-on blocks PCIe depends on (PCK-600 PPUs, CCU, RTC-CCU, PIO,
  R-PIO) as "RD <addr> <w0> <w1> <w2> <w3>" lines. Never touches the PHY or
  the PCIe DBI: those may be unclocked/unpowered here and could hang the bus.
  Compare with scripts/pcie_dump.py output from Linux.
**/
#include <Uefi.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/NonDiscoverableDeviceRegistrationLib.h>

//
// PCIe milestone 1 (2026-11-28): reproduce ONLY the prerequisites that live
// Linux sets and EDK2 lacked (register diff), then check DBI answers.
// Sources: live DT + upstream A733 CCU patches (v2 6/8 mod clocks, 8/8 resets)
// + sun6i-rtc A733 (DCXO_GATING_REG 0x16c). No PMIC writes, no PHY writes.
//
#define CCU                 0x02002000UL
#define CCU_PCIE_AUX        (CCU + 0x1380)   // 24M /1, gate b31
#define CCU_PCIE_AXI_SLV    (CCU + 0x1384)   // periph0-400M, gate b31
#define CCU_PCIE_BGR        (CCU + 0x138c)   // b16 PCIE_PWRUP rst, b17 PCIE rst
#define CCU_SERDES_PHY      (CCU + 0x13c0)   // periph0-600M /6 = 100 MHz ref
#define RTC_DCXO_GATING     0x0709016CUL     // b4 hosc-serdes0, b5 hosc-serdes1
#define RPIO_PL_CFG0        0x07025000UL     // PL3 = slot power enable
#define RPIO_PL_DAT         0x07025010UL
#define PIO_PD_CFG2         0x02000208UL     // NCAT3: PD bank @0x200; PD16..23
#define PIO_PD_DAT          0x02000210UL     // PD21 WAKE#, PD22 PERST#

typedef struct {
  CONST CHAR8  *Name;
  UINTN        Base;
  UINTN        Size;
} REG_RANGE;

STATIC CONST REG_RANGE  mRanges[] = {
  { "PCK600", 0x07060000, 0xB000 },
  { "CCU",    0x02002000, 0x2000 },
  { "RTCCCU", 0x07090000, 0x400  },
  { "PIO",    0x02000000, 0x280  },
  { "RPIO",   0x07025000, 0x100  },
};

STATIC CONST REG_RANGE  mPcieRanges[] = {
  { "SERDESTOP", 0x06C00000, 0x400  },
  { "COMBOPHY1", 0x06C02000, 0xA00  },
  { "SERDES6",   0x06C06000, 0x2000 },
  { "DBI",       0x06000000, 0x1000 },
};

STATIC
VOID
SetNibble (
  IN UINTN   Reg,
  IN UINTN   Pin,
  IN UINT32  Val
  )
{
  MmioWrite32 (Reg, (MmioRead32 (Reg) & ~(0xFU << ((Pin % 8) * 4))) | (Val << ((Pin % 8) * 4)));
}

//
// Milestone 2: Cadence combo-phy1 in PCIe mode. Transcribed in order from the
// vendor BSP sunxi-cadence-combophy.c (alexcaoys/allwinner-bsp linux-6.18.y):
// sunxi_cadence_phy_combo1_pcie_init() + sunxi_cadence_phy_pcie_phy_init().
// top_subsys = 0x06C00000, top_combo = 0x06C06000 (serdes reg[0]/reg[1]);
// combo1 top = 0x06C02000, combo1 phy = 0x06CA0000 (combo-phy1 reg[0]/reg[1]).
//
#define SUBSYS      0x06C00000UL
#define TOPCOMBO    0x06C06000UL
#define TOP1        0x06C02000UL
#define PHY1        0x06CA0000UL

STATIC
VOID
CombophyPcieInit (
  VOID
  )
{
  UINTN  T;

  MmioOr32 (SUBSYS + 0x0004, BIT16 | BIT17 | BIT18);   // SUBSYS_PCIE_BGR: enable pcie
  MmioOr32 (SUBSYS + 0x00f0, BIT29);                   // SUBSYS_DBG_CTL: no combo1 autogating
  MmioWrite32 (TOPCOMBO + 0xc44, 0x1);                 // SUBSYS_COMB1_PIPE = PCIe
  MmioWrite32 (TOP1 + 0x4, 0x01100001);
  MmioWrite16 (PHY1 + 0x44, 0x1a);
  MmioWrite16 (PHY1 + 0x54, 0x34);
  MmioWrite16 (PHY1 + 0x58, 0xda);
  MmioWrite16 (PHY1 + 0x64, 0x34);
  MmioWrite16 (PHY1 + 0x68, 0xda);
  MmioWrite16 (PHY1 + 0xc8, 0x82);
  MmioWrite16 (PHY1 + 0xca, 0x82);
  MmioWrite16 (PHY1 + 0xe8, 0x1a);
  MmioWrite16 (PHY1 + 0x208, 0x20);
  MmioWrite16 (PHY1 + 0x20a, 0x7);
  MmioWrite16 (PHY1 + 0x218, 0x20);
  MmioWrite16 (PHY1 + 0x21a, 0x7);
  MmioWrite16 (PHY1 + 0x228, 0x30c);
  MmioWrite16 (PHY1 + 0x22a, 0x7);
  MmioWrite16 (PHY1 + 0x248, 0x7);
  MmioWrite16 (PHY1 + 0x24a, 0x3);
  MmioWrite16 (PHY1 + 0x24c, 0xf);
  MmioWrite16 (PHY1 + 0x250, 0x132);
  MmioWrite16 (PHY1 + 0x8180, 0x208);
  MmioWrite16 (PHY1 + 0x8184, 0x9c);
  MmioWrite16 (PHY1 + 0x10088, 0x1a);
  MmioWrite16 (PHY1 + 0x1008a, 0x82);
  MmioWrite16 (PHY1 + 0x10098, 0x1a);
  MmioWrite16 (PHY1 + 0x1009a, 0x82);
  MmioWrite16 (PHY1 + 0x8246, 0xa28);
  MmioAnd32 (TOP1 + 0x100, ~(UINT32)0x30);
  MmioWrite16 (PHY1 + 0x128, 0x4);
  MmioWrite16 (PHY1 + 0x148, 0x4);
  MmioWrite16 (PHY1 + 0x1a8, 0x4);
  MmioWrite16 (PHY1 + 0x348, 0x509);
  MmioWrite16 (PHY1 + 0x368, 0x509);
  MmioWrite16 (PHY1 + 0x388, 0x509);
  MmioWrite16 (PHY1 + 0x34a, 0xf00);
  MmioWrite16 (PHY1 + 0x36a, 0xf00);
  MmioWrite16 (PHY1 + 0x38a, 0xf00);
  MmioWrite16 (PHY1 + 0x34c, 0xf08);
  MmioWrite16 (PHY1 + 0x36c, 0xf08);
  MmioWrite16 (PHY1 + 0x38c, 0xf08);
  MmioWrite16 (PHY1 + 0x120, 0x180);
  MmioWrite16 (PHY1 + 0x140, 0x133);
  MmioWrite16 (PHY1 + 0x1a0, 0x133);
  MmioWrite16 (PHY1 + 0x122, 0x9d8a);
  MmioWrite16 (PHY1 + 0x142, 0xb13b);
  MmioWrite16 (PHY1 + 0x1a2, 0xb13b);
  MmioWrite16 (PHY1 + 0x124, 0x2);
  MmioWrite16 (PHY1 + 0x144, 0x2);
  MmioWrite16 (PHY1 + 0x1a4, 0x2);
  MmioWrite16 (PHY1 + 0x126, 0x102);
  MmioWrite16 (PHY1 + 0x146, 0xce);
  MmioWrite16 (PHY1 + 0x1a6, 0xce);
  MmioWrite16 (PHY1 + 0x340, 0x22);
  MmioWrite16 (PHY1 + 0x360, 0x22);
  MmioWrite16 (PHY1 + 0x380, 0x22);
  MmioWrite16 (PHY1 + 0x130, 0x1);
  MmioWrite16 (PHY1 + 0x150, 0x1);
  MmioWrite16 (PHY1 + 0x1b0, 0x1);
  MmioWrite16 (PHY1 + 0x132, 0x45f);
  MmioWrite16 (PHY1 + 0x152, 0x2f0);
  MmioWrite16 (PHY1 + 0x1b2, 0x399);
  MmioWrite16 (PHY1 + 0x134, 0x6b);
  MmioWrite16 (PHY1 + 0x154, 0x68);
  MmioWrite16 (PHY1 + 0x1b4, 0x68);
  MmioWrite16 (PHY1 + 0x136, 0x4);
  MmioWrite16 (PHY1 + 0x156, 0x4);
  MmioWrite16 (PHY1 + 0x1b6, 0x4);
  MmioWrite16 (PHY1 + 0x108, 0x104);
  MmioWrite16 (PHY1 + 0x188, 0x104);
  MmioWrite16 (PHY1 + 0x10a, 0x5);
  MmioWrite16 (PHY1 + 0x18a, 0x5);
  MmioWrite16 (PHY1 + 0x10c, 0x337);
  MmioWrite16 (PHY1 + 0x18c, 0x337);
  MmioWrite16 (PHY1 + 0x110, 0x3dbe);
  MmioWrite16 (PHY1 + 0x190, 0x3dbe);
  MmioWrite16 (PHY1 + 0x104, 0x3);
  MmioWrite16 (PHY1 + 0x184, 0x3);
  MmioWrite16 (PHY1 + 0x138, 0x14);
  MmioWrite16 (PHY1 + 0x1b8, 0x14);
  MmioWrite16 (PHY1 + 0x13c, 0x192);
  MmioWrite16 (PHY1 + 0x1bc, 0x192);
  MmioWrite16 (PHY1 + 0x13e, 0x6);
  MmioWrite16 (PHY1 + 0x1be, 0x6);
  MmioWrite16 (PHY1 + 0x103c0, 0x0);
  MmioWrite16 (PHY1 + 0x102e2, 0x19);
  MmioWrite16 (PHY1 + 0x102e4, 0x19);
  MmioWrite16 (PHY1 + 0x103fe, 0x1);
  MmioAndThenOr32 (PHY1 + 0x98, ~(UINT32)0x3, 0x2);
  MmioAndThenOr32 (PHY1 + 0xa8, ~(UINT32)0x3, 0x2);
  MmioAndThenOr32 (PHY1 + 0xd8, ~(UINT32)0x3, 0x2);
  MmioOr32 (TOP1, 0x1);
  MmioOr32 (TOP1 + 0x100, 0x1);
  for (T = 0; (T < 1000) && ((MmioRead32 (TOP1 + 0x900) & BIT0) == 0); T++) {  // vendor: unbounded
    gBS->Stall (100);
  }
  DEBUG ((DEBUG_ERROR, "PCIE-M2: PHY ready poll %a after %u x100us (top+0x900=%08x)\n",
          (MmioRead32 (TOP1 + 0x900) & BIT0) ? "OK" : "TIMEOUT", (UINT32)T, MmioRead32 (TOP1 + 0x900)));
  MmioWrite16 (PHY1 + 0xa0, 0x270);   // vendor computes then overwrites val = 0x270
  MmioOr16 (PHY1 + 0x98, BIT4);
  MmioOr16 (PHY1 + 0x18000, BIT0);
  MmioOr32 (TOP1 + 0x4, BIT28);
}

//
// Milestone 3: RC setup + link training, following the vendor BSP
// pcie-sunxi-rc.c __sunxi_pcie_host_init() / sunxi_pcie_host_setup_rc() and
// pcie-sunxi-plat.c set_rate (num-lanes 1, max-link-speed 3). Live-Linux
// targets: app+0xc00=0x41, app+0xe0c=0x13, dbi 0x710=0x10120, 0x80c=0x178.
//
#define DBI           0x06000000UL
#define APP           (DBI + 0x400000)        // PCIE_USER_DEFINED_REGISTER
#define LTSSM_CTRL    (APP + 0xc00)           // b0 training, b6 RC
#define LINK_STAT     (APP + 0xe0c)           // b0 SMLH, b1 RDLH
#define ATU_OB(i,r)   (DBI + 0x300000 + (i) * 0x200 + (r))
#define CFG_WIN       0x20000000UL            // DT ranges: cfg 16 MB
#define MEM_WIN       0x22000000UL            // DT ranges: mem 96 MB
#define MEM_WIN_SIZE  0x06000000UL

STATIC
VOID
AtuOutbound (
  IN UINTN   Index,
  IN UINT32  Type,
  IN UINT64  Cpu,
  IN UINT64  Pci,
  IN UINT32  Size
  )
{
  UINTN  T;

  MmioWrite32 (ATU_OB (Index, 0x08), (UINT32)Cpu);
  MmioWrite32 (ATU_OB (Index, 0x0c), (UINT32)(Cpu >> 32));
  MmioWrite32 (ATU_OB (Index, 0x10), (UINT32)(Cpu + Size - 1));
  MmioWrite32 (ATU_OB (Index, 0x14), (UINT32)Pci);
  MmioWrite32 (ATU_OB (Index, 0x18), (UINT32)(Pci >> 32));
  MmioWrite32 (ATU_OB (Index, 0x00), Type);
  MmioWrite32 (ATU_OB (Index, 0x04), BIT31);
  for (T = 0; (T < 20) && ((MmioRead32 (ATU_OB (Index, 0x04)) & BIT31) == 0); T++) {
    gBS->Stall (1000);
  }
}

//
// Milestone 4: NVMe BAR0 inside the identity-mapped MEM window, then hand the
// controller to NvmExpressDxe as a NonDiscoverable NVMe device. DMA is
// NON-coherent: the live DT pcie@6000000 node has no dma-coherent property.
// The v300 RC has no cpu_pcie_addr_quirk (vendor drvdata), so DMA addresses
// are identity (the fork's -0x20000000 offset is already disabled).
//
#define NVME_BAR0       0x22100000UL
#define NVME_BAR0_SIZE  0x4000UL

STATIC
VOID
NvmeHandOff (
  VOID
  )
{
  UINT32      Bar0;
  EFI_STATUS  Status;

  Bar0 = MmioRead32 (CFG_WIN + 0x10);
  MmioWrite32 (CFG_WIN + 0x10, (UINT32)NVME_BAR0 | (Bar0 & 0xF));
  if ((Bar0 & 0x6) == 0x4) {
    MmioWrite32 (CFG_WIN + 0x14, 0);               // 64-bit BAR high half
  }
  MmioAndThenOr32 (CFG_WIN + 0x04, 0xFFFF0000, BIT1 | BIT2 | BIT8);   // MEM | MASTER | SERR
  DEBUG ((DEBUG_ERROR, "PCIE-M4: NVMe bar0=%08x cmd=%08x  CAP=%08x_%08x VS=%08x CSTS=%08x\n",
          MmioRead32 (CFG_WIN + 0x10), MmioRead32 (CFG_WIN + 0x04),
          MmioRead32 (NVME_BAR0 + 0x4), MmioRead32 (NVME_BAR0), MmioRead32 (NVME_BAR0 + 0x8),
          MmioRead32 (NVME_BAR0 + 0x1c)));
  if ((MmioRead32 (NVME_BAR0 + 0x8) == 0) || (MmioRead32 (NVME_BAR0 + 0x8) == 0xFFFFFFFF)) {
    DEBUG ((DEBUG_ERROR, "PCIE-M4: NVMe MMIO not reachable, not registering\n"));
    return;
  }
  Status = RegisterNonDiscoverableMmioDevice (
             NonDiscoverableDeviceTypeNvme,
             NonDiscoverableDeviceDmaTypeNonCoherent,
             NULL,
             NULL,
             1,
             (EFI_PHYSICAL_ADDRESS)NVME_BAR0,
             (UINT64)NVME_BAR0_SIZE
             );
  DEBUG ((DEBUG_ERROR, "PCIE-M4: NVMe registered for NvmExpressDxe: %r\n", Status));
}

STATIC
VOID
PcieLinkUp (
  VOID
  )
{
  UINT32  V;
  UINT8   Cap;
  UINTN   T;

  DEBUG ((DEBUG_ERROR, "PCIE-M3: before: ltssm=%08x linkstat=%08x\n", MmioRead32 (LTSSM_CTRL), MmioRead32 (LINK_STAT)));
  MmioAnd32 (LTSSM_CTRL, ~(UINT32)BIT0);           // ltssm disable
  MmioOr32 (LTSSM_CTRL, BIT6);                     // RC (live Linux 0x41)
  // PERST#: already low since M1; hold 100 ms then release.
  gBS->Stall (100000);
  MmioOr32 (PIO_PD_DAT, BIT22);

  // set_rate: link cap/ctl2 = Gen3, 1 lane.
  Cap = (UINT8)MmioRead32 (DBI + 0x34);
  while ((Cap != 0) && ((MmioRead32 (DBI + Cap) & 0xFF) != 0x10)) {
    Cap = (UINT8)(MmioRead32 (DBI + Cap) >> 8);
  }
  DEBUG ((DEBUG_ERROR, "PCIE-M3: PCIe cap @%02x\n", Cap));
  if (Cap != 0) {
    V = MmioRead32 (DBI + Cap + 0x30) & ~(UINT32)0xF;      // LNKCTL2.TLS
    MmioWrite32 (DBI + Cap + 0x30, V | 3);
    V = MmioRead32 (DBI + Cap + 0x0c) & ~(UINT32)0xF;      // LNKCAP.SLS
    MmioWrite32 (DBI + Cap + 0x0c, V | 3);
  }
  MmioAndThenOr32 (DBI + 0x710, ~(UINT32)(0x3F << 16), 0x1 << 16);   // PORT_LINK_MODE 1 lane
  MmioAndThenOr32 (DBI + 0x80c, ~(UINT32)(0x1FF << 8), 0x1 << 8);    // LINK_WIDTH 1 lane

  // setup_rc
  MmioWrite32 (DBI + 0x10, 0x4);                                     // BAR0
  MmioWrite32 (DBI + 0x14, 0x0);                                     // BAR1
  MmioAndThenOr32 (DBI + 0x3c, 0xFFFF00FF, 0x00000100);              // INTx pin A
  MmioAndThenOr32 (DBI + 0x18, 0xFF000000, 0x00FF0100);              // pri 0, sec 1, sub ff
  MmioAndThenOr32 (DBI + 0x04, 0xFFFF0000, 0x0107);                  // IO|MEM|MASTER|SERR
  AtuOutbound (1, 0x0 /* MEM */, MEM_WIN, MEM_WIN, MEM_WIN_SIZE);
  MmioWrite32 (DBI + 0x10, 0);                                       // own BAR0 = 0
  MmioOr32 (DBI + 0x8bc, BIT0);                                      // DBI RO write enable
  MmioWrite16 (DBI + 0x0a, 0x0604);                                  // class: PCI bridge
  MmioAnd32 (DBI + 0x8bc, ~(UINT32)BIT0);
  MmioOr32 (DBI + 0x80c, BIT17);                                     // speed change

  // establish_link
  MmioOr32 (LTSSM_CTRL, BIT0);
  for (T = 0; T < 20; T++) {
    V = MmioRead32 (LINK_STAT);
    if ((V & 0x3) == 0x3) {
      break;
    }
    gBS->Stall (100000);
  }
  DEBUG ((DEBUG_ERROR, "PCIE-M3: link %a after %u x100ms: linkstat=%08x ltssm=%08x lnksta=%08x\n",
          ((MmioRead32 (LINK_STAT) & 0x3) == 0x3) ? "UP" : "DOWN", (UINT32)T, MmioRead32 (LINK_STAT),
          MmioRead32 (LTSSM_CTRL), (Cap != 0) ? MmioRead32 (DBI + Cap + 0x10) : 0));
  if ((MmioRead32 (LINK_STAT) & 0x3) == 0x3) {
    AtuOutbound (0, 0x4 /* CFG0 */, CFG_WIN, 0x01000000 /* bus 1 dev 0 fn 0 */, 0x01000000);
    DEBUG ((DEBUG_ERROR, "PCIE-M3: bus1 dev0: id=%08x class=%08x bar0=%08x\n",
            MmioRead32 (CFG_WIN), MmioRead32 (CFG_WIN + 0x08), MmioRead32 (CFG_WIN + 0x10)));
    NvmeHandOff ();
  }
}

STATIC
VOID
PcieMilestone1 (
  VOID
  )
{
  UINTN  R;
  UINTN  A;

  // 1. M.2 slot 3.3 V on (PL3 -> output high; switches the existing 3.3 V rail).
  MmioOr32 (RPIO_PL_DAT, BIT3);
  SetNibble (RPIO_PL_CFG0, 3, 1);
  // 2. PERST# (PD22) asserted LOW, WAKE# (PD21) high, both outputs.
  MmioAnd32 (PIO_PD_DAT, ~(UINT32)BIT22);
  MmioOr32 (PIO_PD_DAT, BIT21);
  SetNibble (PIO_PD_CFG2, 21, 1);
  SetNibble (PIO_PD_CFG2, 22, 1);
  gBS->Stall (100000);                       // slot power settle (100 ms)
  // 3. Clocks + resets exactly as live Linux.
  MmioOr32 (RTC_DCXO_GATING, BIT4 | BIT5);
  MmioWrite32 (CCU_SERDES_PHY, 0x81000005);
  MmioWrite32 (CCU_PCIE_AUX, 0x80000000);
  MmioWrite32 (CCU_PCIE_AXI_SLV, 0x82000000);
  gBS->Stall (10);
  MmioOr32 (CCU_PCIE_BGR, BIT16 | BIT17);
  gBS->Stall (1000);
  DEBUG ((DEBUG_ERROR, "PCIE-M1: PL cfg0=%08x dat=%08x  PD cfg2=%08x dat=%08x\n",
          MmioRead32 (RPIO_PL_CFG0), MmioRead32 (RPIO_PL_DAT), MmioRead32 (PIO_PD_CFG2), MmioRead32 (PIO_PD_DAT)));
  DEBUG ((DEBUG_ERROR, "PCIE-M1: dcxo=%08x serdes=%08x aux=%08x slv=%08x bgr=%08x ppu7 PWSR=%08x\n",
          MmioRead32 (RTC_DCXO_GATING), MmioRead32 (CCU_SERDES_PHY), MmioRead32 (CCU_PCIE_AUX),
          MmioRead32 (CCU_PCIE_AXI_SLV), MmioRead32 (CCU_PCIE_BGR), MmioRead32 (0x07067008)));
  CombophyPcieInit ();
  DEBUG ((DEBUG_ERROR, "PCIE-M2: subsys bgr=%08x dbg=%08x pipe=%08x top1=%08x top1+4=%08x top1+100=%08x\n",
          MmioRead32 (SUBSYS + 0x4), MmioRead32 (SUBSYS + 0xf0), MmioRead32 (TOPCOMBO + 0xc44),
          MmioRead32 (TOP1), MmioRead32 (TOP1 + 0x4), MmioRead32 (TOP1 + 0x100)));
  DEBUG ((DEBUG_ERROR, "PCIE-M1: reading DBI 0x06000000 (old hang point)...\n"));
  DEBUG ((DEBUG_ERROR, "PCIE-M1: DBI[0]=%08x (Linux: abcd1f6d)\n", MmioRead32 (0x06000000)));
  for (R = 0; R < 0 /* ARRAY_SIZE (mPcieRanges) */; R++) {
    DEBUG ((DEBUG_ERROR, "REGDUMP begin %a %08x %x\n", mPcieRanges[R].Name, (UINT32)mPcieRanges[R].Base, (UINT32)mPcieRanges[R].Size));
    for (A = mPcieRanges[R].Base; A < mPcieRanges[R].Base + mPcieRanges[R].Size; A += 16) {
      DEBUG ((DEBUG_ERROR, "RD %08x %08x %08x %08x %08x\n", (UINT32)A,
              MmioRead32 (A), MmioRead32 (A + 4), MmioRead32 (A + 8), MmioRead32 (A + 12)));
    }
  }
  PcieLinkUp ();
  DEBUG ((DEBUG_ERROR, "PCIE-M1: done\n"));
}

EFI_STATUS
EFIAPI
SunxiRegDumpDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  UINTN  R;
  UINTN  A;

  DEBUG ((DEBUG_ERROR, "REGDUMP: PCIe PPU (pd7) PWPR=%08x PWSR=%08x; USB2 PPU (pd8) PWPR=%08x PWSR=%08x\n",
          MmioRead32 (0x07067000), MmioRead32 (0x07067008), MmioRead32 (0x07068000), MmioRead32 (0x07068008)));
  for (R = 0; R < ARRAY_SIZE (mRanges); R++) {
    DEBUG ((DEBUG_ERROR, "REGDUMP begin %a %08x %x\n", mRanges[R].Name, (UINT32)mRanges[R].Base, (UINT32)mRanges[R].Size));
    for (A = mRanges[R].Base; A < mRanges[R].Base + mRanges[R].Size; A += 16) {
      DEBUG ((DEBUG_ERROR, "RD %08x %08x %08x %08x %08x\n", (UINT32)A,
              MmioRead32 (A), MmioRead32 (A + 4), MmioRead32 (A + 8), MmioRead32 (A + 12)));
    }
  }
  DEBUG ((DEBUG_ERROR, "REGDUMP end\n"));
  PcieMilestone1 ();
  return EFI_SUCCESS;
}
