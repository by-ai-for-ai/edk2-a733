/** @file
  InstallOs targets: the whole disks an image may be written to, and the writer behind IMAGE_SINK.

  Which disks are offered: whole-disk Block I/O (not a partition) with media present, on USB, SD (the Allwinner
  SD driver or a standard SD/eMMC node) or NVMe, writable, 512-byte sectors, large enough for the image, and not
  the disk this app was loaded from. Others are listed with the reason they cannot be used.

  How a disk is written (the order is the point):
    1. The Block I/O is opened EXCLUSIVE, which stops Disk I/O, the partition driver and FAT on it.
    2. The old partition table goes first: sector 0 is rewritten with bytes 440..511 zeroed, the GPT header area
       (sectors 1..33) and the last MiB of the disk are zeroed. From here an interrupted install leaves a disk that
       reads as blank, never a half-written one that tries to boot.
    3. Every image block is written; the image's own sector 0 is held back (written with its table zeroed).
    4. Flush, then the image pipeline reads every block back and checks it against the signed manifest.
    5. Only then is the real sector 0 (partition table) written, flushed and read back. If the caller set
       NewDiskSig, that sector carries it in place of the image's disk ID, so this install does not share its
       disk ID (and with it root=PARTUUID) with any other copy of the image. It is patched only here, after the
       read-back check of the image, which compares against the image's own sector 0.
  A disk that holds board firmware in the gap before its first partition (an Allwinner boot0, "eGON.BT0", at
  sector 16 or 256) keeps that gap untouched: the image's gap must be all zeros, nothing is written there, and the
  gap's SHA-256 before and after the install must match.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "InstallOs.h"
#include <Library/BaseCryptLib.h>
#include <Library/DevicePathLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/UsbIo.h>
#include <Guid/FileInfo.h>

#define CHUNK_BYTES       SIZE_1MB
#define TAIL_BYTES        SIZE_1MB
#define GPT_AREA_SECTORS  33
#define MBR_TABLE_OFFSET  440
#define BOOT0_SECTOR_A    16     // Allwinner boot0 at 8 KB (seen on the Orange Pi Zero 3W card)
#define BOOT0_SECTOR_B    256    // ... or at 128 KB (Cubie A7A card, Orange Pi 4 Pro)

//
// SunxiMmcDxe's vendor device path (Platform/OrangePi/OrangePi4ProPkg/Drivers/SunxiMmcDxe).
//
STATIC CONST EFI_GUID  mSunxiMmcDpGuid = {
  0x7b9c3e1a, 0x2d4f, 0x4a6b, { 0x9c, 0x8e, 0x1f, 0x0a, 0x3b, 0x5c, 0x7d, 0x9e }
};

CONST CHAR16 *
TargetKindName (
  IN TARGET_KIND  Kind
  )
{
  switch (Kind) {
    case TargetUsb:  return L"USB drive";
    case TargetSd:   return L"SD card";
    case TargetNvme: return L"NVMe drive";
    default:         return L"disk";
  }
}

STATIC
BOOLEAN
Classify (
  IN  EFI_DEVICE_PATH_PROTOCOL  *Dp,
  OUT TARGET_KIND               *Kind
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *Node;

  for (Node = Dp; !IsDevicePathEnd (Node); Node = NextDevicePathNode (Node)) {
    if (DevicePathType (Node) == MESSAGING_DEVICE_PATH) {
      switch (DevicePathSubType (Node)) {
        case MSG_USB_DP:
        case MSG_USB_CLASS_DP:
        case MSG_USB_WWID_DP:
          *Kind = TargetUsb;
          return TRUE;
        case MSG_NVME_NAMESPACE_DP:
          *Kind = TargetNvme;
          return TRUE;
        case MSG_SD_DP:
        case MSG_EMMC_DP:
          *Kind = TargetSd;
          return TRUE;
        default:
          break;
      }
    }

    if ((DevicePathType (Node) == HARDWARE_DEVICE_PATH) && (DevicePathSubType (Node) == HW_VENDOR_DP) &&
        (DevicePathNodeLength (Node) >= sizeof (VENDOR_DEVICE_PATH)) &&
        CompareGuid (&((VENDOR_DEVICE_PATH *)Node)->Guid, &mSunxiMmcDpGuid))
    {
      *Kind = TargetSd;
      return TRUE;
    }
  }

  return FALSE;
}

/**
  TRUE if Short (a whole-disk path) is a prefix of Long (e.g. a partition on that disk).
**/
STATIC
BOOLEAN
IsPrefix (
  IN EFI_DEVICE_PATH_PROTOCOL  *Short,
  IN EFI_DEVICE_PATH_PROTOCOL  *Long
  )
{
  UINTN  S;
  UINTN  L;

  if ((Short == NULL) || (Long == NULL)) {
    return FALSE;
  }

  S = GetDevicePathSize (Short) - END_DEVICE_PATH_LENGTH;
  L = GetDevicePathSize (Long) - END_DEVICE_PATH_LENGTH;
  return (BOOLEAN)((S <= L) && (CompareMem (Short, Long, S) == 0));
}

