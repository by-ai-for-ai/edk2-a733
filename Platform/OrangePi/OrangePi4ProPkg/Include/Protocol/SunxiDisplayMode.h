/** @file
  The display mode chosen by SunxiHdmiDxe (from the sink's EDID, or the 1080p60 fallback) and the frame buffer layout
  that follows from it. SunxiSimpleFbGopDxe publishes its GOP from this, so the GOP always matches what the HDMI
  path scans out.

  Copyright (c) 2026, carpi-os contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef SUNXI_DISPLAY_MODE_H_
#define SUNXI_DISPLAY_MODE_H_

#define SUNXI_DISPLAY_MODE_PROTOCOL_GUID \
  { 0x7C1B2D54, 0x9E38, 0x4A6F, { 0xB1, 0x0D, 0x63, 0xF2, 0x8A, 0x5E, 0x94, 0x17 } }

typedef struct {
  UINT32    Width;
  UINT32    Height;
  UINT32    Pitch;     ///< bytes per line
} SUNXI_DISPLAY_MODE_PROTOCOL;

extern EFI_GUID  gSunxiDisplayModeProtocolGuid;

#endif
