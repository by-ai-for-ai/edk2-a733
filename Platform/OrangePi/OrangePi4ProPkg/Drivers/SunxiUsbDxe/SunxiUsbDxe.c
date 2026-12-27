/** @file
  SunxiUsbDxe - bring up A733 USB2 PHY, gate clocks, deassert resets,
  then publish the EHCI host controllers as non-discoverable devices
  so the EDKII EhciDxe driver attaches to them.

  Confirmed bases (from Linux /proc/iomem on this exact board):
     0x02002000  CCU         (size 0x2000)  main clock controller
     0x04101000  EHCI0       (size 0x400)
     0x04200000  EHCI1       (size 0x400)
     0x06A00000  xHCI2       (size 0x8000)  USB 3.0 (still TODO)
     0x06B00000  USB2 PHY    (size 0x800)   shared aw-phy

  Register layout reverse-engineered from:
    - orange-pi-5.15-sun60iw2 BSP kernel
        bsp/drivers/clk/sunxi-ng/ccu-sun60iw2.c
        bsp/drivers/usb/phy/sunxi-awphy-plat.c
    - YuzukiHD/SyterKit  include/drivers/chips/sun60iw2/reg-ccu.h
    - Live BSP register snapshots in research/sun60iw2-ccu-phy-usb-snapshot.txt

  Implementation is a clean-room reimplementation: we read the GPL
  references for the hardware-behaviour spec (register offsets and
  bit positions are facts about hardware, not copyrightable) and
  write fresh code in EDK2 style.

  Copyright (c) 2026, carpi-os contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/A733BoardLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/NonDiscoverableDeviceRegistrationLib.h>
#include <Guid/EventGroup.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Protocol/DevicePath.h>
#include <Protocol/OhciDeviceProtocol.h>

//
// OHCI companions (USB 1.1) for low/full-speed devices that EHCI hands over: keyboards, mice. Consumed by
// A733Pkg OhciDxe (imported from edk2-rk3588, BSD-2-Clause-Patent). Same registration as edk2-rk3588 UsbHcd.c.
//
#pragma pack (1)
typedef struct {
  VENDOR_DEVICE_PATH          Vendor;
  UINT32                      BaseAddress;
  EFI_DEVICE_PATH_PROTOCOL    End;
} SUNXI_OHCI_DEVICE_PATH;
#pragma pack ()

STATIC
EFI_STATUS
RegisterOhciController (
  IN UINT32  BaseAddress
  )
{
  OHCI_DEVICE_PROTOCOL    *Ohci;
  SUNXI_OHCI_DEVICE_PATH  *Path;
  EFI_HANDLE              Handle;
  EFI_STATUS              Status;

  Ohci = AllocateZeroPool (sizeof (*Ohci));
  if (Ohci == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  Ohci->BaseAddress = BaseAddress;
  Path = (SUNXI_OHCI_DEVICE_PATH *)CreateDeviceNode (HARDWARE_DEVICE_PATH, HW_VENDOR_DP, sizeof (*Path));
  if (Path == NULL) {
    FreePool (Ohci);
    return EFI_OUT_OF_RESOURCES;
  }
  CopyGuid (&Path->Vendor.Guid, &gOhciDeviceProtocolGuid);
  Path->BaseAddress = BaseAddress;                      // device paths must be unique
  SetDevicePathNodeLength (&Path->Vendor, sizeof (*Path) - sizeof (Path->End));
  SetDevicePathEndNode (&Path->End);

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (&Handle,
                  &gEfiDevicePathProtocolGuid, Path,
                  &gOhciDeviceProtocolGuid, Ohci,
                  NULL);
  if (EFI_ERROR (Status)) {
    FreePool (Path);
    FreePool (Ohci);
  }
  return Status;
}

//
// CCU - Allwinner A733 (sun60iw2) Clock Control Unit
//
#define A733_CCU_BASE                0x02002000ULL

//
// PCK-600 power-domain controller (CoreLink PCK600).
// USB2 PHY block lives in power domain SUN60IW2_PCK_USB2 (id = 8).
// The PD is OFF at cold boot until somebody turns it on - if we don't,
// every write to the USB2 PHY MMIO @ 0x06B00000 is silently dropped
// (reads return 0). Found via:
//   bsp/drivers/pm_domain/pck600_domains.c
//     BASE(id) = id << 12, pwr_offset=0x0, status_offset=0x8
//     COMMAND_ON=0x8, STATUS_ON=0x8, status_mask=0xf
//   bsp/include/dt-bindings/power/sun60iw2-power.h:13
//     #define SUN60IW2_PCK_USB2  8
//   bsp/configs/linux-5.15/sun60iw2p1.dtsi:745
//     pck: pck-600@7060000 { reg = <0 0x07060000 0 0xB000>; ... }
// Live status (Linux): 0x07068000 = 0x08, 0x07068008 = 0x08.
//
#define A733_PCK600_BASE             0x07060000ULL
#define PCK600_USB2_DOMAIN_ID        8
#define PCK600_DOMAIN_BASE(id)       ((UINTN)(id) << 12)
#define PCK600_PWR_OFFSET            0x0
#define PCK600_STATUS_OFFSET         0x8
#define PCK600_COMMAND_ON            0x8
#define PCK600_STATUS_ON             0x8
#define PCK600_STATUS_MASK           0xF

//
// R_CCU (always-on / "RTC" CCU) - powers the PCK600 itself.
// CLK_R_PPU is the bus clock for the PCK600 power-domain controller.
//   bsp/drivers/clk/sunxi-ng/ccu-sun60iw2-r.c:144
//     SUNXI_CCU_GATE(r_ppu_clk, "r-ppu", "dcxo", 0x01AC, BIT(0), ...);
//   bsp/configs/linux-5.15/sun60iw2p1.dtsi:937
//     r_ccu: r_ccu@7010000 { reg = <0 0x07010000 0 0x340>; }
//
#define A733_R_CCU_BASE              0x07010000ULL
#define R_CCU_R_PPU_GATE_REG         0x01AC
#define R_CCU_R_PPU_GATE_BIT         BIT0

// AHB master gate register. usb-sys-ahb-gate is BIT(9), and the
// register requires AHB_MASTER_KEY (0x10000FF) in its low bits to
// accept writes. The captured live value 0xB10103F8 is what BSP Linux
// runs with - we just write it through.
#define CCU_AHB_GATE_REG             0x05C0
#define CCU_AHB_GATE_LIVE_VALUE      0xB10103F8

// Additional MBUS / msi-lite / usb-sys-ahb gate registers - confirmed
// from live Linux dump of CCU @ 0x02002000:
//   +0x05E0 = 0xF0050803  (mbus / msi-lite gates incl. usb-sys-ahb-gate)
//   +0x05E4 = 0x00000805  (companion gate set)
// Without these, the EHCI controller's AHB DMA path is gated off:
// USBCMD.PSE/ASE never echo into USBSTS.PSS/ASS because the controller
// state machine cannot run any schedule traversal.
#define CCU_MBUS_GATE0_REG           0x05E0
#define CCU_MBUS_GATE0_LIVE_VALUE    0xF0050803
#define CCU_MBUS_GATE1_REG           0x05E4
#define CCU_MBUS_GATE1_LIVE_VALUE    0x00000805

// USB clock + reset registers (offsets confirmed against BSP
// ccu-sun60iw2.c clock and reset tables).
//
//   +0x1300 usb_clk parent gate   BIT(31)  + USB_0_PHY_RSTN   BIT(30)
//   +0x1304 usb0_device           BIT(8)   + reset BIT(24)
//           usb0_ehci             BIT(4)   + reset BIT(20)
//           usb0_ohci             BIT(0)   + reset BIT(16)
//   +0x1308 usb1_clk parent gate  BIT(31)  + USB_1_PHY_RSTN   BIT(30)
//   +0x130C usb1_ehci             BIT(4)   + reset BIT(20)
//           usb1_ohci             BIT(0)   + reset BIT(16)
//   +0x1340 usb_ref               BIT(31)
//
// We just write the BSP Linux runtime values directly - they are the
// known-good steady state.
#define CCU_USB_CLK_REG              0x1300
#define CCU_USB0_GATE_RST_REG        0x1304
#define CCU_USB1_CLK_REG             0x1308
#define CCU_USB1_GATE_RST_REG        0x130C
#define CCU_USB_REF_REG              0x1340

// USB2 (xHCI2/dwc3 @ 0x06A00000 + USB2-PHY @ 0x06B00000) bus clocks
// and reset. The PHY MMIO @ 0x06B00000 lives behind THIS controller's
// AXI/AHB clock - if these are off, all reads from 0x06B00000 return 0
// and writes are silently dropped (canary 0xDEADBEEF doesn't stick).
//   bsp/drivers/clk/sunxi-ng/ccu-sun60iw2.c:1492
//     usb2_u2_ref_clk: reg 0x1348, gate BIT(31)
//   bsp/drivers/clk/sunxi-ng/ccu-sun60iw2.c:1499
//     usb2_suspend_clk: reg 0x1350, gate BIT(31)
//   bsp/drivers/clk/sunxi-ng/ccu-sun60iw2.c:1508
//     usb2_mf_clk (bus_clk): reg 0x1354, gate BIT(31)
//   bsp/drivers/clk/sunxi-ng/ccu-sun60iw2.c:2139
//     RST_USB_2: reg 0x135C, BIT(16)  (1 = released)
#define CCU_USB2_U2_REF_REG          0x1348
#define CCU_USB2_SUSPEND_REG         0x1350
#define CCU_USB2_MF_REG              0x1354
#define CCU_USB2_RST_REG             0x135C
#define CCU_GATE_BIT                 BIT31
#define CCU_USB2_RST_BIT             BIT16

// CLK_RES_DCAP_24M - "mclk" feeding the USB2 PHY block. Without this
// gate the entire PHY MMIO region @ 0x06B00000 reads as 0, even though
// the controllers behind it appear alive. Found via:
//   bsp/drivers/clk/sunxi-ng/ccu-sun60iw2.c:1785
//     SUNXI_CCU_GATE(res_dcap_24m_clk, "res-dcap-24m", "dcxo",
//                    0x1A00, BIT(3), 0);
//   bsp/configs/linux-5.15/sun60iw2p1.dtsi:2555
//     u2phy: phy@6b00000 { clocks = <&ccu CLK_RES_DCAP_24M>; ... }
#define CCU_RES_DCAP_REG             0x1A00
#define CCU_RES_DCAP_USB_PHY_GATE    BIT3

// CLK_SERDES_PHY_CFG + RST_BUS_SERDES — drive the Cadence combo PHY subsystem.
// Without these, the DWC3 AHB/AXI bus fabric at 0x06A00000 is gated and GCTL reads 0.
//   bsp/drivers/clk/sunxi-ng/ccu-sun60iw2.c:
//     serdes_phy_cfg_clk: reg 0x13C0, gate BIT31
//     RST_BUS_SERDES:     reg 0x13C4, BIT16
//   bsp/drivers/phy/sunxi-cadence-combophy.c::sunxi_cadence_phy_serdes_init()
#define CCU_SERDES_PHY_CFG_REG       0x13C0
#define CCU_SERDES_RST_REG           0x13C4
#define CCU_SERDES_PHY_CFG_GATE      BIT31
#define CCU_SERDES_RST_BIT           BIT16

// Cadence serdes subsystem top register at 0x06C00000.
// SUBSYS_USB3P1_BGR +0x0008: BIT17=USB3P1_ACLK_EN (AXI), BIT16=USB3P1_HCLK_EN (AHB).
// combo_usb_clk_set(true) in Linux sets these — they gate the DWC3 core bus.
//   bsp/drivers/phy/sunxi-cadence-combophy.c::combo_usb_clk_set()
#define A733_SERDES_SUBSYS_BASE      0x06C00000ULL
#define SERDES_SUBSYS_USB3P1_BGR     0x0008
#define SERDES_USB3P1_ACLK_EN        BIT17
#define SERDES_USB3P1_HCLK_EN        BIT16

#define CCU_USB_CLK_LIVE_VALUE       0xC0000000  // gate + PHY_RSTN deasserted
#define CCU_USB_GATE_RST_LIVE_VALUE  0x00110011  // ehci+ohci gates + resets deasserted
#define CCU_USB_REF_LIVE_VALUE       0x80000000  // ref clock gate

//
// USB2 PHY @ 0x06B00000 - aw-phy v2 (Allwinner)
//
// Per-port layout: stride 0x20, ports 0..3 (3 = "common").
//   PHY_CTRL[n]  = +0x10 + n*0x20    SIDDQ = BIT(3) (1 = power-down)
//   RST_CTRL[n]  = +0x28 + n*0x20    PHY_RST = BIT(0) (1 = released)
//
#define A733_USB2_PHY_BASE           0x06B00000ULL
#define USBC_REG_PHY_CTRL(n)         (0x0010 + (0x20 * (n)))
#define USBC_REG_RST_CTRL(n)         (0x0028 + (0x20 * (n)))
#define USBC_PHY_SIDDQ               BIT3
#define USBC_PHY_RST                 BIT0

//
// SYSCFG @ 0x03000000 - SUN60IW2-specific USB resistance calibration.
// Per bsp/drivers/usb/host/sunxi-hci.c::usb_phyx_res_cal() and
// sunxi-hci.h offsets:
//   RESCAL_CTRL_REG    +0x0160   CAL_EN=BIT(0), PHY_o_RES200_SEL(n)=BIT(4+n)
//   RES0_CTRL_REG      +0x0164   PHY_o_RES200_TRIM(n) = (0xFF << (8*n))
//                                PHY_o_RES200_TRIM_DEFAULT(n) = (0xC8 << 8*n)
// To "enable" calibration on a port: clear CAL_EN, set RES200_SEL[n],
// and clear that port's TRIM byte (let calibration drive it).
//
#define A733_SYSCFG_BASE             0x03000000ULL
#define SYSCFG_RESCAL_CTRL_REG       0x0160
#define SYSCFG_RES0_CTRL_REG         0x0164
#define SYSCFG_CAL_EN                BIT0
#define SYSCFG_RES200_SEL(n)         (BIT4 << (n))
#define SYSCFG_RES200_TRIM_MASK(n)   ((UINT32)0xFFu << (8U * (n)))

STATIC
VOID
SunxiUsbPowerDomainOn (
  VOID
  )
{
  UINTN   Base;
  UINT32  Status;
  UINT32  Old;
  UINTN   Tries;

  DEBUG ((DEBUG_ERROR, "SunxiUsbDxe: PD on begin\n"));

  // 1. Ensure the PCK600 controller itself is clocked (CLK_R_PPU).
  Old = MmioRead32 (A733_R_CCU_BASE + R_CCU_R_PPU_GATE_REG);
  DEBUG ((DEBUG_ERROR, "  R_CCU+0x01AC (r_ppu) was 0x%08x\n", Old));
  MmioWrite32 (
    A733_R_CCU_BASE + R_CCU_R_PPU_GATE_REG,
    Old | R_CCU_R_PPU_GATE_BIT
    );
  MicroSecondDelay (10);

  // 2. Power on USB2 domain.
  Base   = (UINTN)A733_PCK600_BASE + PCK600_DOMAIN_BASE (PCK600_USB2_DOMAIN_ID);
  Status = MmioRead32 (Base + PCK600_STATUS_OFFSET);
  DEBUG ((DEBUG_ERROR, "  PCK600 USB2 status was 0x%08x\n", Status));

  if ((Status & PCK600_STATUS_MASK) != PCK600_STATUS_ON) {
    MmioAndThenOr32 (
      Base + PCK600_PWR_OFFSET,
      ~(UINT32)PCK600_STATUS_MASK,
      PCK600_COMMAND_ON
      );

    // Poll for STATUS_ON. Linux uses a 10 ms budget.
    for (Tries = 0; Tries < 1000; Tries++) {
      Status = MmioRead32 (Base + PCK600_STATUS_OFFSET);
      if ((Status & PCK600_STATUS_MASK) == PCK600_STATUS_ON) {
        break;
      }

      MicroSecondDelay (10);
    }

    DEBUG ((
      DEBUG_ERROR,
      "  PCK600 USB2 status now 0x%08x after %u tries\n",
      Status,
      (UINT32)Tries
      ));
  } else {
    DEBUG ((DEBUG_ERROR, "  PCK600 USB2 already on\n"));
  }

  DEBUG ((DEBUG_ERROR, "SunxiUsbDxe: PD on done\n"));
}

STATIC
VOID
SunxiUsbCcuInit (
  VOID
  )
{
  UINT32  Old;

  DEBUG ((DEBUG_ERROR, "SunxiUsbDxe: CCU init begin\n"));

  // 1. AHB master gate - ensure usb-sys-ahb-gate (BIT 9) is on.
  Old = MmioRead32 (A733_CCU_BASE + CCU_AHB_GATE_REG);
  DEBUG ((DEBUG_ERROR, "  CCU+0x05C0 (AHB gate) was 0x%08x\n", Old));
  MmioWrite32 (A733_CCU_BASE + CCU_AHB_GATE_REG, CCU_AHB_GATE_LIVE_VALUE);

  // 1b. MBUS / msi-lite / usb-sys-ahb gates. Live Linux has these set;
  // we never wrote them in builds <=14, which is why USBCMD.PSE/ASE
  // never echoed into USBSTS.PSS/ASS - the controller's DMA fabric was
  // simply ungated. Match the live values.
  Old = MmioRead32 (A733_CCU_BASE + CCU_MBUS_GATE0_REG);
  DEBUG ((DEBUG_ERROR, "  CCU+0x05E0 (mbus gate0) was 0x%08x\n", Old));
  MmioWrite32 (A733_CCU_BASE + CCU_MBUS_GATE0_REG, CCU_MBUS_GATE0_LIVE_VALUE);

  Old = MmioRead32 (A733_CCU_BASE + CCU_MBUS_GATE1_REG);
  DEBUG ((DEBUG_ERROR, "  CCU+0x05E4 (mbus gate1) was 0x%08x\n", Old));
  MmioWrite32 (A733_CCU_BASE + CCU_MBUS_GATE1_REG, CCU_MBUS_GATE1_LIVE_VALUE);

  // 1c. CLK_MSI_LITE2 gate (BIT0) + MSI_LITE2_AHB rst (BIT16) +
  //     MSI_LITE2_MBU rst (BIT17) at CCU+0x05A4. The EHCI0/EHCI1 DT
  //     binding (sun60iw2p1.dtsi:2454) requires this clock; without
  //     it the EHCI controller's MSI/IRQ path is gated and
  //     USBSTS.PSS/ASS never echo USBCMD.PSE/ASE.
  Old = MmioRead32 (A733_CCU_BASE + 0x05A4);
  DEBUG ((DEBUG_ERROR, "  CCU+0x05A4 (msi_lite2) was 0x%08x\n", Old));
  MmioWrite32 (A733_CCU_BASE + 0x05A4, Old | BIT0 | BIT16 | BIT17);
  DEBUG ((DEBUG_ERROR, "  CCU+0x05A4 (msi_lite2) now 0x%08x\n",
    MmioRead32 (A733_CCU_BASE + 0x05A4)));

  // 2. PHY mclk gate - CLK_RES_DCAP_24M, drives the USB2 PHY MMIO.
  // Without this the entire 0x06B00000 region reads 0.
  Old = MmioRead32 (A733_CCU_BASE + CCU_RES_DCAP_REG);
  DEBUG ((DEBUG_ERROR, "  CCU+0x1A00 (res_dcap/phy mclk) was 0x%08x\n", Old));
  MmioWrite32 (A733_CCU_BASE + CCU_RES_DCAP_REG, Old | CCU_RES_DCAP_USB_PHY_GATE);
  MicroSecondDelay (10);

  // 2. USB0 - parent clock gate + PHY reset deassert
  Old = MmioRead32 (A733_CCU_BASE + CCU_USB_CLK_REG);
  DEBUG ((DEBUG_ERROR, "  CCU+0x1300 (usb0_clk/phy_rst) was 0x%08x\n", Old));
  MmioWrite32 (A733_CCU_BASE + CCU_USB_CLK_REG, CCU_USB_CLK_LIVE_VALUE);

  // 3. USB0 - EHCI/OHCI/Device clock gates + resets
  Old = MmioRead32 (A733_CCU_BASE + CCU_USB0_GATE_RST_REG);
  DEBUG ((DEBUG_ERROR, "  CCU+0x1304 (usb0 gate+rst) was 0x%08x\n", Old));
  MmioWrite32 (A733_CCU_BASE + CCU_USB0_GATE_RST_REG, CCU_USB_GATE_RST_LIVE_VALUE);

  // 4. USB1 - same pair
  Old = MmioRead32 (A733_CCU_BASE + CCU_USB1_CLK_REG);
  DEBUG ((DEBUG_ERROR, "  CCU+0x1308 (usb1_clk/phy_rst) was 0x%08x\n", Old));
  MmioWrite32 (A733_CCU_BASE + CCU_USB1_CLK_REG, CCU_USB_CLK_LIVE_VALUE);

  Old = MmioRead32 (A733_CCU_BASE + CCU_USB1_GATE_RST_REG);
  DEBUG ((DEBUG_ERROR, "  CCU+0x130C (usb1 gate+rst) was 0x%08x\n", Old));
  MmioWrite32 (A733_CCU_BASE + CCU_USB1_GATE_RST_REG, CCU_USB_GATE_RST_LIVE_VALUE);

  // Build #29: PHY reset is now driven per-controller in
  // SunxiUsbHciPhyEnable() - assert before SIDDQ-clear, deassert after.
  // This matches BSP usb_hcd_open_clock order:
  //   USBC_Clean_SIDDP -> reset_control_deassert(reset_phy)

  // 5. USB ref clock (24 MHz reference)
  Old = MmioRead32 (A733_CCU_BASE + CCU_USB_REF_REG);
  DEBUG ((DEBUG_ERROR, "  CCU+0x1340 (usb_ref) was 0x%08x\n", Old));
  MmioWrite32 (A733_CCU_BASE + CCU_USB_REF_REG, CCU_USB_REF_LIVE_VALUE);

  // 6. USB2 (xHCI2) bus clocks + reset. The USB2 PHY MMIO @ 0x06B00000
  // sits behind this controller's bus - without these the PHY is dead.
  Old = MmioRead32 (A733_CCU_BASE + CCU_USB2_U2_REF_REG);
  DEBUG ((DEBUG_ERROR, "  CCU+0x1348 (usb2_u2_ref) was 0x%08x\n", Old));
  MmioWrite32 (A733_CCU_BASE + CCU_USB2_U2_REF_REG, Old | CCU_GATE_BIT);
  DEBUG ((DEBUG_ERROR, "    after = 0x%08x\n",
    MmioRead32 (A733_CCU_BASE + CCU_USB2_U2_REF_REG)));

  Old = MmioRead32 (A733_CCU_BASE + CCU_USB2_SUSPEND_REG);
  DEBUG ((DEBUG_ERROR, "  CCU+0x1350 (usb2_suspend) was 0x%08x\n", Old));
  // SUNXI_CCU_M_WITH_MUX_GATE: M[4:0], MUX[24], GATE[31]. mux 1 = sys24M.
  MmioWrite32 (A733_CCU_BASE + CCU_USB2_SUSPEND_REG, 0x81000000);
  DEBUG ((DEBUG_ERROR, "    after = 0x%08x\n",
    MmioRead32 (A733_CCU_BASE + CCU_USB2_SUSPEND_REG)));

  Old = MmioRead32 (A733_CCU_BASE + CCU_USB2_MF_REG);
  DEBUG ((DEBUG_ERROR, "  CCU+0x1354 (usb2_mf/bus) was 0x%08x\n", Old));
  // Match live Linux: gate enable (BIT31) only, mux=0 (sys24M).
  MmioWrite32 (A733_CCU_BASE + CCU_USB2_MF_REG, 0x80000000);
  DEBUG ((DEBUG_ERROR, "    after = 0x%08x\n",
    MmioRead32 (A733_CCU_BASE + CCU_USB2_MF_REG)));

  // Deassert USB2 reset.
  Old = MmioRead32 (A733_CCU_BASE + CCU_USB2_RST_REG);
  DEBUG ((DEBUG_ERROR, "  CCU+0x135C (usb2_rst) was 0x%08x\n", Old));
  MmioWrite32 (A733_CCU_BASE + CCU_USB2_RST_REG, Old | CCU_USB2_RST_BIT);
  DEBUG ((DEBUG_ERROR, "    after = 0x%08x\n",
    MmioRead32 (A733_CCU_BASE + CCU_USB2_RST_REG)));

  MicroSecondDelay (50);

  // 7. Cadence serdes subsystem — enable bus clocks to DWC3.
  //
  // sunxi_cadence_phy_serdes_init() in Linux (called at serdes driver probe,
  // before any per-PHY init) does exactly these three writes. Without them,
  // the DWC3 AHB/AXI slave at 0x06A00000 is bus-gated: GCTL reads 0 and
  // writes are silently dropped (build #34 symptom).
  //
  // Order: clock gate first, then reset deassert, then subsys AHB/AXI enable.
  Old = MmioRead32 (A733_CCU_BASE + CCU_SERDES_PHY_CFG_REG);
  DEBUG ((DEBUG_ERROR, "  CCU+0x13C0 (serdes_phy_cfg) was 0x%08x\n", Old));
  MmioWrite32 (A733_CCU_BASE + CCU_SERDES_PHY_CFG_REG, Old | CCU_SERDES_PHY_CFG_GATE);
  DEBUG ((DEBUG_ERROR, "  CCU+0x13C0 now 0x%08x\n",
    MmioRead32 (A733_CCU_BASE + CCU_SERDES_PHY_CFG_REG)));
  MicroSecondDelay (10);

  Old = MmioRead32 (A733_CCU_BASE + CCU_SERDES_RST_REG);
  DEBUG ((DEBUG_ERROR, "  CCU+0x13C4 (serdes_rst) was 0x%08x\n", Old));
  MmioWrite32 (A733_CCU_BASE + CCU_SERDES_RST_REG, Old | CCU_SERDES_RST_BIT);
  DEBUG ((DEBUG_ERROR, "  CCU+0x13C4 now 0x%08x\n",
    MmioRead32 (A733_CCU_BASE + CCU_SERDES_RST_REG)));
  MicroSecondDelay (50);

  Old = MmioRead32 (A733_SERDES_SUBSYS_BASE + SERDES_SUBSYS_USB3P1_BGR);
  DEBUG ((DEBUG_ERROR, "  SERDES+0x0008 (usb3p1_bgr) was 0x%08x\n", Old));
  MmioWrite32 (A733_SERDES_SUBSYS_BASE + SERDES_SUBSYS_USB3P1_BGR,
               Old | SERDES_USB3P1_ACLK_EN | SERDES_USB3P1_HCLK_EN);
  DEBUG ((DEBUG_ERROR, "  SERDES+0x0008 now 0x%08x\n",
    MmioRead32 (A733_SERDES_SUBSYS_BASE + SERDES_SUBSYS_USB3P1_BGR)));
  MicroSecondDelay (10);

  // Settle.
  MicroSecondDelay (100);
  DEBUG ((DEBUG_ERROR, "SunxiUsbDxe: CCU init done\n"));
}

STATIC
VOID
SunxiUsbResCal (
  IN UINTN  UsbcNo
  )
{
  UINT32  Val;

  // Per BSP usb_phyx_res_cal(enable=true): clear CAL_EN, set this
  // port's RES200_SEL bit, and clear its TRIM byte. SUN60IW2 uses
  // RES0_CTRL_REG for the trim (same address as RES200_CTRL_REG -
  // the BSP defines them both at 0x0164).
  Val  = MmioRead32 (A733_SYSCFG_BASE + SYSCFG_RESCAL_CTRL_REG);
  DEBUG ((
    DEBUG_ERROR,
    "  SYSCFG+0x160 (rescal) was 0x%08x\n",
    Val
    ));
  Val &= ~(UINT32)SYSCFG_CAL_EN;
  Val |=  SYSCFG_RES200_SEL (UsbcNo);
  MmioWrite32 (A733_SYSCFG_BASE + SYSCFG_RESCAL_CTRL_REG, Val);

  Val  = MmioRead32 (A733_SYSCFG_BASE + SYSCFG_RES0_CTRL_REG);
  DEBUG ((
    DEBUG_ERROR,
    "  SYSCFG+0x164 (res0)   was 0x%08x\n",
    Val
    ));
  Val &= ~SYSCFG_RES200_TRIM_MASK (UsbcNo);
  MmioWrite32 (A733_SYSCFG_BASE + SYSCFG_RES0_CTRL_REG, Val);

  DEBUG ((
    DEBUG_ERROR,
    "  SYSCFG+0x160 now 0x%08x  +0x164 now 0x%08x\n",
    MmioRead32 (A733_SYSCFG_BASE + SYSCFG_RESCAL_CTRL_REG),
    MmioRead32 (A733_SYSCFG_BASE + SYSCFG_RES0_CTRL_REG)
    ));
}

//
// EHCI-internal PHY control. For sun60iw2 the EHCI MMIO contains the
// PHY power-down/SIDDQ bit at +0x810 bit 3 (per
// bsp/drivers/usb/host/sunxi-hci.h:106 SUNXI_HCI_PHY_CTRL=0x810
// and :127 SUNXI_HCI_PHY_CTRL_SIDDQ=3 for SUN60IW2).
// Also clear SUNXI_HCI_CTRL_3 bit 9 (FORCE_SUSPEND) at +0x808.
// Enable PMU IRQ at +0x800.
//
#define HCI_USB_CTRL_REG             0x0800
#define HCI_CTRL_3_REG               0x0808
#define HCI_PHY_CTRL_REG             0x0810
#define HCI_PHY_TUNE_REG             0x0818
#define HCI_PHY_CTRL_SIDDQ_BIT       BIT3
#define HCI_CTRL_3_FORCE_SUSPEND_BIT BIT9
//
// PHY tuning value - read from live, working Linux register state on
// this exact A733 board. Without it the EHCI UTMI PHY signal levels
// are wrong and the controller stays halted.
//
#define HCI_PHY_TUNE_VALUE  0x063338C6

//
// SUN60IW2 EHCI "passby" / AHB master configuration. Per BSP
// bsp/drivers/usb/host/sunxi-hci.c::__usb_passby() these bits in
// SUNXI_USB_PMU_IRQ_ENABLE (+0x800) are required for EHCI transfer
// descriptors to actually be fetched over AHB:
//   BIT15 - bypass OHCI bulk out changes (sun60iw2-specific)
//   BIT11 - AHB Master interface INCR16 enable (sun60iw2-specific)
//   BIT9  - AHB Master interface burst type INCR4 enable
//   BIT8  - AHB Master interface INCRX align enable
//   BIT0  - For HCI0: enable UTMI, disable ULPI; for HCI1: ULPI bypass
//           (we set BIT0 unconditionally - both meanings select the
//           on-chip USB2 PHY for the controller).
//
#define HCI_PASSBY_BITS  (BIT15 | BIT11 | BIT9 | BIT8 | BIT0)

STATIC
VOID
SunxiUsbHciPhyEnable (
  IN UINTN  HciBase,
  IN UINTN  CcuPhyClkReg
  )
{
  UINT32  Val;

  // Build #29: BSP order is
  //   USBC_Clean_SIDDP()                   // clear HCI+0x810 bit3
  //   reset_control_deassert(reset_phy)    // CCU bit30
  // We previously deasserted phy_rst in CCU init (before SIDDQ was
  // cleared). UTMI_PHY_STATUS (+0x824) stayed 0 -> PHY clock did not
  // come up. Try: assert phy_rst here, clear SIDDQ, then deassert.
  DEBUG ((DEBUG_ERROR, "  HCI@0x%08x: assert phy_rst on CCU+0x%x\n",
    (UINT32)HciBase, (UINT32)CcuPhyClkReg));
  MmioWrite32 (A733_CCU_BASE + CcuPhyClkReg,
    CCU_USB_CLK_LIVE_VALUE & ~BIT30);
  MicroSecondDelay (200);

  // Clear FORCE_SUSPEND so the controller doesn't keep the PHY parked.
  Val = MmioRead32 (HciBase + HCI_CTRL_3_REG);
  DEBUG ((DEBUG_ERROR, "  HCI@0x%08x +0x808 was 0x%08x\n",
    (UINT32)HciBase, Val));
  Val &= ~(UINT32)HCI_CTRL_3_FORCE_SUSPEND_BIT;
  MmioWrite32 (HciBase + HCI_CTRL_3_REG, Val);

  // Power up PHY: clear SIDDQ.
  Val = MmioRead32 (HciBase + HCI_PHY_CTRL_REG);
  DEBUG ((DEBUG_ERROR, "  HCI@0x%08x +0x810 was 0x%08x\n",
    (UINT32)HciBase, Val));
  Val &= ~(UINT32)HCI_PHY_CTRL_SIDDQ_BIT;
  MmioWrite32 (HciBase + HCI_PHY_CTRL_REG, Val);

  // EHCI passby / AHB master config.
  Val = MmioRead32 (HciBase + HCI_USB_CTRL_REG);
  DEBUG ((DEBUG_ERROR, "  HCI@0x%08x +0x800 was 0x%08x\n",
    (UINT32)HciBase, Val));
  Val |= HCI_PASSBY_BITS;
  MmioWrite32 (HciBase + HCI_USB_CTRL_REG, Val);

  // PHY tune - signal-level / driver-strength register. The BSP reads
  // the value from `aw,phy_tune_param` in DT and writes it via
  // usb_hci_utmi_phy_tune. We hard-code the value observed live.
  Val = MmioRead32 (HciBase + HCI_PHY_TUNE_REG);
  DEBUG ((DEBUG_ERROR, "  HCI@0x%08x +0x818 was 0x%08x\n",
    (UINT32)HciBase, Val));
  MmioWrite32 (HciBase + HCI_PHY_TUNE_REG, HCI_PHY_TUNE_VALUE);

  // Build #28: undocumented HCI register +0x81C. Live Linux has 0x53
  // (bits 0,1,4,6 - likely UTMI bus/clock enables). EDK2 reads 0 here
  // and PSS never echoes - try writing the live value.
  Val = MmioRead32 (HciBase + 0x81C);
  DEBUG ((DEBUG_ERROR, "  HCI@0x%08x +0x81C was 0x%08x, writing 0x53\n",
    (UINT32)HciBase, Val));
  MmioWrite32 (HciBase + 0x81C, 0x00000053);

  // Now (after SIDDQ cleared, PMU/passby set, tune written) deassert
  // the PHY reset. PHY clock domain should now come alive.
  DEBUG ((DEBUG_ERROR, "  HCI@0x%08x: deassert phy_rst on CCU+0x%x\n",
    (UINT32)HciBase, (UINT32)CcuPhyClkReg));
  MmioWrite32 (A733_CCU_BASE + CcuPhyClkReg, CCU_USB_CLK_LIVE_VALUE);
  MicroSecondDelay (1000);

  DEBUG ((DEBUG_ERROR, "  HCI@0x%08x +0x81C now 0x%08x  +0x824 (UTMI_STAT)=0x%08x\n",
    (UINT32)HciBase,
    MmioRead32 (HciBase + 0x81C),
    MmioRead32 (HciBase + 0x824)));

  DEBUG ((DEBUG_ERROR,
    "  HCI@0x%08x +0x800=0x%08x +0x808=0x%08x +0x810=0x%08x +0x818=0x%08x\n",
    (UINT32)HciBase,
    MmioRead32 (HciBase + HCI_USB_CTRL_REG),
    MmioRead32 (HciBase + HCI_CTRL_3_REG),
    MmioRead32 (HciBase + HCI_PHY_CTRL_REG),
    MmioRead32 (HciBase + HCI_PHY_TUNE_REG)));
}

STATIC
VOID
SunxiUsbPhyInit (
  VOID
  )
{
  UINT32 Val;

  DEBUG ((DEBUG_ERROR, "SunxiUsbDxe: PHY init begin\n"));

  // SYSCFG resistance calibration for ports 0 and 1.
  SunxiUsbResCal (0);
  SunxiUsbResCal (1);

  MicroSecondDelay (10);

  // SelectPhyToHci: route the OTG-shared PHY0 to EHCI0/OHCI0 host.
  //   bsp/drivers/usb/host/sunxi-hci.c::USBC_SelectPhyToHci()
  // The BSP does exactly this for HCI0_USBC_NO:
  //     reg = readl(otg_vbase + 0x420);
  //     reg &= ~0x01;
  //     writel(reg, otg_vbase + 0x420);
  // Live Linux ends up with 0x40000000 (BIT30 set, BIT0 cleared); BIT30
  // is set by some other init path (likely MUSB OTG bringup), not by
  // SelectPhyToHci itself. We follow the BSP and only clear BIT0.
  //
  // BUILD #31: must happen *before* EHCI0's PHY reset/SIDDQ sequence,
  // otherwise the OTG block is still owning PHY0 when we try to clear
  // SIDDQ and the UTMI clock never starts on EHCI0.
  Val = MmioRead32 (0x04100000ULL + 0x420);
  DEBUG ((DEBUG_ERROR, "  OTG+0x420 (phy_cfg) was 0x%08x\n", Val));
  Val &= ~(UINT32)BIT0;     // route PHY0 to EHCI host (release from OTG)
  MmioWrite32 (0x04100000ULL + 0x420, Val);
  DEBUG ((DEBUG_ERROR, "  OTG+0x420 (phy_cfg) now 0x%08x\n",
    MmioRead32 (0x04100000ULL + 0x420)));

  // EHCI0 PHY: clear SIDDQ at 0x04101810 bit 3, then deassert PHY reset
  // at CCU+0x1300 BIT(30).
  SunxiUsbHciPhyEnable (0x04101000, CCU_USB_CLK_REG);
  // EHCI1 PHY: clear SIDDQ at 0x04200810 bit 3, then deassert PHY reset
  // at CCU+0x1308 BIT(30).
  SunxiUsbHciPhyEnable (0x04200000, CCU_USB1_CLK_REG);

  // === BUILD #20: Initialize the USB2 PHY core at 0x06B00000 directly ===
  //
  // The BSP driver `bsp/drivers/usb/dwc3/phy-sunxi-plat.c` matches
  // `allwinner,sunxi-plat-phy` and on probe does:
  //   1. clk_prepare_enable(CLK_RES_DCAP_24M)        [we already do this]
  //   2. phy_res_set(true) -> phy_rescal_set_v2:
  //        SYSCFG+0x160: clear CAL_EN(BIT0); set PCIE_USB_RES200_TRIM_SEL(BIT10)
  //   3. phy_u2_set(true): clear SIDDQ at PHY+0x10
  //   4. writel(phy->param=0x143338D6, PHY+0x18)
  //
  // Live Linux register dump (Round-2 captured):
  //   SYSCFG+0x160 = 0x00C81532 (we currently write 0x00C81132 - bit10 missing)
  //   PHY+0x10     = 0x000E2430 (we never write this - reads 0)
  //   PHY+0x18     = 0x143338D6 (we never write this - reads 0)
  //   PHY+0x30     = 0x000E2430 (port 1)
  //   PHY+0x38     = 0x143338D6 (port 1)
  //
  // Without this block the PHY does not produce a UTMI clock to the EHCI,
  // so PSE-set never sees PSS-echo and EhciDxe times out.
  Val = MmioRead32 (A733_SYSCFG_BASE + SYSCFG_RESCAL_CTRL_REG);
  DEBUG ((DEBUG_ERROR, "  SYSCFG+0x160 (pre-bit10) = 0x%08x\n", Val));
  Val |= BIT10;                                     // PCIE_USB_RES200_TRIM_SEL
  MmioWrite32 (A733_SYSCFG_BASE + SYSCFG_RESCAL_CTRL_REG, Val);
  DEBUG ((DEBUG_ERROR, "  SYSCFG+0x160 (post-bit10) = 0x%08x\n",
    MmioRead32 (A733_SYSCFG_BASE + SYSCFG_RESCAL_CTRL_REG)));

  // Sanity: confirm PHY MMIO is writable. Read pre-write, write live value,
  // read post-write - if the readback != written value the block is gated.
  DEBUG ((DEBUG_ERROR,
    "  PHY@0x06B00000 PRE  +0x10=0x%08x +0x18=0x%08x +0x30=0x%08x +0x38=0x%08x\n",
    MmioRead32 (A733_USB2_PHY_BASE + 0x10),
    MmioRead32 (A733_USB2_PHY_BASE + 0x18),
    MmioRead32 (A733_USB2_PHY_BASE + 0x30),
    MmioRead32 (A733_USB2_PHY_BASE + 0x38)));

  // Port 0
  MmioWrite32 (A733_USB2_PHY_BASE + 0x10, 0x000E2430);
  MmioWrite32 (A733_USB2_PHY_BASE + 0x18, 0x143338D6);
  // Port 1
  MmioWrite32 (A733_USB2_PHY_BASE + 0x30, 0x000E2430);
  MmioWrite32 (A733_USB2_PHY_BASE + 0x38, 0x143338D6);

  MicroSecondDelay (10);

  DEBUG ((DEBUG_ERROR,
    "  PHY@0x06B00000 POST +0x10=0x%08x +0x18=0x%08x +0x30=0x%08x +0x38=0x%08x\n",
    MmioRead32 (A733_USB2_PHY_BASE + 0x10),
    MmioRead32 (A733_USB2_PHY_BASE + 0x18),
    MmioRead32 (A733_USB2_PHY_BASE + 0x30),
    MmioRead32 (A733_USB2_PHY_BASE + 0x38)));

  // VBUS for EHCI1 / OHCI1 - reg_usb1_vbus is wired to PB7
  // ACTIVE_LOW with regulator-always-on,boot-on. We must drive PB7
  // LOW so VBUS is enabled. PB7 also needs to be a GPIO output.
  //
  // sun60iw2 PIO layout (HW_TYPE_4 in BSP pinctrl-sunxi.c):
  //   initial_bank_offset = 0x80
  //   bank_mem_size       = 0x80
  //   mux_regs_offset     = 0x00 (4 bits per pin, 8 pins per reg)
  //   data_regs_offset    = 0x10
  //   bank_base[0] -> PB (since first entry = SUNXI_BANK_OFFSET('B','A'))
  //
  // A733 PIO "NCAT3" frame: bank n at 0x80 + n*0x80, so PB = 0x02000100
  // (PB_CFG0 +0x00, PB_DAT +0x10). The old 0x02000080/0x90 is the unimplemented
  // PA bank - VBUS1 was never switched on (fixed 2026-11-28, live Linux: PB7
  // output low).
  // PB7 mux: bits[31:28]; PB7 data: bit 7.
  //
  {
    CONST A733_BOARD_DESC  *Board = A733GetBoardDesc ();
    EFI_STATUS             VbusStatus;

    VbusStatus = A733GpioSetOutput (&Board->UsbVbus1, Board->UsbVbus1.Level);
    DEBUG ((DEBUG_ERROR, "  VBUS1 (%a: P%c%u -> %u): %r\n", Board->Name,
      Board->UsbVbus1.Bank ? Board->UsbVbus1.Bank : '-', Board->UsbVbus1.Num,
      Board->UsbVbus1.Level, VbusStatus));
    VbusStatus = A733GpioSetOutput (&Board->UsbVbus0, Board->UsbVbus0.Level);
    DEBUG ((DEBUG_ERROR, "  VBUS0 (%a: P%c%u -> %u): %r\n", Board->Name,
      Board->UsbVbus0.Bank ? Board->UsbVbus0.Bank : '-', Board->UsbVbus0.Num,
      Board->UsbVbus0.Level, VbusStatus));
  }

  //
  // A Wi-Fi module on USB (Cubie A7A): supply first, then chip-enable, the order its always-on regulators come
  // up under Linux. It then appears on its hub port a few seconds later, like a device being plugged in.
  //
  {
    CONST A733_BOARD_DESC  *Board = A733GetBoardDesc ();

    if (Board->UsbWifiPower.Present) {
      A733GpioSetOutput (&Board->UsbWifiPower, Board->UsbWifiPower.Level);
      MicroSecondDelay (20000);
      A733GpioSetOutput (&Board->UsbWifiEnable, Board->UsbWifiEnable.Level);
      DEBUG ((DEBUG_ERROR, "  USB Wi-Fi module: power P%c%u, enable P%c%u on\n",
        Board->UsbWifiPower.Bank, Board->UsbWifiPower.Num, Board->UsbWifiEnable.Bank, Board->UsbWifiEnable.Num));
    }
  }

  MicroSecondDelay (5000);       // wait for VBUS rise + device debounce

  DEBUG ((DEBUG_ERROR, "SunxiUsbDxe: PHY init done\n"));
}

//
// Cadence combo-phy0 in USB3 (PIPE) mode for the DWC3 xHCI @ 0x06A00000.
// Order follows the vendor BSP combo0_usb_phy_init(); values from the live
// Linux register dump + vendor register definitions (2026-11-28). Without
// this the USB3 PIPE clock never runs and xHCI HCRESET hangs (build #43).
//
#include "Combo0UsbTables.h"

#define CPHY_SUBSYS          0x06C00000UL       // serdes reg[0]
#define CPHY_TOPCOMBO        0x06C06000UL       // serdes reg[1]
#define CPHY0_TOP            0x06C01000UL       // combo-phy0 reg[0]
#define CPHY0_PHY            0x06C80000UL       // combo-phy0 reg[1]
#define SUBSYS_USB3P1_BGR    (CPHY_SUBSYS + 0x08)  // b17 ACLK, b16 HCLK, b4 USB2P0_PHY_RSTN
#define C0_LINK_CTRL0        (CPHY0_TOP + 0x000)   // b12 TYPEC_CONN_DIR, b8 DP_LINK_RST_N, b4 PIPE_LINK_RST_N, b0 PHY_RESET_N
#define C0_LINK_CTRL1        (CPHY0_TOP + 0x004)   // b24/b20 PLL1/PLL0 REFCLK_SEL, b0 REFCLK_DIG_SEL
#define C0_LINK_CTRL2        (CPHY0_TOP + 0x008)   // b1 IDDQ_EN_SEL, b0 IDDQ_EN_SOFT
#define C0_LINK_CTRL3        (CPHY0_TOP + 0x00C)   // b9:4 POWER_STATE_REQ, b0 PLLCLK_EN
#define C0_LINK_STUS0        (CPHY0_TOP + 0x900)   // b0 PMA_CMN_READY
#define TC_DP_RAWS_TXDW_CONV (CPHY_TOPCOMBO + 0x004) // b0 data en, b7:4 lane en, b11:8 lane rstn
#define TC_PIPE_CLK_MAP      (CPHY_TOPCOMBO + 0x100)
#define TC_PIPE_RXD_MAP      (CPHY_TOPCOMBO + 0x104)

STATIC
BOOLEAN
WaitBit32 (
  IN UINTN   Reg,
  IN UINT32  Bit,
  IN UINTN   Tries,
  IN UINTN   UsEach
  )
{
  while (Tries-- > 0) {
    if ((MmioRead32 (Reg) & Bit) != 0) {
      return TRUE;
    }
    MicroSecondDelay (UsEach);
  }
  return FALSE;
}

STATIC
VOID
Combo0UsbPhyInit (
  VOID
  )
{
  UINTN    I;
  BOOLEAN  Ok;

  // Subsystem USB3 bus clocks + USB2.0 PHY reset release (combo_usb[2]_clk_set).
  MmioOr32 (SUBSYS_USB3P1_BGR, BIT17 | BIT16 | BIT4);
  // SerDes reference: 100 MHz serdes-phy clock + DCXO hosc-serdes0 gate
  // (same values SunxiPcieDxe sets; idempotent, driver order independent).
  MmioWrite32 (0x02002000UL + 0x13c0, 0x81000005);
  MmioOr32 (0x0709016CUL, BIT4 | BIT5);
  // Power: leave IDDQ (combo0_usb_pwr_set(false)).
  MmioAnd32 (C0_LINK_CTRL2, ~(UINT32)BIT1);
  MmioAnd32 (C0_LINK_CTRL2, ~(UINT32)BIT0);
  // Clocks: PMA refclk selects, PIPE clk/rxd mapped to PHY0 lane 0.
  MmioOr32 (C0_LINK_CTRL1, BIT24 | BIT20 | BIT0);
  MmioAndThenOr32 (TC_PIPE_CLK_MAP, ~(UINT32)0xF, 0x0);
  MmioAndThenOr32 (TC_PIPE_RXD_MAP, ~(UINT32)0xF, 0x0);
  // Parameter tables (USB3, normal orientation, SSC).
  for (I = 0; I < ARRAY_SIZE (mCombo0UsbA); I++) {
    MmioWrite16 (CPHY0_PHY + 2 * (UINTN)mCombo0UsbA[I].Reg, mCombo0UsbA[I].Val);
  }
  MmioAnd32 (C0_LINK_CTRL0, ~(UINT32)BIT12);          // normal orientation
  for (I = 0; I < ARRAY_SIZE (mCombo0UsbB); I++) {
    MmioWrite16 (CPHY0_PHY + 2 * (UINTN)mCombo0UsbB[I].Reg, mCombo0UsbB[I].Val);
  }
  // Reset sequence (combo0_usb_phy_reset(true)).
  MmioAnd32 (C0_LINK_CTRL0, ~(UINT32)BIT0);
  MicroSecondDelay (1000);
  MmioOr32 (C0_LINK_CTRL0, BIT0);
  MmioOr32 (TC_DP_RAWS_TXDW_CONV, BIT0 | (0xFU << 4) | (0xFU << 8));
  WaitBit32 (C0_LINK_CTRL0, BIT0, 1000, 1);
  MicroSecondDelay (1000);
  MmioOr32 (C0_LINK_CTRL0, BIT4);                      // PIPE link reset release
  MmioOr32 (C0_LINK_CTRL3, BIT0);                      // PLLCLK enable
  WaitBit32 (C0_LINK_CTRL3, BIT0, 1000, 1);
  MmioOr32 (C0_LINK_CTRL3, 1U << 4);                   // power state request = 1
  MmioOr32 (C0_LINK_CTRL0, BIT8);                      // DP link reset release
  if ((MmioRead32 (C0_LINK_STUS0) & BIT0) == 0) {
    MicroSecondDelay (10000);
    MmioAnd16 (CPHY0_PHY + 2 * 0xC008, (UINT16)~(0xFU << 8));
    WaitBit32 (C0_LINK_STUS0, BIT0, 1000, 5);
  }
  Ok = (MmioRead32 (C0_LINK_STUS0) & BIT0) != 0;
  DEBUG ((DEBUG_ERROR, "USB3: combo-phy0 %a: STUS0=%08x CTRL0=%08x CTRL3=%08x BGR=%08x\n",
          Ok ? "PMA READY" : "NOT READY", MmioRead32 (C0_LINK_STUS0), MmioRead32 (C0_LINK_CTRL0),
          MmioRead32 (C0_LINK_CTRL3), MmioRead32 (SUBSYS_USB3P1_BGR)));
}

#define DWC3_BASE          0x06A00000UL
#define DWC3_GSBUSCFG0     (DWC3_BASE + 0xC100)   // live 0x00000001
#define DWC3_GSBUSCFG1     (DWC3_BASE + 0xC104)   // live 0x00006f00
#define DWC3_GCTL          (DWC3_BASE + 0xC110)   // live 0x30c11004 (PRTCAPDIR=host)
#define DWC3_GUCTL1        (DWC3_BASE + 0xC11C)   // live 0x81001988
#define DWC3_GSNPSID       (DWC3_BASE + 0xC120)   // 0x33313130
#define DWC3_GUCTL         (DWC3_BASE + 0xC12C)   // live 0x0a456802
#define DWC3_GUSB2PHYCFG   (DWC3_BASE + 0xC200)   // live 0x02102400
#define DWC3_GUSB3PIPECTL  (DWC3_BASE + 0xC2C0)   // live 0x01001102
#define DWC3_GFLADJ        (DWC3_BASE + 0xC630)   // live 0x0a87f020
#define DWC3_LLUCTL        (DWC3_BASE + 0xD024)   // live 0x408b8080 (b30 INV_SYNC_HDR)

//
// Boards whose USB 3 port is only built for 5 Gb/s: tell the DesignWare USB 3.1 link layer to stay at Gen 1
// (LLUCTL bit 10, "force Gen 1"). Linux sets the same bit for maximum-speed = "super-speed"; read on a Cubie A7A
// under that device tree, LLUCTL is 0x408b8480 against 0x408b8080 without it. Called wherever the globals are
// (re)programmed, before the xHCI driver runs the port.
//
STATIC
VOID
Dwc3LimitSpeed (
  VOID
  )
{
  if (A733GetBoardDesc ()->Usb3Gen1Only) {
    MmioOr32 (DWC3_LLUCTL, BIT10);
  }
}

STATIC
VOID
Dwc3ProgramGlobals (
  VOID
  )
{
  MmioWrite32 (DWC3_GSBUSCFG0, 0x00000001);   // undo the old misaddressed writes
  MmioWrite32 (DWC3_GSBUSCFG1, 0x00006f00);
  MmioWrite32 (DWC3_GUSB2PHYCFG, 0x02102400);
  MmioWrite32 (DWC3_GUSB3PIPECTL, 0x01001102);
  MmioWrite32 (DWC3_GCTL, 0x30c11004);
  MmioWrite32 (DWC3_GUCTL, 0x0a456802);
  MmioWrite32 (DWC3_GUCTL1, 0x81001988);
  MmioWrite32 (DWC3_GFLADJ, 0x0a87f020);
  MmioOr32 (DWC3_LLUCTL, BIT30);              // aw,inv-sync-hdr-quirk
  Dwc3LimitSpeed ();
}

STATIC
VOID
Dwc3ShowGlobals (
  IN CONST CHAR8  *When
  )
{
  DEBUG ((DEBUG_ERROR, "USB3: [%a] GCTL=%08x U2PHY=%08x U3PIPE=%08x GUCTL=%08x LLUCTL=%08x GSBUSCFG0=%08x\n",
          When, MmioRead32 (DWC3_GCTL), MmioRead32 (DWC3_GUSB2PHYCFG), MmioRead32 (DWC3_GUSB3PIPECTL),
          MmioRead32 (DWC3_GUCTL), MmioRead32 (DWC3_LLUCTL), MmioRead32 (DWC3_GSBUSCFG0)));
}

/**
  DWC3 core reset (held across both PHY soft resets), host-mode globals, then a
  bounded xHCI HCRST pre-flight so a broken setup is caught here instead of
  inside XhciDxe. Returns TRUE only if the controller halts and resets cleanly.
**/
STATIC
BOOLEAN
Dwc3HostInit (
  VOID
  )
{
  UINT32  Cap;
  UINTN   Op;
  UINTN   T;

  DEBUG ((DEBUG_ERROR, "USB3: GSNPSID=%08x (expect 3331xxxx)\n", MmioRead32 (DWC3_GSNPSID)));
  if ((MmioRead32 (DWC3_GSNPSID) >> 16) != 0x3331) {
    return FALSE;
  }
  MmioOr32 (DWC3_GCTL, BIT11);                       // CORESOFTRESET
  MmioOr32 (DWC3_GUSB2PHYCFG, BIT31);                // PHYSOFTRST
  MmioOr32 (DWC3_GUSB3PIPECTL, BIT31);
  MicroSecondDelay (100000);
  MmioAnd32 (DWC3_GUSB2PHYCFG, ~(UINT32)BIT31);
  MmioAnd32 (DWC3_GUSB3PIPECTL, ~(UINT32)BIT31);
  MicroSecondDelay (100000);
  MmioAnd32 (DWC3_GCTL, ~(UINT32)BIT11);
  MicroSecondDelay (1000);
  Dwc3ProgramGlobals ();
  Dwc3ShowGlobals ("after init");

  // xHCI pre-flight: halt, HCRST, wait CNR clear (all bounded).
  Cap = MmioRead32 (DWC3_BASE);
  Op  = DWC3_BASE + (Cap & 0xFF);
  DEBUG ((DEBUG_ERROR, "USB3: CAPLENGTH=%02x HCIVERSION=%04x HCSPARAMS1=%08x HCCPARAMS1=%08x\n",
          Cap & 0xFF, Cap >> 16, MmioRead32 (DWC3_BASE + 4), MmioRead32 (DWC3_BASE + 0x10)));
  MmioAnd32 (Op + 0x0, ~(UINT32)BIT0);               // USBCMD.RS = 0
  for (T = 0; (T < 100) && ((MmioRead32 (Op + 0x4) & BIT0) == 0); T++) {
    MicroSecondDelay (1000);                         // wait USBSTS.HCH
  }
  MmioOr32 (Op + 0x0, BIT1);                         // USBCMD.HCRST
  MicroSecondDelay (2000);
  for (T = 0; (T < 1000) && ((MmioRead32 (Op + 0x0) & BIT1) != 0); T++) {
    MicroSecondDelay (1000);
  }
  for (T = 0; (T < 1000) && ((MmioRead32 (Op + 0x4) & BIT11) != 0); T++) {
    MicroSecondDelay (1000);                         // USBSTS.CNR
  }
  DEBUG ((DEBUG_ERROR, "USB3: preflight HCRST %a: USBCMD=%08x USBSTS=%08x\n",
          (((MmioRead32 (Op) & BIT1) == 0) && ((MmioRead32 (Op + 4) & BIT11) == 0)) ? "ok" : "TIMEOUT",
          MmioRead32 (Op), MmioRead32 (Op + 4)));
  Dwc3ShowGlobals ("after HCRST");
  if (((MmioRead32 (DWC3_GCTL) >> 12) & 3) != 1) {
    Dwc3ProgramGlobals ();                           // HCRST cleared the globals: restore
    Dwc3ShowGlobals ("restored");
  } else {
    MmioOr32 (DWC3_LLUCTL, BIT30);
    Dwc3LimitSpeed ();
  }
  return ((MmioRead32 (Op) & BIT1) == 0) && ((MmioRead32 (Op + 4) & BIT11) == 0);
}

