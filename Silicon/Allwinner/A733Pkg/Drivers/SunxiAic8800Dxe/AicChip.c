// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  AIC8800D80: command messages, the receive dispatcher, firmware bring-up, scan and join.

  Framing (host to chip): 4-byte SDIO header {12-bit length, type, CRC-8 of the first 3 bytes}, a zero word, then
  {message, destination task, source task 100, parameter length} and the parameters, padded to whole 512-byte
  blocks. Chip to host: packets {length, type} back to back in one function-1 read; config packets carry their
  payload at +4, data packets a 60-byte hardware header and the 802.11 frame.
**/

#include "Aic8800Dxe.h"

BOOLEAN  gAicConnIndSeen;
UINT8    gAicConnInd[852];
UINT16   gAicConnIndLen;
BOOLEAN  gAicDiscSeen;
UINT16   gAicDiscReason;
UINTN    gAicTxCfmCount;
AIC_BSS  gAicBss[AIC_MAX_NETWORKS];
UINTN    gAicBssCount;

STATIC UINT32  mRx[112 * AIC_BLOCK / 4];      // the largest function-1 read: 112 blocks
STATIC UINT8   mFrame[AIC_BLOCK * 3];         // commands: a 1032-byte block-write parameter set fits in 3 blocks
STATIC UINT8   mTx[2048];                     // one data frame
STATIC UINT32  mTxSeq;
STATIC UINT8   mEth[AIC_FRAME_MAX + 64];

typedef struct {
  UINT16  Len;
  UINT8   Data[AIC_FRAME_MAX];
} AIC_RX_SLOT;

STATIC AIC_RX_SLOT  *mRxq;            // AIC_RXQ_DEPTH slots, allocated at bring-up
STATIC UINTN        mRxDropped;
UINTN               gAicStatReads;
UINTN               gAicStatReadBytes;
UINTN               gAicStatTx;
UINTN               gAicStatTxWaits;
UINTN               gAicStatRxFrames;
UINTN               gAicStatReord;
UINTN               gAicStatOoo;
STATIC UINT64       mLastTraffic;            // ns of the last data frame in or out while joined
STATIC UINT8        mPsMode = 0xFF;          // power save mode in force while joined (0 off, 1 on)
STATIC UINT64       mLastTx;                 // ns of the last frame sent while joined
STATIC UINTN        mRxHead;
STATIC UINTN        mRxCount;

UINT8
AicCrc8 (
  IN CONST UINT8  *Data,
  IN UINTN        Len
  )
{
  UINT8  Crc;
  UINT8  Mask;
  UINTN  I;

  Crc = 0;
  for (I = 0; I < Len; I++) {
    for (Mask = 0x80; Mask != 0; Mask >>= 1) {
      Crc = ((Crc & 0x80) != 0) ? (UINT8)((Crc << 1) ^ 0x07) : (UINT8)(Crc << 1);
      if ((Data[I] & Mask) != 0) {
        Crc ^= 0x07;
      }
    }
  }

  return Crc;
}

STATIC UINT32
AicCommandFrame (
  IN  UINT16       MsgId,
  IN  UINT16       Dest,
  IN  CONST UINT8  *Param,
  IN  UINT16       ParamLen,
  OUT UINT8        *Frame
  )
{
  UINT32  WireLen;
  UINT32  Len;

  WireLen = 4 + 8 + ParamLen;
  if (gAicBus->BlockFramed) {
    Len = (4 + 4 + 8 + ParamLen + 3) & ~3U;
    if ((Len % AIC_BLOCK) != 0) {
      Len = ((Len + 4) + AIC_BLOCK - 1) & ~(AIC_BLOCK - 1);
    }
  } else {
    Len = 4 + 4 + 8 + ParamLen;                  // USB: exactly the frame, no padding
  }

  ZeroMem (Frame, (Len + 3) & ~3U);
  Frame[0] = (UINT8)WireLen;
  Frame[1] = (UINT8)((WireLen >> 8) & 0x0F);
  Frame[2] = AIC_TYPE_CMD_RSP;
  Frame[3] = gAicBus->BlockFramed ? AicCrc8 (Frame, 3) : 0;
  WriteUnaligned16 ((UINT16 *)(Frame + 8), MsgId);
  WriteUnaligned16 ((UINT16 *)(Frame + 10), Dest);
  WriteUnaligned16 ((UINT16 *)(Frame + 12), AIC_TASK_DRV);
  WriteUnaligned16 ((UINT16 *)(Frame + 14), ParamLen);
  if (ParamLen != 0) {
    CopyMem (Frame + 16, Param, ParamLen);
  }

  return Len;
}

//
// ---- Receive queue for SNP (Ethernet frames that are not EAPOL)
//
STATIC VOID
AicRxEnqueue (
  IN CONST UINT8  *Eth,
  IN UINTN        Len
  )
{
  AIC_RX_SLOT  *Slot;

  if ((Len < 14) || (Len > AIC_FRAME_MAX) || (mRxq == NULL)) {
    return;
  }

  if (mRxCount == AIC_RXQ_DEPTH) {               // full: drop the oldest
    mRxHead = (mRxHead + 1) % AIC_RXQ_DEPTH;
    mRxCount--;
    if ((++mRxDropped & 0xFF) == 1) {
      DEBUG ((DEBUG_ERROR, "Aic8800: receive queue full, %u frames dropped so far\n", mRxDropped));
    }
  }

  Slot      = &mRxq[(mRxHead + mRxCount) % AIC_RXQ_DEPTH];
  Slot->Len = (UINT16)Len;
  CopyMem (Slot->Data, Eth, Len);
  mRxCount++;
}

BOOLEAN
AicRxDequeue (
  OUT    UINT8  *Buf,
  IN OUT UINTN  *Len
  )
{
  AIC_RX_SLOT  *Slot;

  if (mRxCount == 0) {
    return FALSE;
  }

  Slot = &mRxq[mRxHead];
  if (*Len < Slot->Len) {
    *Len = Slot->Len;
    return FALSE;
  }

  CopyMem (Buf, Slot->Data, Slot->Len);
  *Len    = Slot->Len;
  mRxHead = (mRxHead + 1) % AIC_RXQ_DEPTH;
  mRxCount--;
  return TRUE;
}

BOOLEAN
AicRxPending (
  VOID
  )
{
  return (BOOLEAN)(mRxCount != 0);
}

STATIC UINTN
AicRxPeekLen (
  VOID
  )
{
  return (mRxCount == 0) ? 0 : mRxq[mRxHead].Len;
}

STATIC VOID
AicOnEthernet (
  IN UINT8  *Eth,
  IN UINTN  Len
  )
{
  if (Len < 14) {
    return;
  }

  if ((Eth[12] == 0x88) && (Eth[13] == 0x8E)) {
    AicWpaOnEapol (Eth + 6, Eth + 14, Len - 14);
  } else if (gAicLinkUp) {
    AicRxEnqueue (Eth, Len);
    mLastTraffic = GetTimeInNanoSecond (GetPerformanceCounter ());
  }
}

