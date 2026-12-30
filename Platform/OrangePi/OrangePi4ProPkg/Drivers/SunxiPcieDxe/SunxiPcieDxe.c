// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  SunxiPcieDxe - Allwinner A733 PCIe root complex (DesignWare v300 "sunxi-pcie-
  v300-rc") + Cadence combo-phy1 bring-up, and hand-off of the NVMe drive in the
  bottom M.2 slot to NvmExpressDxe.

  U-Boot leaves the whole PCIe path off; this driver brings it up from cold,
  in the order the vendor Linux drivers use (verified register-for-register
  against a live Linux dump, 2026-11-28):

    1. slot power where the board table names a pin (none on the Orange Pi 4 Pro), PERST# asserted, WAKE#
    2. clocks/resets: RTC DCXO serdes gates, serdes-phy 100 MHz, pcie-aux,
       pcie-axi-slv 400 MHz, PCIE_PWRUP/PCIE resets (upstream A733 CCU names)
    3. combo-phy1 PCIe mode (vendor sunxi-cadence-combophy.c, transcribed)
    4. RC setup + link training (vendor pcie-sunxi-rc.c): Gen3 x1
    5. NVMe BAR0 -> NonDiscoverable NVMe device, NON-coherent DMA (the DT has no
       dma-coherent), identity DMA (v300 has no cpu_pcie_addr_quirk)

  No PMIC writes: the 1.8 V pcie rail (AXP bldo1) is already on at hand-off.
  Every wait is bounded; any failure logs and returns without hanging boot.

  Sources: alexcaoys/allwinner-bsp (linux-6.18.y) drivers/pcie + drivers/phy,
  upstream "clk: sunxi-ng: Add support for Allwinner A733 CCU" v2, sun6i-rtc A733.
**/
#include <Uefi.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/NonDiscoverableDeviceRegistrationLib.h>
#include <Library/A733BoardLib.h>
#include <Guid/EventGroup.h>

#define CCU                 0x02002000UL
#define CCU_PCIE_AUX        (CCU + 0x1380)   // 24M /1, gate b31
#define CCU_PCIE_AXI_SLV    (CCU + 0x1384)   // periph0-400M, gate b31
#define CCU_PCIE_BGR        (CCU + 0x138c)   // b16 PCIE_PWRUP rst, b17 PCIE rst
#define CCU_SERDES_PHY      (CCU + 0x13c0)   // periph0-600M /6 = 100 MHz ref
#define RTC_DCXO_GATING     0x0709016CUL     // b4 hosc-serdes0, b5 hosc-serdes1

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
  DEBUG ((DEBUG_ERROR, "PCIE: PHY ready poll %a after %u x100us (top+0x900=%08x)\n",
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

//
// OS hand-off: NvmExpressDxe shuts the controller down on reset/shutdown only, so at ExitBootServices
// the SSD is still enabled with live queues that point into firmware memory - the "wedged SSD" state
// that the project's kernel patch 0001 has to reset on every boot. Leave it clean: normal shutdown
// (CC.SHN = 01, flushes the SSD's cache), wait for it, then CC.EN = 0 and wait for CSTS.RDY = 0.
// Bounded waits, no allocation, no prints (ExitBootServices context).
//
STATIC EFI_EVENT  mNvmeExitBsEvent;

STATIC
VOID
EFIAPI
NvmeOnExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT32  Cc;
  UINTN   T;

  if ((MmioRead32 (NVME_BAR0 + 0x1c) == 0xFFFFFFFF) || ((MmioRead32 (NVME_BAR0 + 0x14) & 1) == 0)) {
    return;                                                    // not reachable, or already disabled
  }
  Cc = MmioRead32 (NVME_BAR0 + 0x14);
  MmioWrite32 (NVME_BAR0 + 0x14, (Cc & ~(UINT32)(3 << 14)) | (1 << 14));        // SHN = normal shutdown
  for (T = 0; (T < 100) && (((MmioRead32 (NVME_BAR0 + 0x1c) >> 2) & 3) != 2); T++) {
    gBS->Stall (1000);                                         // SHST = shutdown complete, up to 100 ms
  }
  MmioWrite32 (NVME_BAR0 + 0x14, MmioRead32 (NVME_BAR0 + 0x14) & ~(UINT32)(1 | (3 << 14)));   // EN = 0
  for (T = 0; (T < 500) && ((MmioRead32 (NVME_BAR0 + 0x1c) & 1) != 0); T++) {
    gBS->Stall (1000);                                         // RDY = 0, up to 500 ms
  }
}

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
  DEBUG ((DEBUG_ERROR, "PCIE: NVMe bar0=%08x cmd=%08x  CAP=%08x_%08x VS=%08x CSTS=%08x\n",
          MmioRead32 (CFG_WIN + 0x10), MmioRead32 (CFG_WIN + 0x04),
          MmioRead32 (NVME_BAR0 + 0x4), MmioRead32 (NVME_BAR0), MmioRead32 (NVME_BAR0 + 0x8),
          MmioRead32 (NVME_BAR0 + 0x1c)));
  if ((MmioRead32 (NVME_BAR0 + 0x8) == 0) || (MmioRead32 (NVME_BAR0 + 0x8) == 0xFFFFFFFF)) {
    DEBUG ((DEBUG_ERROR, "PCIE: NVMe MMIO not reachable, not registering\n"));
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
  DEBUG ((DEBUG_ERROR, "PCIE: NVMe registered for NvmExpressDxe: %r\n", Status));
  if (!EFI_ERROR (Status) && A733GetBoardDesc ()->PcieColdStart) {
    gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, NvmeOnExitBootServices, NULL,
                        &gEfiEventExitBootServicesGuid, &mNvmeExitBsEvent);
  }
}

