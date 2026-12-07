/** @file
  SunxiGmacPlatformDxe - A733 GMAC0 board glue for the Synopsys EQoS SNP driver (DwcEqosSnpDxe).

  Brings up GMAC0's clocks, pins and the RGMII PHY, picks a stable MAC address from the SoC's chip ID, and publishes
  DWC_EQOS_PLATFORM_DEVICE_PROTOCOL + a MAC device path; DwcEqosSnpDxe then binds and produces Simple Network.

  Every value is a register fact measured on our Radxa Cubie A7A (firmware vs Linux register diff and the EthProbe
  harness, research/boards/radxa-cubie-a7a/a7a-eth*.txt) or read from the A733 CCU register table. Board-specific
  values (PHY reset pin, RGMII glue word) are the A7A's; other A733 boards add their own when they gain Ethernet.

  Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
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
#define PH_CFG2          (PIO + 0x408)    // PH16.. (A7A: PH16 = PHY reset, active low)
#define PH_DAT           (PIO + 0x410)
#define PH_DRV0          (PIO + 0x430)

#define GMAC0_BASE       0x04500000UL
#define GMAC0_GLUE       0x04508000UL     // +0: RGMII mode, internal TX clock, RX delay
#define GMAC0_GLUE_RGMII 0x00011146U      // the value Linux programs on the A7A (rx-delay 10)

#define A733_CHIPID      0x03006200UL     // SID chip ID, 4 words, unique per SoC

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
  // RGMII with the controller's internal TX clock: the MAC derives 125/25/2.5 MHz itself; nothing to retune here.
  DEBUG ((DEBUG_ERROR, "SunxiGmac: link %u Mbps\n", Speed));
  return EFI_SUCCESS;
}

STATIC
VOID
GmacHardwareInit (
  VOID
  )
{
  // Clocks: PTP 24 MHz, 25 MHz to the PHY, bus gate, then release both resets.
  MmioWrite32 (CCU_GMAC_PTP, 0x80000000);
  MmioWrite32 (CCU_GMAC0_PHY, 0x80000005);
  MmioOr32 (CCU_GMAC0_BGR, BIT0);
  MicroSecondDelay (10);
  MmioOr32 (CCU_GMAC0_BGR, BIT16 | BIT17);
  MicroSecondDelay (100);

  // Pins: PH0..PH15 = function 5 (RGMII0), drive level 1; PH16 = output (PHY reset).
  MmioWrite32 (PH_CFG0, 0x55555555);
  MmioWrite32 (PH_CFG1, 0x55555555);
  MmioWrite32 (PH_DRV0, 0x55555555);
  MmioAndThenOr32 (PH_CFG2, ~0xFU, 0x1);

  MmioWrite32 (GMAC0_GLUE, GMAC0_GLUE_RGMII);

  // PHY reset pulse: low 10 ms, high, 150 ms settle (the device-tree reset timings). Autonegotiation starts by itself.
  MmioAnd32 (PH_DAT, ~BIT16);
  MicroSecondDelay (10000);
  MmioOr32 (PH_DAT, BIT16);
  MicroSecondDelay (150000);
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

  GmacHardwareInit ();                              // never touch GMAC registers before its clock is on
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
