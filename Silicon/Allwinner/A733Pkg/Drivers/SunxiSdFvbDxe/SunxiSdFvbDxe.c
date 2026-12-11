/** @file
  SunxiSdFvbDxe - the UEFI variable store on the firmware SD card.

  For the A733 boards that have no SPI flash (and for any board started from
  an SD card). Same design as the SPI flash store on the Orange Pi 4 Pro: an
  exact copy of the store lives in RAM at PcdFlashNvStorageVariableBase64
  (EfiRuntimeServicesData):
      +0x00000 variable store (FV header + VARIABLE_STORE_HEADER)
      +0x40000 FTW working    +0x42000 FTW spare
  and the same 0x82000 bytes live in the settings window of the SD card
  (SUNXI_SD_NV_PROTOCOL, sectors in the gap before the first partition).

  Before ExitBootServices: Write/Erase go to the card first, are verified by
  read-back, and only then reach the RAM copy. After it: Read serves the RAM
  copy, Write and Erase return EFI_WRITE_PROTECTED and the card is never
  touched (Linux owns the SD controller by then).

  If there is no card, the card is not a firmware card, or the card fails,
  the driver carries on RAM-only, so the variable services always start.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiRuntimeLib.h>
#include <Protocol/FirmwareVolumeBlock.h>
#include <Protocol/DevicePath.h>
#include <Protocol/SunxiSdNv.h>
#include <Guid/SystemNvDataGuid.h>
#include <Guid/VariableFormat.h>
#include <Guid/NvVarStoreFormatted.h>
#include <Guid/EventGroup.h>

#define FVB_BLOCK_SIZE   0x1000
#define SD_SECTOR        512U
#define FVB_LENGTH       (SUNXI_SD_NV_SECTORS * SD_SECTOR)
#define FVB_NUM_BLOCKS   (FVB_LENGTH / FVB_BLOCK_SIZE)
#define FVB_ATTRIBUTES   (EFI_FVB2_READ_ENABLED_CAP | EFI_FVB2_READ_STATUS |   \
                          EFI_FVB2_WRITE_ENABLED_CAP | EFI_FVB2_WRITE_STATUS | \
                          EFI_FVB2_STICKY_WRITE | EFI_FVB2_MEMORY_MAPPED |     \
                          EFI_FVB2_ERASE_POLARITY | EFI_FVB2_ALIGNMENT_16)

STATIC_ASSERT (SUNXI_SD_NV_SECTORS * 512U == 0x82000, "settings window must match the PCD sizes");
STATIC_ASSERT (FVB_BLOCK_SIZE / 512U <= SUNXI_SD_NV_MAX_WRITE, "one FVB block must fit one card write");

STATIC UINT8                 *mShadow;          // converted at SetVirtualAddressMap
STATIC EFI_PHYSICAL_ADDRESS  mShadowPhys;       // physical, for GetPhysicalAddress
STATIC BOOLEAN               mAtRuntime;
STATIC BOOLEAN               mCardOk;
STATIC SUNXI_SD_NV_PROTOCOL  *mNv;
STATIC UINT8                 *mScratch;         // one FVB block, 4-byte aligned
STATIC EFI_EVENT             mExitBsEvent;
STATIC EFI_EVENT             mVirtEvent;

#pragma pack(1)
typedef struct {
  MEMMAP_DEVICE_PATH          MemMap;
  EFI_DEVICE_PATH_PROTOCOL    End;
} FVB_DEVICE_PATH;
#pragma pack()

STATIC FVB_DEVICE_PATH  mFvbDevicePath = {
  {
    { HARDWARE_DEVICE_PATH, HW_MEMMAP_DP, { sizeof (MEMMAP_DEVICE_PATH), 0 } },
    EfiMemoryMappedIO,
    0,                                   // filled in at entry
    0
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

STATIC
EFI_STATUS
FvbCheckRange (
  IN     EFI_LBA  Lba,
  IN     UINTN    Offset,
  IN OUT UINTN    *NumBytes
  )
{
  if ((NumBytes == NULL) || (Lba >= FVB_NUM_BLOCKS) || (Offset >= FVB_BLOCK_SIZE)) {
    return EFI_INVALID_PARAMETER;
  }
  if (*NumBytes == 0) {
    return EFI_INVALID_PARAMETER;
  }
  if (Offset + *NumBytes > FVB_BLOCK_SIZE) {
    *NumBytes = FVB_BLOCK_SIZE - Offset;   // spec: transfer what fits, report it
    return EFI_BAD_BUFFER_SIZE;
  }
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
FvbGetAttributes (
  IN CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *This,
  OUT      EFI_FVB_ATTRIBUTES_2                 *Attributes
  )
{
  *Attributes = FVB_ATTRIBUTES;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
FvbSetAttributes (
  IN CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *This,
  IN OUT   EFI_FVB_ATTRIBUTES_2                 *Attributes
  )
{
  return EFI_UNSUPPORTED;
}

STATIC
EFI_STATUS
EFIAPI
FvbGetPhysicalAddress (
  IN CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *This,
  OUT      EFI_PHYSICAL_ADDRESS                 *Address
  )
{
  *Address = mShadowPhys;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
FvbGetBlockSize (
  IN CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *This,
  IN       EFI_LBA                              Lba,
  OUT      UINTN                                *BlockSize,
  OUT      UINTN                                *NumberOfBlocks
  )
{
  if (Lba >= FVB_NUM_BLOCKS) {
    return EFI_INVALID_PARAMETER;
  }
  *BlockSize      = FVB_BLOCK_SIZE;
  *NumberOfBlocks = (UINTN)(FVB_NUM_BLOCKS - Lba);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
FvbRead (
  IN CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *This,
  IN       EFI_LBA                              Lba,
  IN       UINTN                                Offset,
  IN OUT   UINTN                                *NumBytes,
  IN OUT   UINT8                                *Buffer
  )
{
  EFI_STATUS  Status;

  if (Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  Status = FvbCheckRange (Lba, Offset, NumBytes);
  if (Status == EFI_INVALID_PARAMETER) {
    return Status;
  }
  CopyMem (Buffer, mShadow + (UINTN)Lba * FVB_BLOCK_SIZE + Offset, *NumBytes);
  return Status;
}

/**
  Program Len bytes (within one FVB block) at shadow offset Off. Flash
  semantics, which the variable driver relies on: bits only go 1->0, so the
  result is old AND new. The card is written first (whole sectors, verified by
  the SD driver's read-back); the shadow changes only after that succeeded.
**/
STATIC
EFI_STATUS
FvbProgram (
  IN UINTN        Off,
  IN CONST UINT8  *Data,
  IN UINTN        Len
  )
{
  UINTN       First;
  UINTN       Count;
  UINTN       I;
  EFI_STATUS  Status;

  First = Off / SD_SECTOR;
  Count = (Off + Len - 1) / SD_SECTOR - First + 1;
  ASSERT (Count * SD_SECTOR <= FVB_BLOCK_SIZE);
  if (mCardOk) {
    CopyMem (mScratch, mShadow + First * SD_SECTOR, Count * SD_SECTOR);
    for (I = 0; I < Len; I++) {
      mScratch[Off - First * SD_SECTOR + I] &= Data[I];
    }
    Status = mNv->Write (mNv, (UINT32)First, (UINT32)Count, mScratch);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "SDFVB: write %x+%x failed: %r\n", (UINT32)Off, (UINT32)Len, Status));
      return EFI_DEVICE_ERROR;
    }
  }
  for (I = 0; I < Len; I++) {
    mShadow[Off + I] &= Data[I];
  }
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
FvbWrite (
  IN CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *This,
  IN       EFI_LBA                              Lba,
  IN       UINTN                                Offset,
  IN OUT   UINTN                                *NumBytes,
  IN       UINT8                                *Buffer
  )
{
  EFI_STATUS  Status;
  EFI_STATUS  Range;

  if (mAtRuntime) {
    return EFI_WRITE_PROTECTED;          // boot-time persistence only
  }
  if (Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  Range = FvbCheckRange (Lba, Offset, NumBytes);
  if (Range == EFI_INVALID_PARAMETER) {
    return Range;
  }
  Status = FvbProgram ((UINTN)Lba * FVB_BLOCK_SIZE + Offset, Buffer, *NumBytes);
  return EFI_ERROR (Status) ? Status : Range;
}

STATIC
EFI_STATUS
FvbEraseOne (
  IN EFI_LBA  Lba
  )
{
  UINT8       *Blk;
  UINTN       I;
  EFI_STATUS  Status;

  Blk = mShadow + (UINTN)Lba * FVB_BLOCK_SIZE;
  for (I = 0; I < FVB_BLOCK_SIZE; I++) {
    if (Blk[I] != 0xFF) {
      break;
    }
  }
  if (I == FVB_BLOCK_SIZE) {
    return EFI_SUCCESS;                  // shadow mirrors the card; nothing to do
  }
  if (mCardOk) {
    SetMem (mScratch, FVB_BLOCK_SIZE, 0xFF);
    Status = mNv->Write (mNv, (UINT32)((UINTN)Lba * (FVB_BLOCK_SIZE / SD_SECTOR)), FVB_BLOCK_SIZE / SD_SECTOR, mScratch);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "SDFVB: erase of block %u failed: %r\n", (UINT32)Lba, Status));
      return EFI_DEVICE_ERROR;
    }
  }
  SetMem (Blk, FVB_BLOCK_SIZE, 0xFF);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
