/** @file
  InstallOs network: connect drivers, find the NIC, wait for link, DHCP, and HTTP GET into memory.

  Launched from the boot menu nothing has run 'ifconfig', so the app connects the
  network drivers itself and sets the IPv4 policy to DHCP. The HTTP sequence follows
  ShellPkg's http command (BSD-2-Clause-Patent), as HttpProbe does.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "InstallOs.h"
#include <Library/HttpLib.h>
#include <Protocol/Http.h>
#include <Protocol/Ip4Config2.h>
#include <Protocol/A733Wifi.h>
#include <Protocol/ServiceBinding.h>
#include <Protocol/SimpleNetwork.h>

#define LINK_WAIT_MS    5000
#define DHCP_WAIT_MS    30000
#define NIC_MAX         8
#define HTTP_STEP_S     20
#define HTTP_CHUNK      (64 * 1024)

STATIC BOOLEAN     mTokenDone;
STATIC EFI_HANDLE  mNicHandle;     // the interface that got a DHCP lease; HTTP goes out through it
STATIC UINTN           mUse = NET_USE_ANY;     // which link the user chose on the Network screen
STATIC NET_ADDRESSING  mAddressing;            // .Manual FALSE: DHCP

VOID
NetChoose (
  IN UINTN                 Use,
  IN CONST NET_ADDRESSING  *Addressing
  )
{
  mUse = Use;
  CopyMem (&mAddressing, Addressing, sizeof (mAddressing));
}

/**
  The Wi-Fi interface's handle, or NULL (no Wi-Fi driver, or its chip is not up).
**/
STATIC
EFI_HANDLE
WifiNic (
  VOID
  )
{
  A733_WIFI_PROTOCOL  *Wifi;
  EFI_HANDLE          Nic;
  BOOLEAN             Connected;

  Nic = NULL;
  if (EFI_ERROR (gBS->LocateProtocol (&gA733WifiProtocolGuid, NULL, (VOID **)&Wifi)) ||
      EFI_ERROR (Wifi->GetStatus (Wifi, &Connected, &Nic, NULL)))
  {
    return NULL;
  }

  return Nic;
}

/**
  Give one interface the address the user typed (no DHCP). Ip receives the address as text.
**/
STATIC
EFI_STATUS
ManualOn (
  IN  EFI_HANDLE  Handle,
  IN  UINTN       Index,
  OUT CHAR8       *Ip,
  IN  UINTN       IpSize
  )
{
  EFI_STATUS                      Status;
  EFI_IP4_CONFIG2_PROTOCOL        *Cfg;
  EFI_IP4_CONFIG2_POLICY          Policy;
  EFI_IP4_CONFIG2_MANUAL_ADDRESS  Manual;
  EFI_IP4_CONFIG2_INTERFACE_INFO  *Info;
  UINTN                           Size;
  UINT64                          Start;
  BOOLEAN                         HaveIp;
  INSTALLOS_CTX                   Ctx;

  Start  = ElapsedMs ();
  Status = gBS->HandleProtocol (Handle, &gEfiIp4Config2ProtocolGuid, (VOID **)&Cfg);
  if (!EFI_ERROR (Status)) {
    Policy = Ip4Config2PolicyStatic;
    Status = Cfg->SetData (Cfg, Ip4Config2DataTypePolicy, sizeof (Policy), &Policy);
  }

  if (!EFI_ERROR (Status)) {
    CopyMem (&Manual.Address, mAddressing.Address, 4);
    CopyMem (&Manual.SubnetMask, mAddressing.Netmask, 4);
    Status = Cfg->SetData (Cfg, Ip4Config2DataTypeManualAddress, sizeof (Manual), &Manual);
    if (Status == EFI_NOT_READY) {
      Status = EFI_SUCCESS;                        // being set: the address shows up in the interface info below
    }
  }

  //
  // Wait for the address to be in place (the stack checks nobody else uses it), then the router and name server.
  //
  HaveIp = FALSE;
  while (!EFI_ERROR (Status) && !HaveIp && (ElapsedMs () - Start < 10000)) {
    Size = 0;
    Info = NULL;
    if (Cfg->GetData (Cfg, Ip4Config2DataTypeInterfaceInfo, &Size, NULL) == EFI_BUFFER_TOO_SMALL) {
      Info = AllocatePool (Size);
      if ((Info != NULL) && !EFI_ERROR (Cfg->GetData (Cfg, Ip4Config2DataTypeInterfaceInfo, &Size, Info))) {
        HaveIp = (BOOLEAN)(CompareMem (&Info->StationAddress, mAddressing.Address, 4) == 0);
      }

      if (Info != NULL) {
        FreePool (Info);
      }
    }

    if (!HaveIp) {
      gBS->Stall (100000);
    }
  }

  if (!EFI_ERROR (Status) && !HaveIp) {
    Status = EFI_TIMEOUT;
  }

  if (!EFI_ERROR (Status)) {
    Status = Cfg->SetData (Cfg, Ip4Config2DataTypeGateway, 4, mAddressing.Router);
  }

  if (!EFI_ERROR (Status)) {
    Status = Cfg->SetData (Cfg, Ip4Config2DataTypeDnsServer, 4, mAddressing.NameServer);
  }

  AsciiSPrint (Ip, IpSize, "%u.%u.%u.%u", mAddressing.Address[0], mAddressing.Address[1], mAddressing.Address[2], mAddressing.Address[3]);
  CtxBegin (&Ctx);
  CtxU64 (&Ctx, "nic", Index);
  CtxU64 (&Ctx, "ms", ElapsedMs () - Start);
  CtxStr (&Ctx, "ip", Ip);
  CtxStr (&Ctx, "addressing", "manual");
  LogEvent ("DHCP", EFI_ERROR (Status) ? "MANUAL_ADDRESS_FAILED" : NULL, Status, &Ctx);
  return Status;
}

