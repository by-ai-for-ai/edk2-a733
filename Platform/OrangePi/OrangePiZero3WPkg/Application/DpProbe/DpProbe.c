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
    pd-dp       USB-C source: detect a sink, VBUS on, USB PD contract, enter DisplayPort alt mode (logs every message)
    dp-video    pd-dp, then PHY + DP controller + link training + 1080p60 from TCON-TV1 (the firmware framebuffer)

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
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/LoadedImage.h>

#include "../../Drivers/SunxiTypecDpDxe/TypecDp.c"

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

  if (StrnCmp (Cmd, L"guard-hang", 10) == 0) {
    MmioWrite32 (0x07090114UL, 0xD9A70001U);  // SunxiTypecDpDxe's in-progress marker (RTC GP register 5)
    DEBUG ((DEBUG_ERROR, "DpProbe: RTC GP5 = 0x%08x set; hanging under the 8 s watchdog\n", MmioRead32 (0x07090114UL)));
    WdtArm (0x7);
    for ( ; ; ) {
      CpuPause ();
    }
  }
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
  } else if (StrnCmp (Cmd, L"pd-dp", 5) == 0) {
    CmdPdDp ();
  } else if (StrnCmp (Cmd, L"dp-video", 8) == 0) {
    CmdDpVideo (TRUE);
  } else if (StrnCmp (Cmd, L"wdt-check", 9) != 0) {
    DEBUG ((DEBUG_ERROR, "DpProbe: unknown command\n"));
  }

  WdtStop ();
  DEBUG ((DEBUG_ERROR, "DpProbe: watchdog stopped: MODE 0x%08x. Done.\n", MmioRead32 (WDT_MODE)));
  return EFI_SUCCESS;
}
