/** @file
  SunxiGmacPlatformDxe - A733 GMAC0 board glue for the Synopsys EQoS SNP driver (DwcEqosSnpDxe).

  Brings up GMAC0's clocks, pins and the RGMII PHY, picks a stable MAC address from the SoC's chip ID, and publishes
  DWC_EQOS_PLATFORM_DEVICE_PROTOCOL + a MAC device path; DwcEqosSnpDxe then binds and produces Simple Network.

  Every value is a register fact measured on our Radxa Cubie A7A (firmware vs Linux register diff and the EthProbe
  harness, research/boards/radxa-cubie-a7a/a7a-eth*.txt) or read from the A733 CCU register table. The two
  board-specific values, the RGMII glue word and the PHY reset pin, come from the board table (A733BoardLib), each
  read live under the board's vendor Linux.

  Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/A733BoardLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/DevicePath.h>
#include <Protocol/DwcEqosPlatformDevice.h>

#define CCU              0x02002000UL
#define CCU_GMAC_PTP     (CCU + 0x1400)   // gate 31, mux 26:24 (0 = 24 MHz), M 4:0
#define CCU_GMAC0_PHY    (CCU + 0x1410)   // gate 31, M 4:0 from pll-peri0-150m: M=5 -> 25 MHz to the PHY
#define CCU_GMAC0_BGR    (CCU + 0x141C)   // bit 0 bus gate, bit 16 reset, bit 17 AXI reset

#define PIO              0x02000000UL
#define PH_CFG0          (PIO + 0x400)    // PH0..PH7, 4 bits each
#define PH_CFG1          (PIO + 0x404)    // PH8..PH15
#define PH_DRV0          (PIO + 0x430)

#define GMAC0_BASE       0x04500000UL
#define GMAC0_GLUE       0x04508000UL     // +0: RGMII mode, transmit clock source, delay chains (board table)

#define A733_CHIPID      0x03006200UL     // SID chip ID, 4 words, unique per SoC

// MDIO (Synopsys EQoS MAC_MDIO_Address / MAC_MDIO_Data), CSR clock 200 MHz -> CR 150-250 MHz range.
#define GMAC_MDIO_ADDR   (GMAC0_BASE + 0x200)
#define GMAC_MDIO_DATA   (GMAC0_BASE + 0x204)
#define MDIO_CR_150_250  (4U << 8)
#define MDIO_GOC_READ    (3U << 2)
#define MDIO_GOC_WRITE   (1U << 2)
#define MDIO_GB          BIT0

// Motorcomm YT8531: extended registers through 0x1E (address) / 0x1F (data). SyncE clock-out config 0xA012:
// bit 6 = clock out on, bit 4 = 125 MHz (else 25 MHz), bits 3:1 = source (0 = PLL 125 MHz). Values and access
// method as in Linux drivers/net/phy/motorcomm.c (yt8531_probe, motorcomm,clk-out-frequency-hz = 125000000).
#define YT8531_PHY_ID    0x4F51E91BU
#define YTPHY_PAGE_SEL   0x1E
#define YTPHY_PAGE_DATA  0x1F
#define YTPHY_SYNCE_CFG  0xA012
#define YT8531_SCR_MASK  (BIT6 | BIT4 | (0x7U << 1))
#define YT8531_SCR_125M  (BIT6 | BIT4)

#pragma pack (1)
typedef struct {
  VENDOR_DEVICE_PATH          Vendor;
  MAC_ADDR_DEVICE_PATH        MacAddr;
  EFI_DEVICE_PATH_PROTOCOL    End;
} GMAC_DEVICE_PATH;
#pragma pack ()

// {a733e7e0-6d2b-4f5c-9a41-0c0d00000001}
#define SUNXI_GMAC0_DEVICE_PATH_GUID \
  { 0xa733e7e0, 0x6d2b, 0x4f5c, { 0x9a, 0x41, 0x0c, 0x0d, 0x00, 0x00, 0x00, 0x01 } }

STATIC GMAC_DEVICE_PATH  mDevicePath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { (UINT8)sizeof (VENDOR_DEVICE_PATH), 0 } },
    SUNXI_GMAC0_DEVICE_PATH_GUID
  },
  {
    { MESSAGING_DEVICE_PATH, MSG_MAC_ADDR_DP, { (UINT8)sizeof (MAC_ADDR_DEVICE_PATH), 0 } },
    { { 0 } },
    1                                         // IfType: Ethernet (RFC 1700)
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

STATIC
VOID
EFIAPI
GmacGetConfig (
  IN DWC_EQOS_PLATFORM_DEVICE_PROTOCOL  *This,
  IN DWC_EQOS_CONFIG                    *Config
  )
{
  // Linux programs MDIO clock range 150-250 MHz for this CSR clock; the AXI limits come from the A733 device tree
  // (snps,wr_osr_lmt/rd_osr_lmt 15, snps,blen 256..4, snps,fixed-burst).
  Config->CsrClockRate  = 200000000;
  Config->AxiFixedBurst = TRUE;
  Config->AxiWrOsrLmt   = 15;
  Config->AxiRdOsrLmt   = 15;
  Config->AxiBlen       = EqosAxiBlen256 | EqosAxiBlen128 | EqosAxiBlen64 | EqosAxiBlen32 |
                          EqosAxiBlen16 | EqosAxiBlen8 | EqosAxiBlen4;
}

STATIC
EFI_STATUS
EFIAPI
GmacSetInterfaceSpeed (
  IN DWC_EQOS_PLATFORM_DEVICE_PROTOCOL  *This,
  IN UINT32                             Speed
  )
{
  UINT32  Hi;
  UINT32  Lo;

  // Either transmit clock source needs no retuning per speed: the internal one derives 125/25/2.5 MHz itself, and an
  // external one comes from the PHY, which follows the negotiated speed.
  //
  // Re-latch MAC address 0 now that the link is up. The EQoS MAC copies the address into its receive clock domain
  // when the low register is written; that clock comes from the PHY (RXC). The SNP driver programs the address
  // before autonegotiation finishes, and on the Orange Pi Zero 4 (YT8531, transmit clock from the PHY) the copy did
  // not happen: the registers read back correct, broadcasts arrived, every frame addressed to the board was dropped
  // (ARP, DNS, TCP). Writing the same value again with the link up fixed it (0 % ping loss). High first, then low.
  Hi = MmioRead32 (GMAC0_BASE + 0x300);
  Lo = MmioRead32 (GMAC0_BASE + 0x304);
  MmioWrite32 (GMAC0_BASE + 0x300, Hi);
  MmioWrite32 (GMAC0_BASE + 0x304, Lo);
  DEBUG ((DEBUG_ERROR, "SunxiGmac: link %u Mbps (MAC address re-latched %08x %08x)\n", Speed, Hi, Lo));
  return EFI_SUCCESS;
}

STATIC
VOID
GmacHardwareInit (
  IN CONST A733_BOARD_DESC  *Board
  )
{
  // Clocks: PTP 24 MHz, 25 MHz to the PHY, bus gate, then release both resets.
  MmioWrite32 (CCU_GMAC_PTP, 0x80000000);
  MmioWrite32 (CCU_GMAC0_PHY, 0x80000005);
  MmioOr32 (CCU_GMAC0_BGR, BIT0);
  MicroSecondDelay (10);
  MmioOr32 (CCU_GMAC0_BGR, BIT16 | BIT17);
  MicroSecondDelay (100);

  // Pins: PH0..PH15 = function 5 (RGMII0), drive level 1.
  MmioWrite32 (PH_CFG0, 0x55555555);
  MmioWrite32 (PH_CFG1, 0x55555555);
  MmioWrite32 (PH_DRV0, 0x55555555);
  if (Board->GmacPhyReset.Present) {
    A733GpioSetOutput (&Board->GmacPhyReset, Board->GmacPhyReset.Level);   // reset asserted from here on
  }

  MmioWrite32 (GMAC0_GLUE, Board->GmacGlue);

  // PHY reset pulse: asserted 10 ms, released, 150 ms settle (the device-tree reset timings). Without a reset pin
  // the PHY has been powered all along and only needed its 25 MHz clock: give it the same 150 ms after the clock
  // came on, so a PHY that supplies the transmit clock is running before the MAC's soft reset. Autonegotiation
  // starts by itself.
  if (Board->GmacPhyReset.Present) {
    MicroSecondDelay (10000);
    A733GpioSetLevel (&Board->GmacPhyReset, Board->GmacPhyReset.Level ? 0 : 1);
  }
  MicroSecondDelay (150000);
}

STATIC
EFI_STATUS
MdioWait (
  VOID
  )
{
  UINTN  Try;

  for (Try = 0; Try < 1000; Try++) {             // 10 ms; one MDIO frame takes well under 1 ms at 2 MHz
    if ((MmioRead32 (GMAC_MDIO_ADDR) & MDIO_GB) == 0) {
      return EFI_SUCCESS;
    }
    MicroSecondDelay (10);
  }
  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
MdioRead (
  IN  UINT32  Phy,
  IN  UINT32  Reg,
  OUT UINT16  *Value
  )
{
  if (EFI_ERROR (MdioWait ())) {
    return EFI_TIMEOUT;
  }
  MmioWrite32 (GMAC_MDIO_ADDR, (Phy << 21) | (Reg << 16) | MDIO_CR_150_250 | MDIO_GOC_READ | MDIO_GB);
  if (EFI_ERROR (MdioWait ())) {
    return EFI_TIMEOUT;
  }
  *Value = (UINT16)MmioRead32 (GMAC_MDIO_DATA);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
MdioWrite (
  IN UINT32  Phy,
  IN UINT32  Reg,
  IN UINT16  Value
  )
{
  if (EFI_ERROR (MdioWait ())) {
    return EFI_TIMEOUT;
  }
  MmioWrite32 (GMAC_MDIO_DATA, Value);
  MmioWrite32 (GMAC_MDIO_ADDR, (Phy << 21) | (Reg << 16) | MDIO_CR_150_250 | MDIO_GOC_WRITE | MDIO_GB);
  return MdioWait ();
}

//
// Boards whose MAC takes its RGMII transmit clock from the PHY (glue bits 1:0 = 1): make sure the YT8531 drives
// 125 MHz on its clock output before the SNP driver soft-resets the MAC, which waits for that clock. Linux's
// mainline YT8531 driver programs the same register; without it RX works and nothing is transmitted (seen on the
// Orange Pi 4 Pro under Linux 6.18). Any other PHY is left untouched.
//
STATIC
VOID
GmacPhyTransmitClock (
  VOID
  )
{
  UINT32  Phy;
  UINT16  Id1;
  UINT16  Id2;
  UINT16  Old;
  UINT16  New;
  UINT16  Now;

  for (Phy = 0; Phy < 32; Phy++) {
    if (!EFI_ERROR (MdioRead (Phy, 2, &Id1)) && !EFI_ERROR (MdioRead (Phy, 3, &Id2)) &&
        ((((UINT32)Id1 << 16) | Id2) == YT8531_PHY_ID)) {
      break;
    }
  }
  if (Phy == 32) {
    DEBUG ((DEBUG_ERROR, "SunxiGmac: no YT8531 on MDIO, PHY clock output left as it is\n"));
    return;
  }
  if (EFI_ERROR (MdioWrite (Phy, YTPHY_PAGE_SEL, YTPHY_SYNCE_CFG)) || EFI_ERROR (MdioRead (Phy, YTPHY_PAGE_DATA, &Old))) {
    DEBUG ((DEBUG_ERROR, "SunxiGmac: YT8531 at %u: reading 0xA012 failed\n", Phy));
    return;
  }
  New = (UINT16)((Old & ~YT8531_SCR_MASK) | YT8531_SCR_125M);
  if (New != Old) {
    MdioWrite (Phy, YTPHY_PAGE_SEL, YTPHY_SYNCE_CFG);
    MdioWrite (Phy, YTPHY_PAGE_DATA, New);
  }
  Now = 0;
  MdioWrite (Phy, YTPHY_PAGE_SEL, YTPHY_SYNCE_CFG);
  MdioRead (Phy, YTPHY_PAGE_DATA, &Now);
  DEBUG ((DEBUG_ERROR, "SunxiGmac: YT8531 at MDIO %u: clock out 0xA012 %04x -> %04x (125 MHz from its PLL)\n", Phy, Old, Now));
  MicroSecondDelay (1000);
}

STATIC
VOID
GmacMacFromChipId (
  OUT EFI_MAC_ADDRESS  *Mac
  )
{
  UINT32  Id[4];
  UINT32  Crc;
  UINTN   Index;

  for (Index = 0; Index < 4; Index++) {
    Id[Index] = MmioRead32 (A733_CHIPID + Index * 4);
  }
  Crc = CalculateCrc32 (Id, sizeof (Id));

  // Locally administered, unicast (02:xx), stable per SoC.
  ZeroMem (Mac, sizeof (*Mac));
  Mac->Addr[0] = 0x02;
  Mac->Addr[1] = (UINT8)(Id[3] ^ Id[2]);
  Mac->Addr[2] = (UINT8)(Crc >> 24);
  Mac->Addr[3] = (UINT8)(Crc >> 16);
  Mac->Addr[4] = (UINT8)(Crc >> 8);
  Mac->Addr[5] = (UINT8)Crc;
}

EFI_STATUS
EFIAPI
SunxiGmacPlatformDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  DWC_EQOS_PLATFORM_DEVICE_PROTOCOL  *Platform;
  GMAC_DEVICE_PATH                   *DevicePath;
  EFI_HANDLE                         Handle;
  EFI_STATUS                         Status;
  CONST A733_BOARD_DESC              *Board;

  Board = A733GetBoardDesc ();
  if (!Board->HasEthernet || (Board->GmacGlue == 0)) {
    DEBUG ((DEBUG_ERROR, "SunxiGmac: %a has no measured GMAC0 settings, not registering\n", Board->Name));
    return EFI_UNSUPPORTED;
  }
  DEBUG ((DEBUG_ERROR, "SunxiGmac: %a: glue %08x, %a transmit clock, PHY reset %a\n", Board->Name, Board->GmacGlue,
    ((Board->GmacGlue & 0x3) == 1) ? "PHY" : "internal", Board->GmacPhyReset.Present ? "pin" : "none"));
  GmacHardwareInit (Board);                         // never touch GMAC registers before its clock is on
  if ((Board->GmacGlue & 0x3) == 1) {
    GmacPhyTransmitClock ();
  }
  if ((MmioRead32 (GMAC0_BASE + 0x110) & 0xFF) != 0x53) {
    DEBUG ((DEBUG_ERROR, "SunxiGmac: GMAC0 version %08x unexpected, not registering\n", MmioRead32 (GMAC0_BASE + 0x110)));
    return EFI_DEVICE_ERROR;
  }

  Platform   = AllocateZeroPool (sizeof (*Platform));
  DevicePath = AllocateCopyPool (sizeof (mDevicePath), &mDevicePath);
  if (Platform == NULL || DevicePath == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Platform->BaseAddress       = GMAC0_BASE;
  Platform->GetConfig         = GmacGetConfig;
  Platform->SetInterfaceSpeed = GmacSetInterfaceSpeed;
  GmacMacFromChipId (&Platform->MacAddress);
  CopyMem (&DevicePath->MacAddr.MacAddress, &Platform->MacAddress, 6);

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gDwcEqosPlatformDeviceProtocolGuid,
                  Platform,
                  &gEfiDevicePathProtocolGuid,
                  DevicePath,
                  NULL
                  );
  DEBUG ((DEBUG_ERROR, "SunxiGmac: GMAC0 at %lx, MAC %02x:%02x:%02x:%02x:%02x:%02x: %r\n",
    (UINT64)GMAC0_BASE, Platform->MacAddress.Addr[0], Platform->MacAddress.Addr[1], Platform->MacAddress.Addr[2],
    Platform->MacAddress.Addr[3], Platform->MacAddress.Addr[4], Platform->MacAddress.Addr[5], Status));
  return Status;
}
