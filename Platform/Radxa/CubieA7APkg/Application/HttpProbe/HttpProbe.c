/** @file
  HttpProbe - download over the firmware's HTTP stack into memory, hashing as it streams.

  This is the fetch core the OS installer will use (docs/ports/OS-INSTALLER-PLAN.md,
  milestone 2): HttpDxe GET -> body chunks -> SHA-256 per stream, no file system
  writes. Prints HTTP status, size, elapsed time, throughput and the digest, and
  compares it with an expected digest when one is given.

  Usage:  HttpProbe.efi <url> [expected-sha256-hex]

  Run after 'ifconfig -s eth0 dhcp' so the default IPv4 address is configured.
  Dev harness only, not part of the firmware volume.

  The EFI_HTTP_PROTOCOL call sequence follows ShellPkg's http command
  (ShellPkg/DynamicCommand/HttpDynamicCommand/Http.c, BSD-2-Clause-Patent).

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseCryptLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/HttpLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/Http.h>
#include <Protocol/ServiceBinding.h>
#include <Protocol/ShellParameters.h>

#define CHUNK_SIZE      (256 * 1024)
#define STEP_TIMEOUT_S  20

STATIC BOOLEAN  mDone;

STATIC
VOID
EFIAPI
TokenDone (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  mDone = TRUE;
}

/**
  Poll the HTTP instance until the token's event fires, or STEP_TIMEOUT_S passes.
**/
STATIC
EFI_STATUS
WaitToken (
  IN EFI_HTTP_PROTOCOL  *Http
  )
{
  UINT64  Start;
  UINT64  LimitNs;

  Start   = GetPerformanceCounter ();
  LimitNs = MultU64x32 (1000000000ULL, STEP_TIMEOUT_S);
  while (!mDone) {
    Http->Poll (Http);
    if (GetTimeInNanoSecond (GetPerformanceCounter () - Start) > LimitNs) {
      return EFI_TIMEOUT;
    }
  }

  return EFI_SUCCESS;
}

/**
  "http://host[:port]/path" -> ASCII host[:port] for the Host header.
**/
STATIC
VOID
HostFromUrl (
  IN  CHAR16  *Url,
  OUT CHAR8   *Host,
  IN  UINTN   HostSize
  )
{
  CHAR16  *P;
  UINTN   N;

  P = StrStr (Url, L"://");
  P = (P != NULL) ? P + 3 : Url;
  for (N = 0; (N + 1 < HostSize) && (P[N] != L'\0') && (P[N] != L'/'); N++) {
    Host[N] = (CHAR8)P[N];
  }

  Host[N] = '\0';
}

STATIC
UINT8
HexNibble (
  IN CHAR16  C
  )
{
  if ((C >= L'0') && (C <= L'9')) {
    return (UINT8)(C - L'0');
  }

  if ((C >= L'a') && (C <= L'f')) {
    return (UINT8)(C - L'a' + 10);
  }

  if ((C >= L'A') && (C <= L'F')) {
    return (UINT8)(C - L'A' + 10);
  }

  return 0xFF;
}

