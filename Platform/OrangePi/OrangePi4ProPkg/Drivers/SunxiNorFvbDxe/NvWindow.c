/** @file
  Power-loss recovery of the variable window. See NvWindow.h.

  Copyright (c) 2026, carpi-os contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "NvWindow.h"
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Guid/SystemNvDataGuid.h>
#include <Guid/VariableFormat.h>

#define FV_HEADER_SIZE  (sizeof (EFI_FIRMWARE_VOLUME_HEADER) + sizeof (EFI_FV_BLOCK_MAP_ENTRY))
#define NV_HEADER_SIZE  (FV_HEADER_SIZE + sizeof (VARIABLE_STORE_HEADER))
#define NV_STATE_OFF    (FV_HEADER_SIZE + OFFSET_OF (VARIABLE_STORE_HEADER, State))
#define NV_GUID_OFF     OFFSET_OF (EFI_FIRMWARE_VOLUME_HEADER, FileSystemGuid)

//
// Store state while a format or a restore is running: every other header field is written. The change to
// VARIABLE_STORE_HEALTHY (0xFE) clears a single bit and is the last write.
//
#define NV_STATE_PENDING  0xFF

STATIC
BOOLEAN
IsBlank (
  IN CONST UINT8  *Data,
  IN UINTN        Len
  )
{
  UINTN  I;

  for (I = 0; I < Len; I++) {
    if (Data[I] != 0xFF) {
      return FALSE;
    }
  }
  return TRUE;
}

/**
  TRUE when programming can still turn Have into Want: every bit that is 1 in Want is 1 in Have.
**/
STATIC
BOOLEAN
CanProgram (
  IN CONST UINT8  *Have,
  IN CONST UINT8  *Want,
  IN UINTN        Len
  )
{
  UINTN  I;

  for (I = 0; I < Len; I++) {
    if ((Have[I] & Want[I]) != Want[I]) {
      return FALSE;
    }
  }
  return TRUE;
}

STATIC
VOID
BuildHeader (
  IN  CONST NV_WINDOW  *Window,
  OUT UINT8            *Hdr
  )
{
  EFI_FIRMWARE_VOLUME_HEADER  *Fv;
  VARIABLE_STORE_HEADER       *Vs;

  ZeroMem (Hdr, NV_HEADER_SIZE);
  Fv = (EFI_FIRMWARE_VOLUME_HEADER *)Hdr;
  CopyGuid (&Fv->FileSystemGuid, &gEfiSystemNvDataFvGuid);
  Fv->FvLength              = (UINT64)Window->Blocks * Window->BlockSize;
  Fv->Signature             = EFI_FVH_SIGNATURE;
  Fv->Attributes            = Window->Attributes;
  Fv->HeaderLength          = FV_HEADER_SIZE;
  Fv->Revision              = EFI_FVH_REVISION;
  Fv->BlockMap[0].NumBlocks = Window->Blocks;
  Fv->BlockMap[0].Length    = Window->BlockSize;
  Fv->Checksum              = CalculateCheckSum16 ((UINT16 *)Fv, Fv->HeaderLength);

  Vs = (VARIABLE_STORE_HEADER *)(Hdr + FV_HEADER_SIZE);
  CopyGuid (&Vs->Signature, &gEfiAuthenticatedVariableGuid);
  Vs->Size   = Window->VariableSize - FV_HEADER_SIZE;
  Vs->Format = VARIABLE_STORE_FORMATTED;
  Vs->State  = VARIABLE_STORE_HEALTHY;
}

/**
  TRUE when Volume starts with our volume header and a healthy variable store header (same checks as
  VirtNorFlashDxe ValidateFvHeader + the variable driver's own asserts).
**/
STATIC
BOOLEAN
VolumeIsValid (
  IN CONST NV_WINDOW  *Window,
  IN CONST UINT8      *Volume
  )
{
  CONST EFI_FIRMWARE_VOLUME_HEADER  *Fv;
  CONST VARIABLE_STORE_HEADER       *Vs;

  Fv = (CONST EFI_FIRMWARE_VOLUME_HEADER *)Volume;
  if ((Fv->Signature != EFI_FVH_SIGNATURE) || (Fv->Revision != EFI_FVH_REVISION) ||
      (Fv->FvLength != (UINT64)Window->Blocks * Window->BlockSize) ||
      !CompareGuid (&Fv->FileSystemGuid, &gEfiSystemNvDataFvGuid) || (Fv->HeaderLength != FV_HEADER_SIZE) ||
      (CalculateSum16 ((CONST UINT16 *)Fv, FV_HEADER_SIZE) != 0))
  {
    return FALSE;
  }
  Vs = (CONST VARIABLE_STORE_HEADER *)(Volume + FV_HEADER_SIZE);
  return (BOOLEAN)(CompareGuid (&Vs->Signature, &gEfiAuthenticatedVariableGuid) &&
                   (Vs->Size == Window->VariableSize - FV_HEADER_SIZE) &&
                   (Vs->Format == VARIABLE_STORE_FORMATTED) && (Vs->State == VARIABLE_STORE_HEALTHY));
}

/**
  TRUE when a format had written the whole header and was erasing the other blocks.
**/
STATIC
BOOLEAN
FormatIsPending (
  IN CONST NV_WINDOW  *Window
  )
{
  UINT8  Hdr[NV_HEADER_SIZE];

  BuildHeader (Window, Hdr);
  Hdr[NV_STATE_OFF] = NV_STATE_PENDING;
  return (BOOLEAN)((CompareMem (Window->Base, Hdr, NV_HEADER_SIZE) == 0) &&
                   IsBlank (Window->Base + NV_HEADER_SIZE, Window->BlockSize - NV_HEADER_SIZE));
}

