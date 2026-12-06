// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  SunxiTypecDpDxe - show the firmware screens (splash, boot menu, GRUB) on a USB-C DisplayPort screen on the
  Orange Pi Zero 3W.

  Runs when PlatformBootManagerLib calls A733_TYPEC_DP_PROTOCOL.Start(): after every controller is connected (the
  USB 3 controller shares the Type-C PHY) and SunxiHdmiDxe has the Display Engine scanning out the framebuffer. If a DisplayPort sink is on
  the USB-C port (and no HDMI monitor is), it negotiates USB PD + DP alt mode, trains the link and moves the Display
  Engine output from HDMI (TCON-TV0) to DP (TCON-TV1). The GOP framebuffer is unchanged. Linux takes the port over
  from scratch later (its Type-C driver resets the controller).

  Safety:
  - the SoC watchdog is armed around the whole attempt (16 s), so a hang resets the board;
  - an "attempt in progress" marker in RTC general-purpose register 5 (always-on domain, survives that reset; Linux's
    DT uses registers 6/7, boot0 uses 3) makes the next boot skip DP once and stay on HDMI, so a fault cannot turn
    into a reset loop;
  - every wait inside is bounded; with nothing on the USB-C port the attempt ends after the CC check (~10 ms).
**/

#include "TypecDp.c"

#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/A733TypecDp.h>

#define RTC_GP5             0x07090114UL
#define GUARD_IN_PROGRESS   0xD9A70001U

STATIC
EFI_STATUS
EFIAPI
TypecDpStart (
  VOID
  )
{
  BOOLEAN  Up;

  if (MmioRead32 (RTC_GP5) == GUARD_IN_PROGRESS) {
    MmioWrite32 (RTC_GP5, 0);
    DEBUG ((DEBUG_ERROR, "SunxiTypecDp: the last USB-C DisplayPort attempt did not finish (reset): skipping it this boot\n"));
    return EFI_ABORTED;
  }
  MmioWrite32 (RTC_GP5, GUARD_IN_PROGRESS);
  WdtArm (0xB);                                // 16 s
  Up = CmdDpVideo (FALSE);
  WdtStop ();
  MmioWrite32 (RTC_GP5, 0);
  DEBUG ((DEBUG_ERROR, "SunxiTypecDp: %a\n", Up ? "firmware display on USB-C DisplayPort" : "no USB-C DisplayPort display (HDMI unchanged)"));
  (VOID)CmdFusbId;                             // harness-only helper in the shared source
  return Up ? EFI_SUCCESS : EFI_NOT_FOUND;
}

STATIC A733_TYPEC_DP_PROTOCOL  mTypecDp = { TypecDpStart };

//
// Nothing touches the hardware here: the Type-C PHY is shared with the USB 3 controller, which must be bound first
// (doing DP before that left the controller unreachable and XhciDxe asserted). PlatformBootManagerLib calls Start()
// after EfiBootManagerConnectAll().
//
EFI_STATUS
EFIAPI
SunxiTypecDpEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_HANDLE  Handle = NULL;

  return gBS->InstallMultipleProtocolInterfaces (&Handle, &gA733TypecDpProtocolGuid, &mTypecDp, NULL);
}
