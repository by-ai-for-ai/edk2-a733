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

EFI_STATUS
ImageInstall (
  IN CONST CHAR8            *Js,
  IN CONST BYAI_JSON_TOKEN  *Tok,
  IN INTN                   Count,
  IN INTN                   Os,
  IN IMAGE_WRITE_FN         Write    OPTIONAL,
  IN VOID                   *WriteContext
  )
{
  EFI_STATUS     Status;
  IMAGE_BLOCK    *Blocks;
  UINTN          N;
  UINTN          I;
  UINT64         RawSize;
  UINT8          RawSha[SHA256_DIGEST_SIZE];
  UINT8          Digest[SHA256_DIGEST_SIZE];
  UINT32         MaxComp;
  UINT32         MaxRaw;
  UINT8          *Comp;
  UINT8          *Raw;
  VOID           *Whole;
  CHAR16         Url[INSTALLOS_URL_MAX];
  CHAR8          UrlA[INSTALLOS_URL_MAX];
  INTN           U;
  UINTN          Got;
  UINT64         T0;
  UINT64         T;
  UINT64         FetchMs;
  UINT64         DecodeMs;
  UINT64         Fetched;
  UINT64         Done;
  UINTN          Zeros;
  CONST CHAR8    *Err;
  INSTALLOS_CTX  Ctx;

  Blocks = NULL;
  Comp   = NULL;
  Raw    = NULL;
  Whole  = NULL;
  Err    = NULL;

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
  CtxStr (&Ctx, "mode", (Write == NULL) ? "dry-run" : "write");
  if (EFI_ERROR (Status)) {
    LogEvent ("BLOCK_FETCH", "BAD_MANIFEST", Status, &Ctx);
    return Status;
  }

  CtxU64 (&Ctx, "blocks", N);
  CtxU64 (&Ctx, "raw_size", RawSize);
  CtxU64 (&Ctx, "max_block_comp", MaxComp);
  CtxU64 (&Ctx, "max_block_raw", MaxRaw);

  Comp  = AllocatePool (MaxComp);
  Raw   = AllocatePool (MaxRaw);
  Whole = AllocatePool (Sha256GetContextSize ());
  if ((Comp == NULL) || (Raw == NULL) || (Whole == NULL) || !Sha256Init (Whole)) {
    LogEvent ("BLOCK_FETCH", "NO_MEMORY", EFI_OUT_OF_RESOURCES, &Ctx);
    Status = EFI_OUT_OF_RESOURCES;
    goto Exit;
  }

  LogEvent ("TARGET_SELECT", NULL, EFI_SUCCESS, &Ctx);

  T0       = ElapsedMs ();
  FetchMs  = 0;
  DecodeMs = 0;
  Fetched  = 0;
  Done     = 0;
  Zeros    = 0;
  for (I = 0; I < N; I++) {
    if (Blocks[I].Zero) {
      ZeroMem (Raw, Blocks[I].Usize);
      Zeros++;
    } else {
      T      = ElapsedMs ();
      Status = HttpGetToMemory (Url, Blocks[I].Coff, (UINT64)Blocks[I].Hsize + Blocks[I].Dsize, Comp, MaxComp, &Got, NULL);
      FetchMs += ElapsedMs () - T;
      if (EFI_ERROR (Status)) {
        Err = "FETCH";                                          // HttpGetToMemory logged the details
        break;
      }

      Fetched += Got;
      if (!Sha256Of (Comp, Got, Digest) || (CompareMem (Digest, Blocks[I].CSha, SHA256_DIGEST_SIZE) != 0)) {
        Err    = "HASH_MISMATCH";
        Status = EFI_SECURITY_VIOLATION;
        CtxBegin (&Ctx);
        CtxU64 (&Ctx, "block", I);
        CtxStr (&Ctx, "what", "compressed");
        LogEvent ("BLOCK_VERIFY", Err, Status, &Ctx);
        break;
      }

      T      = ElapsedMs ();
      Status = XzDecodeLzma2Block (Comp + Blocks[I].Hsize, Blocks[I].Dsize, Blocks[I].Props, Raw, Blocks[I].Usize);
      DecodeMs += ElapsedMs () - T;
      if (EFI_ERROR (Status)) {
        Err = "CORRUPT";
        CtxBegin (&Ctx);
        CtxU64 (&Ctx, "block", I);
        LogEvent ("DECOMPRESS", Err, Status, &Ctx);
        break;
      }
    }

    if (!Sha256Of (Raw, Blocks[I].Usize, Digest) || (CompareMem (Digest, Blocks[I].Sha, SHA256_DIGEST_SIZE) != 0)) {
      Err    = "HASH_MISMATCH";
      Status = EFI_SECURITY_VIOLATION;
      CtxBegin (&Ctx);
      CtxU64 (&Ctx, "block", I);
      CtxStr (&Ctx, "what", Blocks[I].Zero ? "zero" : "decoded");
      LogEvent ("BLOCK_VERIFY", Err, Status, &Ctx);
      break;
    }

    Sha256Update (Whole, Raw, Blocks[I].Usize);
    if (Write != NULL) {
      Status = Write (WriteContext, Blocks[I].Uoff, Raw, Blocks[I].Usize);
      if (EFI_ERROR (Status)) {
        Err = "WRITE";                                          // the writer logs the details
        break;
      }
    }

    Done += Blocks[I].Usize;
    CtxBegin (&Ctx);
    CtxU64 (&Ctx, "block", I);
    CtxU64 (&Ctx, "uoff", Blocks[I].Uoff);
    CtxU64 (&Ctx, "csize", Blocks[I].Zero ? 0 : (UINT64)Blocks[I].Hsize + Blocks[I].Dsize);
    CtxU64 (&Ctx, "zero", Blocks[I].Zero ? 1 : 0);
    LogEvent ("BLOCK_VERIFY", NULL, EFI_SUCCESS, &Ctx);
    Print (
      L"\r  block %u/%u   %lu of %lu MB   %lu MB fetched   ",
      (UINT32)(I + 1),
      (UINT32)N,
      DivU64x32 (Done, 1000000),
      DivU64x32 (RawSize, 1000000),
      DivU64x32 (Fetched, 1000000)
      );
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
  CtxU64 (&Ctx, "fetch_kBps", (FetchMs == 0) ? 0 : DivU64x64Remainder (Fetched, FetchMs, NULL));
  if (Err == NULL) {
    Sha256Final (Whole, Digest);
    if (CompareMem (Digest, RawSha, SHA256_DIGEST_SIZE) != 0) {
      Err    = "HASH_MISMATCH";
      Status = EFI_SECURITY_VIOLATION;
      CtxStr (&Ctx, "what", "whole-image");
    } else {
      CtxStr (&Ctx, "whole_image_sha256", "match");
    }
  }

  LogEvent ((Write == NULL) ? "DRY_RUN" : "WRITE_DONE", Err, (Err == NULL) ? EFI_SUCCESS : Status, &Ctx);

Exit:
  if (Blocks != NULL) {
    FreePool (Blocks);
  }

  if (Comp != NULL) {
    FreePool (Comp);
  }

  if (Raw != NULL) {
    FreePool (Raw);
  }

  if (Whole != NULL) {
    FreePool (Whole);
  }

  return (Err == NULL) ? EFI_SUCCESS : (EFI_ERROR (Status) ? Status : EFI_DEVICE_ERROR);
}