//
// Cold-start link sequence, as the project's kernel patch 0001 (pcie-sunxi-rc.c) does on every boot:
// a previous stage may have left the link up and the SSD wedged, and is_link_up can read "up" for a
// while after PERST# is asserted. So the link state decides nothing at the start: assert PERST#, wait
// until the link really drops, release PERST#, restart the LTSSM explicitly, wait for the link, then
// give the SSD time to answer configuration reads (300 ms in the kernel). A link that comes up with no
// endpoint answering behind it is retried, up to five attempts. A link that does not come up gets one more
// PERST# cycle, for a slow or wedged drive; after the second the slot is taken as empty.
// Only on boards whose table sets PcieColdStart; every other board keeps the single attempt: PERST# held for
// 100 ms, released, then up to 2 s for the link.
//
#define PCIE_ATTEMPTS        5
#define PCIE_MAX_DOWN        2          // attempts without a link before the slot is taken as empty
#define PCIE_TPVPERL_US      100000     // PERST# asserted time (kernel msleep(100))
#define PCIE_DROP_TRIES      50         // wait up to 500 ms for the link to drop under PERST#
#define PCIE_TRAIN_START_US  200000     // let the training start before trusting the status bits
#define PCIE_LINK_TRIES      20         // then poll up to 2 s for the link
#define PCIE_SSD_SETTLE_US   300000     // the SSD needs time before it answers configuration reads

STATIC
VOID
PcieSetupRoot (
  VOID
  )
{
  UINT32  V;
  UINT8   Cap;

  // set_rate: link cap/ctl2 = Gen3, 1 lane.
  Cap = (UINT8)MmioRead32 (DBI + 0x34);
  while ((Cap != 0) && ((MmioRead32 (DBI + Cap) & 0xFF) != 0x10)) {
    Cap = (UINT8)(MmioRead32 (DBI + Cap) >> 8);
  }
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
}