EFI_STATUS
EFIAPI
HttpProbeMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                     Status;
  EFI_SHELL_PARAMETERS_PROTOCOL  *Params;
  CHAR16                         *Url;
  CHAR16                         *Expect;
  EFI_HANDLE                     *Handles;
  UINTN                          HandleCount;
  EFI_SERVICE_BINDING_PROTOCOL   *HttpSb;
  EFI_HANDLE                     Child;
  EFI_HTTP_PROTOCOL              *Http;
  EFI_HTTP_CONFIG_DATA           Config;
  EFI_HTTPv4_ACCESS_POINT        Ipv4Node;
  EFI_HTTP_REQUEST_DATA          ReqData;
  EFI_HTTP_HEADER                ReqHeaders[3];
  EFI_HTTP_MESSAGE               ReqMsg;
  EFI_HTTP_TOKEN                 ReqToken;
  EFI_HTTP_RESPONSE_DATA         RespData;
  EFI_HTTP_MESSAGE               RespMsg;
  EFI_HTTP_TOKEN                 RespToken;
  EFI_HTTP_HEADER                *Len;
  CHAR8                          Host[128];
  UINT8                          *Buf;
  VOID                           *Sha;
  UINT8                          Digest[SHA256_DIGEST_SIZE];
  UINT8                          Want[SHA256_DIGEST_SIZE];
  UINTN                          ContentLength;
  UINT64                         Received;
  UINT64                         T0;
  UINT64                         ElapsedUs;
  UINTN                          Index;
  UINTN                          Chunks;
  BOOLEAN                        HaveWant;
  UINT8                          Hi;
  UINT8                          Lo;
  UINT64                         Rem;
  UINT64                         MbInt;
  UINT64                         MbFrac;

  Child   = NULL;
  Http    = NULL;
  Handles = NULL;
  Buf     = NULL;
  Sha     = NULL;

  Status = gBS->HandleProtocol (ImageHandle, &gEfiShellParametersProtocolGuid, (VOID **)&Params);
  if (EFI_ERROR (Status) || (Params->Argc < 2)) {
    Print (L"HttpProbe: usage: HttpProbe.efi <url> [expected-sha256-hex]\n");
    return EFI_INVALID_PARAMETER;
  }

  Url      = Params->Argv[1];
  Expect   = (Params->Argc > 2) ? Params->Argv[2] : NULL;
  HaveWant = FALSE;
  if ((Expect != NULL) && (StrLen (Expect) == 2 * SHA256_DIGEST_SIZE)) {
    HaveWant = TRUE;
    for (Index = 0; Index < SHA256_DIGEST_SIZE; Index++) {
      Hi = HexNibble (Expect[2 * Index]);
      Lo = HexNibble (Expect[2 * Index + 1]);
      if ((Hi > 15) || (Lo > 15)) {
        HaveWant = FALSE;
        break;
      }

      Want[Index] = (UINT8)((Hi << 4) | Lo);
    }
  }

  //
  // 1. HTTP child on the first NIC that offers the HTTP service binding.
  //
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiHttpServiceBindingProtocolGuid, NULL, &HandleCount, &Handles);
  Print (L"HttpProbe: HTTP service binding handles: %u (%r)\n", (UINT32)HandleCount, Status);
  if (EFI_ERROR (Status) || (HandleCount == 0)) {
    return EFI_NOT_FOUND;
  }

  Status = gBS->HandleProtocol (Handles[0], &gEfiHttpServiceBindingProtocolGuid, (VOID **)&HttpSb);
  if (!EFI_ERROR (Status)) {
    Status = HttpSb->CreateChild (HttpSb, &Child);
  }

  if (!EFI_ERROR (Status)) {
    Status = gBS->HandleProtocol (Child, &gEfiHttpProtocolGuid, (VOID **)&Http);
  }

  if (EFI_ERROR (Status)) {
    Print (L"HttpProbe: cannot create HTTP child: %r\n", Status);
    goto Exit;
  }

  ZeroMem (&Ipv4Node, sizeof (Ipv4Node));
  Ipv4Node.UseDefaultAddress = TRUE;
  ZeroMem (&Config, sizeof (Config));
  Config.HttpVersion             = HttpVersion11;
  Config.TimeOutMillisec         = STEP_TIMEOUT_S * 1000;
  Config.LocalAddressIsIPv6      = FALSE;
  Config.AccessPoint.IPv4Node    = &Ipv4Node;
  Status                         = Http->Configure (Http, &Config);
  Print (L"HttpProbe: Configure %r\n", Status);
  if (EFI_ERROR (Status)) {
    goto Exit;
  }

  Buf = AllocatePool (CHUNK_SIZE);
  Sha = AllocatePool (Sha256GetContextSize ());
  if ((Buf == NULL) || (Sha == NULL) || !Sha256Init (Sha)) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Exit;
  }

  //
  // 2. GET request.
  //
  HostFromUrl (Url, Host, sizeof (Host));
  ReqHeaders[0].FieldName  = "Host";
  ReqHeaders[0].FieldValue = Host;
  ReqHeaders[1].FieldName  = "User-Agent";
  ReqHeaders[1].FieldValue = "edk2-a733-HttpProbe/0.1";
  ReqHeaders[2].FieldName  = "Accept";
  ReqHeaders[2].FieldValue = "*/*";
  ReqData.Method           = HttpMethodGet;
  ReqData.Url              = Url;
  ZeroMem (&ReqMsg, sizeof (ReqMsg));
  ReqMsg.Data.Request = &ReqData;
  ReqMsg.HeaderCount  = ARRAY_SIZE (ReqHeaders);
  ReqMsg.Headers      = ReqHeaders;
  ZeroMem (&ReqToken, sizeof (ReqToken));
  ReqToken.Message = &ReqMsg;
  Status           = gBS->CreateEvent (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, TokenDone, NULL, &ReqToken.Event);
  if (EFI_ERROR (Status)) {
    goto Exit;
  }

  T0     = GetPerformanceCounter ();
  mDone  = FALSE;
  Status = Http->Request (Http, &ReqToken);
  if (!EFI_ERROR (Status)) {
    Status = WaitToken (Http);
  }

  if (!EFI_ERROR (Status)) {
    Status = ReqToken.Status;
  }

  gBS->CloseEvent (ReqToken.Event);
  Print (L"HttpProbe: GET %s -> request %r\n", Url, Status);
  if (EFI_ERROR (Status)) {
    goto Exit;
  }

  //
  // 3. Response headers (the first call may also carry the start of the body),
  //    then body chunks until Content-Length bytes have been hashed.
  //
  ContentLength = 0;
  Received      = 0;
  Chunks        = 0;
  ZeroMem (&RespData, sizeof (RespData));
  RespData.StatusCode = HTTP_STATUS_UNSUPPORTED_STATUS;
  ZeroMem (&RespToken, sizeof (RespToken));
  RespToken.Message = &RespMsg;
  Status            = gBS->CreateEvent (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, TokenDone, NULL, &RespToken.Event);
  if (EFI_ERROR (Status)) {
    goto Exit;
  }

  for ( ; ;) {
    ZeroMem (&RespMsg, sizeof (RespMsg));
    RespMsg.Data.Response = (Chunks == 0) ? &RespData : NULL;
    RespMsg.BodyLength    = CHUNK_SIZE;
    RespMsg.Body          = Buf;
    RespToken.Status      = EFI_SUCCESS;
    mDone                 = FALSE;

    Status = Http->Response (Http, &RespToken);
    if (!EFI_ERROR (Status)) {
      Status = WaitToken (Http);
    }

    if (!EFI_ERROR (Status)) {
      Status = RespToken.Status;
    }

    if (EFI_ERROR (Status)) {
      Print (
        L"HttpProbe: response failed after %lu bytes, %lu ms: %r\n",
        Received,
        DivU64x32 (GetTimeInNanoSecond (GetPerformanceCounter () - T0), 1000000),
        Status
        );
      Http->Cancel (Http, &RespToken);
      break;
    }

    if (Chunks == 0) {
      Len = HttpFindHeader (RespMsg.HeaderCount, RespMsg.Headers, "Content-Length");
      if (Len != NULL) {
        ContentLength = AsciiStrDecimalToUintn (Len->FieldValue);
      }

      Print (
        L"HttpProbe: HTTP status %a, Content-Length %u, %u headers\n",
        (RespData.StatusCode == HTTP_STATUS_200_OK) ? "200 OK" : "not 200",
        (UINT32)ContentLength,
        (UINT32)RespMsg.HeaderCount
        );
      if (RespMsg.Headers != NULL) {
        HttpFreeHeaderFields (RespMsg.Headers, RespMsg.HeaderCount);
      }

      if ((RespData.StatusCode != HTTP_STATUS_200_OK) || (ContentLength == 0)) {
        Status = EFI_PROTOCOL_ERROR;
        break;
      }
    }

    Chunks++;
    if (RespMsg.BodyLength > 0) {
      Sha256Update (Sha, Buf, RespMsg.BodyLength);
      if ((Received >> 24) != ((Received + RespMsg.BodyLength) >> 24)) {
        Print (
          L"HttpProbe: %lu MiB at %lu ms\n",
          (Received + RespMsg.BodyLength) >> 20,
          DivU64x32 (GetTimeInNanoSecond (GetPerformanceCounter () - T0), 1000000)
          );
      }

      Received += RespMsg.BodyLength;
    }

    if (Received >= ContentLength) {
      break;
    }
  }

  ElapsedUs = DivU64x32 (GetTimeInNanoSecond (GetPerformanceCounter () - T0), 1000);
  gBS->CloseEvent (RespToken.Event);
  if (EFI_ERROR (Status)) {
    goto Exit;
  }

  Sha256Final (Sha, Digest);
  MbInt  = 0;
  MbFrac = 0;
  if (ElapsedUs != 0) {
    MbInt  = DivU64x64Remainder (Received, ElapsedUs, &Rem);           // bytes per microsecond = MB/s
    MbFrac = DivU64x64Remainder (MultU64x32 (Rem, 100), ElapsedUs, NULL);
  }

  Print (
    L"HttpProbe: received %lu of %u bytes in %lu.%03lu s = %lu.%02lu MB/s (%u Response calls)\n",
    Received,
    (UINT32)ContentLength,
    DivU64x32 (ElapsedUs, 1000000),
    DivU64x32 (ElapsedUs % 1000000, 1000),
    MbInt,
    MbFrac,
    (UINT32)Chunks
    );
  Print (L"HttpProbe: sha256 ");
  for (Index = 0; Index < SHA256_DIGEST_SIZE; Index++) {
    Print (L"%02x", Digest[Index]);
  }

  Print (L"\n");
  if (HaveWant) {
    Print (L"HttpProbe: digest %a the expected value\n", (CompareMem (Digest, Want, SHA256_DIGEST_SIZE) == 0) ? "MATCHES" : "DOES NOT MATCH");
  }

Exit:
  if (Child != NULL) {
    HttpSb->DestroyChild (HttpSb, Child);
  }

  if (Handles != NULL) {
    FreePool (Handles);
  }

  if (Buf != NULL) {
    FreePool (Buf);
  }

  if (Sha != NULL) {
    FreePool (Sha);
  }

  Print (L"HttpProbe: finished (%r)\n", Status);
  return EFI_SUCCESS;
}
