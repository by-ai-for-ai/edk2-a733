// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  EFI_SIMPLE_NETWORK_PROTOCOL for the AIC8800D80: Ethernet frames in and out of the chip's FullMAC data path.
  MediaPresent follows the link: TRUE only while joined with keys in place. Transmit is synchronous, so a sent
  buffer is handed back by the next GetStatus. Every entry point runs at TPL_CALLBACK.
**/

#include "Aic8800Dxe.h"

STATIC VOID   *mTxDone[AIC_TXQ_DEPTH];
STATIC UINTN  mTxDoneCount;

STATIC EFI_STATUS
EFIAPI
SnpStart (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *This
  )
{
  if (This->Mode->State != EfiSimpleNetworkStopped) {
    return EFI_ALREADY_STARTED;
  }

  This->Mode->State = EfiSimpleNetworkStarted;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
SnpStop (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *This
  )
{
  if (This->Mode->State == EfiSimpleNetworkStopped) {
    return EFI_NOT_STARTED;
  }

  This->Mode->State = EfiSimpleNetworkStopped;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
SnpInitialize (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *This,
  IN UINTN                        ExtraRxBufferSize  OPTIONAL,
  IN UINTN                        ExtraTxBufferSize  OPTIONAL
  )
{
  if (This->Mode->State == EfiSimpleNetworkStopped) {
    return EFI_NOT_STARTED;
  }

  This->Mode->State = EfiSimpleNetworkInitialized;
  mTxDoneCount      = 0;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
SnpReset (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *This,
  IN BOOLEAN                      ExtendedVerification
  )
{
  if (This->Mode->State != EfiSimpleNetworkInitialized) {
    return (This->Mode->State == EfiSimpleNetworkStopped) ? EFI_NOT_STARTED : EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
SnpShutdown (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *This
  )
{
  if (This->Mode->State != EfiSimpleNetworkInitialized) {
    return (This->Mode->State == EfiSimpleNetworkStopped) ? EFI_NOT_STARTED : EFI_DEVICE_ERROR;
  }

  This->Mode->State = EfiSimpleNetworkStarted;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
SnpReceiveFilters (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *This,
  IN UINT32                       Enable,
  IN UINT32                       Disable,
  IN BOOLEAN                      ResetMCastFilter,
  IN UINTN                        MCastFilterCnt   OPTIONAL,
  IN EFI_MAC_ADDRESS              *MCastFilter     OPTIONAL
  )
{
  if (This->Mode->State != EfiSimpleNetworkInitialized) {
    return (This->Mode->State == EfiSimpleNetworkStopped) ? EFI_NOT_STARTED : EFI_DEVICE_ERROR;
  }

  if (((Enable | Disable) & ~This->Mode->ReceiveFilterMask) != 0) {
    return EFI_INVALID_PARAMETER;
  }

  //
  // The chip already filters by address; the setting is recorded so callers see what they asked for.
  //
  This->Mode->ReceiveFilterSetting = (This->Mode->ReceiveFilterSetting | Enable) & ~Disable;
  if (ResetMCastFilter) {
    This->Mode->MCastFilterCount = 0;
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
SnpStationAddress (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *This,
  IN BOOLEAN                      Reset,
  IN EFI_MAC_ADDRESS              *New  OPTIONAL
  )
{
  return EFI_UNSUPPORTED;
}

STATIC EFI_STATUS
EFIAPI
SnpStatistics (
  IN     EFI_SIMPLE_NETWORK_PROTOCOL  *This,
  IN     BOOLEAN                      Reset,
  IN OUT UINTN                        *StatisticsSize  OPTIONAL,
  OUT    EFI_NETWORK_STATISTICS       *StatisticsTable OPTIONAL
  )
{
  return EFI_UNSUPPORTED;
}

STATIC EFI_STATUS
EFIAPI
SnpMCastIpToMac (
  IN  EFI_SIMPLE_NETWORK_PROTOCOL  *This,
  IN  BOOLEAN                      IPv6,
  IN  EFI_IP_ADDRESS               *IP,
  OUT EFI_MAC_ADDRESS              *MAC
  )
{
  if ((IP == NULL) || (MAC == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (MAC, sizeof (*MAC));
  if (IPv6) {
    MAC->Addr[0] = 0x33;
    MAC->Addr[1] = 0x33;
    CopyMem (MAC->Addr + 2, &IP->v6.Addr[12], 4);
  } else {
    MAC->Addr[0] = 0x01;
    MAC->Addr[1] = 0x00;
    MAC->Addr[2] = 0x5E;
    MAC->Addr[3] = IP->v4.Addr[1] & 0x7F;
    MAC->Addr[4] = IP->v4.Addr[2];
    MAC->Addr[5] = IP->v4.Addr[3];
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
SnpNvData (
  IN     EFI_SIMPLE_NETWORK_PROTOCOL  *This,
  IN     BOOLEAN                      ReadWrite,
  IN     UINTN                        Offset,
  IN     UINTN                        BufferSize,
  IN OUT VOID                         *Buffer
  )
{
  return EFI_UNSUPPORTED;
}

STATIC EFI_STATUS
EFIAPI
SnpGetStatus (
  IN  EFI_SIMPLE_NETWORK_PROTOCOL  *This,
  OUT UINT32                       *InterruptStatus  OPTIONAL,
  OUT VOID                         **TxBuf           OPTIONAL
  )
{
  EFI_TPL  OldTpl;

  if (This->Mode->State != EfiSimpleNetworkInitialized) {
    return (This->Mode->State == EfiSimpleNetworkStopped) ? EFI_NOT_STARTED : EFI_DEVICE_ERROR;
  }

  OldTpl = gBS->RaiseTPL (TPL_CALLBACK);
  AicPoll ();
  if (InterruptStatus != NULL) {
    *InterruptStatus = AicRxPending () ? EFI_SIMPLE_NETWORK_RECEIVE_INTERRUPT : 0;
  }

  if (TxBuf != NULL) {
    *TxBuf = NULL;
    if (mTxDoneCount != 0) {
      *TxBuf = mTxDone[0];
      CopyMem (&mTxDone[0], &mTxDone[1], (mTxDoneCount - 1) * sizeof (mTxDone[0]));
      mTxDoneCount--;
    }
  }

  gBS->RestoreTPL (OldTpl);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
SnpTransmit (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *This,
  IN UINTN                        HeaderSize,
  IN UINTN                        BufferSize,
  IN VOID                         *Buffer,
  IN EFI_MAC_ADDRESS              *SrcAddr   OPTIONAL,
  IN EFI_MAC_ADDRESS              *DestAddr  OPTIONAL,
  IN UINT16                       *Protocol  OPTIONAL
  )
{
  UINT8       *Eth;
  EFI_TPL     OldTpl;
  EFI_STATUS  Status;

  if (This->Mode->State != EfiSimpleNetworkInitialized) {
    return (This->Mode->State == EfiSimpleNetworkStopped) ? EFI_NOT_STARTED : EFI_DEVICE_ERROR;
  }

  if ((Buffer == NULL) || (BufferSize < 14) || (BufferSize > 14 + 1500)) {
    return (BufferSize > 14 + 1500) ? EFI_BUFFER_TOO_SMALL : EFI_INVALID_PARAMETER;
  }

  Eth = (UINT8 *)Buffer;
  if (HeaderSize != 0) {
    if ((HeaderSize != 14) || (DestAddr == NULL) || (Protocol == NULL)) {
      return EFI_INVALID_PARAMETER;
    }

    CopyMem (Eth, DestAddr, 6);
    CopyMem (Eth + 6, (SrcAddr != NULL) ? (UINT8 *)SrcAddr : gAicMac, 6);
    Eth[12] = (UINT8)(*Protocol >> 8);
    Eth[13] = (UINT8)*Protocol;
  }

  if (!gAicLinkUp) {
    return EFI_NOT_READY;
  }

  OldTpl = gBS->RaiseTPL (TPL_CALLBACK);
  if (mTxDoneCount == AIC_TXQ_DEPTH) {
    gBS->RestoreTPL (OldTpl);
    return EFI_NOT_READY;
  }

  AicPsWake ();
  Status = AicSendEthernet (Eth, BufferSize);
  if (!EFI_ERROR (Status)) {
    mTxDone[mTxDoneCount++] = Buffer;
  }

  gBS->RestoreTPL (OldTpl);
  return EFI_ERROR (Status) ? EFI_NOT_READY : EFI_SUCCESS;
}

STATIC EFI_STATUS
EFIAPI
SnpReceive (
  IN     EFI_SIMPLE_NETWORK_PROTOCOL  *This,
  OUT    UINTN                        *HeaderSize  OPTIONAL,
  IN OUT UINTN                        *BufferSize,
  OUT    VOID                         *Buffer,
  OUT    EFI_MAC_ADDRESS              *SrcAddr     OPTIONAL,
  OUT    EFI_MAC_ADDRESS              *DestAddr    OPTIONAL,
  OUT    UINT16                       *Protocol    OPTIONAL
  )
{
  EFI_TPL  OldTpl;
  UINTN    Len;
  UINT8    *Eth;

  if (This->Mode->State != EfiSimpleNetworkInitialized) {
    return (This->Mode->State == EfiSimpleNetworkStopped) ? EFI_NOT_STARTED : EFI_DEVICE_ERROR;
  }

  if ((BufferSize == NULL) || (Buffer == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  OldTpl = gBS->RaiseTPL (TPL_CALLBACK);
  if (!AicRxPending ()) {
    AicPoll ();
  }

  Len = *BufferSize;
  if (!AicRxDequeue ((UINT8 *)Buffer, &Len)) {
    gBS->RestoreTPL (OldTpl);
    if (Len > *BufferSize) {
      *BufferSize = Len;
      return EFI_BUFFER_TOO_SMALL;
    }

    return EFI_NOT_READY;
  }

  gBS->RestoreTPL (OldTpl);
  Eth         = (UINT8 *)Buffer;
  *BufferSize = Len;
  if (HeaderSize != NULL) {
    *HeaderSize = 14;
  }

  if (DestAddr != NULL) {
    ZeroMem (DestAddr, sizeof (*DestAddr));
    CopyMem (DestAddr, Eth, 6);
  }

  if (SrcAddr != NULL) {
    ZeroMem (SrcAddr, sizeof (*SrcAddr));
    CopyMem (SrcAddr, Eth + 6, 6);
  }

  if (Protocol != NULL) {
    *Protocol = (UINT16)((Eth[12] << 8) | Eth[13]);
  }

  return EFI_SUCCESS;
}

EFI_SIMPLE_NETWORK_PROTOCOL  gAicSnp = {
  EFI_SIMPLE_NETWORK_PROTOCOL_REVISION,
  SnpStart,
  SnpStop,
  SnpInitialize,
  SnpReset,
  SnpShutdown,
  SnpReceiveFilters,
  SnpStationAddress,
  SnpStatistics,
  SnpMCastIpToMac,
  SnpNvData,
  SnpGetStatus,
  SnpTransmit,
  SnpReceive,
  NULL,                 // WaitForPacket: created at install
  &gAicSnpMode
};

EFI_SIMPLE_NETWORK_MODE  gAicSnpMode;

VOID
AicSnpInitMode (
  VOID
  )
{
  ZeroMem (&gAicSnpMode, sizeof (gAicSnpMode));
  gAicSnpMode.State                 = EfiSimpleNetworkStopped;
  gAicSnpMode.HwAddressSize         = 6;
  gAicSnpMode.MediaHeaderSize       = 14;
  gAicSnpMode.MaxPacketSize         = 1500;
  gAicSnpMode.ReceiveFilterMask     = EFI_SIMPLE_NETWORK_RECEIVE_UNICAST | EFI_SIMPLE_NETWORK_RECEIVE_MULTICAST |
                                      EFI_SIMPLE_NETWORK_RECEIVE_BROADCAST |
                                      EFI_SIMPLE_NETWORK_RECEIVE_PROMISCUOUS_MULTICAST;
  gAicSnpMode.ReceiveFilterSetting  = EFI_SIMPLE_NETWORK_RECEIVE_UNICAST | EFI_SIMPLE_NETWORK_RECEIVE_BROADCAST;
  gAicSnpMode.MaxMCastFilterCount   = 16;
  gAicSnpMode.IfType                = 1;    // NET_IFTYPE_ETHERNET: ARP takes its hardware type from this
  gAicSnpMode.MacAddressChangeable  = FALSE;
  gAicSnpMode.MultipleTxSupported   = FALSE;
  gAicSnpMode.MediaPresentSupported = TRUE;
  gAicSnpMode.MediaPresent          = FALSE;
  CopyMem (&gAicSnpMode.CurrentAddress, gAicMac, 6);
  CopyMem (&gAicSnpMode.PermanentAddress, gAicMac, 6);
  SetMem (&gAicSnpMode.BroadcastAddress, 6, 0xFF);
}