//
// One received MPDU -> Ethernet frames: 802.11 header (+addr4, +QoS, +HT control), the security header by the
// hardware's decryption status, LLC/SNAP; A-MSDU subframes each become a frame.
//
STATIC VOID
AicRxData (
  IN CONST UINT8  *F,
  IN UINT32       Len,
  IN UINT8        Decr
  )
{
  UINT16       Fc;
  BOOLEAN      ToDs;
  BOOLEAN      FromDs;
  BOOLEAN      Qos;
  BOOLEAN      Amsdu;
  UINTN        Hdr;
  UINTN        Crypto;
  UINTN        P;
  CONST UINT8  *Da;
  CONST UINT8  *Sa;
  CONST UINT8  *Llc;
  UINTN        LlcLen;
  UINTN        Sub;
  UINTN        MsduLen;

  if (Len < 24) {
    return;
  }

  Fc = (UINT16)(F[0] | (F[1] << 8));
  if (((Fc >> 2) & 3) != 2) {
    return;
  }

  ToDs   = (BOOLEAN)((Fc & 0x0100) != 0);
  FromDs = (BOOLEAN)((Fc & 0x0200) != 0);
  Qos    = (BOOLEAN)(((Fc >> 4) & 0x0F) >= 8);
  Hdr    = 24 + ((ToDs && FromDs) ? 6 : 0);
  Amsdu  = (BOOLEAN)(Qos && (Len > Hdr) && ((F[Hdr] & 0x80) != 0));
  Hdr   += (Qos ? 2 : 0) + (((Fc & 0x8000) != 0) ? 4 : 0);
  switch (Decr) {
    case 0:  Crypto = 0;  break;
    case 1:  Crypto = 4;  break;
    case 2:
    case 3:  Crypto = 8;  break;
    case 7:  Crypto = 18; break;
    default: return;
  }

  P = Hdr + Crypto;
  if (Len < P + 8) {
    return;
  }

  if (Amsdu) {
    for (Sub = P; Sub + 14 <= Len; ) {
      MsduLen = (F[Sub + 12] << 8) | F[Sub + 13];
      if ((MsduLen < 8) || (Sub + 14 + MsduLen > Len) || (MsduLen - 6 + 12 > AIC_FRAME_MAX)) {
        return;
      }

      Llc = F + Sub + 14;
      if ((Llc[0] == 0xAA) && (Llc[1] == 0xAA) && (Llc[2] == 0x03)) {
        CopyMem (mEth, F + Sub, 12);
        CopyMem (mEth + 12, Llc + 6, MsduLen - 6);
        AicOnEthernet (mEth, 12 + MsduLen - 6);
      }

      Sub += (14 + MsduLen + 3) & ~(UINTN)3;
    }

    return;
  }

  if (!ToDs && !FromDs) {
    Da = F + 4;  Sa = F + 10;
  } else if (ToDs && !FromDs) {
    Da = F + 16; Sa = F + 10;
  } else if (!ToDs && FromDs) {
    Da = F + 4;  Sa = F + 16;
  } else {
    Da = F + 16; Sa = F + 24;
  }

  Llc    = F + P;
  LlcLen = Len - P;
  if ((Llc[0] != 0xAA) || (Llc[1] != 0xAA) || (Llc[2] != 0x03) || (Llc[3] != 0) || (Llc[4] != 0) || (Llc[5] != 0) ||
      (LlcLen - 6 + 12 > AIC_FRAME_MAX)) {
    return;
  }

  CopyMem (mEth, Da, 6);
  CopyMem (mEth + 6, Sa, 6);
  CopyMem (mEth + 12, Llc + 6, LlcLen - 6);
  AicOnEthernet (mEth, 12 + LlcLen - 6);
}

//
// ---- Receive reordering (802.11 block-ack): the chip flags unicast data from a block-ack session with need_reord
//      and leaves the order to the host, as the vendor driver does. Per TID a 64-frame window on the sequence number:
//      in-order frames go up at once, early ones wait in a slot until the gap fills or for at most 100 ms, late or
//      duplicate ones are dropped.
//
#define REORD_WIN     64
#define REORD_SLOTS   192
#define REORD_MPDU    4096
#define REORD_WAIT_NS 100000000ULL

typedef struct {
  UINT16  Len;
  UINT8   Decr;
  UINT8   Data[REORD_MPDU];
} AIC_REORD_BUF;

typedef struct {
  BOOLEAN  Init;
  UINT16   Head;                  // next sequence number to deliver
  UINT64   Since;                 // when the oldest waiting frame arrived (0: none waiting)
  INT16    Slot[REORD_WIN];       // pool index per (seq % REORD_WIN), -1 = empty
} AIC_REORD_TID;

STATIC AIC_REORD_BUF  *mReordPool;
STATIC INT16          mReordFree[REORD_SLOTS];
STATIC UINTN          mReordFreeCount;
STATIC AIC_REORD_TID  mReord[8];

STATIC VOID AicRxData (IN CONST UINT8 *F, IN UINT32 Len, IN UINT8 Decr);

STATIC VOID
AicReorderReset (
  VOID
  )
{
  UINTN  T;
  UINTN  I;

  for (T = 0; T < 8; T++) {
    mReord[T].Init  = FALSE;
    mReord[T].Since = 0;
    for (I = 0; I < REORD_WIN; I++) {
      mReord[T].Slot[I] = -1;
    }
  }

  for (I = 0; I < REORD_SLOTS; I++) {
    mReordFree[I] = (INT16)I;
  }

  mReordFreeCount = (mReordPool != NULL) ? REORD_SLOTS : 0;
}

//
// Deliver the frame waiting at R->Head (if any) and advance Head by one.
//
STATIC VOID
AicReorderPop (
  IN AIC_REORD_TID  *R
  )
{
  INT16  S;

  S = R->Slot[R->Head % REORD_WIN];
  if (S >= 0) {
    R->Slot[R->Head % REORD_WIN] = -1;
    AicRxData (mReordPool[S].Data, mReordPool[S].Len, mReordPool[S].Decr);
    mReordFree[mReordFreeCount++] = S;
  }

  R->Head = (R->Head + 1) & 0xFFF;
}

STATIC BOOLEAN
AicReorderWaiting (
  IN AIC_REORD_TID  *R
  )
{
  UINTN  I;

  for (I = 0; I < REORD_WIN; I++) {
    if (R->Slot[I] >= 0) {
      return TRUE;
    }
  }

  return FALSE;
}

STATIC VOID
AicReorderInsert (
  IN UINTN        Tid,
  IN UINT16       Seq,
  IN CONST UINT8  *F,
  IN UINT32       Len,
  IN UINT8        Decr
  )
{
  AIC_REORD_TID  *R;
  UINT16         D;
  INT16          S;

  R = &mReord[Tid & 7];
  if (!R->Init) {
    R->Init = TRUE;
    R->Head = Seq;
  }

  D = (Seq - R->Head) & 0xFFF;
  if ((D >= 2048) && (((R->Head - Seq) & 0xFFF) <= REORD_WIN)) {
    gAicStatOoo++;
    AicRxData (F, Len, Decr);                     // a little behind: late or duplicate; TCP copes with either
    return;
  }

  if ((D >= 2048) || (D >= 2 * REORD_WIN)) {
    //
    // Far behind or far ahead: the window lost track (the block-ack session's start sequence comes from setup
    // frames this driver does not see). Deliver what is waiting, in order, and restart the window here.
    //
    for (D = 0; D < REORD_WIN; D++) {
      AicReorderPop (R);
    }

    R->Head  = Seq;
    R->Since = 0;
    D        = 0;
  }

  while (D >= REORD_WIN) {                        // just beyond the window: release (or skip) the oldest positions
    AicReorderPop (R);
    D = (Seq - R->Head) & 0xFFF;
  }

  if (D == 0) {
    AicRxData (F, Len, Decr);
    R->Head = (R->Head + 1) & 0xFFF;
    while (R->Slot[R->Head % REORD_WIN] >= 0) {
      AicReorderPop (R);
    }

    R->Since = AicReorderWaiting (R) ? GetTimeInNanoSecond (GetPerformanceCounter ()) : 0;
    return;
  }

  if ((R->Slot[Seq % REORD_WIN] >= 0) || (mReordFreeCount == 0) || (Len > REORD_MPDU)) {
    if (R->Slot[Seq % REORD_WIN] < 0) {
      AicRxData (F, Len, Decr);                   // no room to hold it: better delivered out of order than lost
    }

    return;
  }

  S = mReordFree[--mReordFreeCount];
  mReordPool[S].Len  = (UINT16)Len;
  mReordPool[S].Decr = Decr;
  CopyMem (mReordPool[S].Data, F, Len);
  R->Slot[Seq % REORD_WIN] = S;
  gAicStatOoo++;
  if (R->Since == 0) {
    R->Since = GetTimeInNanoSecond (GetPerformanceCounter ());
  }
}

//
// A gap that has not filled in 100 ms is given up: deliver up to the next waiting frame and onwards.
//
STATIC VOID
AicReorderTimeout (
  VOID
  )
{
  UINTN          T;
  AIC_REORD_TID  *R;
  UINT64         Now;

  Now = GetTimeInNanoSecond (GetPerformanceCounter ());
  for (T = 0; T < 8; T++) {
    R = &mReord[T];
    if ((R->Since == 0) || (Now - R->Since < REORD_WAIT_NS)) {
      continue;
    }

    while (R->Slot[R->Head % REORD_WIN] < 0) {
      R->Head = (R->Head + 1) & 0xFFF;           // skip the missing frames
    }

    while (R->Slot[R->Head % REORD_WIN] >= 0) {
      AicReorderPop (R);
    }

    R->Since = AicReorderWaiting (R) ? Now : 0;
  }
}