//
// OS hand-off. The vendor kernel's USB drivers (sunxi-ehci/ohci, dwc3 + the
// combo-phy0 driver) expect to start from the state the vendor U-Boot leaves:
// USB clocks gated, controllers and PHYs held in reset. That is what this
// driver logs at entry (CCU 0x1300..0x135C = 0, 0x1340 = 0x80000000). Left
// running, Linux timed out bringing them up ("xhci-hcd: can't setup: -110",
// EHCI1 never saw the on-board hub) - USB worked under U-Boot, not under EDK2.
//
// Runs at TPL_CALLBACK, i.e. AFTER XhciDxe/EhciDxe's own TPL_NOTIFY
// ExitBootServices handlers have halted and reset their controllers.
// Only USB-private registers are touched: the shared SERDES clock/reset
// (0x13C0/0x13C4, used by PCIe), SYSCFG rescal (HDMI), the bus gates and the
// power domains are left as they are. No prints / allocation (EBS context).
//
STATIC EFI_EVENT  mUsbExitBsEvent;

STATIC
VOID
EFIAPI
SunxiUsbOnExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  // combo-phy0 (USB 3): hold PHY/PIPE/DP links in reset, stop the PLL clock,
  // while its bus clocks are still running.
  MmioAnd32 (C0_LINK_CTRL0, ~(UINT32)(BIT8 | BIT4 | BIT0));
  MmioAnd32 (C0_LINK_CTRL3, ~(UINT32)(BIT0 | (0x3FU << 4)));
  // USB3.1 subsystem: ACLK/HCLK off, USB2P0 PHY back in reset.
  MmioAnd32 (SUBSYS_USB3P1_BGR, ~(UINT32)(BIT17 | BIT16 | BIT4));
  // CCU, reverse order of SunxiUsbCcuInit: resets asserted, gates off.
  MmioWrite32 (A733_CCU_BASE + CCU_USB2_RST_REG,       0x00000000);
  MmioWrite32 (A733_CCU_BASE + CCU_USB2_MF_REG,        0x00000000);
  MmioWrite32 (A733_CCU_BASE + CCU_USB2_SUSPEND_REG,   0x00000000);
  MmioWrite32 (A733_CCU_BASE + CCU_USB2_U2_REF_REG,    0x00000000);
  MmioWrite32 (A733_CCU_BASE + CCU_USB1_GATE_RST_REG,  0x00000000);
  MmioWrite32 (A733_CCU_BASE + CCU_USB1_CLK_REG,       0x00000000);
  MmioWrite32 (A733_CCU_BASE + CCU_USB0_GATE_RST_REG,  0x00000000);
  MmioWrite32 (A733_CCU_BASE + CCU_USB_CLK_REG,        0x00000000);
}