/**
  Connect every driver to every controller (as the boot manager does), so USB drives plugged in after boot and
  disks the boot manager did not connect show up.
**/
STATIC
VOID
ConnectAll (
  VOID
  )
{
  EFI_HANDLE  *Handles;
  UINTN       Count;
  UINTN       I;

  if (EFI_ERROR (gBS->LocateHandleBuffer (AllHandles, NULL, NULL, &Count, &Handles))) {
    return;
  }

  for (I = 0; I < Count; I++) {
    gBS->ConnectController (Handles[I], NULL, NULL, TRUE);
  }

  FreePool (Handles);
}

STATIC
VOID
TrimCopy (
  OUT CHAR16        *Dst,
  IN  UINTN         DstCount,
  IN  CONST CHAR16  *Src
  )
{
  UINTN  N;

  while ((*Src == L' ') || (*Src == L'\t')) {
    Src++;
  }

  StrnCpyS (Dst, DstCount, Src, DstCount - 1);
  N = StrLen (Dst);
  while ((N > 0) && ((Dst[N - 1] == L' ') || (Dst[N - 1] == L'\t'))) {
    Dst[--N] = L'\0';
  }
}

STATIC
VOID
UsbName (
  IN  EFI_HANDLE  Handle,
  OUT CHAR16      *Name,
  IN  UINTN       NameCount
  )
{
  EFI_USB_IO_PROTOCOL        *UsbIo;
  EFI_USB_DEVICE_DESCRIPTOR  Dev;
  CHAR16                     *Mfr;
  CHAR16                     *Prod;
  CHAR16                     A[32];
  CHAR16                     B[40];

  Name[0] = L'\0';
  if (EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiUsbIoProtocolGuid, (VOID **)&UsbIo)) ||
      EFI_ERROR (UsbIo->UsbGetDeviceDescriptor (UsbIo, &Dev)))
  {
    return;
  }

  Mfr  = NULL;
  Prod = NULL;
  A[0] = L'\0';
  B[0] = L'\0';
  if ((Dev.StrManufacturer != 0) && !EFI_ERROR (UsbIo->UsbGetStringDescriptor (UsbIo, 0x0409, Dev.StrManufacturer, &Mfr))) {
    TrimCopy (A, ARRAY_SIZE (A), Mfr);
    FreePool (Mfr);
  }

  if ((Dev.StrProduct != 0) && !EFI_ERROR (UsbIo->UsbGetStringDescriptor (UsbIo, 0x0409, Dev.StrProduct, &Prod))) {
    TrimCopy (B, ARRAY_SIZE (B), Prod);
    FreePool (Prod);
  }

  if ((A[0] != L'\0') && (B[0] != L'\0') && (StrStr (B, A) == NULL)) {
    UnicodeSPrint (Name, NameCount * sizeof (CHAR16), L"%s %s", A, B);
  } else if (B[0] != L'\0') {
    StrCpyS (Name, NameCount, B);
  } else if (A[0] != L'\0') {
    StrCpyS (Name, NameCount, A);
  } else {
    UnicodeSPrint (Name, NameCount * sizeof (CHAR16), L"USB %04x:%04x", Dev.IdVendor, Dev.IdProduct);
  }
}

/**
  Read Count sectors at Lba into a page-aligned scratch buffer (caller frees). NULL on failure.
**/
STATIC
UINT8 *
ReadSectors (
  IN EFI_BLOCK_IO_PROTOCOL  *BlockIo,
  IN EFI_LBA                Lba,
  IN UINTN                  Bytes
  )
{
  UINT8  *Buf;

  Buf = AllocatePages (EFI_SIZE_TO_PAGES (Bytes));
  if (Buf == NULL) {
    return NULL;
  }

  if (EFI_ERROR (BlockIo->ReadBlocks (BlockIo, BlockIo->Media->MediaId, Lba, Bytes, Buf))) {
    FreePages (Buf, EFI_SIZE_TO_PAGES (Bytes));
    return NULL;
  }

  return Buf;
}