FvbEraseBlocks (
  IN CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *This,
  ...
  )
{
  VA_LIST     Args;
  EFI_LBA     Start;
  UINTN       Count;
  EFI_STATUS  Status;

  if (mAtRuntime) {
    return EFI_WRITE_PROTECTED;
  }
  // Validate every (Lba, Count) pair before erasing anything (spec).
  VA_START (Args, This);
  for (Start = VA_ARG (Args, EFI_LBA); Start != EFI_LBA_LIST_TERMINATOR; Start = VA_ARG (Args, EFI_LBA)) {
    Count = VA_ARG (Args, UINTN);
    if ((Count == 0) || (Start + Count > FVB_NUM_BLOCKS)) {
      VA_END (Args);
      return EFI_INVALID_PARAMETER;
    }
  }
  VA_END (Args);

  VA_START (Args, This);
  for (Start = VA_ARG (Args, EFI_LBA); Start != EFI_LBA_LIST_TERMINATOR; Start = VA_ARG (Args, EFI_LBA)) {
    Count = VA_ARG (Args, UINTN);
    DEBUG ((DEBUG_ERROR, "SDFVB: erase lba %u x%u\n", (UINT32)Start, (UINT32)Count));
    for ( ; Count > 0; Count--, Start++) {
      Status = FvbEraseOne (Start);
      if (EFI_ERROR (Status)) {
        VA_END (Args);
        return Status;
      }
    }
  }
  VA_END (Args);
  return EFI_SUCCESS;
}