//
// SCANU_RESULT_IND: {length, framectrl, center_freq, band, sta_idx, inst_nbr, rssi, pad 2} then the beacon or probe
// response: BSSID at +16, capability at +34, IEs from +36. One entry per BSSID.
//
STATIC VOID
AicScanResult (
  IN CONST UINT8  *P,
  IN UINT16       Plen
  )
{
  UINT16       FrameLen;
  CONST UINT8  *F;
  CONST UINT8  *Ie;
  UINTN        IeLen;
  UINTN        I;
  AIC_BSS      *B;

  if (Plen < 12 + 36) {
    return;
  }

  FrameLen = ReadUnaligned16 ((UINT16 *)P);
  F        = P + 12;
  {
    UINT16  Fq;

    Fq = ReadUnaligned16 ((UINT16 *)(P + 4));
    if (!(((Fq >= 2412) && (Fq <= 2484)) || ((Fq >= 5160) && (Fq <= 5885)))) {
      DEBUG ((DEBUG_ERROR, "Aic8800: scan result with frequency %u dropped: plen %u, %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x | %02x %02x %02x %02x\n",
              Fq, Plen, P[0], P[1], P[2], P[3], P[4], P[5], P[6], P[7], P[8], P[9], P[10], P[11], F[0], F[1], F[2], F[3]));
      return;
    }
  }

  if ((FrameLen < 36) || (12 + (UINTN)FrameLen > Plen)) {
    FrameLen = (UINT16)(Plen - 12);
  }

  for (I = 0; I < gAicBssCount; I++) {
    if (CompareMem (gAicBss[I].Net.Bssid, F + 16, 6) == 0) {
      return;
    }
  }

  if (gAicBssCount == AIC_MAX_NETWORKS) {
    return;
  }

  B = &gAicBss[gAicBssCount];
  ZeroMem (B, sizeof (*B));
  CopyMem (B->Net.Bssid, F + 16, 6);
  B->Net.Rssi    = (INT8)P[9];
  B->Net.FreqMhz = ReadUnaligned16 ((UINT16 *)(P + 4));
  B->Privacy     = (BOOLEAN)((ReadUnaligned16 ((UINT16 *)(F + 34)) & BIT4) != 0);
  Ie             = F + 36;
  IeLen          = FrameLen - 36;
  while (IeLen >= 2) {
    UINT8  Id  = Ie[0];
    UINT8  Len = Ie[1];

    if ((UINTN)Len + 2 > IeLen) {
      break;
    }

    if ((Id == 0) && (Len <= 32)) {
      CopyMem (B->Net.Ssid, Ie + 2, Len);
      B->Net.Ssid[Len] = 0;
    } else if ((Id == 48) && (Len + 2 <= sizeof (B->Rsn))) {
      CopyMem (B->Rsn, Ie, Len + 2);
      B->RsnLen = (UINT8)(Len + 2);
    }

    IeLen -= (UINTN)Len + 2;
    Ie    += (UINTN)Len + 2;
  }

  gAicBssCount++;
}

/**
  Poll the chip and dispatch everything read: wait up to TimeoutMs (at least one poll) for a message with ID Want
  (its parameters go to Param). Scan results, connect/disconnect events, EAPOL and data frames are handled
  whatever is awaited. AIC_WAIT_ANY polls without awaiting anything.
**/
BOOLEAN
AicRecvFor (
  IN  UINT16  Want,
  IN  UINTN   TimeoutMs,
  OUT VOID    *Param     OPTIONAL,
  IN  UINT16  ParamMax,
  OUT UINT16  *ParamLen  OPTIONAL
  )
{
  UINT64           Deadline;
  AIC_RECV_RESULT  Result;
  UINT32           Bytes;
  UINT8    *B;
  UINT8    *P;
  UINT32   Off;
  UINT32   PktLen;
  UINT8    Type;
  UINT16   Id;
  UINT16   Plen;
  BOOLEAN  Found;

  Found = FALSE;
  Deadline = GetTimeInNanoSecond (GetPerformanceCounter ()) + (UINT64)TimeoutMs * 1000000ULL;
  for ( ; ;) {
    {
      UINT64  Now;

      Now    = GetTimeInNanoSecond (GetPerformanceCounter ());
      Result = gAicBus->Recv (
                          mRx,
                          sizeof (mRx),
                          &Bytes,
                          ((TimeoutMs == 0) || (Now >= Deadline)) ? 0 : (UINTN)DivU64x32 (Deadline - Now, 1000000) + 1,
                          (BOOLEAN)(Want != AIC_WAIT_ANY)
                          );
    }

    if (Result == AicRecvError) {
      return FALSE;
    }

    if (Result == AicRecvNothing) {
      if (GetTimeInNanoSecond (GetPerformanceCounter ()) >= Deadline) {
        break;
      }

      MicroSecondDelay (gAicBus->PollGapUs);
      continue;
    }

    gAicStatReads++;
    gAicStatReadBytes += Bytes;
    B   = (UINT8 *)mRx;
    Off = 0;
    while (Off + 4 <= Bytes) {
      PktLen = B[Off] | (B[Off + 1] << 8);
      if (PktLen == 0) {
        break;
      }

      Type = B[Off + 2] & 0x7F;
      if (Type == AIC_TYPE_DATA) {
        if ((PktLen < 24) || (Off + 60 + PktLen > Bytes)) {
          break;
        }

        {
          UINT32  Flags;
          UINT8   *F;
          UINT16  Seq;
          UINT8   Tid;

          Flags = ReadUnaligned32 ((UINT32 *)(B + Off + 48));
          F     = B + Off + 60;
          gAicStatRxFrames++;
          if ((Flags & BIT5) != 0) {
            gAicStatReord++;                  // need_reord: the host is asked to reorder this frame
          }

          if (((Flags & BIT5) != 0) && (((F[0] >> 2) & 3) == 2) && ((F[4] & 1) == 0) && (mReordPool != NULL)) {
            Tid = (((F[0] >> 4) & 0x0F) >= 8) ? (F[24 + ((((F[1] & 3) == 3) ? 6 : 0))] & 7) : 0;
            Seq = (UINT16)(ReadUnaligned16 ((UINT16 *)(F + 22)) >> 4);
            AicReorderInsert (Tid, Seq, F, PktLen, (UINT8)((ReadUnaligned32 ((UINT32 *)(B + Off + 36)) >> 2) & 7));
          } else {
            AicRxData (F, PktLen, (UINT8)((ReadUnaligned32 ((UINT32 *)(B + Off + 36)) >> 2) & 7));
          }
        }

        Off += gAicBus->RxDataAligned ? ((60 + PktLen + 3) & ~3U) : (60 + PktLen);
        continue;
      }

      if ((Type == AIC_TYPE_CMD_RSP) && (Off + 4 + 12 <= Bytes)) {
        Id   = ReadUnaligned16 ((UINT16 *)(B + Off + 4));
        Plen = ReadUnaligned16 ((UINT16 *)(B + Off + 4 + 6));
        P    = B + Off + 4 + 12;
        if (Off + 16 + Plen > Bytes) {
          Plen = (UINT16)(Bytes - Off - 16);
        }

        if (Id == Want) {
          Found = TRUE;
          if (Param != NULL) {
            CopyMem (Param, P, MIN (Plen, ParamMax));
          }

          if (ParamLen != NULL) {
            *ParamLen = Plen;
          }
        }

        if (Id == AIC_SCANU_RESULT_IND) {
          AicScanResult (P, Plen);
        } else if (Id == AIC_SM_CONNECT_IND) {
          gAicConnIndLen = MIN (Plen, (UINT16)sizeof (gAicConnInd));
          CopyMem (gAicConnInd, P, gAicConnIndLen);
          CopyMem (gAicApMac, gAicConnInd + 2, 6);      // at once: EAPOL message 1 can follow in this same read
          gAicStaIdx      = gAicConnInd[10];
          gAicConnIndSeen = TRUE;
        } else if (Id == AIC_SM_DISCONNECT_IND) {
          gAicDiscReason = ReadUnaligned16 ((UINT16 *)P);
          gAicDiscSeen   = TRUE;
          gAicLinkUp     = FALSE;
          gAicSnpMode.MediaPresent = FALSE;
          DEBUG ((DEBUG_ERROR, "Aic8800: disconnected, reason %u\n", gAicDiscReason));
        }
      } else if (Type == AIC_TYPE_DATA_CFM) {
        gAicTxCfmCount++;
      }

      Off += 4 + ((PktLen + 3) & ~3U);
    }

    //
    // A bus that delivers one frame per read (USB): a background poll keeps reading while frames keep coming, so
    // a download is not held to one frame per call from the network stack.
    //
    //
    // USB hands over one frame per read, and a read that is cancelled while a frame is arriving loses that frame.
    // So when nothing particular is awaited, return with the first read instead of probing for more.
    //
    if (!Found && (Want == AIC_WAIT_ANY) && !gAicBus->BlockFramed) {
      break;
    }

    if (Found || (GetTimeInNanoSecond (GetPerformanceCounter ()) >= Deadline)) {
      break;
    }
  }

  return Found;
}