UINTN
TargetScan (
  IN  EFI_HANDLE      ImageHandle,
  IN  UINT64          MinBytes,
  IN  BOOLEAN         AllowFirmwareCard,
  OUT INSTALL_TARGET  *List,
  IN  UINTN           Max
  )
{
  EFI_HANDLE                 *Handles;
  UINTN                      Count;
  UINTN                      I;
  UINTN                      N;
  EFI_BLOCK_IO_PROTOCOL      *BlockIo;
  EFI_DEVICE_PATH_PROTOCOL   *Dp;
  EFI_DEVICE_PATH_PROTOCOL   *SelfDp;
  EFI_LOADED_IMAGE_PROTOCOL  *Loaded;
  INSTALL_TARGET             *T;
  TARGET_KIND                Kind;
  UINT8                      *Sec;

  ConnectAll ();

  SelfDp = NULL;
  if (!EFI_ERROR (gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Loaded)) &&
      (Loaded->DeviceHandle != NULL))
  {
    SelfDp = DevicePathFromHandle (Loaded->DeviceHandle);
  }

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles))) {
    return 0;
  }

  N = 0;
  for (I = 0; (I < Count) && (N < Max); I++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo)) ||
        BlockIo->Media->LogicalPartition || !BlockIo->Media->MediaPresent)
    {
      continue;
    }

    Dp = DevicePathFromHandle (Handles[I]);
    if ((Dp == NULL) || !Classify (Dp, &Kind)) {
      continue;                                   // RAM disks, firmware volumes, unknown buses
    }

    T = &List[N++];
    ZeroMem (T, sizeof (*T));
    T->Handle    = Handles[I];
    T->Kind      = Kind;
    T->BlockSize = BlockIo->Media->BlockSize;
    T->Bytes     = MultU64x32 (BlockIo->Media->LastBlock + 1, BlockIo->Media->BlockSize);
    T->PathText  = ConvertDevicePathToText (Dp, FALSE, FALSE);
    if (Kind == TargetUsb) {
      UsbName (Handles[I], T->Name, ARRAY_SIZE (T->Name));
    }

    if (T->Name[0] == L'\0') {
      StrCpyS (T->Name, ARRAY_SIZE (T->Name), TargetKindName (Kind));
    }

    if ((T->BlockSize == 512) && (BlockIo->Media->IoAlign <= EFI_PAGE_SIZE)) {
      Sec = ReadSectors (BlockIo, 0, 512);
      if (Sec != NULL) {
        if ((Sec[510] == 0x55) && (Sec[511] == 0xAA)) {
          UINTN  E;

          T->HasPartTable = TRUE;
          T->DiskSig      = ReadUnaligned32 ((UINT32 *)(Sec + MBR_TABLE_OFFSET));
          for (E = 0; E < 4; E++) {
            if (Sec[446 + E * 16 + 4] != 0) {     // partition type byte: 0 = unused entry
              T->HasPartitions = TRUE;
            }
          }
        }

        FreePages (Sec, 1);
      }

      if (T->Bytes > (BOOT0_SECTOR_B + 1) * 512) {
        Sec = ReadSectors (BlockIo, BOOT0_SECTOR_A, 512);
        if (Sec != NULL) {
          T->HasFirmware = (BOOLEAN)(CompareMem (Sec + 4, "eGON.BT0", 8) == 0);
          FreePages (Sec, 1);
        }

        Sec = ReadSectors (BlockIo, BOOT0_SECTOR_B, 512);
        if (Sec != NULL) {
          T->HasFirmware = (BOOLEAN)(T->HasFirmware || (CompareMem (Sec + 4, "eGON.BT0", 8) == 0));
          FreePages (Sec, 1);
        }
      }
    }

    T->Usable = FALSE;
    if (IsPrefix (Dp, SelfDp)) {
      T->Why = L"the installer is running from it";
    } else if (T->HasFirmware && !AllowFirmwareCard) {
      //
      // An Allwinner boot0 in the gap = the card a board starts its firmware from (the Orange Pi Zero 3W / Zero 4
      // have no SPI flash). Installing onto it overwrites the medium this firmware runs from; an interrupted install
      // would leave the board unable to start until the card is rebuilt on a PC. Off unless asked for explicitly.
      //
      T->Why = L"holds the firmware this board starts from (InstallOs --override to allow)";
    } else if (BlockIo->Media->ReadOnly) {
      T->Why = (Kind == TargetSd) ? L"this firmware cannot write SD cards yet" : L"read-only";
    } else if (T->BlockSize != 512) {
      T->Why = L"sector size not supported";
    } else if (BlockIo->Media->IoAlign > EFI_PAGE_SIZE) {
      T->Why = L"transfer alignment not supported";
    } else if (T->Bytes < MinBytes) {
      T->Why = L"too small for this image";
    } else {
      T->Usable = TRUE;
      T->Why    = NULL;
    }
  }

  FreePool (Handles);
  return N;
}

VOID
TargetFreeList (
  IN INSTALL_TARGET  *List,
  IN UINTN           Count
  )
{
  UINTN  I;

  for (I = 0; I < Count; I++) {
    if (List[I].PathText != NULL) {
      FreePool (List[I].PathText);
      List[I].PathText = NULL;
    }
  }
}