/**
  TRUE when block 0 is blank, or holds the first part of the header a format writes. The volume GUID goes first, so
  other bytes count as ours only once the GUID is complete.
**/
STATIC
BOOLEAN
HeaderCanContinue (
  IN CONST NV_WINDOW  *Window
  )
{
  UINT8  Hdr[NV_HEADER_SIZE];

  BuildHeader (Window, Hdr);
  if (!CanProgram (Window->Base, Hdr, NV_HEADER_SIZE) ||
      !IsBlank (Window->Base + NV_HEADER_SIZE, Window->BlockSize - NV_HEADER_SIZE))
  {
    return FALSE;
  }
  return (BOOLEAN)((CompareMem (Window->Base + NV_GUID_OFF, Hdr + NV_GUID_OFF, sizeof (EFI_GUID)) == 0) ||
                   (IsBlank (Window->Base, NV_GUID_OFF) &&
                    IsBlank (Window->Base + NV_GUID_OFF + sizeof (EFI_GUID),
                             NV_HEADER_SIZE - NV_GUID_OFF - sizeof (EFI_GUID))));
}

NV_WINDOW_STATE
NvWindowClassify (
  IN CONST NV_WINDOW  *Window
  )
{
  CONST UINT8  *Working;
  CONST UINT8  *Spare;

  Working = Window->Base + Window->VariableSize;
  Spare   = Working + Window->WorkingSize;

  if (VolumeIsValid (Window, Window->Base)) {
    return NvWindowGood;
  }
  // The fault-tolerant write erases the volume only after its new content is complete in the spare area. This comes
  // before every test that allows a format.
  if (VolumeIsValid (Window, Spare)) {
    return NvWindowRestore;
  }
  // Only our variable stack writes the working block signature.
  if (FormatIsPending (Window) ||
      CompareGuid ((CONST EFI_GUID *)Working, &gEdkiiWorkingBlockSignatureGuid) ||
      CompareGuid ((CONST EFI_GUID *)Spare, &gEdkiiWorkingBlockSignatureGuid))
  {
    return NvWindowFormat;
  }
  if (HeaderCanContinue (Window) &&
      IsBlank (Window->Base + Window->BlockSize, (UINTN)(Window->Blocks - 1) * Window->BlockSize))
  {
    return NvWindowFormat;
  }
  return NvWindowForeign;
}

/**
  Write the header with the store state pending. The caller sets the state when everything else is done.
**/
STATIC
EFI_STATUS
ProgramHeader (
  IN CONST NV_WINDOW  *Window,
  IN CONST UINT8      *Header
  )
{
  UINT8       Hdr[NV_HEADER_SIZE];
  EFI_STATUS  Status;

  CopyMem (Hdr, Header, NV_HEADER_SIZE);
  Hdr[NV_STATE_OFF] = NV_STATE_PENDING;
  Status            = Window->Program (NV_GUID_OFF, Hdr + NV_GUID_OFF, sizeof (EFI_GUID));
  if (EFI_ERROR (Status)) {
    return Status;
  }
  return Window->Program (0, Hdr, NV_HEADER_SIZE);
}

STATIC
EFI_STATUS
ProgramHealthy (
  IN CONST NV_WINDOW  *Window
  )
{
  UINT8  State;

  State = VARIABLE_STORE_HEALTHY;
  return Window->Program (NV_STATE_OFF, &State, sizeof (State));
}

EFI_STATUS
NvWindowDoRestore (
  IN CONST NV_WINDOW  *Window
  )
{
  CONST UINT8  *Copy;
  UINTN        Off;
  EFI_STATUS   Status;

  Copy = Window->Base + Window->VariableSize + Window->WorkingSize;
  for (Off = Window->BlockSize; Off < Window->VariableSize; Off += Window->BlockSize) {
    if (CompareMem (Window->Base + Off, Copy + Off, Window->BlockSize) == 0) {
      continue;
    }
    Status = Window->Erase (Off / Window->BlockSize);
    if (!EFI_ERROR (Status)) {
      Status = Window->Program (Off, Copy + Off, Window->BlockSize);
    }
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  // Block 0: the variables first, then the header, then its state.
  Status = Window->Erase (0);
  if (!EFI_ERROR (Status)) {
    Status = Window->Program (NV_HEADER_SIZE, Copy + NV_HEADER_SIZE, Window->BlockSize - NV_HEADER_SIZE);
  }
  if (!EFI_ERROR (Status)) {
    Status = ProgramHeader (Window, Copy);
  }
  if (!EFI_ERROR (Status)) {
    Status = ProgramHealthy (Window);
  }
  return Status;
}

EFI_STATUS
NvWindowDoFormat (
  IN CONST NV_WINDOW  *Window
  )
{
  UINT8       Hdr[NV_HEADER_SIZE];
  EFI_LBA     Lba;
  EFI_STATUS  Status;

  // 1. The pending header, while whatever showed that the window is ours is still there. Block 0 is erased only when
  //    the header cannot be written over it: an interrupted header is completed in place.
  if (!FormatIsPending (Window)) {
    if (!HeaderCanContinue (Window)) {
      Status = Window->Erase (0);
      if (EFI_ERROR (Status)) {
        return Status;
      }
    }
    BuildHeader (Window, Hdr);
    Status = ProgramHeader (Window, Hdr);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  // 2. The pending header now marks the window as ours: erase the rest.
  for (Lba = 1; Lba < Window->Blocks; Lba++) {
    Status = Window->Erase (Lba);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  // 3. Done.
  return ProgramHealthy (Window);
}