STATIC
EFI_STATUS
DhcpOn (
  IN  EFI_HANDLE  Handle,
  IN  UINTN       Index,
  OUT CHAR8       *Ip,
  IN  UINTN       IpSize
  );

STATIC
VOID
EFIAPI
TokenDone (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  mTokenDone = TRUE;
}

STATIC
VOID
ConnectAll (
  VOID
  )
{
  EFI_HANDLE  *Handles;
  UINTN       Count;
  UINTN       Index;

  if (!EFI_ERROR (gBS->LocateHandleBuffer (AllHandles, NULL, NULL, &Count, &Handles))) {
    for (Index = 0; Index < Count; Index++) {
      gBS->ConnectController (Handles[Index], NULL, NULL, TRUE);
    }

    FreePool (Handles);
  }
}

/**
  Connect every driver, then wait up to WaitMs for any network interface that reports a link. Used before the Wi-Fi
  step: a board with a cable in does not need Wi-Fi.
**/
BOOLEAN
NetWiredLinkUp (
  IN UINTN  WaitMs
  )
{
  EFI_HANDLE                   *Handles;
  UINTN                        Count;
  UINTN                        I;
  EFI_SIMPLE_NETWORK_PROTOCOL  *Snp;
  UINT64                       Start;
  BOOLEAN                      Up;

  ConnectAll ();
  Start = ElapsedMs ();
  Up    = FALSE;
  do {
    if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleNetworkProtocolGuid, NULL, &Count, &Handles))) {
      for (I = 0; (I < Count) && !Up; I++) {
        if ((Handles[I] != WifiNic ()) &&
            !EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleNetworkProtocolGuid, (VOID **)&Snp)) &&
            Snp->Mode->MediaPresentSupported)
        {
          Snp->GetStatus (Snp, NULL, NULL);
          Up = Snp->Mode->MediaPresent;
        }
      }

      FreePool (Handles);
    }

    if (!Up) {
      gBS->Stall (100000);
    }
  } while (!Up && (ElapsedMs () - Start < WaitMs));

  return Up;
}

