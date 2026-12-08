/** @file
  InstallOs structured install log.

  Line format (docs/ports/OS-INSTALLER-PLAN.md, "Install log"):
    {"v":1,"sid":"..","seq":N,"t_ms":N,"fw":"..","board":"..","step":"..","result":"OK|FAIL",
     "err":null|"CLASS","efi_status":"0x..","ctx":{..}}
  Each line goes to the console (and so the UART) prefixed "BYAI-LOG ", and into a RAM ring
  that a later milestone writes to \EFI\byai\install-<sid>.jsonl.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "InstallOs.h"
#include <Library/SerialPortLib.h>
#include <Protocol/Rng.h>

#define LOG_RING_SIZE  (256 * 1024)

STATIC CHAR8   mSid[17];
STATIC CHAR8   mFw[48];
STATIC CHAR8   mBoard[48];
STATIC UINT32  mSeq;
STATIC UINT64  mT0;
STATIC CHAR8   mRing[LOG_RING_SIZE];
STATIC UINTN   mRingUsed;
STATIC UINT32  mRingDropped;

UINT64
ElapsedMs (
  VOID
  )
{
  return DivU64x32 (GetTimeInNanoSecond (GetPerformanceCounter () - mT0), 1000000);
}

VOID
LogInit (
  VOID
  )
{
  EFI_RNG_PROTOCOL  *Rng;
  UINT8             Raw[8];
  UINTN             Index;
  CONST CHAR16      *Fw;
  CONST CHAR8       *Board;
  UINT64            Pc;

  mT0  = GetPerformanceCounter ();
  mSeq = 0;
  if (EFI_ERROR (gBS->LocateProtocol (&gEfiRngProtocolGuid, NULL, (VOID **)&Rng)) ||
      EFI_ERROR (Rng->GetRNG (Rng, NULL, sizeof (Raw), Raw)))
  {
    Pc = mT0;                                   // no RNG: still unique enough to tell runs apart
    CopyMem (Raw, &Pc, sizeof (Raw));
  }

  for (Index = 0; Index < sizeof (Raw); Index++) {
    AsciiSPrint (mSid + 2 * Index, 3, "%02x", Raw[Index]);
  }

  Fw = (CONST CHAR16 *)PcdGetPtr (PcdFirmwareVersionString);
  mFw[0] = '\0';
  if (Fw != NULL) {
    for (Index = 0; (Index + 1 < sizeof (mFw)) && (Fw[Index] != L'\0'); Index++) {
      mFw[Index] = (Fw[Index] < 0x80) ? (CHAR8)Fw[Index] : '?';
    }

    mFw[Index] = '\0';
  }

  Board = (CONST CHAR8 *)PcdGetPtr (PcdInstallOsBoardId);
  AsciiStrCpyS (mBoard, sizeof (mBoard), (Board != NULL) ? Board : "");
}

VOID
CtxBegin (
  OUT INSTALLOS_CTX  *Ctx
  )
{
  Ctx->Buf[0]   = '{';
  Ctx->Buf[1]   = '\0';
  Ctx->Used     = 1;
  Ctx->First    = TRUE;
  Ctx->Overflow = FALSE;
}

STATIC
VOID
CtxRaw (
  IN OUT INSTALLOS_CTX  *Ctx,
  IN     CONST CHAR8    *S
  )
{
  UINTN  N;

  N = AsciiStrLen (S);
  if (Ctx->Overflow || (Ctx->Used + N + 2 >= sizeof (Ctx->Buf))) {
    Ctx->Overflow = TRUE;
    return;
  }

  CopyMem (Ctx->Buf + Ctx->Used, S, N);
  Ctx->Used          += N;
  Ctx->Buf[Ctx->Used] = '\0';
}

STATIC
VOID
CtxKey (
  IN OUT INSTALLOS_CTX  *Ctx,
  IN     CONST CHAR8    *Key
  )
{
  if (!Ctx->First) {
    CtxRaw (Ctx, ",");
  }

  Ctx->First = FALSE;
  CtxRaw (Ctx, "\"");
  CtxRaw (Ctx, Key);                            // keys are our own constants
  CtxRaw (Ctx, "\":");
}

VOID
CtxStr (
  IN OUT INSTALLOS_CTX  *Ctx,
  IN     CONST CHAR8    *Key,
  IN     CONST CHAR8    *Value
  )
{
  UINTN  Used;

  CtxKey (Ctx, Key);
  CtxRaw (Ctx, "\"");
  if (Ctx->Overflow) {
    return;
  }

  Used = ByaiJsonEscape (Ctx->Buf, sizeof (Ctx->Buf) - 2, Ctx->Used, (Value != NULL) ? Value : "");
  if (Used == (UINTN)-1) {
    Ctx->Overflow = TRUE;
    return;
  }

  Ctx->Used = Used;
  CtxRaw (Ctx, "\"");
}

VOID
CtxU64 (
  IN OUT INSTALLOS_CTX  *Ctx,
  IN     CONST CHAR8    *Key,
  IN     UINT64         Value
  )
{
  CHAR8  Num[24];

  CtxKey (Ctx, Key);
  AsciiSPrint (Num, sizeof (Num), "%lu", Value);
  CtxRaw (Ctx, Num);
}

/**
  Log lines go to the serial port only (machine-readable; the screen shows the human-readable steps).
**/
STATIC
VOID
SerialWrite (
  IN CONST CHAR8  *S
  )
{
  SerialPortWrite ((UINT8 *)S, AsciiStrLen (S));
}