/**
  Send one command and wait for its confirm. Waits for a free credit first.
**/
EFI_STATUS
AicCall (
  IN  UINT16      Id,
  IN  UINT16      Dest,
  IN  CONST VOID  *In      OPTIONAL,
  IN  UINT16      InLen,
  IN  UINT16      Cfm,
  OUT VOID        *Out     OPTIONAL,
  IN  UINT16      OutMax,
  OUT UINT16      *OutLen  OPTIONAL,
  IN  UINTN       TimeoutMs
  )
{
  UINT32      Len;
  UINTN       Try;
  EFI_STATUS  Status;

  for (Try = 0; !gAicBus->CommandRoom () && (Try < 1000); Try++) {
    MicroSecondDelay (1000);
  }

  if (Try == 1000) {
    DEBUG ((DEBUG_ERROR, "Aic8800: message %04x: no command credit\n", Id));
    return EFI_TIMEOUT;
  }

  Len    = AicCommandFrame (Id, Dest, (CONST UINT8 *)In, InLen, mFrame);
  Status = gAicBus->Send (mFrame, Len, TRUE);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (!AicRecvFor (Cfm, TimeoutMs, Out, OutMax, OutLen)) {
    DEBUG ((DEBUG_ERROR, "Aic8800: message %04x: no confirm %04x within %u ms\n", Id, Cfm, TimeoutMs));
    return EFI_TIMEOUT;
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS
AicMemRead (
  IN  UINT32  Addr,
  OUT UINT32  *Value
  )
{
  UINT32      Reply[2];
  UINT16      Len;
  EFI_STATUS  Status;

  Len    = 0;
  Status = AicCall (AIC_DBG_MEM_READ, AIC_TASK_DBG, &Addr, 4, AIC_DBG_MEM_READ + 1, Reply, sizeof (Reply), &Len, 1000);
  if (!EFI_ERROR (Status) && ((Len != 8) || (Reply[0] != Addr))) {
    Status = EFI_DEVICE_ERROR;
  }

  if (!EFI_ERROR (Status)) {
    *Value = Reply[1];
  }

  return Status;
}

STATIC EFI_STATUS
AicMemWrite (
  IN UINT32  Addr,
  IN UINT32  Value
  )
{
  UINT32      Req[2];
  UINT32      Reply[2];
  UINT16      Len;
  EFI_STATUS  Status;

  Req[0] = Addr;
  Req[1] = Value;
  Len    = 0;
  Status = AicCall (AIC_DBG_MEM_WRITE, AIC_TASK_DBG, Req, 8, AIC_DBG_MEM_WRITE + 1, Reply, sizeof (Reply), &Len, 1000);
  if (!EFI_ERROR (Status) && ((Len != 8) || (Reply[0] != Addr) || (Reply[1] != Value))) {
    Status = EFI_DEVICE_ERROR;
  }

  return Status;
}

/**
  Data transmit: SDIO header type 0x01 (length = 28 + payload, unaligned on the D80), the 28-byte hostdesc
  {packet_len, flags_ext, hostid, DA, SA, ethertype, ac, tid, vif, staid, flags}, then the payload (the Ethernet
  frame without its 14-byte header).
**/
EFI_STATUS
AicSendEthernet (
  IN CONST UINT8  *Eth,
  IN UINTN        Len
  )
{
  UINTN  Payload;
  UINTN  Adv;
  UINTN  Aligned;
  UINTN  Final;
  UINT8  *D;
  UINTN  Try;

  if ((Len < 14) || (Len - 14 > 1600)) {
    return EFI_INVALID_PARAMETER;
  }

  Payload = Len - 14;
  Adv     = 28 + Payload;
  Aligned = (4 + Adv + 3) & ~(UINTN)3;
  if (gAicBus->BlockFramed) {
    Final = ((Aligned % AIC_BLOCK) == 0) ? Aligned : ((Aligned + 4 + AIC_BLOCK - 1) & ~(UINTN)(AIC_BLOCK - 1));
  } else {
    Final = Aligned;
  }

  ZeroMem (mTx, Final);
  if (!gAicBus->BlockFramed) {
    Adv = Aligned;              // USB: the length counts the whole transfer, its 4-byte header and padding included
  }

  mTx[0] = (UINT8)Adv;
  mTx[1] = (UINT8)((Adv >> 8) & 0x0F);
  mTx[2] = AIC_TYPE_DATA_TX;
  mTx[3] = gAicBus->BlockFramed ? AicCrc8 (mTx, 3) : 0;
  D      = mTx + 4;
  WriteUnaligned16 ((UINT16 *)D, (UINT16)Payload);
  if ((Eth[12] == 0x88) && (Eth[13] == 0x8E)) {
    WriteUnaligned32 ((UINT32 *)(D + 4), BIT31 | (++mTxSeq & 0x7FFFFFFF));   // EAPOL: ask for a TX confirm, as the vendor does
  }
  CopyMem (D + 8, Eth, 6);
  CopyMem (D + 14, Eth + 6, 6);
  D[20] = Eth[12];
  D[21] = Eth[13];
  D[24] = gAicVif;
  D[25] = gAicStaIdx;
  CopyMem (mTx + 32, Eth + 14, Payload);
  //
  // Data only goes out while the bus says there is room for it (commands keep a reserve).
  //
  for (Try = 0; !gAicBus->DataRoom () && (Try < 200); Try++) {
    MicroSecondDelay (200);
  }

  gAicStatTx++;
  gAicStatTxWaits += Try;
  mLastTraffic = GetTimeInNanoSecond (GetPerformanceCounter ());
  mLastTx      = mLastTraffic;

  if (Try == 200) {
    return EFI_NOT_READY;
  }

  return gAicBus->Send (mTx, (UINT32)Final, FALSE);
}

/**
  Read Name from \aic8800d80 (or the older \aicfw) on the first FAT volume that has it.
**/
STATIC EFI_STATUS
AicLoadFirmwareFile (
  IN  CONST CHAR16  *Name,
  OUT UINT8         **Data,
  OUT UINTN         *Size
  )
{
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            I;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  EFI_FILE_INFO                    *Info;
  UINTN                            InfoSize;
  CHAR16                           Path[64];
  EFI_STATUS                       Status;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // \aic8800d80 is where the card maker puts the files (Linux's a733-wifi-firmware reads the same folder);
  // \aicfw is the older development location.
  //
  Status = EFI_NOT_FOUND;
  for (I = 0; (I < 2 * Count) && (Status == EFI_NOT_FOUND); I++) {
    if ((I >= Count) && gAicBus->BlockFramed) {
      UnicodeSPrint (Path, sizeof (Path), L"\\aicfw\\%s", Name);
    } else if (I >= Count) {
      break;                    // the older folder only ever held the SDIO set
    } else {
      UnicodeSPrint (Path, sizeof (Path), L"\\%s\\%s", gAicBus->FwDir, Name);
    }

    if (EFI_ERROR (gBS->HandleProtocol (Handles[I % Count], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
        EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      continue;
    }

    if (EFI_ERROR (Root->Open (Root, &File, Path, EFI_FILE_MODE_READ, 0))) {
      Root->Close (Root);
      continue;
    }

    Root->Close (Root);
    InfoSize = SIZE_OF_EFI_FILE_INFO + 512;
    Info     = AllocatePool (InfoSize);
    Status   = (Info == NULL) ? EFI_OUT_OF_RESOURCES : File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
    if (!EFI_ERROR (Status)) {
      *Size  = (UINTN)Info->FileSize;
      *Data  = AllocateZeroPool (*Size + AIC_DBG_BLOCK_DATA);
      Status = (*Data == NULL) ? EFI_OUT_OF_RESOURCES : File->Read (File, Size, *Data);
    }

    if (Info != NULL) {
      FreePool (Info);
    }

    File->Close (File);
  }

  FreePool (Handles);
  return Status;
}

/**
  Power the chip up and bring its FullMAC firmware to the point where it can scan: vendor setup, chip revision,
  firmware upload to 0x00120000 in 1 KiB block writes, the D80 runtime config patch, start, interface re-init,
  stack start, tx power, RF calibration, MAC address, reset, ME and channel configuration, MM_START and a station
  interface.
**/
STATIC EFI_STATUS AicChipBringUpAt (IN UINTN Speed);

EFI_STATUS
AicChipBringUp (
  VOID
  )
{
  EFI_STATUS  Status;

  //
  // Bring-up moves ~1,000 blocks through the bus, which proves the fast clock; on any failure start over at 12 MHz.
  //
  Status = AicChipBringUpAt (2);
  if (EFI_ERROR (Status) && (Status != EFI_NOT_FOUND) && (Status != EFI_UNSUPPORTED) && gAicBus->BlockFramed) {
    DEBUG ((DEBUG_ERROR, "Aic8800: bring-up at the fast clock failed (%r), retrying at 12 MHz\n", Status));
    Status = AicChipBringUpAt (0);
  }

  return Status;
}

STATIC
EFI_STATUS
AicChipBringUpAt (
  IN UINTN  Speed
  )
{
  EFI_STATUS           Status;
  UINT32               Value;
  UINT8                *Fw;
  UINTN                FwSize;
  UINTN                Off;
  UINT32               Chunk;
  STATIC UINT8         Blk[8 + AIC_DBG_BLOCK_DATA];
  UINT32               Reply[2];
  UINT16               Len;
  UINT32               Config;
  UINT32               Struct;
  UINT32               Ver;
  UINT32               Buffer;
  UINT32               W[14][2];
  UINTN                I;
  UINT32               Start[2];
  UINT8                Out[64];
  UINT8                V;
  STATIC CONST UINT32  Pairs[3][2] = {
    { 0x00B4, 0xF3010000 },     // 2.4 GHz only
    { 0x0170, 0x0100000A },     // receive aggregation
    { 0x0188, 0x00000001 }      // power-offset table overrides calibration (the vendor value on this board)
  };
  STATIC CONST UINT32  UsbPairs[3][2] = {
    { 0x00B4, 0xF3010001 },     // the vendor's USB build sets the 5 GHz bit
    { 0x0170, 0x00010001 },     // receive aggregation counter 1: hand each frame over at once (the vendor's
                                // default of 10 holds frames back ~10 ms, which starves a TCP download here)
    { 0x0188, 0x00000001 }
  };
  CONST UINT32         (*Pair)[2];

  if (mRxq == NULL) {
    mRxq = AllocatePool (AIC_RXQ_DEPTH * sizeof (AIC_RX_SLOT));
    if (mRxq == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }
  }

  if (mReordPool == NULL) {
    mReordPool = AllocatePool (REORD_SLOTS * sizeof (AIC_REORD_BUF));    // ~770 KB; without it frames go up unordered
  }

  AicReorderReset ();

  Status = gAicBus->Up (Speed);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = AicMemRead (AIC_CHIP_REV_ADDR, &Value);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  V = (UINT8)((Value >> 16) & 0x3F);
  DEBUG ((DEBUG_ERROR, "Aic8800: chip revision %u (%08x)\n", V, Value));
  if ((V != 3) && (V != 7)) {
    return EFI_UNSUPPORTED;
  }

  Status = AicLoadFirmwareFile (
             (((Value >> 16) & 0xC0) == 0xC0) ? L"fmacfw_8800d80_h_u02.bin" : L"fmacfw_8800d80_u02.bin",
             &Fw,
             &FwSize
             );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Aic8800: chip firmware not found in \\%s\\ on any FAT volume: %r\n", gAicBus->FwDir, Status));
    return EFI_NOT_FOUND;
  }

  for (Off = 0; Off < FwSize; Off += Chunk) {
    Chunk = (UINT32)MIN ((UINTN)AIC_DBG_BLOCK_DATA, FwSize - Off);
    ZeroMem (Blk, sizeof (Blk));
    WriteUnaligned32 ((UINT32 *)Blk, AIC_FW_ADDR + (UINT32)Off);
    WriteUnaligned32 ((UINT32 *)(Blk + 4), Chunk);
    CopyMem (Blk + 8, Fw + Off, Chunk);
    Status = AicCall (AIC_DBG_BLOCK_WRITE, AIC_TASK_DBG, Blk, sizeof (Blk), AIC_DBG_BLOCK_WRITE + 1, Reply, sizeof (Reply), &Len, 1000);
    if (EFI_ERROR (Status)) {
      FreePool (Fw);
      return Status;
    }
  }

  Value  = 0;
  Status = AicMemRead (AIC_FW_ADDR + 0x1C, &Value);
  Ver    = ReadUnaligned32 ((UINT32 *)(Fw + 0x1C));
  FreePool (Fw);
  if (EFI_ERROR (Status) || (Value != Ver)) {
    DEBUG ((DEBUG_ERROR, "Aic8800: firmware read-back %08x, file %08x\n", Value, Ver));
    return EFI_DEVICE_ERROR;
  }

  //
  // Runtime config patch at the pointers the image carries.
  //
  Status  = AicMemRead (AIC_FW_ADDR + 0x198, &Config);
  Status |= AicMemRead (AIC_FW_ADDR + 0x1A0, &Struct);
  Buffer  = 0x0016F800;
  if (!EFI_ERROR (Status) && (Ver > 0x06090100)) {
    Status = AicMemRead (AIC_FW_ADDR + 0x1A4, &Buffer);
  }

  if (EFI_ERROR (Status) || (Config == 0) || (Struct == 0) || (Buffer == 0) || (((Config | Struct | Buffer) & 3) != 0)) {
    return EFI_DEVICE_ERROR;
  }

  Pair    = gAicBus->BlockFramed ? Pairs : UsbPairs;
  W[0][0] = Struct;      W[0][1] = 0x48435450;      // "PTCH"
  W[1][0] = Struct + 8;  W[1][1] = 0x50544348;      // "HCTP"
  W[2][0] = Struct + 4;  W[2][1] = Buffer;
  W[3][0] = Struct + 12; W[3][1] = 3;
  for (I = 0; I < 3; I++) {
    W[4 + 2 * I][0] = Buffer + (UINT32)I * 8;
    W[4 + 2 * I][1] = Config + Pair[I][0];
    W[5 + 2 * I][0] = Buffer + (UINT32)I * 8 + 4;
    W[5 + 2 * I][1] = Pair[I][1];
  }

  for (I = 0; I < 4; I++) {
    W[10 + I][0] = Struct + 48 + (UINT32)I * 4;
    W[10 + I][1] = 0;
  }

  for (I = 0; I < 14; I++) {
    Status = AicMemWrite (W[I][0], W[I][1]);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  Start[0] = AIC_FW_ADDR;
  Start[1] = 1;                 // HOST_START_APP_AUTO
  if (gAicBus->BlockFramed) {
    Status = AicCall (AIC_DBG_START_APP, AIC_TASK_DBG, Start, 8, AIC_DBG_START_APP + 1, Reply, sizeof (Reply), &Len, 3000);
  } else {
    //
    // USB: the chip answers nothing; it drops off the bus and returns as the running device (Started waits).
    //
    Status = gAicBus->Send (mFrame, AicCommandFrame (AIC_DBG_START_APP, AIC_TASK_DBG, (CONST UINT8 *)Start, 8, mFrame), TRUE);
  }

  if (EFI_ERROR (Status)) {
    return Status;
  }

  DEBUG ((DEBUG_ERROR, "Aic8800: firmware %08x uploaded and started\n", Ver));

  Status = gAicBus->Started ();
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // FullMAC configuration.
  //
  {
    STATIC CONST UINT8   StackStart[4] = { 1, 0, 0x20, 0 };
    UINT8                Zero[4]       = { 0, 0, 0, 0 };
    STATIC UINT8         TxPwr[95];
    UINT32               Calib[6];
    UINT32               GetMac;
    STATIC UINT8         MeCfg[112];
    STATIC UINT8         Chans[254];
    STATIC UINT8         MmStart[72];
    UINT8                AddIf[10];
    UINTN                N;
    STATIC CONST UINT8   Lvl[] = {
      20, 20, 20, 20, 20, 20, 20, 20, 18, 18, 16, 16,
      20, 20, 20, 20, 18, 18, 16, 16, 16, 16,
      20, 20, 20, 20, 18, 18, 16, 16, 16, 16, 15, 15,
      0x80, 0x80, 0x80, 0x80, 20, 20, 20, 20, 18, 18, 16, 16,
      20, 20, 20, 20, 18, 18, 16, 16, 16, 15,
      20, 20, 20, 20, 18, 18, 16, 16, 16, 15, 14, 14
    };
    STATIC CONST UINT16  F24[] = { 2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462 };
    STATIC CONST UINT16  F5[]  = { 5180, 5200, 5220, 5240, 5745, 5765, 5785, 5805, 5825 };

    Status = AicCall (AIC_MM_STACK_START, AIC_TASK_MM, StackStart, 4, AIC_MM_STACK_START + 1, Out, sizeof (Out), &Len, 3000);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    ZeroMem (Out, sizeof (Out));
    if (!EFI_ERROR (AicCall (AIC_MM_FW_VERSION, AIC_TASK_MM, Zero, 1, AIC_MM_FW_VERSION + 1, Out, sizeof (Out), &Len, 3000))) {
      Out[63] = 0;
      DEBUG ((DEBUG_ERROR, "Aic8800: firmware \"%a\"\n", (CHAR8 *)(Out + 1)));
    }

    ZeroMem (TxPwr, sizeof (TxPwr));
    TxPwr[0] = 1;
    CopyMem (TxPwr + 1, Lvl, sizeof (Lvl));
    Status = AicCall (AIC_MM_TXPWR_LVL, AIC_TASK_MM, TxPwr, sizeof (TxPwr), AIC_MM_TXPWR_LVL + 1, NULL, 0, NULL, 3000);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    ZeroMem (Calib, sizeof (Calib));
    Calib[0] = 0x00000F8F;
    Calib[1] = 0x00000F0F;
    Calib[2] = 0x0C34C008;
    Calib[4] = 0x00264203;
    Status   = AicCall (AIC_MM_SET_RF_CALIB, AIC_TASK_MM, Calib, sizeof (Calib), AIC_MM_SET_RF_CALIB + 1, Out, sizeof (Out), &Len, 5000);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    GetMac = 1;
    ZeroMem (Out, sizeof (Out));
    Status = AicCall (AIC_MM_GET_MAC, AIC_TASK_MM, &GetMac, 4, AIC_MM_GET_MAC + 1, Out, sizeof (Out), &Len, 3000);
    if (EFI_ERROR (Status) || ((Out[0] | Out[1] | Out[2] | Out[3]) == 0)) {
      return EFI_DEVICE_ERROR;
    }

    CopyMem (gAicMac, Out, 6);
    Status = AicCall (AIC_MM_RESET, AIC_TASK_MM, NULL, 0, AIC_MM_RESET + 1, NULL, 0, NULL, 3000);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    ZeroMem (MeCfg, sizeof (MeCfg));
    WriteUnaligned16 ((UINT16 *)MeCfg, AIC_HT_CAPA);  // HT capability info (see AIC_HT_CAPA)
    MeCfg[2]  = 3 | (7 << 2);                         // A-MPDU length/spacing
    MeCfg[3]  = 0xFF;                                 // MCS 0-7
    WriteUnaligned16 ((UINT16 *)(MeCfg + 13), 65);    // highest rx rate
    MeCfg[15] = 1;
    WriteUnaligned16 ((UINT16 *)(MeCfg + 100), 1000); // tx lifetime ms
    MeCfg[102] = 2;                                   // max bandwidth 80 MHz (vendor forces this for the D80)
    MeCfg[103] = 1;                                   // HT supported
#if AIC_VHT
    //
    // VHT (5 GHz): capability info @32 = RX LDPC, short GI 80, max A-MPDU exponent 7; MCS maps @36/@40 = one stream,
    // MCS 0-9 (0xFFFE); vht_supp @104.
    //
    WriteUnaligned32 ((UINT32 *)(MeCfg + 32), BIT4 | BIT5 | (7U << 23));
    WriteUnaligned16 ((UINT16 *)(MeCfg + 36), 0xFFFE);
    WriteUnaligned16 ((UINT16 *)(MeCfg + 40), 0xFFFE);
    MeCfg[104] = 1;
#endif
    MeCfg[107] = 1;                                   // power save on, as the vendor driver configures it; after a
                                                      // join it follows traffic (AicPsSet: off while busy)
    Status = AicCall (AIC_ME_CONFIG, AIC_TASK_ME, MeCfg, sizeof (MeCfg), AIC_ME_CONFIG + 1, NULL, 0, NULL, 3000);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    ZeroMem (Chans, sizeof (Chans));
    for (N = 0; N < ARRAY_SIZE (F24); N++) {
      WriteUnaligned16 ((UINT16 *)(Chans + N * 6), F24[N]);
      Chans[N * 6 + 4] = 20;
    }

    for (N = 0; N < ARRAY_SIZE (F5); N++) {
      WriteUnaligned16 ((UINT16 *)(Chans + 84 + N * 6), F5[N]);
      Chans[84 + N * 6 + 2] = 1;
      Chans[84 + N * 6 + 4] = 20;
    }

    Chans[252] = (UINT8)ARRAY_SIZE (F24);
    Chans[253] = (UINT8)ARRAY_SIZE (F5);
    Status     = AicCall (AIC_ME_CHAN_CONFIG, AIC_TASK_ME, Chans, sizeof (Chans), AIC_ME_CHAN_CONFIG + 1, NULL, 0, NULL, 3000);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    ZeroMem (MmStart, sizeof (MmStart));
    WriteUnaligned32 ((UINT32 *)(MmStart + 64), 300); // uapsd timeout
    WriteUnaligned16 ((UINT16 *)(MmStart + 68), 20);  // low-power clock accuracy
    Status = AicCall (AIC_MM_START, AIC_TASK_MM, MmStart, sizeof (MmStart), AIC_MM_START + 1, NULL, 0, NULL, 3000);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    ZeroMem (AddIf, sizeof (AddIf));
    CopyMem (AddIf + 2, gAicMac, 6);                  // type 0: station
    ZeroMem (Out, sizeof (Out));
    Status = AicCall (AIC_MM_ADD_IF, AIC_TASK_MM, AddIf, sizeof (AddIf), AIC_MM_ADD_IF + 1, Out, sizeof (Out), &Len, 3000);
    if (EFI_ERROR (Status) || (Out[0] != 0)) {
      return EFI_DEVICE_ERROR;
    }

    gAicVif = Out[1];
  }

  DEBUG ((DEBUG_ERROR, "Aic8800: up, MAC %02x:%02x:%02x:%02x:%02x:%02x\n",
          gAicMac[0], gAicMac[1], gAicMac[2], gAicMac[3], gAicMac[4], gAicMac[5]));
  return EFI_SUCCESS;
}

/**
  Scan 2.4 GHz channels 1-11 and the non-DFS 5 GHz channels; results land in gAicBss.
**/
EFI_STATUS
AicScan (
  VOID
  )
{
  STATIC UINT8         Scan[376];
  STATIC CONST UINT16  F24[] = { 2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462 };
  STATIC CONST UINT16  F5[]  = { 5180, 5200, 5220, 5240, 5745, 5765, 5785, 5805, 5825 };
  UINTN                N;
  UINTN                C;
  EFI_STATUS           Status;

  ZeroMem (Scan, sizeof (Scan));
  for (N = 0, C = 0; N < ARRAY_SIZE (F24); N++, C++) {
    WriteUnaligned16 ((UINT16 *)(Scan + C * 6), F24[N]);
    Scan[C * 6 + 4] = 20;
  }

  for (N = 0; N < ARRAY_SIZE (F5); N++, C++) {
    WriteUnaligned16 ((UINT16 *)(Scan + C * 6), F5[N]);
    Scan[C * 6 + 2] = 1;
    Scan[C * 6 + 4] = 20;
  }

  SetMem (Scan + 352, 6, 0xFF);                     // any BSSID
  Scan[366]    = gAicVif;
  Scan[367]    = (UINT8)C;
  Scan[368]    = 1;                                 // one SSID entry, empty = wildcard
  gAicBssCount = 0;
  Status       = AicCall (AIC_SCANU_START, AIC_TASK_SCANU, Scan, sizeof (Scan), AIC_SCANU_STARTED, NULL, 0, NULL, 3000);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return AicRecvFor (AIC_SCANU_DONE, 15000, NULL, 0, NULL) ? EFI_SUCCESS : EFI_TIMEOUT;
}

/**
  Join one access point: SM_CONNECT, wait for the association, run the WPA2 handshake (when Pmk is given), install
  the keys, open the control port. On success gAicLinkUp is TRUE.
**/
EFI_STATUS
AicJoin (
  IN CONST AIC_BSS  *Bss,
  IN CONST UINT8    *Pmk  OPTIONAL
  )
{
  STATIC UINT8  Conn[320];
  STATIC CONST UINT8  RsnIe[22] = {     // RSN v1, group CCMP, pairwise CCMP, AKM PSK, no capabilities
    0x30, 20, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 2, 0, 0
  };
  UINT8       Out[64];
  UINT8       Key[44];
  UINT8       Port[2];
  UINT8       Tk[16];
  UINT8       Gtk[32];
  UINT8       GtkLen;
  UINT8       GtkIdx;
  UINT16      Len;
  UINTN       Ms;
  EFI_STATUS  Status;

  gAicLinkUp               = FALSE;
  gAicSnpMode.MediaPresent = FALSE;
  ZeroMem (Conn, sizeof (Conn));
  Conn[0] = (UINT8)AsciiStrLen (Bss->Net.Ssid);
  CopyMem (Conn + 1, Bss->Net.Ssid, Conn[0]);
  CopyMem (Conn + 34, Bss->Net.Bssid, 6);           // this access point
  WriteUnaligned16 ((UINT16 *)(Conn + 40), 0xFFFF); // channel: the firmware takes it from its scan
  if (Pmk != NULL) {
    WriteUnaligned32 ((UINT32 *)(Conn + 48), 0x0B); // control port to host | unencrypted control port | WPA/WPA2
    WriteUnaligned16 ((UINT16 *)(Conn + 54), sizeof (RsnIe));
    CopyMem (Conn + 64, RsnIe, sizeof (RsnIe));
  }

  Conn[52] = 0x88;                                  // EAPOL ethertype, network order
  Conn[53] = 0x8E;
  Conn[59] = 0;                                     // open system authentication
  Conn[61] = gAicVif;
  gAicConnIndSeen = FALSE;
  gAicDiscSeen    = FALSE;
  gAicDiscReason  = 0;
  gAicStaIdx      = 0xFF;
  if (Pmk != NULL) {
    AicWpaStart (Pmk);
  }

  ZeroMem (Out, sizeof (Out));
  Status = AicCall (AIC_SM_CONNECT, AIC_TASK_SM, Conn, sizeof (Conn), AIC_SM_CONNECT + 1, Out, sizeof (Out), &Len, 5000);
  if (EFI_ERROR (Status) || (Out[0] != 0)) {
    DEBUG ((DEBUG_ERROR, "Aic8800: SM_CONNECT %r, status %u\n", Status, Out[0]));
    return EFI_ERROR (Status) ? Status : EFI_DEVICE_ERROR;
  }

  for (Ms = 0; (Ms < 10000) && !gAicConnIndSeen && !gAicDiscSeen; Ms += 50) {
    AicRecvFor (AIC_WAIT_ANY, 50, NULL, 0, NULL);
  }

  if (!gAicConnIndSeen || (ReadUnaligned16 ((UINT16 *)gAicConnInd) != 0)) {
    DEBUG ((DEBUG_ERROR, "Aic8800: association failed (seen %u, 802.11 status %u, disconnect reason %u)\n",
            gAicConnIndSeen, gAicConnIndSeen ? ReadUnaligned16 ((UINT16 *)gAicConnInd) : 0, gAicDiscReason));
    return EFI_TIMEOUT;
  }

  if (Pmk != NULL) {
    for (Ms = 0; (Ms < 10000) && (AicWpaState () != 2) && (AicWpaState () != 9) && !gAicDiscSeen; Ms += 20) {
      AicRecvFor (AIC_WAIT_ANY, 20, NULL, 0, NULL);
    }

    if (AicWpaState () != 2) {
      DEBUG ((DEBUG_ERROR, "Aic8800: handshake failed (state %u, disconnect reason %u)\n", AicWpaState (), gAicDiscReason));
      //
      // An access point that rejects message 2 (wrong key) resends message 1 and then deauthenticates with
      // reason 15 (4-way handshake timeout) or 2; message 3 never arrives.
      //
      Status = ((AicWpaState () == 1) || (AicWpaState () == 9) || (gAicDiscReason == 15) || (gAicDiscReason == 2)) ?
               EFI_ACCESS_DENIED : EFI_TIMEOUT;
      AicLeave ();
      return Status;
    }

    for (Ms = 0; (Ms < 200) && (gAicTxCfmCount < 2); Ms += 10) {    // let message 4 leave before the keys go in
      AicRecvFor (AIC_WAIT_ANY, 10, NULL, 0, NULL);
    }

    AicWpaKeys (Tk, Gtk, &GtkLen, &GtkIdx);
    ZeroMem (Key, sizeof (Key));
    Key[1]  = gAicStaIdx;
    Key[4]  = 16;
    CopyMem (Key + 8, Tk, 16);
    Key[40] = 2;                                    // CCMP
    Key[41] = gAicVif;
    Key[43] = 1;                                    // pairwise
    ZeroMem (Out, sizeof (Out));
    Status = AicCall (AIC_MM_KEY_ADD, AIC_TASK_MM, Key, sizeof (Key), AIC_MM_KEY_ADD + 1, Out, sizeof (Out), &Len, 3000);
    if (!EFI_ERROR (Status) && (Out[0] == 0)) {
      ZeroMem (Key, sizeof (Key));
      Key[0]  = GtkIdx;
      Key[1]  = 0xFF;
      Key[4]  = GtkLen;
      CopyMem (Key + 8, Gtk, GtkLen);
      Key[40] = 2;
      Key[41] = gAicVif;
      ZeroMem (Out, sizeof (Out));
      Status = AicCall (AIC_MM_KEY_ADD, AIC_TASK_MM, Key, sizeof (Key), AIC_MM_KEY_ADD + 1, Out, sizeof (Out), &Len, 3000);
    }

    ZeroMem (Key, sizeof (Key));
    ZeroMem (Tk, sizeof (Tk));
    ZeroMem (Gtk, sizeof (Gtk));
    if (EFI_ERROR (Status) || (Out[0] != 0)) {
      DEBUG ((DEBUG_ERROR, "Aic8800: key install %r, status %u\n", Status, Out[0]));
      AicLeave ();
      return EFI_DEVICE_ERROR;
    }
  }

  Port[0] = gAicStaIdx;
  Port[1] = 1;
  Status  = AicCall (AIC_ME_SET_CTRL_PORT, AIC_TASK_ME, Port, 2, AIC_ME_SET_CTRL_PORT + 1, NULL, 0, NULL, 3000);
  if (EFI_ERROR (Status)) {
    AicLeave ();
    return Status;
  }

  //
  // Dynamic power save: awake while traffic flows, dozing (and keeping the access point's idle timer happy) when
  // idle. Static power save made downloads bursty (1.0-3.1 MB/s); off was steady but leaves an idle link silent.
  //
  {
    UINT8  Ps;

    Ps      = 0;
    Status  = AicCall (AIC_ME_SET_PS_MODE, AIC_TASK_ME, &Ps, 1, AIC_ME_SET_PS_MODE + 1, NULL, 0, NULL, 3000);
    mPsMode = EFI_ERROR (Status) ? 0xFF : 0;
  }

  mLastTraffic = GetTimeInNanoSecond (GetPerformanceCounter ());

  AicReorderReset ();
  mLastTx                  = GetTimeInNanoSecond (GetPerformanceCounter ());
  mRxHead                  = 0;
  mRxCount                 = 0;
  gAicLinkUp               = TRUE;
  gAicSnpMode.MediaPresent = TRUE;
  DEBUG ((DEBUG_ERROR, "Aic8800: joined \"%a\" via %02x:%02x:%02x:%02x:%02x:%02x\n", Bss->Net.Ssid,
          gAicApMac[0], gAicApMac[1], gAicApMac[2], gAicApMac[3], gAicApMac[4], gAicApMac[5]));
  return EFI_SUCCESS;
}

EFI_STATUS
AicLeave (
  VOID
  )
{
  UINT8  Req[4];

  gAicLinkUp               = FALSE;
  gAicSnpMode.MediaPresent = FALSE;
  AicWpaClear ();
  if (!gAicConnIndSeen || gAicDiscSeen) {
    return EFI_SUCCESS;
  }

  Req[0] = 3;                                       // reason: leaving
  Req[1] = 0;
  Req[2] = gAicVif;
  Req[3] = 0;
  gAicConnIndSeen = FALSE;
  return AicCall (AIC_SM_DISCONNECT, AIC_TASK_SM, Req, 4, AIC_SM_DISCONNECT + 1, NULL, 0, NULL, 3000);
}

/**
  Power save follows traffic: off while data moves (static power save made downloads bursty), on after 10 idle
  seconds so an idle link still talks to the access point (with it off, an idle link was dropped after ~10 min).
  Never called from the receive dispatcher.
**/
STATIC VOID
AicPsSet (
  IN UINT8  Mode
  )
{
  if (gAicLinkUp && (mPsMode != Mode) &&
      !EFI_ERROR (AicCall (AIC_ME_SET_PS_MODE, AIC_TASK_ME, &Mode, 1, AIC_ME_SET_PS_MODE + 1, NULL, 0, NULL, 1000)))
  {
    mPsMode = Mode;
    DEBUG ((DEBUG_ERROR, "Aic8800: power save %a\n", (Mode == 0) ? "off (traffic)" : "on (idle)"));
  }
}

VOID
AicPsWake (
  VOID
  )
{
  if (gAicLinkUp && (mPsMode != 0)) {
    AicPsSet (0);
  }

  mLastTraffic = GetTimeInNanoSecond (GetPerformanceCounter ());
}

/**
  The periodic poll (timer, SNP Receive/GetStatus): drain what the chip has, then do the work the dispatcher
  deferred (a group key from a rekey goes in with MM_KEY_ADD here, outside the dispatch).
**/
VOID
AicPoll (
  VOID
  )
{
  UINT8   Key[44];
  UINT8   Gtk[32];
  UINT8   GtkLen;
  UINT8   GtkIdx;
  UINT8   Out[8];
  UINT16  Len;

  STATIC UINT64  StatStart;
  STATIC UINT64  StatBusy;
  STATIC UINTN   StatPolls;
  UINT64         T0;
  UINT64         Now;
  UINT64         Span;

  if (!gAicChipUp) {
    return;
  }

  STATIC UINT64   LastChipPoll;
  STATIC BOOLEAN  LastHadData;
  BOOLEAN         Busy;

  T0 = GetTimeInNanoSecond (GetPerformanceCounter ());
  StatPolls++;
  //
  // The network stack calls Receive/GetStatus tens of thousands of times a second; asking the chip each time (one
  // CMD52) took half the CPU. Ask at most every 100 us: one read then brings everything that arrived meanwhile.
  //
  //
  // A bus whose empty poll is costly (USB) keeps an idle gap between polls, but not while traffic is flowing: then
  // the poll itself waits on the chip, which returns the moment a frame arrives. Only briefly (4 ms): the poll runs
  // inside the network stack at raised TPL, and a long wait there holds back everything else the stack has to do.
  // With 50 ms the download sat idle ~20 ms at a time (1.4-2.0 MB/s); 4 ms gives 2.8-3.1 MB/s (48 MB bench, A7A).
  //
  Busy = (BOOLEAN)(!gAicBus->BlockFramed && gAicLinkUp && (T0 >= mLastTraffic) && (T0 - mLastTraffic < 300000000ULL));
  if ((AicRxPeekLen () == 0) && (LastHadData || Busy || (T0 - LastChipPoll >= gAicBus->IdleGapNs))) {
    UINTN  Reads;

    LastChipPoll = T0;
    Reads        = gAicStatReads;
    AicRecvFor (AIC_WAIT_ANY, Busy ? 4 : 0, NULL, 0, NULL);
    LastHadData  = (BOOLEAN)(gAicStatReads != Reads);      // more may be waiting: do not sit out the idle gap
  }

  if (gAicLinkUp) {
    UINT64  Idle;

    AicReorderTimeout ();
    //
    // Time since the last frame, from a fresh timestamp: the receive work above can move mLastTraffic past T0, and
    // the unsigned difference must not wrap (it did, flipping power save on and off every poll during downloads).
    //
    Idle = GetTimeInNanoSecond (GetPerformanceCounter ());
    Idle = (Idle > mLastTraffic) ? (Idle - mLastTraffic) : 0;
    if ((mPsMode == 0) && (Idle > 10000000000ULL)) {
      AicPsSet (1);
    }

    //
    // Keep-alive: access points drop a client that sends nothing (this one after ~10 min, reason 7), whatever its
    // power save state. After 30 s without a frame out, send the access point one 60-byte frame with the local
    // experimental EtherType 0x88B5, which nothing on the network acts on.
    //
    if ((T0 > mLastTx) && (T0 - mLastTx > 30000000000ULL)) {
      UINT8  Ka[60];

      ZeroMem (Ka, sizeof (Ka));
      CopyMem (Ka, gAicApMac, 6);
      CopyMem (Ka + 6, gAicMac, 6);
      Ka[12] = 0x88;
      Ka[13] = 0xB5;
      mLastTx = T0;
      AicSendEthernet (Ka, sizeof (Ka));
    }
  }

  if (gAicLinkUp && AicWpaTakeRekey (Gtk, &GtkLen, &GtkIdx)) {
    ZeroMem (Key, sizeof (Key));
    Key[0]  = GtkIdx;
    Key[1]  = 0xFF;
    Key[4]  = GtkLen;
    CopyMem (Key + 8, Gtk, GtkLen);
    Key[40] = 2;
    Key[41] = gAicVif;
    ZeroMem (Out, sizeof (Out));
    AicCall (AIC_MM_KEY_ADD, AIC_TASK_MM, Key, sizeof (Key), AIC_MM_KEY_ADD + 1, Out, sizeof (Out), &Len, 3000);
    DEBUG ((DEBUG_ERROR, "Aic8800: group key rekeyed (index %u, status %u)\n", GtkIdx, Out[0]));
    ZeroMem (Key, sizeof (Key));
    ZeroMem (Gtk, sizeof (Gtk));
  }

  //
  // Development statistics, every 2 s while joined: where the driver's time goes.
  //
  Now       = GetTimeInNanoSecond (GetPerformanceCounter ());
  StatBusy += Now - T0;
  if (StatStart == 0) {
    StatStart = Now;
  }

  Span = Now - StatStart;
  if (Span >= 2000000000ULL) {
    if (gAicLinkUp) {
      DEBUG ((DEBUG_INFO, "Aic8800 stats 2s: reads %u (%u KB), frames %u (reorder flag %u, out of order %u), rxq %u, dropped %u, tx %u, busy %u%%\n",
              gAicStatReads, gAicStatReadBytes / 1024, gAicStatRxFrames, gAicStatReord, gAicStatOoo, mRxCount, mRxDropped,
              gAicStatTx, (UINT32)DivU64x64Remainder (StatBusy * 100, Span, NULL)));
    }

    StatStart         = Now;
    StatBusy          = 0;
    StatPolls         = 0;
    gAicStatReads     = 0;
    gAicStatReadBytes = 0;
    gAicStatTx        = 0;
    gAicStatTxWaits   = 0;
    gAicStatRxFrames  = 0;
    gAicStatReord     = 0;
    gAicStatOoo       = 0;
  }
}
