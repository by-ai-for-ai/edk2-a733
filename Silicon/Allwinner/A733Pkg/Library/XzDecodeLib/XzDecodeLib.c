/** @file
  XzDecodeLib - one-call wrapper around XZ Embedded's raw LZMA2 decoder, plus the EDK2 glue its
  xz/xz_config.h asks for. Used by InstallOs to decode release .img.xz files block by block (each block is
  fetched with an HTTP Range request and verified before it reaches the decoder).

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/XzDecodeLib.h>
#include "xz/xz_private.h"

void *
XzEdk2Alloc (
  size_t  Size
  )
{
  return AllocatePool (Size);
}

void
XzEdk2Free (
  void  *Ptr
  )
{
  if (Ptr != NULL) {
    FreePool (Ptr);
  }
}

void *
XzEdk2Copy (
  void        *Dst,
  const void  *Src,
  size_t      Size
  )
{
  return CopyMem (Dst, Src, Size);
}

void
XzEdk2Zero (
  void    *Buf,
  size_t  Size
  )
{
  ZeroMem (Buf, Size);
}

EFI_STATUS
EFIAPI
XzDecodeLzma2Block (
  IN  CONST VOID  *Data,
  IN  UINTN       DataSize,
  IN  UINT8       Props,
  OUT VOID        *Out,
  IN  UINTN       OutSize
  )
{
  struct xz_dec_lzma2  *Dec;
  struct xz_buf        Buf;
  enum xz_ret          Ret;

  if ((Data == NULL) || (Out == NULL) || (DataSize == 0) || (OutSize == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  if (Props > 40) {
    return EFI_UNSUPPORTED;
  }

  Dec = xz_dec_lzma2_create (XZ_SINGLE, 0);
  if (Dec == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  if (xz_dec_lzma2_reset (Dec, Props) != XZ_OK) {
    xz_dec_lzma2_end (Dec);
    return EFI_UNSUPPORTED;
  }

  Buf.in       = (const uint8_t *)Data;
  Buf.in_pos   = 0;
  Buf.in_size  = DataSize;
  Buf.out      = (uint8_t *)Out;
  Buf.out_pos  = 0;
  Buf.out_size = OutSize;
  Ret          = xz_dec_lzma2_run (Dec, &Buf);
  xz_dec_lzma2_end (Dec);

  if ((Ret != XZ_STREAM_END) || (Buf.out_pos != OutSize) || (Buf.in_pos != DataSize)) {
    return EFI_COMPROMISED_DATA;
  }

  return EFI_SUCCESS;
}