VOID
LogEvent (
  IN CONST CHAR8    *Step,
  IN CONST CHAR8    *Err,
  IN EFI_STATUS     Status,
  IN INSTALLOS_CTX  *Ctx  OPTIONAL
  )
{
  CHAR8  Line[1280];
  CHAR8  Fw[96];
  CHAR8  Board[96];
  CHAR8  ErrJson[40];
  UINTN  N;

  if (ByaiJsonEscape (Fw, sizeof (Fw), 0, mFw) == (UINTN)-1) {
    AsciiStrCpyS (Fw, sizeof (Fw), "?");
  }

  if (ByaiJsonEscape (Board, sizeof (Board), 0, mBoard) == (UINTN)-1) {
    AsciiStrCpyS (Board, sizeof (Board), "?");
  }

  if (Err == NULL) {
    AsciiStrCpyS (ErrJson, sizeof (ErrJson), "null");
  } else {
    AsciiSPrint (ErrJson, sizeof (ErrJson), "\"%a\"", Err);
  }

  if (Ctx != NULL) {
    if (Ctx->Overflow) {
      CtxBegin (Ctx);
      CtxU64 (Ctx, "ctx_truncated", 1);
    }

    AsciiStrCatS (Ctx->Buf, sizeof (Ctx->Buf), "}");
  }

  N = AsciiSPrint (
        Line,
        sizeof (Line),
        "{\"v\":1,\"sid\":\"%a\",\"seq\":%u,\"t_ms\":%lu,\"fw\":\"%a\",\"board\":\"%a\",\"step\":\"%a\","
        "\"result\":\"%a\",\"err\":%a,\"efi_status\":\"0x%lx\",\"ctx\":%a}",
        mSid,
        mSeq++,
        ElapsedMs (),
        Fw,
        Board,
        Step,
        (Err == NULL) ? "OK" : "FAIL",
        ErrJson,
        (UINT64)Status,
        (Ctx != NULL) ? Ctx->Buf : "{}"
        );

  SerialWrite ("\r\nBYAI-LOG ");
  SerialWrite (Line);
  SerialWrite ("\r\n");

  if (mRingUsed + N + 1 <= sizeof (mRing)) {
    CopyMem (mRing + mRingUsed, Line, N);
    mRingUsed        += N;
    mRing[mRingUsed++] = '\n';
  } else {
    mRingDropped++;
  }
}

CONST CHAR8 *
LogRing (
  OUT UINTN  *Size
  )
{
  *Size = mRingUsed;
  return mRing;
}

CONST CHAR8 *
LogSid (
  VOID
  )
{
  return mSid;
}
