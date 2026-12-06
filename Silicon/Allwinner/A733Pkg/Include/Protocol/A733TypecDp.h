// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  A733 USB-C DisplayPort hand-over. Installed by a board's Type-C DP driver (Orange Pi Zero 3W: SunxiTypecDpDxe);
  PlatformBootManagerLib calls Start() once, after EfiBootManagerConnectAll() (so every controller sharing the
  Type-C PHY is already bound) and before the boot screen is drawn.
**/

#ifndef A733_TYPEC_DP_H_
#define A733_TYPEC_DP_H_

#define A733_TYPEC_DP_PROTOCOL_GUID \
  { 0x9d1f2b7a, 0x5c3e, 0x4a61, { 0x8b, 0x2d, 0xa7, 0x33, 0x0d, 0x0c, 0x00, 0x01 } }

typedef
EFI_STATUS
(EFIAPI *A733_TYPEC_DP_START)(
  VOID
  );

typedef struct {
  A733_TYPEC_DP_START  Start;                  // EFI_SUCCESS: the firmware display is on USB-C DisplayPort
} A733_TYPEC_DP_PROTOCOL;

extern EFI_GUID  gA733TypecDpProtocolGuid;

#endif
