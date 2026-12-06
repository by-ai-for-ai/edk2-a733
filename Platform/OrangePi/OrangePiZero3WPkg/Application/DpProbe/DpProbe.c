// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  DpProbe - development harness for USB-C DisplayPort in the firmware (Orange Pi Zero 3W).

  Started from GRUB over the serial console ("chainloader /dpprobe.efi <command>"), never from the boot path. Every
  command first arms the SoC watchdog, so a hang or an exception in the code under test resets the board into its
  normal boot (GRUB -> Linux) instead of leaving it stuck; the watchdog is stopped again before returning.

  Commands (the first word of the load options):
    wdt-check   arm the watchdog for 16 s, read it back, stop it
    wdt-hang    arm the watchdog for 8 s and spin forever (the board must reset by itself)
    fusb-id     read the FUSB302-compatible USB-C controller (R_TWI1, 0x22): device ID and status (read-only)

  Facts (verified, not assumed):
  - Watchdog 0x02050000, A523 layout (Linux sunxi_wdt.c "allwinner,sun55i-a523-wdt"): CTRL 0x0c, CFG 0x10, MODE 0x14,
    key 0x16aa0000 in CFG/MODE writes; MODE bits 7:4 = interval (0xB = 16 s, 0x7 = 8 s), bit 0 = enable;
    CFG bits 1:0 = 1 -> system reset. Linux on this board leaves CFG=0x00000001 MODE=0x000000b1 (read live).
  - R_TWI1 0x07084000 (same mv64xxx/sun6i TWI as R_TWI0, see SunxiPmicDxe): R-CCU 0x0701019C gate bit 1, reset
    bit 17 (A733 BSP ccu-sun60iw2-r.c); pins PL12/PL13 function 3 (read live: PL_CFG1 0x07025004 = 0x0033ffe1);
    USB-C controller at 0x22 (DT r_i2c1/typec@22, "fcs,fusb302").
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/LoadedImage.h>

#define WDT_BASE        0x02050000UL
#define WDT_CTRL        (WDT_BASE + 0x0C)
#define WDT_CFG         (WDT_BASE + 0x10)
#define WDT_MODE        (WDT_BASE + 0x14)
#define WDT_KEY         0x16AA0000U
#define WDT_CTRL_RELOAD ((0x0A57U << 1) | 1U)  // key 0xA57 in bits 12:1, bit 0 = restart (sun6i-family layout)

#define RCCU_TWI        0x0701019CUL
#define RCCU_TWI1_GATE  BIT1
#define RCCU_TWI1_RST   BIT17
#define RPIO_PL_CFG1    0x07025004UL         // PL8..PL15, 4 bits per pin
#define PL12_13_MASK    0x00FF0000U
#define PL12_13_TWI1    0x00330000U

#define TWI_BASE        0x07084000UL
#define TWI_DATA        (TWI_BASE + 0x08)
#define TWI_CNTR        (TWI_BASE + 0x0C)
#define TWI_STAT        (TWI_BASE + 0x10)
#define TWI_CCR         (TWI_BASE + 0x14)
#define TWI_SRST        (TWI_BASE + 0x18)
#define CNTR_ACK        BIT2
#define CNTR_IFLG       BIT3
#define CNTR_STOP       BIT4
#define CNTR_START      BIT5
#define CNTR_TWSIEN     BIT6
#define ST_START        0x08
#define ST_RESTART      0x10
#define ST_ADDR_W_ACK   0x18
#define ST_DATA_W_ACK   0x28
#define ST_ADDR_R_ACK   0x40
#define ST_DATA_R_ACK   0x50
#define ST_DATA_R_NACK  0x58
#define ST_IDLE         0xF8
#define TWI_CCR_100KHZ  0x59

#define FUSB_ADDR       0x22

STATIC
VOID
WdtArm (
  IN UINT32  Interval        // MODE bits 7:4 code
  )
{
  MmioWrite32 (WDT_CFG, WDT_KEY | 1);
  MmioWrite32 (WDT_MODE, WDT_KEY | (Interval << 4) | 1);
  MmioWrite32 (WDT_CTRL, WDT_CTRL_RELOAD);
}