EFI_STATUS
NetBringUp (
  OUT EFI_HANDLE  *NicHandle
  )
{
  EFI_STATUS                   Status;
  EFI_HANDLE                   *Handles;
  UINTN                        Count;
  UINTN                        I;
  UINTN                        Linked;
  BOOLEAN                      Up[NIC_MAX];
  EFI_SIMPLE_NETWORK_PROTOCOL  *Snp;
  UINT64                       Start;
  INSTALLOS_CTX                Ctx;
  CHAR8                        Ip[16];

  //
  // NIC_DETECT
  //
  Start = ElapsedMs ();
  ConnectAll ();
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiIp4Config2ProtocolGuid, NULL, &Count, &Handles);
  CtxBegin (&Ctx);
  CtxU64 (&Ctx, "interfaces", EFI_ERROR (Status) ? 0 : Count);
  CtxU64 (&Ctx, "ms", ElapsedMs () - Start);
  if (EFI_ERROR (Status) || (Count == 0)) {
    LogEvent ("NIC_DETECT", "NO_NIC", EFI_ERROR (Status) ? Status : EFI_NOT_FOUND, &Ctx);
    return EFI_NOT_FOUND;
  }

  LogEvent ("NIC_DETECT", NULL, EFI_SUCCESS, &Ctx);
  if (Count > NIC_MAX) {
    Count = NIC_MAX;
  }

  //
  // LINK: wait until at least one interface reports a cable. An interface that cannot tell counts as linked.
  //
  Start = ElapsedMs ();
  while (TRUE) {
    Linked = 0;
    for (I = 0; I < Count; I++) {
      Up[I] = TRUE;
      if (!EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleNetworkProtocolGuid, (VOID **)&Snp)) &&
          Snp->Mode->MediaPresentSupported)
      {
        Snp->GetStatus (Snp, NULL, NULL);     // refreshes Mode->MediaPresent on most drivers
        Up[I] = Snp->Mode->MediaPresent;
      }

      //
      // The user's choice on the Network screen: only the cable, or only Wi-Fi.
      //
      if (((mUse == NET_USE_CABLE) && (Handles[I] == WifiNic ())) || ((mUse == NET_USE_WIFI) && (Handles[I] != WifiNic ()))) {
        Up[I] = FALSE;
      }

      Linked += Up[I] ? 1 : 0;
    }

    if ((Linked > 0) || (ElapsedMs () - Start > LINK_WAIT_MS)) {
      break;
    }

    gBS->Stall (50000);
  }

  CtxBegin (&Ctx);
  CtxU64 (&Ctx, "ms", ElapsedMs () - Start);
  CtxU64 (&Ctx, "linked", Linked);
  if (Linked == 0) {
    CtxStr (&Ctx, "msg", "no Ethernet link - check the cable");
    LogEvent ("LINK", "NO_LINK", EFI_NO_MEDIA, &Ctx);
    FreePool (Handles);
    return EFI_NO_MEDIA;
  }

  CtxStr (&Ctx, "link", "up");
  LogEvent ("LINK", NULL, EFI_SUCCESS, &Ctx);

  //
  // DHCP on each linked interface in turn; the first lease wins (a dock can bring a second adapter, and an
  // adapter can show a link it cannot use).
  //
  Status = EFI_TIMEOUT;
  for (I = 0; I < Count; I++) {
    if (!Up[I]) {
      continue;
    }

    Status = mAddressing.Manual ? ManualOn (Handles[I], I, Ip, sizeof (Ip)) : DhcpOn (Handles[I], I, Ip, sizeof (Ip));
    if (!EFI_ERROR (Status)) {
      *NicHandle = Handles[I];
      mNicHandle = Handles[I];
      break;
    }
  }

  FreePool (Handles);
  return Status;
}

