/** @file
  Access to the UEFI settings window on the firmware SD card.

  The SD driver stays read-only for everyone else (BlockIo refuses writes).
  This protocol is the only way to write the card, and only inside the window
  below, which lies in the unused gap between the firmware package and the
  first partition (sector 65536). The window is defined here and nowhere else.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef SUNXI_SD_NV_H_
#define SUNXI_SD_NV_H_

#define SUNXI_SD_NV_PROTOCOL_GUID \
  { 0x6c4d8e15, 0x2a97, 0x4b3f, { 0x8d, 0x52, 0xa7, 0x33, 0x0d, 0x0c, 0x00, 0x03 } }

#define SUNXI_SD_NV_FIRST_SECTOR  64000U     // 31.25 MiB
#define SUNXI_SD_NV_SECTORS       1040U      // 0x82000 bytes: variables + FTW working + FTW spare
#define SUNXI_SD_FIRST_PARTITION  65536U     // nothing of ours may reach this sector
#define SUNXI_SD_NV_MAX_WRITE     8U         // sectors per Write call

typedef struct _SUNXI_SD_NV_PROTOCOL SUNXI_SD_NV_PROTOCOL;

/** Read Count sectors starting at window-relative Sector. Buffer must be 4-byte aligned. **/
typedef EFI_STATUS (EFIAPI *SUNXI_SD_NV_READ)(
  IN  SUNXI_SD_NV_PROTOCOL  *This,
  IN  UINT32                Sector,
  IN  UINT32                Count,
  OUT VOID                  *Buffer
  );

/** Write up to SUNXI_SD_NV_MAX_WRITE sectors and verify them by reading back. **/
typedef EFI_STATUS (EFIAPI *SUNXI_SD_NV_WRITE)(
  IN SUNXI_SD_NV_PROTOCOL  *This,
  IN UINT32                Sector,
  IN UINT32                Count,
  IN CONST VOID            *Buffer
  );

struct _SUNXI_SD_NV_PROTOCOL {
  BOOLEAN              Usable;   // a firmware card with the window free; FALSE: do not call Read/Write
  SUNXI_SD_NV_READ     Read;
  SUNXI_SD_NV_WRITE    Write;
};

extern EFI_GUID  gSunxiSdNvProtocolGuid;

#endif