//
// Block writes and reads in 1 MiB pieces, through the aligned bounce buffer when the caller's buffer does not meet
// the device's alignment.
//
STATIC
EFI_STATUS
BlkIo (
  IN     TARGET_WRITER  *W,
  IN     BOOLEAN        Write,
  IN     EFI_LBA        Lba,
  IN OUT UINT8          *Buf,
  IN     UINT64         Bytes
  )
{
  EFI_BLOCK_IO_PROTOCOL  *BlockIo;
  EFI_STATUS             Status;
  UINTN                  Chunk;
  UINT32                 Align;
  BOOLEAN                Bounce;

  BlockIo = (EFI_BLOCK_IO_PROTOCOL *)W->BlockIo;
  Align   = BlockIo->Media->IoAlign;
  while (Bytes > 0) {
    Chunk  = (UINTN)MIN (Bytes, (UINT64)CHUNK_BYTES);
    Bounce = (BOOLEAN)((Align > 1) && (((UINTN)Buf & (Align - 1)) != 0));
    if (Write) {
      if (Bounce) {
        CopyMem (W->Bounce, Buf, Chunk);
      }

      Status = BlockIo->WriteBlocks (BlockIo, W->MediaId, Lba, Chunk, Bounce ? W->Bounce : Buf);
    } else {
      Status = BlockIo->ReadBlocks (BlockIo, W->MediaId, Lba, Chunk, Bounce ? W->Bounce : Buf);
      if (!EFI_ERROR (Status) && Bounce) {
        CopyMem (Buf, W->Bounce, Chunk);
      }
    }

    if (EFI_ERROR (Status)) {
      INSTALLOS_CTX  Ctx;

      CtxBegin (&Ctx);
      CtxU64 (&Ctx, "lba", Lba);
      CtxU64 (&Ctx, "bytes", Chunk);
      LogEvent (
        Write ? "WRITE_BLOCK" : "READBACK",
        (Status == EFI_NO_MEDIA) || (Status == EFI_MEDIA_CHANGED) ? "NO_MEDIA" : (Write ? "MEDIA_WRITE" : "MEDIA_READ"),
        Status,
        &Ctx
        );
      return Status;
    }

    Buf   += Chunk;
    Lba   += Chunk / W->BlockSize;
    Bytes -= Chunk;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
ZeroSectors (
  IN TARGET_WRITER  *W,
  IN EFI_LBA        Lba,
  IN UINT64         Bytes
  )
{
  EFI_STATUS  Status;
  UINTN       Chunk;

  ZeroMem (W->Bounce, CHUNK_BYTES);
  while (Bytes > 0) {
    Chunk  = (UINTN)MIN (Bytes, (UINT64)CHUNK_BYTES);
    Status = BlkIo (W, TRUE, Lba, W->Bounce, Chunk);
    ZeroMem (W->Bounce, CHUNK_BYTES);           // BlkIo used it as its own buffer; keep it zero
    if (EFI_ERROR (Status)) {
      return Status;
    }

    Lba   += Chunk / W->BlockSize;
    Bytes -= Chunk;
  }

  return EFI_SUCCESS;
}

/**
  SHA-256 of sectors 1 .. GapEnd-1 (the preserved firmware area).
**/
STATIC
BOOLEAN
HashGap (
  IN  TARGET_WRITER  *W,
  OUT UINT8          *Digest
  )
{
  VOID     *Sha;
  EFI_LBA  Lba;
  UINT64   Left;
  UINTN    Chunk;
  BOOLEAN  Ok;
  UINT8    *Buf;

  Sha = AllocatePool (Sha256GetContextSize ());
  Buf = AllocatePages (EFI_SIZE_TO_PAGES (CHUNK_BYTES));
  Ok  = (BOOLEAN)((Sha != NULL) && (Buf != NULL) && Sha256Init (Sha));
  Lba = 1;
  Left = MultU64x32 (W->GapEnd - 1, W->BlockSize);
  while (Ok && (Left > 0)) {
    Chunk = (UINTN)MIN (Left, (UINT64)CHUNK_BYTES);
    Ok    = (BOOLEAN)(!EFI_ERROR (BlkIo (W, FALSE, Lba, Buf, Chunk)) && Sha256Update (Sha, Buf, Chunk));
    Lba  += Chunk / W->BlockSize;
    Left -= Chunk;
  }

  if (Ok) {
    Ok = Sha256Final (Sha, Digest);
  }

  if (Sha != NULL) {
    FreePool (Sha);
  }

  if (Buf != NULL) {
    FreePages (Buf, EFI_SIZE_TO_PAGES (CHUNK_BYTES));
  }

  return Ok;
}

EFI_STATUS
TargetBegin (
  IN  INSTALL_TARGET  *T,
  IN  EFI_HANDLE      ImageHandle,
  IN  UINT64          RawSize,
  IN  UINT64          FirstDataLba,
  OUT TARGET_WRITER   *W
  )
{
  EFI_STATUS             Status;
  EFI_BLOCK_IO_PROTOCOL  *BlockIo;
  UINT8                  *Sec;
  UINT64                 TailStart;
  INSTALLOS_CTX          Ctx;

  ZeroMem (W, sizeof (*W));
  W->T           = T;
  W->ImageHandle = ImageHandle;
  W->RawSize     = RawSize;

  CtxBegin (&Ctx);
  CtxStr (&Ctx, "kind", (T->Kind == TargetUsb) ? "usb" : (T->Kind == TargetSd) ? "sd" : "nvme");
  CtxU64 (&Ctx, "bytes", T->Bytes);
  CtxU64 (&Ctx, "raw_size", RawSize);
  CtxU64 (&Ctx, "had_firmware", T->HasFirmware ? 1 : 0);

  //
  // Exclusive: Disk I/O (and so the partition and FAT drivers above it) let go of the disk while we write.
  //
  Status = gBS->OpenProtocol (
                  T->Handle,
                  &gEfiBlockIoProtocolGuid,
                  (VOID **)&BlockIo,
                  ImageHandle,
                  NULL,
                  EFI_OPEN_PROTOCOL_EXCLUSIVE
                  );
  if (EFI_ERROR (Status)) {
    LogEvent ("TARGET_PROBE", "IN_USE", Status, &Ctx);
    return Status;
  }

  W->Opened    = TRUE;
  W->BlockIo   = BlockIo;
  W->MediaId   = BlockIo->Media->MediaId;
  W->BlockSize = BlockIo->Media->BlockSize;
  if ((W->BlockSize != 512) || BlockIo->Media->ReadOnly || !BlockIo->Media->MediaPresent ||
      (MultU64x32 (BlockIo->Media->LastBlock + 1, W->BlockSize) < RawSize))
  {
    LogEvent ("TARGET_PROBE", "TARGET_UNSUITABLE", EFI_UNSUPPORTED, &Ctx);
    TargetEnd (W);
    return EFI_UNSUPPORTED;
  }

  W->Sector0     = AllocatePages (1);
  W->Sector0Held = AllocatePages (1);
  W->Bounce      = AllocatePages (EFI_SIZE_TO_PAGES (CHUNK_BYTES));
  if ((W->Sector0 == NULL) || (W->Sector0Held == NULL) || (W->Bounce == NULL)) {
    LogEvent ("TARGET_PROBE", "NO_MEMORY", EFI_OUT_OF_RESOURCES, &Ctx);
    TargetEnd (W);
    return EFI_OUT_OF_RESOURCES;
  }

  //
  // Board firmware in the gap stays where it is (checked again by hash after the install).
  //
  if (T->HasFirmware) {
    if ((FirstDataLba <= BOOT0_SECTOR_B) || (FirstDataLba > DivU64x32 (RawSize, W->BlockSize))) {
      CtxU64 (&Ctx, "first_data_lba", FirstDataLba);
      LogEvent ("TARGET_PROBE", "FIRMWARE_AREA", EFI_UNSUPPORTED, &Ctx);
      TargetEnd (W);
      return EFI_UNSUPPORTED;
    }

    W->GapEnd = FirstDataLba;
    if (!HashGap (W, W->FwShaBefore)) {
      LogEvent ("TARGET_PROBE", "MEDIA_READ", EFI_DEVICE_ERROR, &Ctx);
      TargetEnd (W);
      return EFI_DEVICE_ERROR;
    }

    CtxU64 (&Ctx, "preserve_sectors", W->GapEnd - 1);
  }

  //
  // Invalidate the old partition table first (sector 0 bytes 440..511), then the GPT area and the disk's tail.
  //
  Sec = ReadSectors (BlockIo, 0, W->BlockSize);
  if (Sec == NULL) {
    LogEvent ("TARGET_PROBE", "MEDIA_READ", EFI_DEVICE_ERROR, &Ctx);
    TargetEnd (W);
    return EFI_DEVICE_ERROR;
  }

  ZeroMem (Sec + MBR_TABLE_OFFSET, W->BlockSize - MBR_TABLE_OFFSET);
  Status = BlkIo (W, TRUE, 0, Sec, W->BlockSize);
  FreePages (Sec, 1);
  if (!EFI_ERROR (Status) && (W->GapEnd == 0)) {
    Status = ZeroSectors (W, 1, MultU64x32 (GPT_AREA_SECTORS, W->BlockSize));
  }

  if (!EFI_ERROR (Status)) {
    TailStart = MAX (RawSize, T->Bytes - MIN (T->Bytes, (UINT64)TAIL_BYTES));
    if (T->Bytes > TailStart) {
      Status = ZeroSectors (W, DivU64x32 (TailStart, W->BlockSize), T->Bytes - TailStart);
    }
  }

  if (EFI_ERROR (Status)) {
    TargetEnd (W);
    return Status;                              // BlkIo logged it
  }

  LogEvent ("TARGET_PROBE", NULL, EFI_SUCCESS, &Ctx);
  return EFI_SUCCESS;
}

EFI_STATUS
TargetWrite (
  IN VOID        *Context,
  IN UINT64      Offset,
  IN CONST VOID  *Data,
  IN UINTN       Size
  )
{
  TARGET_WRITER  *W;
  EFI_LBA        Lba;
  EFI_LBA        End;
  EFI_LBA        From;
  UINT8          *P;
  UINTN          I;
  UINT64         T;
  EFI_STATUS     Status;
  INSTALLOS_CTX  Ctx;

  W = (TARGET_WRITER *)Context;
  P = (UINT8 *)Data;
  if (((Offset % W->BlockSize) != 0) || ((Size % W->BlockSize) != 0) || (Offset + Size > W->T->Bytes)) {
    CtxBegin (&Ctx);
    CtxU64 (&Ctx, "offset", Offset);
    CtxU64 (&Ctx, "size", Size);
    LogEvent ("WRITE_BLOCK", "ALIGNMENT", EFI_INVALID_PARAMETER, &Ctx);
    return EFI_INVALID_PARAMETER;
  }

  T    = ElapsedMs ();
  Lba  = DivU64x32 (Offset, W->BlockSize);
  End  = Lba + Size / W->BlockSize;
  From = Lba;

  //
  // Sector 0: keep the image's, write it with its partition table zeroed (the real one is written last).
  //
  if (Lba == 0) {
    CopyMem (W->Sector0, P, W->BlockSize);
    CopyMem (W->Sector0Held, P, W->BlockSize);
    ZeroMem (W->Sector0Held + MBR_TABLE_OFFSET, W->BlockSize - MBR_TABLE_OFFSET);
    W->HaveSector0 = TRUE;
    Status         = BlkIo (W, TRUE, 0, W->Sector0Held, W->BlockSize);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    From = 1;
  }

  //
  // The preserved firmware gap [1, GapEnd): the image must have nothing there; skip it.
  //
  if ((W->GapEnd != 0) && (From < W->GapEnd)) {
    EFI_LBA  GapStop;

    GapStop = MIN (End, W->GapEnd);
    for (I = (UINTN)MultU64x32 (From - Lba, W->BlockSize); I < (UINTN)MultU64x32 (GapStop - Lba, W->BlockSize); I++) {
      if (P[I] != 0) {
        CtxBegin (&Ctx);
        CtxU64 (&Ctx, "lba", Lba + I / W->BlockSize);
        LogEvent ("WRITE_BLOCK", "FIRMWARE_AREA", EFI_UNSUPPORTED, &Ctx);
        return EFI_UNSUPPORTED;
      }
    }

    From = GapStop;
  }

  if (From < End) {
    Status = BlkIo (W, TRUE, From, P + MultU64x32 (From - Lba, W->BlockSize), MultU64x32 (End - From, W->BlockSize));
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  W->WriteBytes += Size;
  W->WriteMs    += ElapsedMs () - T;
  return EFI_SUCCESS;
}

EFI_STATUS
TargetFlush (
  IN VOID  *Context
  )
{
  TARGET_WRITER          *W;
  EFI_BLOCK_IO_PROTOCOL  *BlockIo;

  W       = (TARGET_WRITER *)Context;
  BlockIo = (EFI_BLOCK_IO_PROTOCOL *)W->BlockIo;
  W->Flushed = TRUE;
  return BlockIo->FlushBlocks (BlockIo);
}

EFI_STATUS
TargetRead (
  IN  VOID    *Context,
  IN  UINT64  Offset,
  OUT VOID    *Data,
  IN  UINTN   Size
  )
{
  TARGET_WRITER  *W;
  EFI_LBA        Lba;
  EFI_LBA        End;
  UINT8          *P;
  UINT64         T;
  EFI_STATUS     Status;

  W = (TARGET_WRITER *)Context;
  P = (UINT8 *)Data;
  if (((Offset % W->BlockSize) != 0) || ((Size % W->BlockSize) != 0)) {
    return EFI_INVALID_PARAMETER;
  }

  T      = ElapsedMs ();
  Lba    = DivU64x32 (Offset, W->BlockSize);
  End    = Lba + Size / W->BlockSize;
  Status = BlkIo (W, FALSE, Lba, P, Size);
  W->ReadMs += ElapsedMs () - T;
  if (EFI_ERROR (Status)) {
    return Status;
  }

  W->ReadBytes += Size;

  //
  // What the disk holds now differs from the image in two known places; check the first exactly, then make the
  // buffer the image's bytes so the per-block digest checks everything else that was written.
  //
  if (Lba == 0) {
    if (!W->HaveSector0 || (CompareMem (P, W->Sector0Held, W->BlockSize) != 0)) {
      INSTALLOS_CTX  Ctx;

      CtxBegin (&Ctx);
      CtxU64 (&Ctx, "lba", 0);
      CtxStr (&Ctx, "what", "held sector 0");
      LogEvent ("READBACK", "HASH_MISMATCH", EFI_VOLUME_CORRUPTED, &Ctx);
      return EFI_VOLUME_CORRUPTED;
    }

    CopyMem (P, W->Sector0, W->BlockSize);
  }

  if ((W->GapEnd != 0) && (Lba < W->GapEnd)) {
    EFI_LBA  From;
    EFI_LBA  Stop;

    From = MAX (Lba, (EFI_LBA)1);
    Stop = MIN (End, W->GapEnd);
    if (From < Stop) {
      ZeroMem (P + MultU64x32 (From - Lba, W->BlockSize), (UINTN)MultU64x32 (Stop - From, W->BlockSize));
    }
  }

  return EFI_SUCCESS;
}

EFI_STATUS
TargetCommit (
  IN TARGET_WRITER  *W
  )
{
  EFI_STATUS             Status;
  EFI_BLOCK_IO_PROTOCOL  *BlockIo;
  UINT8                  *Back;
  UINT8                  FwShaAfter[32];
  INSTALLOS_CTX          Ctx;

  BlockIo = (EFI_BLOCK_IO_PROTOCOL *)W->BlockIo;
  CtxBegin (&Ctx);
  if (!W->HaveSector0) {
    LogEvent ("MBR_COMMIT", "NO_SECTOR0", EFI_NOT_READY, &Ctx);
    return EFI_NOT_READY;
  }

  if (W->GapEnd != 0) {
    if (!HashGap (W, FwShaAfter) || (CompareMem (FwShaAfter, W->FwShaBefore, sizeof (FwShaAfter)) != 0)) {
      CtxStr (&Ctx, "what", "firmware area changed");
      LogEvent ("MBR_COMMIT", "FIRMWARE_AREA", EFI_VOLUME_CORRUPTED, &Ctx);
      return EFI_VOLUME_CORRUPTED;
    }

    CtxStr (&Ctx, "firmware_area", "unchanged");
  }

  CtxU64 (&Ctx, "disk_sig_image", ReadUnaligned32 ((UINT32 *)(W->Sector0 + MBR_TABLE_OFFSET)));
  if (W->NewDiskSig != 0) {
    WriteUnaligned32 ((UINT32 *)(W->Sector0 + MBR_TABLE_OFFSET), W->NewDiskSig);
  }

  Status = BlkIo (W, TRUE, 0, W->Sector0, W->BlockSize);
  if (!EFI_ERROR (Status)) {
    Status = BlockIo->FlushBlocks (BlockIo);
  }

  if (EFI_ERROR (Status)) {
    LogEvent ("MBR_COMMIT", "MEDIA_WRITE", Status, &Ctx);
    return Status;
  }

  Back = AllocatePages (1);
  if ((Back == NULL) || EFI_ERROR (BlkIo (W, FALSE, 0, Back, W->BlockSize)) ||
      (CompareMem (Back, W->Sector0, W->BlockSize) != 0))
  {
    if (Back != NULL) {
      FreePages (Back, 1);
    }

    LogEvent ("MBR_COMMIT", "HASH_MISMATCH", EFI_VOLUME_CORRUPTED, &Ctx);
    return EFI_VOLUME_CORRUPTED;
  }

  FreePages (Back, 1);
  CtxU64 (&Ctx, "disk_sig", ReadUnaligned32 ((UINT32 *)(W->Sector0 + MBR_TABLE_OFFSET)));
  CtxU64 (&Ctx, "write_ms", W->WriteMs);
  CtxU64 (&Ctx, "read_ms", W->ReadMs);
  LogEvent ("MBR_COMMIT", NULL, EFI_SUCCESS, &Ctx);
  return EFI_SUCCESS;
}

VOID
TargetEnd (
  IN TARGET_WRITER  *W
  )
{
  if (W->Opened) {
    gBS->CloseProtocol (W->T->Handle, &gEfiBlockIoProtocolGuid, W->ImageHandle, NULL);
    W->Opened = FALSE;
    //
    // Let the partition and file system drivers find the new layout.
    //
    gBS->ConnectController (W->T->Handle, NULL, NULL, TRUE);
  }

  if (W->Sector0 != NULL) {
    FreePages (W->Sector0, 1);
    W->Sector0 = NULL;
  }

  if (W->Sector0Held != NULL) {
    FreePages (W->Sector0Held, 1);
    W->Sector0Held = NULL;
  }

  if (W->Bounce != NULL) {
    FreePages (W->Bounce, EFI_SIZE_TO_PAGES (CHUNK_BYTES));
    W->Bounce = NULL;
  }
}

EFI_STATUS
TargetSaveLog (
  IN INSTALL_TARGET  *T
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            I;
  EFI_DEVICE_PATH_PROTOCOL         *DiskDp;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *Dir;
  EFI_FILE_PROTOCOL                *File;
  CHAR16                           Path[64];
  CONST CHAR8                      *Ring;
  UINTN                            Size;

  DiskDp = DevicePathFromHandle (T->Handle);
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = EFI_NOT_FOUND;
  for (I = 0; I < Count; I++) {
    if (!IsPrefix (DiskDp, DevicePathFromHandle (Handles[I])) ||
        EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
        EFI_ERROR (Fs->OpenVolume (Fs, &Root)))
    {
      continue;
    }

    Dir    = NULL;
    File   = NULL;
    Status = Root->Open (Root, &Dir, L"\\EFI\\byai", EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, EFI_FILE_DIRECTORY);
    if (!EFI_ERROR (Status)) {
      UnicodeSPrint (Path, sizeof (Path), L"install-%a.jsonl", LogSid ());
      Status = Dir->Open (Dir, &File, Path, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
      if (!EFI_ERROR (Status)) {
        Ring   = LogRing (&Size);
        Status = File->Write (File, &Size, (VOID *)Ring);
        File->Close (File);
      }

      Dir->Close (Dir);
    }

    Root->Close (Root);
    if (!EFI_ERROR (Status)) {
      break;
    }
  }

  FreePool (Handles);
  return Status;
}

//
// Wi-Fi chip firmware hand-over. A Zero 3W has no Ethernet, so the installed Ubuntu cannot download the AIC8800 files
// itself; its a733-wifi-firmware service installs them offline from \aic8800d80 on the ESP. The card maker puts that
// folder on the firmware card (from the user's own vendor image, SHA-256 pinned), so copy it to the new drive's ESP.
//
#define WIFI_FW_DIR        L"\\aic8800d80"
#define WIFI_FW_MAX_FILES  32
#define WIFI_FW_MAX_BYTES  SIZE_4MB

typedef struct {
  CHAR16    Name[64];
  UINT8     *Data;
  UINTN     Size;
} WIFI_FW_FILE;

STATIC
UINTN
WifiFwRead (
  IN  EFI_FILE_PROTOCOL  *Dir,
  OUT WIFI_FW_FILE       *Files
  )
{
  UINT8              Buf[SIZE_OF_EFI_FILE_INFO + 256];
  EFI_FILE_INFO      *Info;
  EFI_FILE_PROTOCOL  *File;
  UINTN              BufSize;
  UINTN              N;

  N = 0;
  Dir->SetPosition (Dir, 0);
  while (N < WIFI_FW_MAX_FILES) {
    BufSize = sizeof (Buf);
    if (EFI_ERROR (Dir->Read (Dir, &BufSize, Buf)) || (BufSize == 0)) {
      break;
    }

    Info = (EFI_FILE_INFO *)Buf;
    if (((Info->Attribute & EFI_FILE_DIRECTORY) != 0) || (Info->FileSize == 0) || (Info->FileSize > WIFI_FW_MAX_BYTES) ||
        (StrLen (Info->FileName) >= ARRAY_SIZE (Files[N].Name)))
    {
      continue;
    }

    if (EFI_ERROR (Dir->Open (Dir, &File, Info->FileName, EFI_FILE_MODE_READ, 0))) {
      continue;
    }

    Files[N].Size = (UINTN)Info->FileSize;
    Files[N].Data = AllocatePool (Files[N].Size);
    if ((Files[N].Data != NULL) && !EFI_ERROR (File->Read (File, &Files[N].Size, Files[N].Data)) &&
        (Files[N].Size == (UINTN)Info->FileSize))
    {
      StrCpyS (Files[N].Name, ARRAY_SIZE (Files[N].Name), Info->FileName);
      N++;
    } else if (Files[N].Data != NULL) {
      FreePool (Files[N].Data);
      Files[N].Data = NULL;
    }

    File->Close (File);
  }

  return N;
}

/**
  Copy \aic8800d80 (every plain file in it) from a FAT volume on another disk to the ESP of the drive just installed.
  Returns EFI_NOT_FOUND when no other disk has the folder (nothing to do), or the first write error.
**/
EFI_STATUS
TargetCopyWifiFirmware (
  IN  INSTALL_TARGET  *T,
  OUT UINTN           *FilesCopied
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            I;
  UINTN                            J;
  UINTN                            N;
  UINTN                            Bytes;
  UINTN                            Size;
  EFI_DEVICE_PATH_PROTOCOL         *DiskDp;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *Dir;
  EFI_FILE_PROTOCOL                *File;
  WIFI_FW_FILE                     *Files;
  INSTALLOS_CTX                    Ctx;

  *FilesCopied = 0;
  DiskDp       = DevicePathFromHandle (T->Handle);
  Files        = AllocateZeroPool (WIFI_FW_MAX_FILES * sizeof (WIFI_FW_FILE));
  if ((DiskDp == NULL) || (Files == NULL)) {
    if (Files != NULL) {
      FreePool (Files);
    }

    return EFI_OUT_OF_RESOURCES;
  }

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    FreePool (Files);
    return Status;
  }

  //
  // Source: the first volume outside the target drive with the folder in it.
  //
  N = 0;
  for (I = 0; (I < Count) && (N == 0); I++) {
    if (IsPrefix (DiskDp, DevicePathFromHandle (Handles[I])) ||
        EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
        EFI_ERROR (Fs->OpenVolume (Fs, &Root)))
    {
      continue;
    }

    if (!EFI_ERROR (Root->Open (Root, &Dir, WIFI_FW_DIR, EFI_FILE_MODE_READ, 0))) {
      N = WifiFwRead (Dir, Files);
      Dir->Close (Dir);
    }

    Root->Close (Root);
  }

  Status = EFI_NOT_FOUND;
  Bytes  = 0;
  if (N > 0) {
    //
    // Destination: the new drive's FAT volume (its ESP; TargetEnd reconnected the drive).
    //
    for (I = 0; I < Count; I++) {
      if (!IsPrefix (DiskDp, DevicePathFromHandle (Handles[I])) ||
          EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
          EFI_ERROR (Fs->OpenVolume (Fs, &Root)))
      {
        continue;
      }

      Status = Root->Open (Root, &Dir, WIFI_FW_DIR, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, EFI_FILE_DIRECTORY);
      if (!EFI_ERROR (Status)) {
        for (J = 0; (J < N) && !EFI_ERROR (Status); J++) {
          //
          // Replace any older copy: a smaller new file must not keep the old tail.
          //
          if (!EFI_ERROR (Dir->Open (Dir, &File, Files[J].Name, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0))) {
            File->Delete (File);
          }

          Status = Dir->Open (Dir, &File, Files[J].Name, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
          if (!EFI_ERROR (Status)) {
            Size   = Files[J].Size;
            Status = File->Write (File, &Size, Files[J].Data);
            if (!EFI_ERROR (Status) && (Size != Files[J].Size)) {
              Status = EFI_VOLUME_FULL;
            }

            if (!EFI_ERROR (Status)) {
              Status = File->Flush (File);
            }

            File->Close (File);
            if (!EFI_ERROR (Status)) {
              Bytes += Files[J].Size;
              (*FilesCopied)++;
            }
          }
        }

        Dir->Close (Dir);
      }

      Root->Close (Root);
      break;
    }
  }

  CtxBegin (&Ctx);
  CtxU64 (&Ctx, "files_found", N);
  CtxU64 (&Ctx, "files_copied", *FilesCopied);
  CtxU64 (&Ctx, "bytes", Bytes);
  if (N == 0) {
    LogEvent ("WIFI_FW_COPY", NULL, EFI_SUCCESS, &Ctx);      // no folder on any other disk: nothing to hand over
  } else {
    LogEvent ("WIFI_FW_COPY", EFI_ERROR (Status) ? "MEDIA_WRITE" : NULL, Status, &Ctx);
  }

  for (J = 0; J < N; J++) {
    FreePool (Files[J].Data);
  }

  FreePool (Files);
  FreePool (Handles);
  return Status;
}