STATIC
VOID
WdtStop (
  VOID
  )
{
  MmioWrite32 (WDT_MODE, WDT_KEY | (MmioRead32 (WDT_MODE) & 0xF0));
}

STATIC
EFI_STATUS
TwiWaitFlag (
  IN UINT8  Expect
  )
{
  UINTN   Us;
  UINT32  Status;

  MicroSecondDelay (10);
  for (Us = 0; Us < 20000; Us += 10) {
    if (MmioRead32 (TWI_CNTR) & CNTR_IFLG) {
      MicroSecondDelay (10);
      Status = MmioRead32 (TWI_STAT) & 0xFF;
      if (Status == Expect) {
        return EFI_SUCCESS;
      }
      DEBUG ((DEBUG_ERROR, "DpProbe: TWI status 0x%02x, expected 0x%02x\n", Status, Expect));
      return EFI_DEVICE_ERROR;
    }
    MicroSecondDelay (10);
  }
  DEBUG ((DEBUG_ERROR, "DpProbe: TWI timeout waiting for 0x%02x (status 0x%02x)\n", Expect, MmioRead32 (TWI_STAT) & 0xFF));
  return EFI_TIMEOUT;
}

STATIC
VOID
TwiStop (
  VOID
  )
{
  UINTN  Us;

  MmioWrite32 (TWI_CNTR, CNTR_TWSIEN | CNTR_STOP | CNTR_IFLG);
  for (Us = 0; Us < 20000; Us += 10) {
    MicroSecondDelay (10);
    if (!(MmioRead32 (TWI_CNTR) & CNTR_STOP) && ((MmioRead32 (TWI_STAT) & 0xFF) == ST_IDLE)) {
      return;
    }
  }
  DEBUG ((DEBUG_ERROR, "DpProbe: bus not idle after STOP (status 0x%02x)\n", MmioRead32 (TWI_STAT) & 0xFF));
}

STATIC
EFI_STATUS
TwiStep (
  IN UINT32  ExtraCntr,
  IN INTN    Data,
  IN UINT8   Expect
  )
{
  if (Data >= 0) {
    MmioWrite32 (TWI_DATA, (UINT32)Data);
  }
  MmioWrite32 (TWI_CNTR, CNTR_TWSIEN | CNTR_IFLG | ExtraCntr);
  return TwiWaitFlag (Expect);
}

STATIC
EFI_STATUS
FusbRead (
  IN  UINT8  Reg,
  OUT UINT8  *Value
  )
{
  EFI_STATUS  Status;

  if ((MmioRead32 (TWI_STAT) & 0xFF) != ST_IDLE) {
    DEBUG ((DEBUG_ERROR, "DpProbe: TWI busy (status 0x%02x)\n", MmioRead32 (TWI_STAT) & 0xFF));
    return EFI_NOT_READY;
  }
  Status = TwiStep (CNTR_START | CNTR_ACK, -1, ST_START);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, FUSB_ADDR << 1, ST_ADDR_W_ACK);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, Reg, ST_DATA_W_ACK);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_START | CNTR_ACK, -1, ST_RESTART);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, (FUSB_ADDR << 1) | 1, ST_ADDR_R_ACK);
  if (!EFI_ERROR (Status)) Status = TwiStep (0, -1, ST_DATA_R_NACK);
  if (!EFI_ERROR (Status)) {
    *Value = (UINT8)(MmioRead32 (TWI_DATA) & 0xFF);
  }
  TwiStop ();
  return Status;
}