STATIC EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  mFvb = {
  FvbGetAttributes,
  FvbSetAttributes,
  FvbGetPhysicalAddress,
  FvbGetBlockSize,
  FvbRead,
  FvbWrite,
  FvbEraseBlocks,
  NULL
};

/**
  TRUE when the shadow holds a store this driver formatted (same checks as
  ArmPlatformPkg's flash driver ValidateFvHeader + the variable driver's own asserts).
**/
STATIC
BOOLEAN
FvbHeaderValid (
  VOID
  )
{
  EFI_FIRMWARE_VOLUME_HEADER  *Fv;
  VARIABLE_STORE_HEADER       *Vs;

  Fv = (EFI_FIRMWARE_VOLUME_HEADER *)mShadow;
  if ((Fv->Signature != EFI_FVH_SIGNATURE) || (Fv->Revision != EFI_FVH_REVISION) ||
      (Fv->FvLength != FVB_LENGTH) || !CompareGuid (&Fv->FileSystemGuid, &gEfiSystemNvDataFvGuid) ||
      (Fv->HeaderLength != sizeof (EFI_FIRMWARE_VOLUME_HEADER) + sizeof (EFI_FV_BLOCK_MAP_ENTRY)) ||
      (CalculateSum16 ((UINT16 *)Fv, Fv->HeaderLength) != 0))
  {
    return FALSE;
  }
  Vs = (VARIABLE_STORE_HEADER *)(mShadow + Fv->HeaderLength);
  return CompareGuid (&Vs->Signature, &gEfiAuthenticatedVariableGuid) &&
         (Vs->Size == PcdGet32 (PcdFlashNvStorageVariableSize) - Fv->HeaderLength) &&
         (Vs->Format == VARIABLE_STORE_FORMATTED) && (Vs->State == VARIABLE_STORE_HEALTHY);
}

/**
  Erase the whole NV window and write a fresh FV header + empty variable store.
**/
STATIC
EFI_STATUS
FvbFormat (
  VOID
  )
{
  UINT8                       Hdr[sizeof (EFI_FIRMWARE_VOLUME_HEADER) + sizeof (EFI_FV_BLOCK_MAP_ENTRY) +
                                  sizeof (VARIABLE_STORE_HEADER)];
  EFI_FIRMWARE_VOLUME_HEADER  *Fv;
  VARIABLE_STORE_HEADER       *Vs;
  EFI_LBA                     Lba;
  EFI_STATUS                  Status;

  for (Lba = 0; Lba < FVB_NUM_BLOCKS; Lba++) {
    Status = FvbEraseOne (Lba);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  ZeroMem (Hdr, sizeof (Hdr));
  Fv = (EFI_FIRMWARE_VOLUME_HEADER *)Hdr;
  CopyGuid (&Fv->FileSystemGuid, &gEfiSystemNvDataFvGuid);
  Fv->FvLength                = FVB_LENGTH;
  Fv->Signature               = EFI_FVH_SIGNATURE;
  Fv->Attributes              = FVB_ATTRIBUTES;
  Fv->HeaderLength            = sizeof (EFI_FIRMWARE_VOLUME_HEADER) + sizeof (EFI_FV_BLOCK_MAP_ENTRY);
  Fv->Revision                = EFI_FVH_REVISION;
  Fv->BlockMap[0].NumBlocks   = FVB_NUM_BLOCKS;
  Fv->BlockMap[0].Length      = FVB_BLOCK_SIZE;
  Fv->BlockMap[1].NumBlocks   = 0;
  Fv->BlockMap[1].Length      = 0;
  Fv->Checksum                = CalculateCheckSum16 ((UINT16 *)Fv, Fv->HeaderLength);

  Vs = (VARIABLE_STORE_HEADER *)(Hdr + Fv->HeaderLength);
  CopyGuid (&Vs->Signature, &gEfiAuthenticatedVariableGuid);
  Vs->Size   = PcdGet32 (PcdFlashNvStorageVariableSize) - Fv->HeaderLength;
  Vs->Format = VARIABLE_STORE_FORMATTED;
  Vs->State  = VARIABLE_STORE_HEALTHY;

  return FvbProgram (0, Hdr, sizeof (Hdr));
}

STATIC
VOID
EFIAPI
FvbOnExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  mAtRuntime = TRUE;                     // from here on: no card access, no prints
}

