/** @file
  InstallOs image pipeline: fetch -> verify -> decode -> verify, one .xz block at a time.

  The signed manifest describes each block of a release .img.xz: its byte range in the file (block header +
  LZMA2 data), the SHA-256 of those bytes, the LZMA2 properties byte, its place in the raw image and the
  SHA-256 of its decoded output; all-zero blocks are flagged and not fetched. Nothing reaches the decoder
  before its compressed bytes match the manifest, and nothing would reach a disk before the decoded bytes
  match it too. ImageInstall() with Write == NULL is the dry run (milestone 4/5 gate): the whole image is
  fetched, decoded and verified, and nothing is written anywhere.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "InstallOs.h"
#include <Library/BaseCryptLib.h>
#include <Library/XzDecodeLib.h>

#define MAX_BLOCKS        4096
#define MAX_BLOCK_RAW     (64 * 1024 * 1024)
#define MAX_BLOCK_COMP    (32 * 1024 * 1024)

typedef struct {
  UINT64     Coff;
  UINT32     Hsize;
  UINT32     Dsize;
  UINT8      Props;
  BOOLEAN    Zero;
  UINT64     Uoff;
  UINT32     Usize;
  UINT8      CSha[SHA256_DIGEST_SIZE];
  UINT8      Sha[SHA256_DIGEST_SIZE];
} IMAGE_BLOCK;

STATIC
BOOLEAN
GetU64 (
  IN  CONST CHAR8            *Js,
  IN  CONST BYAI_JSON_TOKEN  *Tok,
  IN  INTN                   Count,
  IN  INTN                   Obj,
  IN  CONST CHAR8            *Key,
  OUT UINT64                 *Value
  )
{
  INTN  V;

  V = ByaiJsonObjectGet (Js, Tok, Count, Obj, Key);
  return (BOOLEAN)((V >= 0) && ByaiJsonToU64 (Js, Tok, V, Value));
}

STATIC
BOOLEAN
GetSha (
  IN  CONST CHAR8            *Js,
  IN  CONST BYAI_JSON_TOKEN  *Tok,
  IN  INTN                   Count,
  IN  INTN                   Obj,
  IN  CONST CHAR8            *Key,
  OUT UINT8                  *Out
  )
{
  INTN   V;
  CHAR8  Hex[2 * SHA256_DIGEST_SIZE + 1];
  UINTN  I;
  UINT8  Hi;
  UINT8  Lo;
  CHAR8  C;

  V = ByaiJsonObjectGet (Js, Tok, Count, Obj, Key);
  if ((V < 0) || !ByaiJsonCopyString (Js, Tok, V, Hex, sizeof (Hex)) || (AsciiStrLen (Hex) != 2 * SHA256_DIGEST_SIZE)) {
    return FALSE;
  }

  for (I = 0; I < 2 * SHA256_DIGEST_SIZE; I++) {
    C = Hex[I];
    if ((C >= '0') && (C <= '9')) {
      Lo = (UINT8)(C - '0');
    } else if ((C >= 'a') && (C <= 'f')) {
      Lo = (UINT8)(C - 'a' + 10);
    } else if ((C >= 'A') && (C <= 'F')) {
      Lo = (UINT8)(C - 'A' + 10);
    } else {
      return FALSE;
    }

    if ((I & 1) == 0) {
      Hi = Lo;
    } else {
      Out[I / 2] = (UINT8)((Hi << 4) | Lo);
    }
  }

  return TRUE;
}

STATIC
BOOLEAN
GetBool (
  IN  CONST CHAR8            *Js,
  IN  CONST BYAI_JSON_TOKEN  *Tok,
  IN  INTN                   Count,
  IN  INTN                   Obj,
  IN  CONST CHAR8            *Key,
  OUT BOOLEAN                *Value
  )
{
  INTN  V;

  V = ByaiJsonObjectGet (Js, Tok, Count, Obj, Key);
  if ((V < 0) || (Tok[V].Type != ByaiJsonPrimitive)) {
    return FALSE;
  }

  if ((Tok[V].End - Tok[V].Start == 4) && (CompareMem (Js + Tok[V].Start, "true", 4) == 0)) {
    *Value = TRUE;
    return TRUE;
  }

  if ((Tok[V].End - Tok[V].Start == 5) && (CompareMem (Js + Tok[V].Start, "false", 5) == 0)) {
    *Value = FALSE;
    return TRUE;
  }

  return FALSE;
}

STATIC
BOOLEAN
Sha256Of (
  IN  CONST VOID  *Data,
  IN  UINTN       Size,
  OUT UINT8       *Digest
  )
{
  return Sha256HashAll (Data, Size, Digest);
}

/**
  Read and validate the OS entry's block list (structure, caps, contiguity, totals).
**/
STATIC
EFI_STATUS
LoadBlocks (
  IN  CONST CHAR8            *Js,
  IN  CONST BYAI_JSON_TOKEN  *Tok,
  IN  INTN                   Count,
  IN  INTN                   Os,
  OUT IMAGE_BLOCK            **Blocks,
  OUT UINTN                  *BlockCount,
  OUT UINT64                 *RawSize,
  OUT UINT8                  *RawSha,
  OUT UINT32                 *MaxComp,
  OUT UINT32                 *MaxRaw
  )
{
  INTN         Arr;
  INTN         E;
  UINTN        N;
  UINTN        I;
  UINT64       V;
  UINT64       Next;
  IMAGE_BLOCK  *B;

  if (!GetU64 (Js, Tok, Count, Os, "raw_size", RawSize) || !GetSha (Js, Tok, Count, Os, "raw_sha256", RawSha)) {
    return EFI_COMPROMISED_DATA;
  }

  Arr = ByaiJsonObjectGet (Js, Tok, Count, Os, "blocks");
  if ((Arr < 0) || (Tok[Arr].Type != ByaiJsonArray) || (Tok[Arr].Size <= 0) || (Tok[Arr].Size > MAX_BLOCKS)) {
    return EFI_COMPROMISED_DATA;
  }

  N = (UINTN)Tok[Arr].Size;
  B = AllocateZeroPool (N * sizeof (IMAGE_BLOCK));
  if (B == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Next     = 0;
  *MaxComp = 0;
  *MaxRaw  = 0;
  for (I = 0; I < N; I++) {
    E = ByaiJsonArrayGet (Tok, Count, Arr, (INTN)I);
    if ((E < 0) || (Tok[E].Type != ByaiJsonObject)) {
      goto Bad;
    }

    if (!GetU64 (Js, Tok, Count, E, "coff", &B[I].Coff)) {
      goto Bad;
    }

    if (!GetU64 (Js, Tok, Count, E, "hsize", &V) || (V == 0) || (V > 1024)) {
      goto Bad;
    }

    B[I].Hsize = (UINT32)V;
    if (!GetU64 (Js, Tok, Count, E, "dsize", &V) || (V == 0) || (V > MAX_BLOCK_COMP)) {
      goto Bad;
    }

    B[I].Dsize = (UINT32)V;
    if (!GetU64 (Js, Tok, Count, E, "props", &V) || (V > 40)) {
      goto Bad;
    }

    B[I].Props = (UINT8)V;
    if (!GetU64 (Js, Tok, Count, E, "uoff", &B[I].Uoff) || (B[I].Uoff != Next)) {
      goto Bad;
    }

    if (!GetU64 (Js, Tok, Count, E, "usize", &V) || (V == 0) || (V > MAX_BLOCK_RAW)) {
      goto Bad;
    }

    B[I].Usize = (UINT32)V;
    if (!GetBool (Js, Tok, Count, E, "zero", &B[I].Zero) ||
        !GetSha (Js, Tok, Count, E, "csha256", B[I].CSha) ||
        !GetSha (Js, Tok, Count, E, "sha256", B[I].Sha) ||
        ((UINT64)B[I].Hsize + B[I].Dsize > MAX_BLOCK_COMP))
    {
      goto Bad;
    }

    Next += B[I].Usize;
    if (B[I].Hsize + B[I].Dsize > *MaxComp) {
      *MaxComp = B[I].Hsize + B[I].Dsize;
    }

    if (B[I].Usize > *MaxRaw) {
      *MaxRaw = B[I].Usize;
    }
  }

  if (Next != *RawSize) {
    goto Bad;
  }

  *Blocks     = B;
  *BlockCount = N;
  return EFI_SUCCESS;

Bad:
  FreePool (B);
  return EFI_COMPROMISED_DATA;
}

BOOLEAN
ImageInfo (
  IN  CONST CHAR8            *Js,
  IN  CONST BYAI_JSON_TOKEN  *Tok,
  IN  INTN                   Count,
  IN  INTN                   Os,
  OUT UINT64                 *RawSize,
  OUT UINT64                 *FirstDataLba
  )
{
  if (!GetU64 (Js, Tok, Count, Os, "raw_size", RawSize) || (*RawSize == 0) || ((*RawSize % 512) != 0)) {
    return FALSE;
  }

  if (!GetU64 (Js, Tok, Count, Os, "first_data_lba", FirstDataLba) || (*FirstDataLba > DivU64x32 (*RawSize, 512))) {
    *FirstDataLba = 0;
  }

  return TRUE;
}

STATIC
VOID
ProgressLine (
  IN CONST CHAR16  *What,
  IN UINTN         I,
  IN UINTN         N,
  IN UINT64        Done,
  IN UINT64        Total,
  IN UINT64        T0
  )
{
  UINT64  Ms;
  UINT64  Left;

  CHAR16  Text[96];
  UINTN   Cols;
  UINTN   Len;
  UINTN   BarW;

  Ms   = ElapsedMs () - T0;
  Left = ((Done == 0) || (Ms == 0)) ? 0 : DivU64x64Remainder (MultU64x64 (Ms, Total - Done), Done, NULL) / 1000;
  //
  // One line that never wraps: the text first (the serial harnesses match it), then a bar sized to what is left
  // of the console width. A wrapped line made every update start a new row (80-column console, seen on the Zero 4).
  //
  UnicodeSPrint (
    Text,
    sizeof (Text),
    L"  %s %3u%%  %lu/%lu MB  about %lu min %02lu s left ",
    What,
    (UINT32)DivU64x64Remainder (MultU64x32 (Done, 100), Total, NULL),
    DivU64x32 (Done, 1000000),
    DivU64x32 (Total, 1000000),
    DivU64x32 (Left, 60),
    Left % 60
    );
  Cols = UiCols ();
  Len  = StrLen (Text);
  BarW = (Cols > Len + 13) ? (Cols - Len - 4) : 0;    // brackets + one spare column, at least 10 wide
  if (BarW > 40) {
    BarW = 40;
  }

  UiProgress (What, I, N, Done, Total, Ms);          // the progress screen (graphical mode)
  Print (L"\r%s", Text);
  if (BarW >= 10) {
    UiBar (Done, Total, BarW);
  }
}

EFI_STATUS
ImageInstall (
  IN CONST CHAR8            *Js,
  IN CONST BYAI_JSON_TOKEN  *Tok,
  IN INTN                   Count,
  IN INTN                   Os,
  IN CONST IMAGE_SINK       *Sink    OPTIONAL
  )
{
  EFI_STATUS     Status;
  IMAGE_BLOCK    *Blocks;
  UINTN          N;
  UINTN          I;
  UINT64         RawSize;
  UINT8          RawSha[SHA256_DIGEST_SIZE];
  UINT8          Digest[SHA256_DIGEST_SIZE];
  UINT8          ZeroSha[SHA256_DIGEST_SIZE];
  UINT32         ZeroShaSize;
  UINT32         MaxComp;
  UINT32         MaxRaw;
  UINTN          RawPages;
  UINT8          *Comp;
  UINT8          *Raw;
  CHAR16         Url[INSTALLOS_URL_MAX];
  CHAR8          UrlA[INSTALLOS_URL_MAX];
  INTN           U;
  UINTN          Got;
  UINT64         T0;
  UINT64         T;
  UINT64         FetchMs;
  UINT64         DecodeMs;
  UINT64         HashMs;
  UINT64         WriteMs;
  UINT64         BlockWriteMs;
  UINT64         ReadMs;
  UINT64         Fetched;
  UINT64         Done;
  UINTN          Zeros;
  CONST CHAR8    *Err;
  CONST CHAR8    *Step;
  INSTALLOS_CTX  Ctx;

  Blocks      = NULL;
  Comp        = NULL;
  Raw         = NULL;
  RawPages    = 0;
  Err         = NULL;
  Step        = (Sink == NULL) ? "DRY_RUN" : "WRITE_BLOCK";
  ZeroShaSize = 0;

  if ((Sink != NULL) && ((Sink->Write == NULL) || (Sink->Read == NULL))) {
    return EFI_INVALID_PARAMETER;
  }

  U = ByaiJsonObjectGet (Js, Tok, Count, Os, "urls");
  if ((U < 0) || (Tok[U].Type != ByaiJsonArray) || (Tok[U].Size < 1) ||
      !ByaiJsonCopyString (Js, Tok, ByaiJsonArrayGet (Tok, Count, U, 0), UrlA, sizeof (UrlA)))
  {
    LogEvent ("BLOCK_FETCH", "BAD_MANIFEST", EFI_COMPROMISED_DATA, NULL);
    return EFI_COMPROMISED_DATA;
  }

  AsciiStrToUnicodeStrS (UrlA, Url, ARRAY_SIZE (Url));

  Status = LoadBlocks (Js, Tok, Count, Os, &Blocks, &N, &RawSize, RawSha, &MaxComp, &MaxRaw);
  CtxBegin (&Ctx);
  CtxStr (&Ctx, "url", UrlA);
  CtxStr (&Ctx, "mode", (Sink == NULL) ? "dry-run" : "write");
  if (EFI_ERROR (Status)) {
    LogEvent ("BLOCK_FETCH", "BAD_MANIFEST", Status, &Ctx);
    return Status;
  }

  CtxU64 (&Ctx, "blocks", N);
  CtxU64 (&Ctx, "raw_size", RawSize);
  CtxU64 (&Ctx, "max_block_comp", MaxComp);
  CtxU64 (&Ctx, "max_block_raw", MaxRaw);

  //
  // The raw buffer is page aligned: block devices may require aligned transfer buffers (Media->IoAlign).
  //
  RawPages = EFI_SIZE_TO_PAGES (MaxRaw);
  Comp     = AllocatePool (MaxComp);
  Raw      = AllocatePages (RawPages);
  if ((Comp == NULL) || (Raw == NULL)) {
    LogEvent ("BLOCK_FETCH", "NO_MEMORY", EFI_OUT_OF_RESOURCES, &Ctx);
    Status = EFI_OUT_OF_RESOURCES;
    goto Exit;
  }

  CtxStr (&Ctx, "msg", "begin");
  LogEvent ("BLOCK_FETCH", NULL, EFI_SUCCESS, &Ctx);

  T0       = ElapsedMs ();
  FetchMs  = 0;
  DecodeMs = 0;
  HashMs   = 0;
  WriteMs  = 0;
  Fetched  = 0;
  Done     = 0;
  Zeros    = 0;
  for (I = 0; I < N; I++) {
    if (Blocks[I].Zero) {
      //
      // Generated here, never fetched. The manifest's digest must still be the digest of that many zero bytes
      // (computed once per block size): a "zero" flag on a block that is not zero is a bad manifest.
      //
      ZeroMem (Raw, Blocks[I].Usize);
      Zeros++;
      if (ZeroShaSize != Blocks[I].Usize) {
        T = ElapsedMs ();
        if (!Sha256Of (Raw, Blocks[I].Usize, ZeroSha)) {
          Err    = "HASH_MISMATCH";
          Status = EFI_DEVICE_ERROR;
          break;
        }

        HashMs     += ElapsedMs () - T;
        ZeroShaSize = Blocks[I].Usize;
      }

      CopyMem (Digest, ZeroSha, SHA256_DIGEST_SIZE);
    } else {
      UINTN  Try;

      //
      // A block download can fail on a passing network problem (a Wi-Fi access point dropping and the driver
      // rejoining, a router hiccup): retry up to 5 times with growing pauses before giving up on the install.
      //
      T = ElapsedMs ();
      for (Try = 0; ; Try++) {
        Status = HttpGetToMemory (Url, Blocks[I].Coff, (UINT64)Blocks[I].Hsize + Blocks[I].Dsize, Comp, MaxComp, &Got, NULL);
        if (!EFI_ERROR (Status) || (Try == 4)) {
          break;
        }

        CtxBegin (&Ctx);
        CtxU64 (&Ctx, "block", I);
        CtxU64 (&Ctx, "attempt", Try + 1);
        LogEvent ("BLOCK_FETCH", "RETRY", Status, &Ctx);
        gBS->Stall ((Try + 1) * 2000000);
      }

      FetchMs += ElapsedMs () - T;
      if (EFI_ERROR (Status)) {
        Err = "FETCH";                                          // HttpGetToMemory logged the details
        break;
      }

      Fetched += Got;
      T        = ElapsedMs ();
      if (!Sha256Of (Comp, Got, Digest) || (CompareMem (Digest, Blocks[I].CSha, SHA256_DIGEST_SIZE) != 0)) {
        Err    = "HASH_MISMATCH";
        Status = EFI_SECURITY_VIOLATION;
        CtxBegin (&Ctx);
        CtxU64 (&Ctx, "block", I);
        CtxStr (&Ctx, "what", "compressed");
        LogEvent ("BLOCK_VERIFY", Err, Status, &Ctx);
        break;
      }

      HashMs += ElapsedMs () - T;
      T       = ElapsedMs ();
      Status  = XzDecodeLzma2Block (Comp + Blocks[I].Hsize, Blocks[I].Dsize, Blocks[I].Props, Raw, Blocks[I].Usize);
      DecodeMs += ElapsedMs () - T;
      if (EFI_ERROR (Status)) {
        Err = "CORRUPT";
        CtxBegin (&Ctx);
        CtxU64 (&Ctx, "block", I);
        LogEvent ("DECOMPRESS", Err, Status, &Ctx);
        break;
      }

      T = ElapsedMs ();
      if (!Sha256Of (Raw, Blocks[I].Usize, Digest)) {
        Err    = "HASH_MISMATCH";
        Status = EFI_DEVICE_ERROR;
        break;
      }

      HashMs += ElapsedMs () - T;
    }

    if (CompareMem (Digest, Blocks[I].Sha, SHA256_DIGEST_SIZE) != 0) {
      Err    = "HASH_MISMATCH";
      Status = EFI_SECURITY_VIOLATION;
      CtxBegin (&Ctx);
      CtxU64 (&Ctx, "block", I);
      CtxStr (&Ctx, "what", Blocks[I].Zero ? "zero" : "decoded");
      LogEvent ("BLOCK_VERIFY", Err, Status, &Ctx);
      break;
    }

    BlockWriteMs = 0;
    if (Sink != NULL) {
      T      = ElapsedMs ();
      Status = Sink->Write (Sink->Context, Blocks[I].Uoff, Raw, Blocks[I].Usize);
      BlockWriteMs = ElapsedMs () - T;
      WriteMs     += BlockWriteMs;
      if (EFI_ERROR (Status)) {
        Err = "WRITE";                                          // the sink logged WRITE_BLOCK with the details
        break;
      }
    }

    Done += Blocks[I].Usize;
    CtxBegin (&Ctx);
    CtxU64 (&Ctx, "block", I);
    CtxU64 (&Ctx, "uoff", Blocks[I].Uoff);
    CtxU64 (&Ctx, "csize", Blocks[I].Zero ? 0 : (UINT64)Blocks[I].Hsize + Blocks[I].Dsize);
    CtxU64 (&Ctx, "zero", Blocks[I].Zero ? 1 : 0);
    if (Sink != NULL) {
      CtxU64 (&Ctx, "write_ms", BlockWriteMs);
    }

    LogEvent ("BLOCK_VERIFY", NULL, EFI_SUCCESS, &Ctx);
    ProgressLine ((Sink == NULL) ? L"Checking (dry run)" : L"Installing", I + 1, N, Done, RawSize, T0);
  }

  Print (L"\n");
  T = ElapsedMs () - T0;
  CtxBegin (&Ctx);
  CtxU64 (&Ctx, "blocks_done", I);
  CtxU64 (&Ctx, "zero_blocks", Zeros);
  CtxU64 (&Ctx, "fetched_bytes", Fetched);
  CtxU64 (&Ctx, "raw_bytes", Done);
  CtxU64 (&Ctx, "total_ms", T);
  CtxU64 (&Ctx, "fetch_ms", FetchMs);
  CtxU64 (&Ctx, "decode_ms", DecodeMs);
  CtxU64 (&Ctx, "hash_ms", HashMs);
  CtxU64 (&Ctx, "fetch_kBps", (FetchMs == 0) ? 0 : DivU64x64Remainder (Fetched, FetchMs, NULL));
  if (Sink != NULL) {
    CtxU64 (&Ctx, "write_ms", WriteMs);
    CtxU64 (&Ctx, "write_kBps", (WriteMs == 0) ? 0 : DivU64x64Remainder (Done, WriteMs, NULL));
  }

  //
  // Every byte of the image is covered by exactly one signed per-block digest (contiguous, totals checked in
  // LoadBlocks), so no separate whole-image hash pass is made here; raw_sha256 stays in the manifest for host tools.
  //
  LogEvent (Step, Err, (Err == NULL) ? EFI_SUCCESS : Status, &Ctx);
  if ((Err != NULL) || (Sink == NULL)) {
    goto Exit;
  }

  //
  // Read-back pass, after everything is written and flushed: a drive that silently drops or wraps writes (fake
  // capacity) fails here, not after the partition table is committed.
  //
  if (Sink->Flush != NULL) {
    Status = Sink->Flush (Sink->Context);
    if (EFI_ERROR (Status)) {
      Err = "MEDIA_WRITE";
      LogEvent ("READBACK", Err, Status, NULL);
      goto Exit;
    }
  }

  T0     = ElapsedMs ();
  ReadMs = 0;
  HashMs = 0;
  Done   = 0;
  for (I = 0; I < N; I++) {
    T      = ElapsedMs ();
    Status = Sink->Read (Sink->Context, Blocks[I].Uoff, Raw, Blocks[I].Usize);
    ReadMs += ElapsedMs () - T;
    if (EFI_ERROR (Status)) {
      Err = "MEDIA_READ";                                       // the sink logged READBACK with the details
      break;
    }

    T = ElapsedMs ();
    if (!Sha256Of (Raw, Blocks[I].Usize, Digest) || (CompareMem (Digest, Blocks[I].Sha, SHA256_DIGEST_SIZE) != 0)) {
      Err    = "HASH_MISMATCH";
      Status = EFI_VOLUME_CORRUPTED;
      CtxBegin (&Ctx);
      CtxU64 (&Ctx, "block", I);
      CtxU64 (&Ctx, "uoff", Blocks[I].Uoff);
      CtxStr (&Ctx, "what", "read-back");
      LogEvent ("READBACK", Err, Status, &Ctx);
      break;
    }

    HashMs += ElapsedMs () - T;
    Done   += Blocks[I].Usize;
    ProgressLine (L"Checking the drive", I + 1, N, Done, RawSize, T0);
  }

  Print (L"\n");
  if (Err == NULL) {
    CtxBegin (&Ctx);
    CtxU64 (&Ctx, "blocks", N);
    CtxU64 (&Ctx, "raw_bytes", Done);
    CtxU64 (&Ctx, "total_ms", ElapsedMs () - T0);
    CtxU64 (&Ctx, "read_ms", ReadMs);
    CtxU64 (&Ctx, "hash_ms", HashMs);
    CtxU64 (&Ctx, "read_kBps", (ReadMs == 0) ? 0 : DivU64x64Remainder (Done, ReadMs, NULL));
    LogEvent ("READBACK", NULL, EFI_SUCCESS, &Ctx);
  }

Exit:
  if (Blocks != NULL) {
    FreePool (Blocks);
  }

  if (Comp != NULL) {
    FreePool (Comp);
  }

  if (Raw != NULL) {
    FreePages (Raw, RawPages);
  }

  return (Err == NULL) ? EFI_SUCCESS : (EFI_ERROR (Status) ? Status : EFI_DEVICE_ERROR);
}
