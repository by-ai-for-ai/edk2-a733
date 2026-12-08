/** @file
  XzDecodeLib - decode one LZMA2-compressed .xz block (XZ Embedded, single-call mode).

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef XZ_DECODE_LIB_H_
#define XZ_DECODE_LIB_H_

#include <Uefi.h>

/**
  Decode the compressed data of one .xz block whose only filter is LZMA2.

  @param[in]  Data      The block's compressed data (after the block header, before padding/check).
  @param[in]  DataSize  Its size (the "compressed size" field of the block header).
  @param[in]  Props     The LZMA2 filter's properties byte (dictionary size) from the block header.
  @param[out] Out       Output buffer; also used as the dictionary.
  @param[in]  OutSize   The block's uncompressed size: decoding must produce exactly this many bytes.

  @retval EFI_SUCCESS            Exactly OutSize bytes decoded and all of Data consumed.
  @retval EFI_COMPROMISED_DATA   Corrupt or truncated data, or the sizes do not match.
  @retval EFI_UNSUPPORTED        Bad properties byte.
  @retval EFI_OUT_OF_RESOURCES   Decoder state allocation failed.
**/
EFI_STATUS
EFIAPI
XzDecodeLzma2Block (
  IN  CONST VOID  *Data,
  IN  UINTN       DataSize,
  IN  UINT8       Props,
  OUT VOID        *Out,
  IN  UINTN       OutSize
  );

#endif