/**
  Get a DHCP lease on one interface (Index is only for the log). Ip receives the address as text.
**/
STATIC
EFI_STATUS
DhcpOn (
  IN  EFI_HANDLE  Handle,
  IN  UINTN       Index,
  OUT CHAR8       *Ip,
  IN  UINTN       IpSize
  )
{
  EFI_STATUS                      Status;
  EFI_IP4_CONFIG2_PROTOCOL        *Cfg;
  EFI_IP4_CONFIG2_POLICY          Policy;
  EFI_IP4_CONFIG2_INTERFACE_INFO  *Info;
  UINTN                           Size;
  UINT64                          Start;
  BOOLEAN                         HaveIp;
  INSTALLOS_CTX                   Ctx;

  Start  = ElapsedMs ();
  Status = gBS->HandleProtocol (Handle, &gEfiIp4Config2ProtocolGuid, (VOID **)&Cfg);
  if (EFI_ERROR (Status)) {
    CtxBegin (&Ctx);
    CtxU64 (&Ctx, "nic", Index);
    LogEvent ("DHCP", "NO_IP4_CONFIG", Status, &Ctx);
    return Status;
  }

  Size   = sizeof (Policy);
  Status = Cfg->GetData (Cfg, Ip4Config2DataTypePolicy, &Size, &Policy);
  if (EFI_ERROR (Status) || (Policy != Ip4Config2PolicyDhcp)) {
    Policy = Ip4Config2PolicyDhcp;
    Cfg->SetData (Cfg, Ip4Config2DataTypePolicy, sizeof (Policy), &Policy);
  }

  HaveIp = FALSE;
  Ip[0]  = '\0';
  while (!HaveIp && (ElapsedMs () - Start < DHCP_WAIT_MS)) {
    Size   = 0;
    Info   = NULL;
    Status = Cfg->GetData (Cfg, Ip4Config2DataTypeInterfaceInfo, &Size, NULL);
    if (Status == EFI_BUFFER_TOO_SMALL) {
      Info = AllocatePool (Size);
      if ((Info != NULL) && !EFI_ERROR (Cfg->GetData (Cfg, Ip4Config2DataTypeInterfaceInfo, &Size, Info))) {
        if ((Info->StationAddress.Addr[0] | Info->StationAddress.Addr[1] |
             Info->StationAddress.Addr[2] | Info->StationAddress.Addr[3]) != 0)
        {
          HaveIp = TRUE;
          AsciiSPrint (
            Ip,
            IpSize,
            "%u.%u.%u.%u",
            Info->StationAddress.Addr[0],
            Info->StationAddress.Addr[1],
            Info->StationAddress.Addr[2],
            Info->StationAddress.Addr[3]
            );
        }
      }

      if (Info != NULL) {
        FreePool (Info);
      }
    }

    if (!HaveIp) {
      gBS->Stall (100000);
    }
  }

  CtxBegin (&Ctx);
  CtxU64 (&Ctx, "nic", Index);
  CtxU64 (&Ctx, "ms", ElapsedMs () - Start);
  if (!HaveIp) {
    CtxStr (&Ctx, "msg", "no DHCP lease");
    LogEvent ("DHCP", "DHCP_TIMEOUT", EFI_TIMEOUT, &Ctx);
    return EFI_TIMEOUT;
  }

  CtxStr (&Ctx, "ip", Ip);
  LogEvent ("DHCP", NULL, EFI_SUCCESS, &Ctx);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
WaitToken (
  IN EFI_HTTP_PROTOCOL  *Http
  )
{
  UINT64  Start;

  Start = ElapsedMs ();
  while (!mTokenDone) {
    Http->Poll (Http);
    if (ElapsedMs () - Start > HTTP_STEP_S * 1000) {
      return EFI_TIMEOUT;
    }
  }

  return EFI_SUCCESS;
}

STATIC
VOID
UrlToAscii (
  IN  CHAR16  *Url,
  OUT CHAR8   *Out,
  IN  UINTN   OutSize
  )
{
  UINTN  N;

  for (N = 0; (N + 1 < OutSize) && (Url[N] != L'\0'); N++) {
    Out[N] = (Url[N] < 0x80) ? (CHAR8)Url[N] : '?';
  }

  Out[N] = '\0';
}

EFI_STATUS
HttpGetToMemory (
  IN  CHAR16       *Url,
  IN  UINT64       RangeStart,
  IN  UINT64       RangeLength,
  OUT UINT8        *Buf,
  IN  UINTN        BufSize,
  OUT UINTN        *Got,
  IN  CONST CHAR8  *Step  OPTIONAL
  )
{
  EFI_STATUS                    Status;
  EFI_HANDLE                    *Handles;
  UINTN                         HandleCount;
  EFI_SERVICE_BINDING_PROTOCOL  *HttpSb;
  EFI_HANDLE                    Child;
  EFI_HTTP_PROTOCOL             *Http;
  EFI_HTTP_CONFIG_DATA          Config;
  EFI_HTTPv4_ACCESS_POINT       Ipv4Node;
  EFI_HTTP_REQUEST_DATA         ReqData;
  EFI_HTTP_HEADER               ReqHeaders[4];
  CHAR8                         RangeValue[48];
  EFI_HTTP_MESSAGE              ReqMsg;
  EFI_HTTP_TOKEN                ReqToken;
  EFI_HTTP_RESPONSE_DATA        RespData;
  EFI_HTTP_MESSAGE              RespMsg;
  EFI_HTTP_TOKEN                RespToken;
  EFI_HTTP_HEADER               *LenHdr;
  CHAR8                         UrlA[INSTALLOS_URL_MAX];
  CHAR8                         Host[128];
  CHAR8                         *P;
  UINTN                         N;
  UINTN                         ContentLength;
  UINTN                         Calls;
  UINT64                        Start;
  CONST CHAR8                   *Err;
  INSTALLOS_CTX                 Ctx;

  *Got          = 0;
  Child         = NULL;
  HttpSb        = NULL;
  Http          = NULL;
  Err           = NULL;
  ContentLength = 0;
  Calls         = 0;
  Start         = ElapsedMs ();
  ReqToken.Event  = NULL;
  RespToken.Event = NULL;
  UrlToAscii (Url, UrlA, sizeof (UrlA));

  //
  // Host header from "http://host[:port]/..."
  //
  P = AsciiStrStr (UrlA, "://");
  P = (P != NULL) ? P + 3 : UrlA;
  for (N = 0; (N + 1 < sizeof (Host)) && (P[N] != '\0') && (P[N] != '/'); N++) {
    Host[N] = P[N];
  }

  Host[N] = '\0';

  //
  // The HTTP service of the interface that got the lease (NetBringUp); the first one only if that is unknown.
  //
  Status = EFI_NOT_FOUND;
  if (mNicHandle != NULL) {
    Status = gBS->HandleProtocol (mNicHandle, &gEfiHttpServiceBindingProtocolGuid, (VOID **)&HttpSb);
  }

  if (EFI_ERROR (Status)) {
    Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiHttpServiceBindingProtocolGuid, NULL, &HandleCount, &Handles);
    if (EFI_ERROR (Status) || (HandleCount == 0)) {
      Err = "HTTP_CONNECT";
      goto Done;
    }

    Status = gBS->HandleProtocol (Handles[0], &gEfiHttpServiceBindingProtocolGuid, (VOID **)&HttpSb);
    FreePool (Handles);
  }

  if (!EFI_ERROR (Status)) {
    Status = HttpSb->CreateChild (HttpSb, &Child);
  }

  if (!EFI_ERROR (Status)) {
    Status = gBS->HandleProtocol (Child, &gEfiHttpProtocolGuid, (VOID **)&Http);
  }

  if (!EFI_ERROR (Status)) {
    ZeroMem (&Ipv4Node, sizeof (Ipv4Node));
    Ipv4Node.UseDefaultAddress = TRUE;
    ZeroMem (&Config, sizeof (Config));
    Config.HttpVersion          = HttpVersion11;
    Config.TimeOutMillisec      = HTTP_STEP_S * 1000;
    Config.LocalAddressIsIPv6   = FALSE;
    Config.AccessPoint.IPv4Node = &Ipv4Node;
    Status                      = Http->Configure (Http, &Config);
  }

  if (EFI_ERROR (Status)) {
    Err = "HTTP_CONNECT";
    goto Done;
  }

  ReqHeaders[0].FieldName  = "Host";
  ReqHeaders[0].FieldValue = Host;
  ReqHeaders[1].FieldName  = "User-Agent";
  ReqHeaders[1].FieldValue = "edk2-a733-InstallOs/0.1";
  ReqHeaders[2].FieldName  = "Accept";
  ReqHeaders[2].FieldValue = "*/*";
  ReqHeaders[3].FieldName  = "Range";
  ReqHeaders[3].FieldValue = RangeValue;
  if (RangeLength != 0) {
    AsciiSPrint (RangeValue, sizeof (RangeValue), "bytes=%lu-%lu", RangeStart, RangeStart + RangeLength - 1);
  }

  ReqData.Method = HttpMethodGet;
  ReqData.Url    = Url;
  ZeroMem (&ReqMsg, sizeof (ReqMsg));
  ReqMsg.Data.Request = &ReqData;
  ReqMsg.HeaderCount  = (RangeLength != 0) ? 4 : 3;
  ReqMsg.Headers      = ReqHeaders;
  ZeroMem (&ReqToken, sizeof (ReqToken));
  ReqToken.Message = &ReqMsg;
  Status           = gBS->CreateEvent (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, TokenDone, NULL, &ReqToken.Event);
  if (!EFI_ERROR (Status)) {
    mTokenDone = FALSE;
    Status     = Http->Request (Http, &ReqToken);
  }

  if (!EFI_ERROR (Status)) {
    Status = WaitToken (Http);
  }

  if (!EFI_ERROR (Status)) {
    Status = ReqToken.Status;
  }

  if (EFI_ERROR (Status)) {
    Err = (Status == EFI_TIMEOUT) ? "TIMEOUT" : "HTTP_CONNECT";
    goto Done;
  }

  ZeroMem (&RespData, sizeof (RespData));
  RespData.StatusCode = HTTP_STATUS_UNSUPPORTED_STATUS;
  ZeroMem (&RespToken, sizeof (RespToken));
  RespToken.Message = &RespMsg;
  Status            = gBS->CreateEvent (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, TokenDone, NULL, &RespToken.Event);
  if (EFI_ERROR (Status)) {
    Err = "HTTP_CONNECT";
    goto Done;
  }

  for ( ; ;) {
    //
    // Never ask for more than the space left in the caller's buffer.
    //
    ZeroMem (&RespMsg, sizeof (RespMsg));
    RespMsg.Data.Response = (Calls == 0) ? &RespData : NULL;
    RespMsg.BodyLength    = MIN (BufSize - *Got, (UINTN)HTTP_CHUNK);
    RespMsg.Body          = Buf + *Got;
    if (RespMsg.BodyLength == 0) {
      Status = EFI_BAD_BUFFER_SIZE;
      Err    = "TOO_LARGE";
      break;
    }

    RespToken.Status = EFI_SUCCESS;
    mTokenDone       = FALSE;
    Status           = Http->Response (Http, &RespToken);
    if (!EFI_ERROR (Status)) {
      Status = WaitToken (Http);
    }

    if (!EFI_ERROR (Status)) {
      Status = RespToken.Status;
    }

    if (EFI_ERROR (Status)) {
      Http->Cancel (Http, &RespToken);
      Err = (Status == EFI_TIMEOUT) ? "TIMEOUT" : "HTTP_CONNECT";
      break;
    }

    if (Calls == 0) {
      LenHdr = HttpFindHeader (RespMsg.HeaderCount, RespMsg.Headers, "Content-Length");
      if (LenHdr != NULL) {
        ContentLength = AsciiStrDecimalToUintn (LenHdr->FieldValue);
      }

      if (RespMsg.Headers != NULL) {
        HttpFreeHeaderFields (RespMsg.Headers, RespMsg.HeaderCount);
      }

      if (RespData.StatusCode != ((RangeLength != 0) ? HTTP_STATUS_206_PARTIAL_CONTENT : HTTP_STATUS_200_OK)) {
        Status = EFI_NOT_FOUND;
        Err    = "HTTP_STATUS";                // includes a server that ignored the Range header (200)
        break;
      }

      if ((RangeLength != 0) && (ContentLength != RangeLength)) {
        Status = EFI_PROTOCOL_ERROR;
        Err    = "RANGE_MISMATCH";
        break;
      }

      if (ContentLength == 0) {
        Status = EFI_PROTOCOL_ERROR;
        Err    = "NO_LENGTH";
        break;
      }

      if (ContentLength > BufSize) {
        Status = EFI_BAD_BUFFER_SIZE;
        Err    = "TOO_LARGE";
        break;
      }
    }

    Calls++;
    *Got += MIN (RespMsg.BodyLength, BufSize - *Got);
    if (*Got >= ContentLength) {
      break;
    }
  }

Done:
  if (RespToken.Event != NULL) {
    gBS->CloseEvent (RespToken.Event);
  }

  if (ReqToken.Event != NULL) {
    gBS->CloseEvent (ReqToken.Event);
  }

  if ((Child != NULL) && (HttpSb != NULL)) {
    HttpSb->DestroyChild (HttpSb, Child);
  }

  if ((Step != NULL) || (Err != NULL)) {             // block fetches log only failures here; the caller logs the rest
    CtxBegin (&Ctx);
    CtxStr (&Ctx, "url", UrlA);
    if (RangeLength != 0) {
      CtxU64 (&Ctx, "range_start", RangeStart);
      CtxU64 (&Ctx, "range_length", RangeLength);
    }

    CtxU64 (&Ctx, "bytes", *Got);
    CtxU64 (&Ctx, "content_length", ContentLength);
    CtxU64 (&Ctx, "ms", ElapsedMs () - Start);
    LogEvent ((Step != NULL) ? Step : "BLOCK_FETCH", Err, (Err == NULL) ? EFI_SUCCESS : Status, &Ctx);
  }

  return (Err == NULL) ? EFI_SUCCESS : (EFI_ERROR (Status) ? Status : EFI_DEVICE_ERROR);
}
