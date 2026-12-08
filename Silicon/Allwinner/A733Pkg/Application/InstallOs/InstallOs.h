/** @file
  InstallOs - "Install an OS" from the firmware: shared declarations.

  Milestone 3 of docs/ports/OS-INSTALLER-PLAN.md: bring up the network, fetch the
  signed manifest, verify its RSA-PSS signature against keys built into the
  firmware, list the OSes for this board, and log every step as one JSON line.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef INSTALL_OS_H_
#define INSTALL_OS_H_

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/PrintLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

#include "ByaiJson.h"

#define INSTALLOS_MANIFEST_MAX  (256 * 1024)   // manifest bytes accepted before verification
#define INSTALLOS_SIG_MAX       4096           // fetch buffer for the .sig (must then equal the modulus size)
#define INSTALLOS_URL_MAX       512

//
// Install log (one JSON object per line on the console/UART, prefixed "BYAI-LOG ", and kept in a RAM ring).
// Steps and error classes are fixed vocabularies (see the plan); free text only in ctx "msg".
//
typedef struct {
  CHAR8    Buf[768];
  UINTN    Used;
  BOOLEAN  First;
  BOOLEAN  Overflow;
} INSTALLOS_CTX;

VOID
LogInit (
  VOID
  );

VOID
CtxBegin (
  OUT INSTALLOS_CTX  *Ctx
  );

VOID
CtxStr (
  IN OUT INSTALLOS_CTX  *Ctx,
  IN     CONST CHAR8    *Key,
  IN     CONST CHAR8    *Value
  );

VOID
CtxU64 (
  IN OUT INSTALLOS_CTX  *Ctx,
  IN     CONST CHAR8    *Key,
  IN     UINT64         Value
  );

/**
  Emit one event. Err is one of the fixed classes or NULL for success. Ctx may be NULL.
**/
VOID
LogEvent (
  IN CONST CHAR8    *Step,
  IN CONST CHAR8    *Err,
  IN EFI_STATUS     Status,
  IN INSTALLOS_CTX  *Ctx  OPTIONAL
  );

UINT64
ElapsedMs (
  VOID
  );

//
// Network.
//
EFI_STATUS
NetBringUp (
  OUT EFI_HANDLE  *NicHandle
  );

/**
  HTTP GET Url into Buf (at most BufSize bytes). *Got = bytes received. Fails with EFI_BAD_BUFFER_SIZE if the
  body is larger than BufSize (the transfer is abandoned), EFI_NOT_FOUND for a non-200 status.
**/
EFI_STATUS
HttpGetToMemory (
  IN  CHAR16       *Url,
  IN  UINT64       RangeStart,
  IN  UINT64       RangeLength,       // 0 = whole resource (expects 200), else exactly this range (expects 206)
  OUT UINT8        *Buf,
  IN  UINTN        BufSize,
  OUT UINTN        *Got,
  IN  CONST CHAR8  *Step  OPTIONAL    // NULL: log failures only (as BLOCK_FETCH)
  );

//
// Manifest signature.
//
typedef struct {
  CONST UINT8    *N;
  UINTN          NSize;
  CONST UINT8    *E;
  UINTN          ESize;
  CONST UINT8    *Id;          // 8 bytes: SHA-256(DER public key)[0..7]
  CONST CHAR8    *Label;
} INSTALLOS_KEY;

/**
  Verify Sig over Manifest against every built-in key. On success *KeyUsed points at the key that verified.
**/
EFI_STATUS
ManifestVerify (
  IN  CONST UINT8          *Manifest,
  IN  UINTN                ManifestSize,
  IN  CONST UINT8          *Sig,
  IN  UINTN                SigSize,
  OUT CONST INSTALLOS_KEY  **KeyUsed
  );

UINTN
ManifestKeyCount (
  VOID
  );

//
// Image pipeline (InstallOsImage.c): fetch -> verify -> decode -> verify per .xz block, then hand each verified
// raw block to Write (NULL = dry run: nothing is written anywhere).
//
typedef
EFI_STATUS
(*IMAGE_WRITE_FN)(
  IN VOID        *Context,
  IN UINT64      Offset,
  IN CONST VOID  *Data,
  IN UINTN       Size
  );

EFI_STATUS
ImageInstall (
  IN CONST CHAR8            *Js,
  IN CONST BYAI_JSON_TOKEN  *Tok,
  IN INTN                   Count,
  IN INTN                   Os,
  IN IMAGE_WRITE_FN         Write    OPTIONAL,
  IN VOID                   *WriteContext
  );

#endif