STATIC
VOID
EFIAPI
FvbOnVirtualAddressChange (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EfiConvertPointer (0x0, (VOID **)&mShadow);
}

EFI_STATUS
EFIAPI
SunxiSdFvbDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_HANDLE  Handle;
  UINT32      Sector;
  UINT32      Count;
  EFI_STATUS  Status;

  mShadowPhys = FixedPcdGet64 (PcdFlashNvStorageVariableBase64);
  mShadow     = (UINT8 *)(UINTN)mShadowPhys;
  ASSERT (FixedPcdGet64 (PcdFlashNvStorageFtwWorkingBase64) == mShadowPhys + PcdGet32 (PcdFlashNvStorageVariableSize));
  ASSERT (FixedPcdGet64 (PcdFlashNvStorageFtwSpareBase64) ==
          FixedPcdGet64 (PcdFlashNvStorageFtwWorkingBase64) + PcdGet32 (PcdFlashNvStorageFtwWorkingSize));
  ASSERT (PcdGet32 (PcdFlashNvStorageVariableSize) + PcdGet32 (PcdFlashNvStorageFtwWorkingSize) +
          PcdGet32 (PcdFlashNvStorageFtwSpareSize) == FVB_LENGTH);

  mScratch = AllocatePool (FVB_BLOCK_SIZE);
  Status   = gBS->LocateProtocol (&gSunxiSdNvProtocolGuid, NULL, (VOID **)&mNv);
  mCardOk  = (BOOLEAN)(!EFI_ERROR (Status) && mNv->Usable && mScratch != NULL);

  // Load the whole window into the RAM copy.
  for (Sector = 0; mCardOk && Sector < SUNXI_SD_NV_SECTORS; Sector += Count) {
    Count = MIN (SUNXI_SD_NV_SECTORS - Sector, 512U);
    if (EFI_ERROR (mNv->Read (mNv, Sector, Count, mShadow + (UINTN)Sector * SD_SECTOR))) {
      DEBUG ((DEBUG_ERROR, "SDFVB: cannot read the settings window\n"));
      mCardOk = FALSE;
    }
  }
  if (!mCardOk) {
    SetMem (mShadow, FVB_LENGTH, 0xFF);
  }

  if (FvbHeaderValid ()) {
    DEBUG ((DEBUG_ERROR, "SDFVB: header valid, no format\n"));
  } else {
    // The window is ours alone, so an invalid header means a new card or our
    // own interrupted format: format it.
    DEBUG ((DEBUG_ERROR, "SDFVB: no store yet -> formatting\n"));
    Status = FvbFormat ();
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "SDFVB: format failed (%r)\n", Status));
      mCardOk = FALSE;
      SetMem (mShadow, FVB_LENGTH, 0xFF);
      FvbFormat ();                      // RAM-only
    }
  }

  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, FvbOnExitBootServices,
                               NULL, &gEfiEventExitBootServicesGuid, &mExitBsEvent);
  ASSERT_EFI_ERROR (Status);
  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, FvbOnVirtualAddressChange,
                               NULL, &gEfiEventVirtualAddressChangeGuid, &mVirtEvent);
  ASSERT_EFI_ERROR (Status);

  mFvbDevicePath.MemMap.StartingAddress = mShadowPhys;
  mFvbDevicePath.MemMap.EndingAddress   = mShadowPhys + FVB_LENGTH - 1;
  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gEfiFirmwareVolumeBlock2ProtocolGuid, &mFvb,
                  &gEfiDevicePathProtocolGuid,           &mFvbDevicePath,
                  &gEdkiiNvVarStoreFormattedGuid,        NULL,
                  NULL
                  );
  DEBUG ((DEBUG_ERROR, "SDFVB: FVB installed (%r), settings %a\n", Status,
          mCardOk ? "SAVED ON THE SD CARD" : "IN RAM ONLY (not saved)"));
  return Status;
}