STATIC
BOOLEAN
PcieLinkUp (
  VOID
  )
{
  CONST A733_BOARD_DESC  *Board = A733GetBoardDesc ();
  UINT32                 V;
  UINT8                  Cap;
  UINTN                  T;
  UINTN                  Attempt;
  UINTN                  Attempts = Board->PcieColdStart ? PCIE_ATTEMPTS : 1;
  UINTN                  Downs    = 0;
  BOOLEAN                Up;

  Cap = (UINT8)MmioRead32 (DBI + 0x34);
  while ((Cap != 0) && ((MmioRead32 (DBI + Cap) & 0xFF) != 0x10)) {
    Cap = (UINT8)(MmioRead32 (DBI + Cap) >> 8);
  }

  for (Attempt = 0; Attempt < Attempts; Attempt++) {
    // 1. Endpoint reset: LTSSM off, RC mode, PERST# asserted for Tpvperl (asserted since the entry on the first attempt).
    MmioAnd32 (LTSSM_CTRL, ~(UINT32)BIT0);
    MmioOr32 (LTSSM_CTRL, BIT6);                                     // RC (live Linux 0x41)
    if (Board->PcieColdStart) {
      A733GpioSetLevel (&Board->PciePerst, Board->PciePerst.Level);
    }
    gBS->Stall (PCIE_TPVPERL_US);
    // 2. Wait until the link really drops (kernel: 50 x 10 ms); report if it does not.
    if (Board->PcieColdStart) {
      for (T = 0; (T < PCIE_DROP_TRIES) && ((MmioRead32 (LINK_STAT) & 0x3) == 0x3); T++) {
        gBS->Stall (10000);
      }
      if ((MmioRead32 (LINK_STAT) & 0x3) == 0x3) {
        DEBUG ((DEBUG_ERROR, "PCIE: link still reports up with PERST# asserted (attempt %u)\n", (UINT32)Attempt));
      }
    }
    // 3. Release PERST#, program the root port, restart the LTSSM explicitly.
    A733GpioSetLevel (&Board->PciePerst, (UINT8)!Board->PciePerst.Level);
    PcieSetupRoot ();
    MmioOr32 (LTSSM_CTRL, BIT0);
    if (Board->PcieColdStart) {
      gBS->Stall (PCIE_TRAIN_START_US);
    }
    for (T = 0; T < PCIE_LINK_TRIES; T++) {
      if ((MmioRead32 (LINK_STAT) & 0x3) == 0x3) {
        break;
      }
      gBS->Stall (100000);
    }
    Up = ((MmioRead32 (LINK_STAT) & 0x3) == 0x3);
    DEBUG ((DEBUG_ERROR, "PCIE: attempt %u link %a after %u x100ms: linkstat=%08x ltssm=%08x lnksta=%08x\n",
            (UINT32)Attempt, Up ? "UP" : "DOWN", (UINT32)T, MmioRead32 (LINK_STAT),
            MmioRead32 (LTSSM_CTRL), (Cap != 0) ? MmioRead32 (DBI + Cap + 0x10) : 0));
    if (!Up) {
      if (++Downs >= PCIE_MAX_DOWN) {
        DEBUG ((DEBUG_ERROR, "PCIE: no link after %u PERST# cycles, slot taken as empty\n", (UINT32)Downs));
        return FALSE;
      }
      continue;
    }
    // 4. The SSD needs time before it answers configuration reads, then it must actually answer.
    if (Board->PcieColdStart) {
      gBS->Stall (PCIE_SSD_SETTLE_US);
    }
    AtuOutbound (0, 0x4 /* CFG0 */, CFG_WIN, 0x01000000 /* bus 1 dev 0 fn 0 */, 0x01000000);
    V = MmioRead32 (CFG_WIN);
    DEBUG ((DEBUG_ERROR, "PCIE: bus1 dev0: id=%08x class=%08x bar0=%08x\n",
            V, MmioRead32 (CFG_WIN + 0x08), MmioRead32 (CFG_WIN + 0x10)));
    if (!Board->PcieColdStart || ((V != 0) && (V != 0xFFFFFFFF))) {
      NvmeHandOff ();
      return TRUE;
    }
  }
  DEBUG ((DEBUG_ERROR, "PCIE: link up but no endpoint answered in %u attempt(s)\n", (UINT32)Attempts));
  return FALSE;
}

EFI_STATUS
EFIAPI
SunxiPcieDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  UINT32                 Id;
  CONST A733_BOARD_DESC  *Board = A733GetBoardDesc ();

  // 1. Slot power + PERST# asserted + WAKE#.
  if (!Board->PciePerst.Present) {
    DEBUG ((DEBUG_ERROR, "SunxiPcie: %a has no PERST# in its board table - PCIe left off\n", Board->Name));
    return EFI_UNSUPPORTED;
  }
  A733GpioSetOutput (&Board->PciePower, Board->PciePower.Level);    // NOT_FOUND if the board has none: fine
  A733GpioSetOutput (&Board->PciePerst, Board->PciePerst.Level);    // assert PERST#
  A733GpioSetOutput (&Board->PcieWake,  Board->PcieWake.Level);
  gBS->Stall (100000);
  // 2. Clocks + resets.
  MmioOr32 (RTC_DCXO_GATING, BIT4 | BIT5);
  MmioWrite32 (CCU_SERDES_PHY, 0x81000005);
  MmioWrite32 (CCU_PCIE_AUX, 0x80000000);
  MmioWrite32 (CCU_PCIE_AXI_SLV, 0x82000000);
  gBS->Stall (10);
  MmioOr32 (CCU_PCIE_BGR, BIT16 | BIT17);
  gBS->Stall (1000);
  // 3. Combo PHY.
  CombophyPcieInit ();
  if ((MmioRead32 (TOP1 + 0x900) & BIT0) == 0) {
    DEBUG ((DEBUG_ERROR, "PCIE: combo PHY not ready, giving up\n"));
    return EFI_DEVICE_ERROR;
  }
  Id = MmioRead32 (DBI);
  DEBUG ((DEBUG_ERROR, "PCIE: controller %04x:%04x\n", Id & 0xFFFF, Id >> 16));
  if ((Id == 0) || (Id == 0xFFFFFFFF)) {
    return EFI_DEVICE_ERROR;
  }
  // 4 + 5. Link, then NVMe.
  return PcieLinkUp () ? EFI_SUCCESS : EFI_NOT_FOUND;
}