EFI_STATUS
EFIAPI
SunxiUsbDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  UINT32      Cap;

  DEBUG ((DEBUG_ERROR, "SunxiUsbDxe: entry\n"));

  // ENTRY-time PHY MMIO sanity check: read PHY @ 0x06B00000 BEFORE we
  // touch CCU/PCK600/SYSCFG. This tells us whether U-Boot left the PHY
  // accessible (we'd then know our own init clobbers it) or whether it
  // was already gated coming out of U-Boot.
  DEBUG ((DEBUG_ERROR,
    "  ENTRY PHY @0x06B00000 +0x10=0x%08x +0x18=0x%08x +0x1A00(CCU)=0x%08x\n",
    MmioRead32 (0x06B00000ULL + 0x10),
    MmioRead32 (0x06B00000ULL + 0x18),
    MmioRead32 (0x02002000ULL + 0x1A00)));

  // ENTRY-time write probe: try writing a sentinel to PHY+0x10 and
  // reading back. If write fails here too, the block is gated by
  // something U-Boot didn't enable. If write succeeds here but our
  // later writes fail, our CCU init disabled access.

  //
  // Bring up clocks/resets/PHY before exposing the controllers, so
  // EhciDxe sees a powered, out-of-reset device when it probes MMIO.
  //
  SunxiUsbPowerDomainOn ();
  SunxiUsbCcuInit ();
  SunxiUsbPhyInit ();

  // Sanity probe - dump capability + operational regs for both EHCIs.
  for (UINTN Idx = 0; Idx < 2; Idx++) {
    UINTN Base = (Idx == 0) ? 0x04101000ULL : 0x04200000ULL;
    UINT32 CapL;
    Cap = MmioRead32 (Base + 0x00);  // HCCAPBASE
    CapL = Cap & 0xFF;               // CAPLENGTH
    DEBUG ((DEBUG_ERROR,
      "SunxiUsbDxe: EHCI%u HCCAPBASE=0x%08x HCSPARAMS=0x%08x HCCPARAMS=0x%08x\n",
      (UINT32)Idx, Cap,
      MmioRead32 (Base + 0x04),
      MmioRead32 (Base + 0x08)));
    DEBUG ((DEBUG_ERROR,
      "SunxiUsbDxe: EHCI%u USBCMD=0x%08x USBSTS=0x%08x USBINTR=0x%08x CONFIGFLAG=0x%08x\n",
      (UINT32)Idx,
      MmioRead32 (Base + CapL + 0x00),
      MmioRead32 (Base + CapL + 0x04),
      MmioRead32 (Base + CapL + 0x08),
      MmioRead32 (Base + CapL + 0x40)));
    DEBUG ((DEBUG_ERROR,
      "SunxiUsbDxe: EHCI%u PORTSC0=0x%08x\n",
      (UINT32)Idx,
      MmioRead32 (Base + CapL + 0x44)));
  }

  // xHCI2 (USB 3.0 controller, snps,dwc3 at 0x06A00000). Build #34:
  // Live PCK snapshot showed SUN60IW2_PCK_USB2 power domain (PCK+0x8000)
  // already on at boot - so it isn't the missing piece. What we never
  // did is touch the DWC3 core itself. In Linux dwc3_core_init() does a
  // PHYSOFTRST + GCTL.CORESOFTRESET toggle, and dwc3_set_prtcap() sets
  // PRTCAPDIR=HOST in GCTL. Without that, the xHCI register window
  // exposed by the DWC3 wrapper stays as zeros (CAPLENGTH=0).
  //
  // Probe-then-init-then-probe so we can see what the CCU init alone
  // gave us versus what the DWC3 reset/PRTCAP unlocks.
  //
  // USB 3.0: combo-phy0 PIPE PHY, then the DWC3 core, then xHCI.
  // DWC3 global offsets VERIFIED on live Linux 2026-11-28 (GSNPSID @0xC120 =
  // 0x33313130, DWC3.1 1.30a). The previous code used 0xC100 as GCTL - that is
  // GSBUSCFG0 (live 0x1); GCTL is 0xC110. Target values = live Linux.
  //
  Combo0UsbPhyInit ();
  if ((MmioRead32 (0x06C01000UL + 0x900) & BIT0) != 0) {
    if (Dwc3HostInit ()) {
      Status = RegisterNonDiscoverableMmioDevice (
                 NonDiscoverableDeviceTypeXhci,
                 NonDiscoverableDeviceDmaTypeNonCoherent,
                 NULL, NULL, 1,
                 0x06A00000ULL, 0x00100000ULL
                 );
      DEBUG ((DEBUG_ERROR, "USB3: xHCI registered for XhciDxe: %r\n", Status));
    }
  } else {
    DEBUG ((DEBUG_ERROR, "USB3: combo-phy0 not ready, xHCI not registered\n"));
  }

  // EHCI0 - left-bottom USB-A port. Build #31 fixed the
  // OTG-PHY-routing order (OTG+0x420 &= ~BIT0 now happens before the
  // EHCI0 SIDDQ-clear / PHY-reset sequence). Re-enable registration.
  Status = RegisterNonDiscoverableMmioDevice (
             NonDiscoverableDeviceTypeEhci,
             NonDiscoverableDeviceDmaTypeNonCoherent,
             NULL, NULL, 1,
             0x04101000ULL, 0x00000400ULL
             );
  DEBUG ((DEBUG_ERROR, "SunxiUsbDxe: EHCI0 register: %r\n", Status));


  Status = RegisterNonDiscoverableMmioDevice (
             NonDiscoverableDeviceTypeEhci,
             NonDiscoverableDeviceDmaTypeNonCoherent,
             NULL, NULL, 1,
             0x04200000ULL, 0x00000400ULL
             );
  DEBUG ((DEBUG_ERROR, "SunxiUsbDxe: EHCI1 register: %r\n", Status));

  // OHCI companions: EDK2 has no OhciDxe in MdeModulePkg; A733Pkg carries one (see Drivers/OhciDxe/README.md).
  // Addresses from the vendor DTs: ohci0-controller@4101400, ohci1-controller@4200400 (clocks/resets already set
  // above together with EHCI: CCU USB gates 0x00110011).
  Status = RegisterOhciController (0x04101400);
  DEBUG ((DEBUG_ERROR, "SunxiUsbDxe: OHCI0 register: %r\n", Status));
  Status = RegisterOhciController (0x04200400);
  DEBUG ((DEBUG_ERROR, "SunxiUsbDxe: OHCI1 register: %r\n", Status));

  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK,
                               SunxiUsbOnExitBootServices, NULL,
                               &gEfiEventExitBootServicesGuid, &mUsbExitBsEvent);
  DEBUG ((DEBUG_ERROR, "SunxiUsbDxe: OS hand-off (USB back to reset) armed: %r\n", Status));

  return EFI_SUCCESS;
}