STATIC
EFI_STATUS
TwiInit (
  VOID
  )
{
  UINT32  Cfg;

  DEBUG ((DEBUG_ERROR, "DpProbe: R-CCU TWI 0x%08x, PL_CFG1 0x%08x (before)\n", MmioRead32 (RCCU_TWI),
          MmioRead32 (RPIO_PL_CFG1)));
  MmioOr32 (RCCU_TWI, RCCU_TWI1_GATE | RCCU_TWI1_RST);
  MicroSecondDelay (100);
  Cfg = MmioRead32 (RPIO_PL_CFG1);
  if ((Cfg & PL12_13_MASK) != PL12_13_TWI1) {
    MmioWrite32 (RPIO_PL_CFG1, (Cfg & ~PL12_13_MASK) | PL12_13_TWI1);
  }
  MmioWrite32 (TWI_SRST, 1);                 // soft reset of the controller
  MicroSecondDelay (100);
  MmioWrite32 (TWI_CCR, TWI_CCR_100KHZ);
  MmioWrite32 (TWI_CNTR, CNTR_TWSIEN);
  MicroSecondDelay (100);
  DEBUG ((DEBUG_ERROR, "DpProbe: R-CCU TWI 0x%08x, PL_CFG1 0x%08x, TWI STAT 0x%02x (after init)\n",
          MmioRead32 (RCCU_TWI), MmioRead32 (RPIO_PL_CFG1), MmioRead32 (TWI_STAT) & 0xFF));
  return ((MmioRead32 (TWI_STAT) & 0xFF) == ST_IDLE) ? EFI_SUCCESS : EFI_NOT_READY;
}

STATIC
VOID
CmdFusbId (
  VOID
  )
{
  STATIC CONST UINT8  Regs[] = { 0x01, 0x02, 0x03, 0x06, 0x07, 0x0B, 0x3C, 0x3D, 0x40, 0x41 };
  UINTN               Index;
  UINT8               Value;
  EFI_STATUS          Status;

  if (EFI_ERROR (TwiInit ())) {
    DEBUG ((DEBUG_ERROR, "DpProbe: R_TWI1 not idle after init, not reading\n"));
    return;
  }
  for (Index = 0; Index < ARRAY_SIZE (Regs); Index++) {
    Value  = 0;
    Status = FusbRead (Regs[Index], &Value);
    DEBUG ((DEBUG_ERROR, "DpProbe: fusb reg 0x%02x = 0x%02x (%r)\n", Regs[Index], Value, Status));
  }
}

EFI_STATUS
EFIAPI
DpProbeMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_LOADED_IMAGE_PROTOCOL  *Loaded;
  CHAR16                     *Cmd;
  UINTN                      Index;
  UINT32                     Mode;

  Cmd = L"";
  if (!EFI_ERROR (gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Loaded)) &&
      (Loaded->LoadOptions != NULL) && (Loaded->LoadOptionsSize >= sizeof (CHAR16)))
  {
    Cmd = (CHAR16 *)Loaded->LoadOptions;
    for (Index = 0; Index < Loaded->LoadOptionsSize / sizeof (CHAR16) && Cmd[Index] != L'\0'; Index++) {
      if (Cmd[Index] == L' ') {
        Cmd = &Cmd[Index + 1];               // GRUB passes "<path> <args>": skip the path
        break;
      }
    }
  }
  DEBUG ((DEBUG_ERROR, "DpProbe: command '%s'; watchdog before: CFG 0x%08x MODE 0x%08x\n", Cmd,
          MmioRead32 (WDT_CFG), MmioRead32 (WDT_MODE)));

  if (StrnCmp (Cmd, L"wdt-hang", 8) == 0) {
    WdtArm (0x7);                            // 8 s
    DEBUG ((DEBUG_ERROR, "DpProbe: watchdog armed 8 s (MODE 0x%08x); spinning - the board must reset itself\n",
            MmioRead32 (WDT_MODE)));
    for ( ; ; ) {
      CpuPause ();
    }
  }

  WdtArm (0xB);                              // 16 s for everything else
  Mode = MmioRead32 (WDT_MODE);
  DEBUG ((DEBUG_ERROR, "DpProbe: watchdog armed: CFG 0x%08x MODE 0x%08x\n", MmioRead32 (WDT_CFG), Mode));

  if (StrnCmp (Cmd, L"fusb-id", 7) == 0) {
    CmdFusbId ();
  } else if (StrnCmp (Cmd, L"wdt-check", 9) != 0) {
    DEBUG ((DEBUG_ERROR, "DpProbe: unknown command\n"));
  }

  WdtStop ();
  DEBUG ((DEBUG_ERROR, "DpProbe: watchdog stopped: MODE 0x%08x. Done.\n", MmioRead32 (WDT_MODE)));
  return EFI_SUCCESS;
}
