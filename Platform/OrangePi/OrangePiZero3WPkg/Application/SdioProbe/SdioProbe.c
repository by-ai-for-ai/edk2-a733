/** @file
  SdioProbe - development harness for Wi-Fi in the firmware (Orange Pi Zero 3W).

  Powers the board's AICSemi AIC8800D80 Wi-Fi chip and enumerates it over SDIO on the A733's second SD/MMC
  controller (SMHC1, 0x04021000), then prints what it finds. Milestone 1 of the firmware Wi-Fi driver: it proves
  the power-up, pins, clocks and the SDIO command layer before any chip-specific protocol.

  Board facts (measured on the Zero 3W under Linux, 2026-12-10; see research/wifi/):
    - chip reset WL_REG_ON = PM1, active low (mmc-pwrseq-simple), 200 ms after release before the first command;
    - SDIO pins PG0-PG5 function 2 (sdc1), pull-ups on CMD/DAT;
    - SMHC1 module clock CCU 0x0D10 (as SMHC0's 0x0D00), bus gate b0 + reset b16 at CCU 0x0D1C;
    - card supply DCDC1 3.3 V and I/O supply CLDO1 1.8 V, both always on (no PMIC access here).
  The controller code is the same as SunxiMmcDxe's (SMHC0), with the base and clock registers of SMHC1.

  Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiApplicationEntryPoint.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>
#include <Guid/FileInfo.h>
#include <Library/BaseCryptLib.h>
#include <Protocol/Rng.h>

#define SMHC1_BASE          0x04021000UL
#define A733_CCU            0x02002000UL
#define A733_PIO_PG         (0x02000000UL + 0x80UL + 6UL * 0x80UL)   // bank G, stride 0x80
#define A733_PIO_POW_MOD    0x02000040UL
#define A733_RPIO_PM        (0x07025000UL + 1UL * 0x30UL)            // r_pio bank M, stride 0x30
#define CCU_SMHC1_CLK       0x0D10
#define CCU_SMHC1_BGR       0x0D1C

#define SMHC_GCTRL   0x00
#define SMHC_CLKCR   0x04
#define SMHC_TMOUT   0x08
#define SMHC_WIDTH   0x0C
#define SMHC_BLKSZ   0x10
#define SMHC_BYTECNT 0x14
#define SMHC_CMDR    0x18
#define SMHC_CARG    0x1C
#define SMHC_RESP0   0x20
#define SMHC_IMASK   0x30
#define SMHC_RINT    0x38
#define SMHC_STATUS  0x3C
#define SMHC_NTSR    0x5C
#define SMHC_FIFO    0x200

#define GCTRL_HW_RESET    (BIT0 | BIT1 | BIT2)
#define GCTRL_AHB         BIT31
#define CLKCR_CARD_ON     BIT16
#define CMD_RESP_EXPIRE   BIT6
#define CMD_LONG_RESP     BIT7
#define CMD_CHECK_CRC     BIT8
#define CMD_WAIT_PRE_OVER BIT13
#define CMD_SEND_INIT     BIT15
#define CMD_UPCLK_ONLY    BIT21
#define CMD_START         BIT31
#define RINT_CMD_DONE     BIT2
#define RINT_RESP_TIMEOUT BIT8
#define RINT_ERRORS       0xbbc2U
#define STATUS_CARD_BUSY  BIT9
#define STATUS_FIFO_EMPTY BIT2
#define STATUS_FIFO_FULL  BIT3
#define GCTRL_FIFO_RESET  BIT1
#define CMD_DATA_EXPIRE   BIT9
#define CMD_WRITE         BIT10
#define RINT_DATA_OVER    BIT3

//
// AIC8800D80 host interface (facts from the Apache-2.0 aic8800 driver core, rcore-os/tgoskits crate aic8800 0.3.3:
// common/mod.rs, registers.rs, protocol.rs, rx.rs). Function 1 carries commands and data on the D80; its "v3"
// register layout:
//
#define AIC_F1_INT_ENABLE   0x00
#define AIC_F1_SLEEP        0x01    // bit 4: interface ready
#define AIC_F1_WAKEUP       0x02
#define AIC_F1_FLOW         0x03    // free command/data credits
#define AIC_F1_MISC_INT     0x04    // receive length / other-interrupt flag
#define AIC_F1_BYTE_LEN     0x05
#define AIC_F1_BYTE_LEN_MSB 0x06
#define AIC_F1_BYTE_EN      0x07
#define AIC_F1_RD_FIFO      0x0F
#define AIC_F1_WR_FIFO      0x10
#define AIC_WAKEUP_VALUE    0x11
#define AIC_INTS_ENABLED    0x07    // data | command | error
#define AIC_BLOCK           512
#define AIC_TYPE_CMD_RSP    0x11
#define AIC_TYPE_PRINT      0x13
#define AIC_TASK_DBG        1
#define AIC_TASK_DRV        100
#define AIC_DBG_MEM_READ    0x0400
#define AIC_DBG_MEM_WRITE   0x0402
#define AIC_DBG_BLOCK_WRITE 0x040B
#define AIC_DBG_START_APP   0x040D
#define AIC_DBG_BLOCK_DATA  1024
#define AIC_TASK_MM         0
#define AIC_MM_RESET        0x0000
#define AIC_MM_SET_RF_CALIB 0x0069
#define AIC_MM_GET_MAC      0x0073
#define AIC_MM_TXPWR_LVL    0x0077
#define AIC_MM_STACK_START  0x007B
#define AIC_MM_FW_VERSION   0x0080
#define AIC_FW_ADDR         0x00120000
#define AIC_MM_START        0x0002
#define AIC_MM_ADD_IF       0x0006
#define AIC_TASK_SCANU      4
#define AIC_TASK_ME         5
#define AIC_SCANU_START     0x1000
#define AIC_SCANU_DONE      0x1001
#define AIC_SCANU_STARTED   0x1009
#define AIC_ME_CONFIG       0x1400
#define AIC_ME_CHAN_CONFIG  0x1402
#define AIC_CHIP_REV_ADDR   0x40500000

#define R_SHORT_CRC   (CMD_RESP_EXPIRE | CMD_CHECK_CRC)     // R1, R5, R6
#define R_SHORT_NOCRC (CMD_RESP_EXPIRE)                     // R4 (CMD5): no CRC

#define CCU_IDENT     (BIT31 | 29)    // 24 MHz / 30 -> 400 kHz card clock (2x timing mode)
#define CCU_TRANSFER  (BIT31 | 0)     // 24 MHz -> 12 MHz card clock

STATIC UINT32
Rd (
  IN UINT32  Off
  )
{
  return MmioRead32 (SMHC1_BASE + Off);
}

STATIC VOID
Wr (
  IN UINT32  Off,
  IN UINT32  Val
  )
{
  MmioWrite32 (SMHC1_BASE + Off, Val);
}

STATIC EFI_STATUS
UpdateClock (
  VOID
  )
{
  UINTN  Spin;

  Wr (SMHC_CMDR, CMD_START | CMD_UPCLK_ONLY | CMD_WAIT_PRE_OVER);
  for (Spin = 0; Spin < 100000; Spin++) {
    if ((Rd (SMHC_CMDR) & CMD_START) == 0) {
      Wr (SMHC_RINT, 0xFFFFFFFF);
      return EFI_SUCCESS;
    }

    MicroSecondDelay (10);
  }

  return EFI_TIMEOUT;
}

STATIC EFI_STATUS
SetClock (
  IN UINT32  CcuValue
  )
{
  EFI_STATUS  Status;

  Wr (SMHC_CLKCR, Rd (SMHC_CLKCR) & ~CLKCR_CARD_ON);
  Status = UpdateClock ();
  if (EFI_ERROR (Status)) {
    return Status;
  }

  MmioWrite32 (A733_CCU + CCU_SMHC1_CLK, CcuValue);
  MicroSecondDelay (100);
  Wr (SMHC_CLKCR, Rd (SMHC_CLKCR) & ~0xFFU);
  Status = UpdateClock ();
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Wr (SMHC_CLKCR, Rd (SMHC_CLKCR) | CLKCR_CARD_ON);
  return UpdateClock ();
}

STATIC EFI_STATUS
Command (
  IN  UINT32  Index,
  IN  UINT32  Arg,
  IN  UINT32  Flags,
  OUT UINT32  *Resp OPTIONAL
  )
{
  UINT32  Rint;
  UINTN   Spin;

  Wr (SMHC_RINT, 0xFFFFFFFF);
  Wr (SMHC_CARG, Arg);
  Wr (SMHC_CMDR, CMD_START | CMD_WAIT_PRE_OVER | Flags | (Index & 0x3F));
  for (Spin = 0; ; Spin++) {
    Rint = Rd (SMHC_RINT);
    if ((Rint & RINT_ERRORS) != 0) {
      Wr (SMHC_RINT, 0xFFFFFFFF);
      return ((Rint & RINT_RESP_TIMEOUT) != 0) ? EFI_TIMEOUT : EFI_DEVICE_ERROR;
    }

    if ((Rint & RINT_CMD_DONE) != 0) {
      break;
    }

    if (Spin >= 100000) {
      return EFI_TIMEOUT;
    }

    MicroSecondDelay (10);
  }

  if (Resp != NULL) {
    *Resp = Rd (SMHC_RESP0);
  }

  Wr (SMHC_RINT, 0xFFFFFFFF);
  return EFI_SUCCESS;
}

//
// CMD52 IO_RW_DIRECT: one byte of function Func's register space. R5 flags (response bits 15:8) checked:
// COM_CRC_ERROR 0x80, ILLEGAL_COMMAND 0x40, ERROR 0x08, FUNCTION_NUMBER 0x02, OUT_OF_RANGE 0x01.
//
STATIC EFI_STATUS
Cmd52 (
  IN  UINT8    Func,
  IN  UINT32   Addr,
  IN  BOOLEAN  Write,
  IN  UINT8    In,
  OUT UINT8    *Out OPTIONAL
  )
{
  EFI_STATUS  Status;
  UINT32      Resp;

  Status = Command (
             52,
             (Write ? BIT31 : 0) | ((UINT32)(Func & 7) << 28) | ((Addr & 0x1FFFF) << 9) | In,
             R_SHORT_CRC,
             &Resp
             );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (((Resp >> 8) & 0xCB) != 0) {
    return EFI_DEVICE_ERROR;
  }

  if (Out != NULL) {
    *Out = (UINT8)Resp;
  }

  return EFI_SUCCESS;
}

STATIC UINT8
Rd52 (
  IN UINT8   Func,
  IN UINT32  Addr
  )
{
  UINT8  V;

  V = 0xEE;
  if (EFI_ERROR (Cmd52 (Func, Addr, FALSE, 0, &V))) {
    Print (L"    CMD52 read f%u 0x%05x failed\n", Func, Addr);
  }

  return V;
}

//
// CMD53 IO_RW_EXTENDED on a fixed address (a FIFO register): Bytes bytes in block mode (multiples of 512) or byte
// mode (1-512). PIO through the controller FIFO, as SunxiMmcDxe reads blocks.
//
STATIC EFI_STATUS
Cmd53 (
  IN     UINT8    Func,
  IN     UINT32   Addr,
  IN     BOOLEAN  Write,
  IN OUT UINT32   *Buf,
  IN     UINT32   Bytes
  )
{
  BOOLEAN  Block;
  UINT32   Count;
  UINT32   Words;
  UINT32   W;
  UINT32   Rint;
  UINTN    Spin;

  Block = (BOOLEAN)((Bytes >= AIC_BLOCK) && ((Bytes % AIC_BLOCK) == 0));
  Count = Block ? (Bytes / AIC_BLOCK) : (Bytes & 0x1FF);       // byte mode: 0 means 512
  Words = (Bytes + 3) / 4;
  Wr (SMHC_GCTRL, Rd (SMHC_GCTRL) | GCTRL_FIFO_RESET);
  for (Spin = 0; ((Rd (SMHC_GCTRL) & GCTRL_FIFO_RESET) != 0) && (Spin < 100000); Spin++) {
  }

  Wr (SMHC_GCTRL, Rd (SMHC_GCTRL) | GCTRL_AHB);
  Wr (SMHC_BLKSZ, Block ? AIC_BLOCK : Bytes);
  Wr (SMHC_BYTECNT, Bytes);
  Wr (SMHC_RINT, 0xFFFFFFFF);
  Wr (
    SMHC_CARG,
    (Write ? BIT31 : 0) | ((UINT32)(Func & 7) << 28) | (Block ? BIT27 : 0) | ((Addr & 0x1FFFF) << 9) | Count
    );
  Wr (
    SMHC_CMDR,
    CMD_START | CMD_WAIT_PRE_OVER | R_SHORT_CRC | CMD_DATA_EXPIRE | (Write ? CMD_WRITE : 0) | 53
    );
  for (W = 0; W < Words; W++) {
    for (Spin = 0; ; Spin++) {
      if ((Rd (SMHC_STATUS) & (Write ? STATUS_FIFO_FULL : STATUS_FIFO_EMPTY)) == 0) {
        break;
      }

      Rint = Rd (SMHC_RINT);
      if (((Rint & RINT_ERRORS) != 0) || (Spin > 2000000)) {
        Print (L"    CMD53 %a f%u 0x%x %u bytes: stuck at word %u, RINT %08x STATUS %08x\n",
               Write ? "write" : "read", Func, Addr, Bytes, W, Rint, Rd (SMHC_STATUS));
        return EFI_DEVICE_ERROR;
      }
    }

    if (Write) {
      MmioWrite32 (SMHC1_BASE + SMHC_FIFO, Buf[W]);
    } else {
      Buf[W] = MmioRead32 (SMHC1_BASE + SMHC_FIFO);
    }
  }

  for (Spin = 0; ; Spin++) {
    Rint = Rd (SMHC_RINT);
    if ((Rint & RINT_ERRORS) != 0) {
      Print (L"    CMD53 %a: RINT %08x after data\n", Write ? "write" : "read", Rint);
      return EFI_DEVICE_ERROR;
    }

    if ((Rint & RINT_DATA_OVER) != 0) {
      break;
    }

    if (Spin > 2000000) {
      Print (L"    CMD53 %a: no data-over, RINT %08x\n", Write ? "write" : "read", Rint);
      return EFI_TIMEOUT;
    }
  }

  Wr (SMHC_RINT, 0xFFFFFFFF);
  return EFI_SUCCESS;
}

//
// The CRC-8 the D80 checks in byte 3 of every host-to-chip header (polynomial 0x07, as the aic8800 crate's
// crc8_ponl_107).
//
STATIC UINT8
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

//
// A command frame: 4-byte SDIO header (12-bit length, type, CRC-8), a dummy word, the 8-byte message header
// (message, destination task, source task, parameter length) and the parameters, padded to whole 512-byte blocks.
// Returns the frame length.
//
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
  Len     = (4 + 4 + 8 + ParamLen + 3) & ~3U;
  if ((Len % AIC_BLOCK) != 0) {
    Len = ((Len + 4) + AIC_BLOCK - 1) & ~(AIC_BLOCK - 1);
  }

  ZeroMem (Frame, Len);
  Frame[0] = (UINT8)WireLen;
  Frame[1] = (UINT8)((WireLen >> 8) & 0x0F);
  Frame[2] = AIC_TYPE_CMD_RSP;
  Frame[3] = AicCrc8 (Frame, 3);
  WriteUnaligned16 ((UINT16 *)(Frame + 8), MsgId);
  WriteUnaligned16 ((UINT16 *)(Frame + 10), Dest);
  WriteUnaligned16 ((UINT16 *)(Frame + 12), AIC_TASK_DRV);
  WriteUnaligned16 ((UINT16 *)(Frame + 14), ParamLen);
  CopyMem (Frame + 16, Param, ParamLen);
  return Len;
}

STATIC EFI_HANDLE  mImage;
STATIC UINT32      mRx[112 * AIC_BLOCK / 4];   // the largest function-1 read: 112 blocks
STATIC BOOLEAN mVerbose = TRUE;

//
// Scan results (SCANU_RESULT_IND 0x1004): 12-byte header {length u16, framectrl u16, center_freq u16, band, sta_idx,
// inst_nbr, rssi s8, pad 2} then the received beacon/probe response; BSSID at frame +16, capability at +34, IEs at +36.
// Each BSSID is printed once.
//
#define AIC_SCANU_RESULT_IND  0x1004
STATIC UINT8   mSeen[64][6];
STATIC UINTN   mSeenCount;
STATIC CHAR8   mTargetSsid[33];
STATIC INT8    mTargetRssi = -128;
STATIC UINT16  mTargetFreq;
STATIC UINT8   mTargetRsn[64];
STATIC UINT8   mTargetRsnLen;

STATIC VOID
AicScanResult (
  IN CONST UINT8  *P,
  IN UINT16       Plen
  )
{
  UINT16        FrameLen;
  UINT16        Freq;
  INT8          Rssi;
  CONST UINT8   *F;
  CONST UINT8   *Ie;
  UINTN         IeLen;
  UINTN         I;
  CHAR8         Ssid[33];
  CONST CHAR8   *Sec;
  UINT16        Cap;

  if (Plen < 12 + 36) {
    return;
  }

  FrameLen = ReadUnaligned16 ((UINT16 *)P);
  Freq     = ReadUnaligned16 ((UINT16 *)(P + 4));
  Rssi     = (INT8)P[9];
  F        = P + 12;
  if ((FrameLen < 36) || (12 + (UINTN)FrameLen > Plen)) {
    FrameLen = (UINT16)(Plen - 12);
  }

  for (I = 0; I < mSeenCount; I++) {
    if (CompareMem (mSeen[I], F + 16, 6) == 0) {
      return;
    }
  }

  if (mSeenCount < 64) {
    CopyMem (mSeen[mSeenCount++], F + 16, 6);
  }

  Cap     = ReadUnaligned16 ((UINT16 *)(F + 34));
  Sec     = ((Cap & BIT4) != 0) ? "WEP?" : "open";
  Ssid[0] = 0;
  Ie      = F + 36;
  IeLen   = FrameLen - 36;
  while (IeLen >= 2) {
    UINT8  Id  = Ie[0];
    UINT8  Len = Ie[1];

    if ((UINTN)Len + 2 > IeLen) {
      break;
    }

    if ((Id == 0) && (Len <= 32)) {
      CopyMem (Ssid, Ie + 2, Len);
      Ssid[Len] = 0;
    } else if (Id == 48) {
      Sec = "WPA2/3";
      if ((mTargetSsid[0] != 0) && (AsciiStrCmp (Ssid, mTargetSsid) == 0) && (Rssi > mTargetRssi) && (Len + 2 <= sizeof (mTargetRsn))) {
        mTargetRssi   = Rssi;
        mTargetFreq   = Freq;
        mTargetRsnLen = (UINT8)(Len + 2);
        CopyMem (mTargetRsn, Ie, Len + 2);
      }
    } else if ((Id == 221) && (Len >= 4) && (Ie[2] == 0x00) && (Ie[3] == 0x50) && (Ie[4] == 0xF2) && (Ie[5] == 1) &&
               (AsciiStrCmp (Sec, "WPA2/3") != 0)) {
      Sec = "WPA";
    }

    IeLen -= (UINTN)Len + 2;
    Ie    += (UINTN)Len + 2;
  }

  Print (L"    %4d dBm  %4u MHz  %02x:%02x:%02x:%02x:%02x:%02x  %-6a  \"%a\"\n", Rssi, Freq,
         F[16], F[17], F[18], F[19], F[20], F[21], Sec, (Ssid[0] != 0) ? Ssid : "(hidden)");
}

//
// Events the dispatcher latches whatever message is being awaited (they can share a read with a confirm).
//
#define AIC_TYPE_DATA          0x00
#define AIC_TYPE_DATA_TX       0x01
#define AIC_TYPE_DATA_CFM      0x12
#define AIC_SM_CONNECT_IND     0x1802
#define AIC_SM_DISCONNECT_IND  0x1805
#define AIC_WAIT_ANY           0xFFFF     // poll: no message awaited, no timeout message

STATIC BOOLEAN  mConnIndSeen;
STATIC UINT8    mApMac[6];
STATIC UINT8    mStaIdx = 0xFF;
STATIC UINT8    mConnInd[852];
STATIC UINT16   mConnIndLen;
STATIC BOOLEAN  mDiscSeen;
STATIC UINT16   mDiscReason;
STATIC UINTN    mTxCfmCount;
STATIC UINT32   mTxCfmStatus;
STATIC UINTN    mRxDataCount;
STATIC UINTN    mRxDecrypted;

STATIC VOID AicOnEthernet (IN UINT8 *Eth, IN UINTN Len);

//
// One received MPDU (decr_status from the hardware header) -> Ethernet frames, as the crate's decapsulate_data_frames
// and the vendor rx path: 802.11 header (+QoS, +HT control, +addr4), security header by cipher, LLC/SNAP.
//
STATIC UINT8  mEth[2400];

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
  UINTN        Hdr;
  UINTN        Crypto;
  UINTN        P;
  CONST UINT8  *Da;
  CONST UINT8  *Sa;
  CONST UINT8  *Llc;
  UINTN        LlcLen;
  UINTN        Sub;
  UINTN        MsduLen;

  mRxDataCount++;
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
  if (Qos && (Len > Hdr) && ((F[Hdr] & 0x80) != 0)) {
    Sub = 1;                       // A-MSDU
  } else {
    Sub = 0;
  }

  Hdr += (Qos ? 2 : 0) + (((Fc & 0x8000) != 0) ? 4 : 0);
  switch (Decr) {
    case 0:  Crypto = 0;  break;
    case 1:  Crypto = 4;  break;
    case 2:
    case 3:  Crypto = 8;  break;
    case 7:  Crypto = 18; break;
    default: return;
  }

  if (Decr != 0) {
    mRxDecrypted++;
  }

  P = Hdr + Crypto;
  if (Len < P + 8) {
    return;
  }

  if (Sub != 0) {
    for (Sub = P; Sub + 14 <= Len; ) {
      MsduLen = (F[Sub + 12] << 8) | F[Sub + 13];
      if ((MsduLen < 8) || (Sub + 14 + MsduLen > Len) || (MsduLen > sizeof (mEth) - 12)) {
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
      (LlcLen - 6 > sizeof (mEth) - 12)) {
    return;
  }

  CopyMem (mEth, Da, 6);
  CopyMem (mEth + 6, Sa, 6);
  CopyMem (mEth + 12, Llc + 6, LlcLen - 6);
  AicOnEthernet (mEth, 12 + LlcLen - 6);
}

//
// Wait for the chip to have something to read and read it. Every frame is parsed: a command/indication frame whose
// message ID is Want completes the wait (its parameters go to Param, at most ParamMax bytes); firmware log text is
// printed; other messages are listed when verbose. Returns TRUE when Want arrived.
//   Length decode (aic8800 crate, RegisterMap::v3 receive_length): reg 0x04 bit 7 = other interrupt; 120, or 127
//   after OR-ing bit 3 = byte mode (reg 0x05 x 4 bytes); above 120 = (v & 7) blocks; else (v & 0x7F) blocks.
//
STATIC BOOLEAN
AicRecvFor (
  IN  UINT16  Want,
  IN  UINTN   TimeoutMs,
  OUT UINT8   *Param     OPTIONAL,
  IN  UINT16  ParamMax,
  OUT UINT16  *ParamLen  OPTIONAL
  )
{
  UINTN    Ticks;
  UINT8    V;
  UINT32   Bytes;
  UINT8    *B;
  UINT8    *P;
  UINT32   Off;
  UINT32   PktLen;
  UINT8    Type;
  UINT16   Id;
  UINT16   Plen;
  UINT32   I;
  BOOLEAN  Found;

  Found = FALSE;
  for (Ticks = 0; Ticks < TimeoutMs * 5; Ticks++) {      // 0.2 ms per idle poll
    V = Rd52 (1, AIC_F1_MISC_INT);
    if (V == 0) {
      MicroSecondDelay (200);
      continue;
    }

    if ((V & 0x80) != 0) {
      Print (L"    receive: other interrupt (status %02x), clearing\n", V);
      Cmd52 (1, AIC_F1_SLEEP, TRUE, (UINT8)(Rd52 (1, AIC_F1_SLEEP) & ~1), NULL);
      continue;
    }

    if ((V == 120) || ((V | 8) == 127)) {
      Bytes = (UINT32)Rd52 (1, AIC_F1_BYTE_LEN) * 4;
    } else if ((V | 8) > 120) {
      Bytes = (V & 0x07) * AIC_BLOCK;
    } else {
      Bytes = (V & 0x7F) * AIC_BLOCK;
    }

    if ((Bytes == 0) || (Bytes > sizeof (mRx))) {
      Print (L"    receive: status %02x gives %u bytes, ignored\n", V, Bytes);
      continue;
    }

    if (EFI_ERROR (Cmd53 (1, AIC_F1_RD_FIFO, FALSE, mRx, Bytes))) {
      return FALSE;
    }

    B   = (UINT8 *)mRx;
    Off = 0;
    while (Off + 4 <= Bytes) {
      PktLen = B[Off] | (B[Off + 1] << 8);
      if (PktLen == 0) {
        break;
      }

      Type = B[Off + 2] & 0x7F;
      if (Type == AIC_TYPE_DATA) {
        //
        // Data: a 60-byte hardware header (decr_status in bits 2-4 of the word at +36), then the MPDU.
        //
        if ((PktLen < 24) || (Off + 60 + PktLen > Bytes)) {
          Print (L"    receive: data frame of %u bytes at %u overruns the %u-byte read\n", PktLen, Off, Bytes);
          break;
        }

        AicRxData (B + Off + 60, PktLen, (UINT8)((ReadUnaligned32 ((UINT32 *)(B + Off + 36)) >> 2) & 7));
        Off += (60 + PktLen + 3) & ~3U;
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
          if (Id != Want) {
            AicScanResult (P, Plen);
          }
        } else if (Id == AIC_SM_CONNECT_IND) {
          mConnIndLen = MIN (Plen, (UINT16)sizeof (mConnInd));
          CopyMem (mConnInd, P, mConnIndLen);
          CopyMem (mApMac, mConnInd + 2, 6);      // needed at once: M1 can follow in this same read
          mStaIdx      = mConnInd[10];
          mConnIndSeen = TRUE;
        } else if (Id == AIC_SM_DISCONNECT_IND) {
          mDiscReason = ReadUnaligned16 ((UINT16 *)P);
          mDiscSeen   = TRUE;
          Print (L"    SM_DISCONNECT_IND: reason %u\n", mDiscReason);
        } else if ((Id == 0x004F) || (Id == 0x140B) || (Id == 0x002C) || (Id == 0x002D)) {
          // channel survey, tx credits update, TBTT: routine
        } else if (mVerbose || (Id != Want)) {
          Print (L"    message %04x%a, %u parameter bytes:", Id, (Id == Want) ? "" : " (not the one awaited)", Plen);
          for (I = 0; (I < Plen) && (I < 24); I++) {
            Print (L" %02x", P[I]);
          }

          Print (L"\n");
        }
      } else if (Type == AIC_TYPE_DATA_CFM) {
        mTxCfmCount++;
        mTxCfmStatus = ReadUnaligned32 ((UINT32 *)(B + Off + 4));
      } else if (Type == AIC_TYPE_PRINT) {
        Print (L"    firmware: ");
        for (I = 0; (I < PktLen) && (I < 160) && (Off + 4 + I < Bytes); I++) {
          if ((B[Off + 4 + I] >= 0x20) && (B[Off + 4 + I] < 0x7F)) {
            Print (L"%c", (CHAR16)B[Off + 4 + I]);
          }
        }

        Print (L"\n");
      } else {
        Print (L"    frame: type %02x len %u\n", Type, PktLen);
      }

      Off += 4 + ((PktLen + 3) & ~3U);
    }

    if (Found) {
      return TRUE;
    }
  }

  if (Want != AIC_WAIT_ANY) {
    Print (L"    receive: message %04x did not arrive within %u ms\n", Want, TimeoutMs);
  }

  return FALSE;
}

STATIC UINT8  mFrame[AIC_BLOCK * 3];      // a 1032-byte block-write parameter set fits in 3 blocks

//
// Send one command and wait for its confirm (message ID Cfm). Waits for a free command credit first (reg 0x03,
// non-zero = room, as the crate's credit-gated mailbox).
//
STATIC EFI_STATUS
AicCall (
  IN  UINT16       Id,
  IN  UINT16       Dest,
  IN  CONST VOID   *In,
  IN  UINT16       InLen,
  IN  UINT16       Cfm,
  OUT VOID         *Out     OPTIONAL,
  IN  UINT16       OutMax,
  OUT UINT16       *OutLen  OPTIONAL,
  IN  UINTN        TimeoutMs
  )
{
  UINT32      Len;
  UINTN       Try;
  EFI_STATUS  Status;

  for (Try = 0; (Rd52 (1, AIC_F1_FLOW) == 0) && (Try < 1000); Try++) {
    MicroSecondDelay (1000);
  }

  if (Try == 1000) {
    Print (L"    message %04x: no command credit after 1 s\n", Id);
    return EFI_TIMEOUT;
  }

  Len    = AicCommandFrame (Id, Dest, (CONST UINT8 *)In, InLen, mFrame);
  Status = Cmd53 (1, AIC_F1_WR_FIFO, TRUE, (UINT32 *)mFrame, Len);
  if (EFI_ERROR (Status)) {
    Print (L"    message %04x: write %r\n", Id, Status);
    return Status;
  }

  return AicRecvFor (Cfm, TimeoutMs, (UINT8 *)Out, OutMax, OutLen) ? EFI_SUCCESS : EFI_TIMEOUT;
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
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if ((Len != 8) || (Reply[0] != Addr)) {
    Print (L"    DBG_MEM_READ(%08x): reply for %08x, %u bytes\n", Addr, Reply[0], Len);
    return EFI_DEVICE_ERROR;
  }

  *Value = Reply[1];
  return EFI_SUCCESS;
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
    Print (L"    DBG_MEM_WRITE(%08x, %08x): confirm %08x %08x (%u bytes)\n", Addr, Value, Reply[0], Reply[1], Len);
    Status = EFI_DEVICE_ERROR;
  }

  return Status;
}

//
// Read a whole file from the file system this application was started from.
//
STATIC EFI_STATUS
LoadEspFile (
  IN  CONST CHAR16  *Path,
  OUT UINT8         **Data,
  OUT UINTN         *Size
  )
{
  EFI_LOADED_IMAGE_PROTOCOL        *Li;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  EFI_FILE_INFO                    *Info;
  UINTN                            InfoSize;
  EFI_STATUS                       Status;

  Status = gBS->HandleProtocol (mImage, &gEfiLoadedImageProtocolGuid, (VOID **)&Li);
  if (!EFI_ERROR (Status)) {
    Status = gBS->HandleProtocol (Li->DeviceHandle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
  }

  if (!EFI_ERROR (Status)) {
    Status = Fs->OpenVolume (Fs, &Root);
  }

  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0);
  Root->Close (Root);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  InfoSize = SIZE_OF_EFI_FILE_INFO + 512;
  Info     = AllocatePool (InfoSize);
  Status   = (Info == NULL) ? EFI_OUT_OF_RESOURCES : File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
  if (!EFI_ERROR (Status)) {
    *Size = (UINTN)Info->FileSize;
    *Data = AllocateZeroPool (*Size + AIC_DBG_BLOCK_DATA);
    Status = (*Data == NULL) ? EFI_OUT_OF_RESOURCES : File->Read (File, Size, *Data);
  }

  if (Info != NULL) {
    FreePool (Info);
  }

  File->Close (File);
  return Status;
}

//
// ---- Data transmit: SDIO header type 0x01 (length = 28 + payload, unaligned on the D80), the 28-byte hostdesc
//      {packet_len, flags_ext, hostid, DA, SA, ethertype, ac, tid, vif, staid, flags}, then the payload (the Ethernet
//      frame without its 14-byte header). As the crate's ethernet_tx_frame.
//
STATIC UINT8   mTx[2048];
STATIC UINT32  mTxSeq;
STATIC UINT8   mVif;

STATIC EFI_STATUS
AicSendEthernet (
  IN CONST UINT8  *Eth,
  IN UINTN        Len
  )
{
  UINTN   Payload;
  UINTN   Adv;
  UINTN   Aligned;
  UINTN   Final;
  UINT8   *D;
  UINTN   Try;

  if ((Len < 14) || (Len - 14 > 1600)) {
    return EFI_INVALID_PARAMETER;
  }

  Payload = Len - 14;
  Adv     = 28 + Payload;
  Aligned = (4 + Adv + 3) & ~(UINTN)3;
  Final   = ((Aligned % AIC_BLOCK) == 0) ? Aligned : ((Aligned + 4 + AIC_BLOCK - 1) & ~(UINTN)(AIC_BLOCK - 1));
  ZeroMem (mTx, Final);
  mTx[0] = (UINT8)Adv;
  mTx[1] = (UINT8)((Adv >> 8) & 0x0F);
  mTx[2] = AIC_TYPE_DATA_TX;
  mTx[3] = AicCrc8 (mTx, 3);
  D      = mTx + 4;
  WriteUnaligned16 ((UINT16 *)D, (UINT16)Payload);
  WriteUnaligned32 ((UINT32 *)(D + 4), BIT31 | ++mTxSeq);    // ask for a TX confirm, as the vendor does for EAPOL
  CopyMem (D + 8, Eth, 6);
  CopyMem (D + 14, Eth + 6, 6);
  D[20] = Eth[12];
  D[21] = Eth[13];
  D[24] = mVif;
  D[25] = mStaIdx;
  CopyMem (mTx + 32, Eth + 14, Payload);
  for (Try = 0; (Rd52 (1, AIC_F1_FLOW) == 0) && (Try < 1000); Try++) {
    MicroSecondDelay (1000);
  }

  return Cmd53 (1, AIC_F1_WR_FIFO, TRUE, (UINT32 *)mTx, (UINT32)Final);
}

//
// ---- Crypto for WPA2-PSK (AKM 00-0F-AC:2, key descriptor version 2): HMAC-SHA1 built on BaseCryptLib's SHA-1,
//      the 802.11 PRF for the PTK, and RFC 3394 AES key unwrap built on one-block AES-CBC with a zero IV.
//
STATIC VOID   *mSha1Ctx;
STATIC VOID   *mAesCtx;

STATIC VOID
HmacSha1 (
  IN  CONST UINT8  *Key,
  IN  UINTN        KeyLen,
  IN  CONST UINT8  *Data,
  IN  UINTN        DataLen,
  OUT UINT8        *Out
  )
{
  UINT8  K[64];
  UINT8  Inner[20];
  UINTN  I;

  ZeroMem (K, sizeof (K));
  if (KeyLen > 64) {
    Sha1HashAll (Key, KeyLen, K);
  } else {
    CopyMem (K, Key, KeyLen);
  }

  for (I = 0; I < 64; I++) {
    K[I] ^= 0x36;
  }

  Sha1Init (mSha1Ctx);
  Sha1Update (mSha1Ctx, K, 64);
  Sha1Update (mSha1Ctx, Data, DataLen);
  Sha1Final (mSha1Ctx, Inner);
  for (I = 0; I < 64; I++) {
    K[I] ^= 0x36 ^ 0x5C;
  }

  Sha1Init (mSha1Ctx);
  Sha1Update (mSha1Ctx, K, 64);
  Sha1Update (mSha1Ctx, Inner, 20);
  Sha1Final (mSha1Ctx, Out);
  ZeroMem (K, sizeof (K));
  ZeroMem (Inner, sizeof (Inner));
}

STATIC VOID
WpaDerivePtk (
  IN  CONST UINT8  *Pmk,
  IN  CONST UINT8  *Aa,
  IN  CONST UINT8  *Spa,
  IN  CONST UINT8  *ANonce,
  IN  CONST UINT8  *SNonce,
  OUT UINT8        *Ptk          // 48 bytes: KCK, KEK, TK
  )
{
  UINT8  In[100];
  UINT8  D[20];
  UINTN  C;
  UINTN  Done;

  CopyMem (In, "Pairwise key expansion", 22);
  In[22] = 0;
  CopyMem (In + 23, (CompareMem (Aa, Spa, 6) < 0) ? Aa : Spa, 6);
  CopyMem (In + 29, (CompareMem (Aa, Spa, 6) < 0) ? Spa : Aa, 6);
  CopyMem (In + 35, (CompareMem (ANonce, SNonce, 32) < 0) ? ANonce : SNonce, 32);
  CopyMem (In + 67, (CompareMem (ANonce, SNonce, 32) < 0) ? SNonce : ANonce, 32);
  for (C = 0, Done = 0; Done < 48; C++) {
    In[99] = (UINT8)C;
    HmacSha1 (Pmk, 32, In, sizeof (In), D);
    CopyMem (Ptk + Done, D, MIN (20, 48 - Done));
    Done += MIN (20, 48 - Done);
  }

  ZeroMem (D, sizeof (D));
  ZeroMem (In, sizeof (In));
}

STATIC BOOLEAN
AesKeyUnwrap (
  IN  CONST UINT8  *Kek,
  IN  CONST UINT8  *In,
  IN  UINTN        InLen,
  OUT UINT8        *Out          // InLen - 8 bytes
  )
{
  UINT8   A[8];
  UINT8   B[16];
  UINT8   Dec[16];
  UINT8   Iv[16];
  UINTN   N;
  INTN    J;
  UINTN   I;
  UINT64  T;
  UINTN   K;

  if ((InLen < 24) || ((InLen % 8) != 0) || !AesInit (mAesCtx, Kek, 128)) {
    return FALSE;
  }

  N = InLen / 8 - 1;
  CopyMem (A, In, 8);
  CopyMem (Out, In + 8, N * 8);
  ZeroMem (Iv, sizeof (Iv));
  for (J = 5; J >= 0; J--) {
    for (I = N; I >= 1; I--) {
      T = (UINT64)N * (UINT64)J + I;
      for (K = 0; K < 8; K++) {
        B[K] = A[K] ^ (UINT8)(T >> (8 * (7 - K)));
      }

      CopyMem (B + 8, Out + (I - 1) * 8, 8);
      if (!AesCbcDecrypt (mAesCtx, B, 16, Iv, Dec)) {
        return FALSE;
      }

      CopyMem (A, Dec, 8);
      CopyMem (Out + (I - 1) * 8, Dec + 8, 8);
    }
  }

  ZeroMem (B, sizeof (B));
  ZeroMem (Dec, sizeof (Dec));
  for (K = 0; K < 8; K++) {
    if (A[K] != 0xA6) {
      return FALSE;
    }
  }

  return TRUE;
}

STATIC BOOLEAN
HexEq (
  IN CONST UINT8  *Got,
  IN CONST CHAR8  *Hex,
  IN UINTN        Len
  )
{
  UINTN  I;
  UINT8  V;
  CHAR8  C;
  UINTN  H;

  for (I = 0; I < Len; I++) {
    V = 0;
    for (H = 0; H < 2; H++) {
      C = Hex[2 * I + H];
      V = (UINT8)((V << 4) | ((C <= '9') ? (C - '0') : ((C | 0x20) - 'a' + 10)));
    }

    if (Got[I] != V) {
      return FALSE;
    }
  }

  return TRUE;
}

//
// Known-answer tests, run on the board before any network traffic: HMAC-SHA1 (RFC 2202 case 1), PBKDF2-SHA1 for
// the WPA passphrase (802.11 "password"/"IEEE" vector), the PTK PRF (aic8800 crate vector), RFC 3394 unwrap (4.1).
//
STATIC BOOLEAN
WpaSelfTest (
  VOID
  )
{
  UINT8                Key[20];
  UINT8                Out[48];
  UINT8                Aa[6]  = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55 };
  UINT8                Spa[6] = { 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB };
  UINT8                An[32];
  UINT8                Sn[32];
  UINTN                I;
  BOOLEAN              Ok[4];
  STATIC CONST UINT8   Kek[16]     = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
  STATIC CONST UINT8   Wrapped[24] = {
    0x1F, 0xA6, 0x8B, 0x0A, 0x81, 0x12, 0xB4, 0x47, 0xAE, 0xF3, 0x4B, 0xD8,
    0xFB, 0x5A, 0x7B, 0x82, 0x9D, 0x3E, 0x86, 0x23, 0x71, 0xD2, 0xCF, 0xE5
  };

  SetMem (Key, sizeof (Key), 0x0B);
  HmacSha1 (Key, 20, (CONST UINT8 *)"Hi There", 8, Out);
  Ok[0] = HexEq (Out, "b617318655057264e28bc0b6fb378c8ef146be00", 20);
  Ok[1] = Pkcs5HashPassword (8, "password", 4, (CONST UINT8 *)"IEEE", 4096, SHA1_DIGEST_SIZE, 32, Out) &&
          HexEq (Out, "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e", 32);
  for (I = 0; I < 32; I++) {
    An[I] = (UINT8)I;
    Sn[I] = (UINT8)(I + 32);
  }

  {
    UINT8  Pmk[32];

    CopyMem (Pmk, Out, 32);
    WpaDerivePtk (Pmk, Aa, Spa, An, Sn, Out);
    Ok[2] = HexEq (Out, "85c98eca56145629359ac8830bb66a59c5562d473fddcb4eee9ce4de54e1cb1a12cdd4448325c84079abcd76b1b89f8f", 48);
  }

  Ok[3] = AesKeyUnwrap (Kek, Wrapped, sizeof (Wrapped), Out) && HexEq (Out, "00112233445566778899aabbccddeeff", 16);
  Print (L"  crypto self-test: HMAC-SHA1 %a, PBKDF2 %a, PTK PRF %a, AES unwrap %a\n",
         Ok[0] ? "ok" : "FAIL", Ok[1] ? "ok" : "FAIL", Ok[2] ? "ok" : "FAIL", Ok[3] ? "ok" : "FAIL");
  return (BOOLEAN)(Ok[0] && Ok[1] && Ok[2] && Ok[3]);
}

//
// ---- The WPA2 4-way handshake (host side; the firmware hands EAPOL to the host). Messages 1 and 3 arrive as data
//      frames with EtherType 0x888E; the replies go out the same way. Keys are installed by the caller afterwards.
//
#define KI_VER_MASK  0x0007
#define KI_PAIRWISE  0x0008
#define KI_INSTALL   0x0040
#define KI_ACK       0x0080
#define KI_MIC       0x0100
#define KI_SECURE    0x0200
#define KI_ENCDATA   0x1000

STATIC CONST UINT8  mRsnIe[22] = {     // RSN v1, group CCMP, pairwise CCMP, AKM PSK, no capabilities
  0x30, 20, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 2, 0, 0
};

STATIC UINT8    mOwnMac[6];
STATIC UINT8    mPmk[32];
STATIC UINT8    mPtk[48];
STATIC UINT8    mANonce[32];
STATIC UINT8    mSNonce[32];
STATIC UINT8    mReplay[8];
STATIC UINT8    mGtk[32];
STATIC UINT8    mGtkLen;
STATIC UINT8    mGtkIdx;
STATIC UINTN    mWpaState;            // 0 waiting for M1, 1 sent M2, 2 sent M4 (keys ready), 9 failed
STATIC UINT8    mPending[512];        // an EAPOL frame that arrived before SM_CONNECT_IND was processed
STATIC UINTN    mPendingLen;
STATIC UINTN    mArpReplies;

STATIC VOID
WpaSendKey (
  IN UINT16       KeyInfo,
  IN CONST UINT8  *Nonce,
  IN CONST UINT8  *KeyData,
  IN UINT16       KeyDataLen
  )
{
  STATIC UINT8  Eth[14 + 99 + 64];
  UINT8         *K;
  UINT8         Mic[20];
  EFI_STATUS    Status;

  ZeroMem (Eth, sizeof (Eth));
  CopyMem (Eth, mApMac, 6);
  CopyMem (Eth + 6, mOwnMac, 6);
  Eth[12] = 0x88;
  Eth[13] = 0x8E;
  K       = Eth + 14;
  K[0]    = 1;                        // EAPOL version
  K[1]    = 3;                        // EAPOL-Key
  K[2]    = (UINT8)((95 + KeyDataLen) >> 8);
  K[3]    = (UINT8)(95 + KeyDataLen);
  K[4]    = 2;                        // RSN key descriptor
  K[5]    = (UINT8)(KeyInfo >> 8);
  K[6]    = (UINT8)KeyInfo;
  CopyMem (K + 9, mReplay, 8);
  if (Nonce != NULL) {
    CopyMem (K + 17, Nonce, 32);
  }

  K[97] = (UINT8)(KeyDataLen >> 8);
  K[98] = (UINT8)KeyDataLen;
  if (KeyDataLen != 0) {
    CopyMem (K + 99, KeyData, KeyDataLen);
  }

  HmacSha1 (mPtk, 16, K, 99 + KeyDataLen, Mic);      // KCK = PTK[0..15]
  CopyMem (K + 81, Mic, 16);
  Status = AicSendEthernet (Eth, 14 + 99 + KeyDataLen);
  Print (L"    sent EAPOL-Key (key info %04x, %u data bytes): %r\n", KeyInfo, KeyDataLen, Status);
}

STATIC VOID
WpaOnEapol (
  IN CONST UINT8  *Src,
  IN UINT8        *Pdu,
  IN UINTN        Len
  )
{
  UINT16  BodyLen;
  UINT16  KeyInfo;
  UINT16  KdLen;
  UINT8   Mic[20];
  UINT8   Got[16];
  STATIC UINT8  Kd[256];
  UINTN   O;

  if ((Len < 99) || (Pdu[1] != 3)) {
    return;
  }

  BodyLen = (UINT16)((Pdu[2] << 8) | Pdu[3]);
  if ((4 + (UINTN)BodyLen > Len) || (Pdu[4] != 2)) {
    Print (L"    EAPOL: body %u of %u bytes, descriptor %u: ignored\n", BodyLen, Len, Pdu[4]);
    return;
  }

  Len     = 4 + BodyLen;
  KeyInfo = (UINT16)((Pdu[5] << 8) | Pdu[6]);
  KdLen   = (UINT16)((Pdu[97] << 8) | Pdu[98]);
  if (99 + (UINTN)KdLen > Len) {
    return;
  }

  if (!mConnIndSeen) {
    if (Len <= sizeof (mPending)) {
      CopyMem (mPending, Pdu, Len);
      mPendingLen = Len;
    }

    return;
  }

  if ((KeyInfo & KI_VER_MASK) != 2) {
    Print (L"    EAPOL-Key version %u (not HMAC-SHA1/AES): unsupported\n", KeyInfo & KI_VER_MASK);
    mWpaState = 9;
    return;
  }

  if ((KeyInfo & (KI_PAIRWISE | KI_ACK | KI_MIC)) == (KI_PAIRWISE | KI_ACK)) {
    //
    // Message 1: take ANonce and the replay counter (a retransmitted M1 normally carries a higher counter), derive
    // the PTK, answer with M2 carrying SNonce and our RSN IE.
    //
    Print (L"    EAPOL M1 from %02x:%02x:%02x:%02x:%02x:%02x (key info %04x)\n", Src[0], Src[1], Src[2], Src[3], Src[4], Src[5], KeyInfo);
    if (CompareMem (Src, mApMac, 6) != 0) {
      Print (L"    (M1 source differs from the associated AP; using the source)\n");
      CopyMem (mApMac, Src, 6);
    }

    if ((mWpaState >= 1) && (CompareMem (Pdu + 9, mReplay, 8) < 0)) {
      Print (L"    M1 replay counter went backwards: ignored\n");
      return;
    }

    CopyMem (mANonce, Pdu + 17, 32);
    CopyMem (mReplay, Pdu + 9, 8);
    WpaDerivePtk (mPmk, mApMac, mOwnMac, mANonce, mSNonce, mPtk);
    WpaSendKey (2 | KI_PAIRWISE | KI_MIC, mSNonce, mRsnIe, sizeof (mRsnIe));
    mWpaState = 1;
    return;
  }

  if ((KeyInfo & (KI_PAIRWISE | KI_ACK | KI_MIC | KI_INSTALL)) == (KI_PAIRWISE | KI_ACK | KI_MIC | KI_INSTALL)) {
    //
    // Message 3: check replay counter, ANonce and MIC, unwrap the key data for the GTK KDE, answer with M4.
    //
    Print (L"    EAPOL M3 (key info %04x, %u key data bytes)\n", KeyInfo, KdLen);
    if ((mWpaState < 1) || (CompareMem (Pdu + 9, mReplay, 8) <= 0) || (CompareMem (Pdu + 17, mANonce, 32) != 0)) {
      Print (L"    M3 out of order, stale replay counter or different ANonce: ignored\n");
      return;
    }

    CopyMem (Got, Pdu + 81, 16);
    ZeroMem (Pdu + 81, 16);
    HmacSha1 (mPtk, 16, Pdu, Len, Mic);
    if (CompareMem (Got, Mic, 16) != 0) {
      Print (L"    M3 MIC does not verify (wrong passphrase/PMK?)\n");
      mWpaState = 9;
      return;
    }

    mGtkLen = 0;
    if (((KeyInfo & KI_ENCDATA) != 0) && (KdLen >= 24) && (KdLen - 8 <= sizeof (Kd)) &&
        AesKeyUnwrap (mPtk + 16, Pdu + 99, KdLen, Kd)) {
      for (O = 0; O + 2 <= (UINTN)KdLen - 8; ) {
        if (Kd[O] == 0) {
          break;                      // padding
        }

        if ((Kd[O] == 0xDD) && (Kd[O + 1] >= 6) && (Kd[O + 2] == 0x00) && (Kd[O + 3] == 0x0F) && (Kd[O + 4] == 0xAC) &&
            (Kd[O + 5] == 0x01) && (Kd[O + 1] - 6 <= 32)) {
          mGtkIdx = Kd[O + 6] & 3;
          mGtkLen = (UINT8)(Kd[O + 1] - 6);
          CopyMem (mGtk, Kd + O + 8, mGtkLen);
        }

        O += 2 + Kd[O + 1];
      }

      ZeroMem (Kd, sizeof (Kd));
    }

    if (mGtkLen == 0) {
      Print (L"    M3 key data: no GTK found\n");
      mWpaState = 9;
      return;
    }

    CopyMem (mReplay, Pdu + 9, 8);
    WpaSendKey (2 | KI_PAIRWISE | KI_MIC | KI_SECURE, NULL, NULL, 0);
    Print (L"    group key: index %u, %u bytes\n", mGtkIdx, mGtkLen);
    mWpaState = 2;
    return;
  }

  Print (L"    EAPOL-Key with key info %04x: not handled\n", KeyInfo);
}

STATIC VOID
AicOnEthernet (
  IN UINT8  *Eth,
  IN UINTN  Len
  )
{
  UINT16  Type;

  if (Len < 14) {
    return;
  }

  Type = (UINT16)((Eth[12] << 8) | Eth[13]);
  if (Type == 0x888E) {
    WpaOnEapol (Eth + 6, Eth + 14, Len - 14);
  } else if ((Type == 0x0806) && (Len >= 42) && (Eth[20] == 0) && (Eth[21] == 2) && (CompareMem (Eth, mOwnMac, 6) == 0)) {
    mArpReplies++;
    Print (L"    ARP reply: %u.%u.%u.%u is at %02x:%02x:%02x:%02x:%02x:%02x\n", Eth[28], Eth[29], Eth[30], Eth[31],
           Eth[22], Eth[23], Eth[24], Eth[25], Eth[26], Eth[27]);
  }
}

//
// Print the RSN IE of the target and say whether this handshake can work with it: group and a pairwise cipher CCMP,
// AKM 00-0F-AC:2 offered, management frame protection not required.
//
STATIC BOOLEAN
RsnUsable (
  IN CONST UINT8  *Ie,
  IN UINTN        Len
  )
{
  UINTN    O;
  UINTN    N;
  UINTN    I;
  BOOLEAN  PairCcmp;
  BOOLEAN  Psk;
  UINT16   Caps;
  UINT8    Group;

  if ((Len < 8) || (Ie[0] != 48)) {
    return FALSE;
  }

  Group    = Ie[7];
  O        = 8;
  N        = Ie[O] | (Ie[O + 1] << 8);
  PairCcmp = FALSE;
  Psk      = FALSE;
  Print (L"  target RSN: group cipher %u, pairwise", Group);
  for (I = 0, O += 2; (I < N) && (O + 4 <= Len); I++, O += 4) {
    Print (L" %u", Ie[O + 3]);
    PairCcmp |= (BOOLEAN)(Ie[O + 3] == 4);
  }

  N = (O + 2 <= Len) ? (Ie[O] | (Ie[O + 1] << 8)) : 0;
  Print (L", AKM");
  for (I = 0, O += 2; (I < N) && (O + 4 <= Len); I++, O += 4) {
    Print (L" %u", Ie[O + 3]);
    Psk |= (BOOLEAN)(Ie[O + 3] == 2);
  }

  Caps = (O + 2 <= Len) ? (UINT16)(Ie[O] | (Ie[O + 1] << 8)) : 0;
  Print (L", capabilities %04x (MFP %a)\n", Caps, ((Caps & BIT6) != 0) ? "required" : (((Caps & BIT7) != 0) ? "capable" : "off"));
  return (BOOLEAN)((Group == 4) && PairCcmp && Psk && ((Caps & BIT6) == 0));
}

//
// Walk a CIS chain from Ptr and print the manufacturer ID tuple (CISTPL_MANFID 0x20) and the tuple list.
//
STATIC VOID
WalkCis (
  IN CONST CHAR16  *What,
  IN UINT32        Ptr
  )
{
  UINTN  Guard;
  UINT8  Code;
  UINT8  Len;
  UINT8  B[4];
  UINTN  I;

  Print (L"  %s CIS at 0x%05x:", What, Ptr);
  for (Guard = 0; Guard < 40; Guard++) {
    Code = Rd52 (0, Ptr);
    if ((Code == 0xFF) || (Code == 0xEE)) {
      break;
    }

    Len = Rd52 (0, Ptr + 1);
    Print (L" %02x(%u)", Code, Len);
    if ((Code == 0x20) && (Len >= 4)) {
      for (I = 0; I < 4; I++) {
        B[I] = Rd52 (0, Ptr + 2 + I);
      }

      Print (L"=[vendor %04x device %04x]", B[0] | (B[1] << 8), B[2] | (B[3] << 8));
    }

    Ptr += 2 + Len;
  }

  Print (L"\n");
}

EFI_STATUS
EFIAPI
SdioProbeMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  UINT32      Resp;
  UINT32      Ocr;
  UINT32      Rca;
  UINTN       Try;
  UINTN       Spin;
  UINT8       V;
  UINT32      Ptr;
  UINT8       F;

  mImage = ImageHandle;
  Print (L"SdioProbe: AIC8800D80 on SMHC1 (Orange Pi Zero 3W)\n");
  Print (
    L"  before: CCU clk %08x bgr %08x | PG cfg0 %08x pull %08x | POW_MOD %08x | PM cfg0 %08x dat %08x\n",
    MmioRead32 (A733_CCU + CCU_SMHC1_CLK),
    MmioRead32 (A733_CCU + CCU_SMHC1_BGR),
    MmioRead32 (A733_PIO_PG + 0x00),
    MmioRead32 (A733_PIO_PG + 0x30),
    MmioRead32 (A733_PIO_POW_MOD),
    MmioRead32 (A733_RPIO_PM + 0x00),
    MmioRead32 (A733_RPIO_PM + 0x10)
    );

  //
  // 1. Chip in reset (PM1 low), pins and clocks, then release reset and wait 200 ms (the DT's pwrseq).
  //
  MmioAndThenOr32 (A733_RPIO_PM + 0x00, ~(UINT32)0xF0, 0x10);       // PM1 output
  MmioAnd32 (A733_RPIO_PM + 0x10, ~(UINT32)BIT1);                    // WL_REG_ON low: reset
  MmioAndThenOr32 (A733_PIO_PG + 0x00, ~(UINT32)0x00FFFFFF, 0x00222222);   // PG0-PG5 sdc1
  MmioAndThenOr32 (A733_PIO_PG + 0x30, ~(UINT32)0x00000FFF, 0x00000554);   // pull-up PG1-PG5
  MmioWrite32 (A733_CCU + 0x05C0, MmioRead32 (A733_CCU + 0x05C0) | 0x010000FF | BIT24);
  MmioWrite32 (A733_CCU + 0x05E0, MmioRead32 (A733_CCU + 0x05E0) | 0x41055800 | BIT30);
  MmioOr32 (A733_CCU + 0x059C, BIT0);
  MmioAnd32 (A733_CCU + CCU_SMHC1_BGR, ~(UINT32)(BIT0 | BIT16));
  MmioWrite32 (A733_CCU + CCU_SMHC1_CLK, BIT31);
  MicroSecondDelay (10);
  MmioOr32 (A733_CCU + CCU_SMHC1_BGR, BIT16);
  MmioOr32 (A733_CCU + CCU_SMHC1_BGR, BIT0);
  MicroSecondDelay (50000);
  MmioOr32 (A733_RPIO_PM + 0x10, BIT1);                              // release reset
  MicroSecondDelay (200000);
  Print (
    L"  after:  CCU clk %08x bgr %08x | PG cfg0 %08x pull %08x | PM cfg0 %08x dat %08x\n",
    MmioRead32 (A733_CCU + CCU_SMHC1_CLK),
    MmioRead32 (A733_CCU + CCU_SMHC1_BGR),
    MmioRead32 (A733_PIO_PG + 0x00),
    MmioRead32 (A733_PIO_PG + 0x30),
    MmioRead32 (A733_RPIO_PM + 0x00),
    MmioRead32 (A733_RPIO_PM + 0x10)
    );

  //
  // 2. Controller: reset, PIO over AHB, 2x timing mode, 1-bit bus, 400 kHz.
  //
  Wr (SMHC_GCTRL, GCTRL_HW_RESET);
  for (Spin = 0; (Rd (SMHC_GCTRL) & GCTRL_HW_RESET) != 0; Spin++) {
    if (Spin > 10000) {
      Print (L"  controller reset timed out\n");
      return EFI_DEVICE_ERROR;
    }

    MicroSecondDelay (10);
  }

  Wr (SMHC_GCTRL, GCTRL_AHB);
  Wr (SMHC_IMASK, 0);
  Wr (SMHC_RINT, 0xFFFFFFFF);
  Wr (SMHC_TMOUT, 0xFFFFFFFF);
  Wr (SMHC_NTSR, Rd (SMHC_NTSR) | BIT31);
  Wr (SMHC_WIDTH, 0);
  Status = SetClock (CCU_IDENT);
  Print (L"  controller: clock %r, STATUS %08x, NTSR %08x\n", Status, Rd (SMHC_STATUS), Rd (SMHC_NTSR));
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // 3. SDIO identification: 80 clocks, CMD5 (IO_SEND_OP_COND, R4) until ready, CMD3 (RCA), CMD7 (select).
  //
  Command (0, 0, CMD_SEND_INIT, NULL);
  MicroSecondDelay (1000);
  Status = Command (5, 0, R_SHORT_NOCRC, &Ocr);
  Print (L"  CMD5(0): %r, R4 %08x (functions %u, memory %u, OCR %06x)\n", Status, Ocr,
         (Ocr >> 28) & 7, (Ocr >> 27) & 1, Ocr & 0xFFFFFF);
  if (EFI_ERROR (Status)) {
    Print (L"  no SDIO card answered CMD5\n");
    return Status;
  }

  for (Try = 0; Try < 200; Try++) {
    Status = Command (5, Ocr & 0x00FFFF00, R_SHORT_NOCRC, &Resp);
    if (!EFI_ERROR (Status) && ((Resp & BIT31) != 0)) {
      break;
    }

    MicroSecondDelay (5000);
  }

  Print (L"  CMD5(%06x): %r, R4 %08x, ready %u after %u tries\n", Ocr & 0x00FFFF00, Status, Resp, Resp >> 31, Try);
  if ((Resp & BIT31) == 0) {
    return EFI_DEVICE_ERROR;
  }

  Status = Command (3, 0, R_SHORT_CRC, &Resp);
  Rca    = Resp >> 16;
  Print (L"  CMD3: %r, R6 %08x, RCA %04x\n", Status, Resp, Rca);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = Command (7, Rca << 16, R_SHORT_CRC, &Resp);
  for (Spin = 0; ((Rd (SMHC_STATUS) & STATUS_CARD_BUSY) != 0) && (Spin < 100000); Spin++) {
    MicroSecondDelay (10);
  }

  Print (L"  CMD7: %r, R1 %08x\n", Status, Resp);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // 4. CCCR, common CIS, the function basic registers and their CIS.
  //
  Print (L"  CCCR:");
  for (Ptr = 0; Ptr < 0x16; Ptr++) {
    Print (L" %02x", Rd52 (0, Ptr));
  }

  Print (L"\n  (CCCR/SDIO rev %02x, SD rev %02x, card caps %02x, bus if %02x, high speed %02x)\n",
         Rd52 (0, 0x00), Rd52 (0, 0x01), Rd52 (0, 0x08), Rd52 (0, 0x07), Rd52 (0, 0x13));
  WalkCis (L"common", Rd52 (0, 0x09) | (Rd52 (0, 0x0A) << 8) | ((UINT32)Rd52 (0, 0x0B) << 16));
  for (F = 1; F <= 2; F++) {
    Ptr = 0x100 * F;
    Print (L"  FBR f%u: class %02x, block size %u\n", F, Rd52 (0, Ptr) & 0x0F,
           Rd52 (0, Ptr + 0x10) | (Rd52 (0, Ptr + 0x11) << 8));
    WalkCis (
      (F == 1) ? L"f1" : L"f2",
      Rd52 (0, Ptr + 0x09) | (Rd52 (0, Ptr + 0x0A) << 8) | ((UINT32)Rd52 (0, Ptr + 0x0B) << 16)
      );
  }

  //
  // 5. Enable functions 1 and 2 and wait for IO_READY; 4-bit bus; 12 MHz.
  //
  Status = Cmd52 (0, 0x02, TRUE, 0x06, NULL);
  for (Try = 0; Try < 100; Try++) {
    V = Rd52 (0, 0x03);
    if ((V & 0x06) == 0x06) {
      break;
    }

    MicroSecondDelay (10000);
  }

  Print (L"  IO_ENABLE write %r, IO_READY %02x after %u ms\n", Status, V, Try * 10);
  V      = Rd52 (0, 0x07);
  Status = Cmd52 (0, 0x07, TRUE, (UINT8)((V & ~0x03) | 0x02), NULL);
  if (!EFI_ERROR (Status)) {
    Wr (SMHC_WIDTH, 1);
  }

  Print (L"  4-bit bus: %r (bus if now %02x)\n", Status, Rd52 (0, 0x07));
  Status = SetClock (CCU_TRANSFER);
  Print (L"  12 MHz clock: %r; CCCR rev again %02x\n", Status, Rd52 (0, 0x00));
  //
  // 6. Milestone 2a: function 1 block size 512, the D80 vendor setup, wait for the interface, then one mailbox
  //    round trip: DBG_MEM_READ of the chip revision register (answered by the boot ROM, before any firmware).
  //
  {
    UINT32        Value;

    Cmd52 (0, 0x110, TRUE, (UINT8)(AIC_BLOCK & 0xFF), NULL);
    Cmd52 (0, 0x111, TRUE, (UINT8)(AIC_BLOCK >> 8), NULL);
    Print (L"  f1 block size now %u\n", Rd52 (0, 0x110) | (Rd52 (0, 0x111) << 8));
    Status = Cmd52 (0, 0xF2, TRUE, 0x7F, NULL);
    Print (L"  vendor f0[F2]=7F: %r (reads %02x)\n", Status, Rd52 (0, 0xF2));
    Status = Cmd52 (1, AIC_F1_BYTE_EN, TRUE, 1, NULL);
    Print (L"  vendor f1[07]=01: %r (reads %02x)\n", Status, Rd52 (1, AIC_F1_BYTE_EN));
    Status = Cmd52 (1, AIC_F1_WAKEUP, TRUE, AIC_WAKEUP_VALUE, NULL);
    Print (L"  vendor f1[02]=11: %r (reads %02x)\n", Status, Rd52 (1, AIC_F1_WAKEUP));
    Status = Cmd52 (1, AIC_F1_INT_ENABLE, TRUE, AIC_INTS_ENABLED, NULL);
    Print (L"  vendor f1[00]=07: %r (reads %02x)\n", Status, Rd52 (1, AIC_F1_INT_ENABLE));
    for (Try = 0; Try < 100; Try++) {
      V = Rd52 (1, AIC_F1_SLEEP);
      if ((V & 0x10) != 0) {
        break;
      }

      MicroSecondDelay (10000);
    }

    Print (L"  f1 sleep status %02x (ready bit 4) after %u ms; flow credits %02x\n", V, Try * 10, Rd52 (1, AIC_F1_FLOW));
    Status = AicMemRead (AIC_CHIP_REV_ADDR, &Value);
    if (EFI_ERROR (Status)) {
      Print (L"  chip revision read: %r\n", Status);
      return Status;
    }

    Print (L"  chip revision register %08x = %08x (rev %u)\n", AIC_CHIP_REV_ADDR, Value, (Value >> 16) & 0x3F);
    if ((((Value >> 16) & 0x3F) != 3) && (((Value >> 16) & 0x3F) != 7)) {
      Print (L"  not a D80 U02/U03; stopping\n");
      return EFI_UNSUPPORTED;
    }
  }

  //
  // 7. Milestone 2b: upload fmacfw_8800d80_u02.bin to 0x00120000 in 1 KiB DBG_MEM_BLOCK_WRITE messages, check it,
  //    apply the D80 runtime config patch (crate d80.rs / BSP aic8800d80_compat.c values), start it, re-initialise
  //    the interface, then the first FullMAC messages: stack start, firmware version, tx power, RF calibration and
  //    the MAC address. The chip firmware is the board's own copy, placed on the ESP as \aicfw\ for development.
  //
  {
    UINT8          *Fw;
    UINTN          FwSize;
    UINTN          Off;
    UINT32         Chunk;
    STATIC UINT8   Blk[8 + AIC_DBG_BLOCK_DATA];
    UINT32         Reply[2];
    UINT16         Len;
    UINT64         T0;
    UINT32         Config;
    UINT32         Struct;
    UINT32         Ver;
    UINT32         Buffer;
    UINT32         W[14][2];
    UINTN          I;
    UINT32         Start[2];
    UINT8          Out[64];
    UINT32         Value;
    STATIC CONST UINT32  Pairs[3][2] = {
      { 0x00B4, 0xF3010000 },     // 2.4 GHz only
      { 0x0170, 0x0100000A },     // receive aggregation
      { 0x0188, 0x00000001 }      // power-offset table overrides calibration (vendor value on this board)
    };

    Status = LoadEspFile (L"\\aicfw\\fmacfw_8800d80_u02.bin", &Fw, &FwSize);
    Print (L"  firmware file: %r, %u bytes\n", Status, FwSize);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    mVerbose = FALSE;
    T0       = GetPerformanceCounter ();
    for (Off = 0; Off < FwSize; Off += Chunk) {
      Chunk = (UINT32)MIN ((UINTN)AIC_DBG_BLOCK_DATA, FwSize - Off);
      ZeroMem (Blk, sizeof (Blk));
      WriteUnaligned32 ((UINT32 *)Blk, AIC_FW_ADDR + (UINT32)Off);
      WriteUnaligned32 ((UINT32 *)(Blk + 4), Chunk);
      CopyMem (Blk + 8, Fw + Off, Chunk);
      Len    = 0;
      Status = AicCall (AIC_DBG_BLOCK_WRITE, AIC_TASK_DBG, Blk, sizeof (Blk), AIC_DBG_BLOCK_WRITE + 1, Reply, sizeof (Reply), &Len, 1000);
      if (EFI_ERROR (Status)) {
        Print (L"  upload stopped at offset %u: %r\n", Off, Status);
        return Status;
      }

      if ((Off == 0) || (Off + Chunk >= FwSize)) {
        Print (L"  block %u: confirm %u bytes %08x %08x\n", Off / AIC_DBG_BLOCK_DATA, Len, Reply[0], Reply[1]);
      }
    }

    Print (L"  uploaded %u bytes in %lu ms\n", FwSize,
           DivU64x32 (GetTimeInNanoSecond (GetPerformanceCounter () - T0), 1000000));
    //
    // Check: a few words read back must match the file.
    //
    for (I = 0; I < 4; I++) {
      Off    = (I == 0) ? 0 : ((I == 1) ? 0x1C : ((I == 2) ? 0x198 : (FwSize & ~3U) - 4));
      Status = AicMemRead (AIC_FW_ADDR + (UINT32)Off, &Value);
      Print (L"  read back +0x%05x: %08x, file %08x %a\n", Off, Value, ReadUnaligned32 ((UINT32 *)(Fw + Off)),
             (!EFI_ERROR (Status) && (Value == ReadUnaligned32 ((UINT32 *)(Fw + Off)))) ? "ok" : "MISMATCH");
    }

    //
    // Runtime config patch.
    //
    Status  = AicMemRead (AIC_FW_ADDR + 0x198, &Config);
    Status |= AicMemRead (AIC_FW_ADDR + 0x1A0, &Struct);
    Status |= AicMemRead (AIC_FW_ADDR + 0x1C, &Ver);
    Buffer  = 0x0016F800;
    if (!EFI_ERROR (Status) && (Ver > 0x06090100)) {
      Status = AicMemRead (AIC_FW_ADDR + 0x1A4, &Buffer);
    }

    Print (L"  patch layout: config %08x, struct %08x, version %08x, buffer %08x\n", Config, Struct, Ver, Buffer);
    if (EFI_ERROR (Status) || (Config == 0) || (Struct == 0) || (Buffer == 0) || ((Config | Struct | Buffer) & 3)) {
      Print (L"  bad patch layout; stopping\n");
      return EFI_DEVICE_ERROR;
    }

    W[0][0] = Struct;      W[0][1] = 0x48435450;      // "PTCH"
    W[1][0] = Struct + 8;  W[1][1] = 0x50544348;      // "HCTP"
    W[2][0] = Struct + 4;  W[2][1] = Buffer;
    W[3][0] = Struct + 12; W[3][1] = 3;
    for (I = 0; I < 3; I++) {
      W[4 + 2 * I][0] = Buffer + (UINT32)I * 8;
      W[4 + 2 * I][1] = Config + Pairs[I][0];
      W[5 + 2 * I][0] = Buffer + (UINT32)I * 8 + 4;
      W[5 + 2 * I][1] = Pairs[I][1];
    }

    for (I = 0; I < 4; I++) {
      W[10 + I][0] = Struct + 48 + (UINT32)I * 4;
      W[10 + I][1] = 0;
    }

    for (I = 0; I < 14; I++) {
      Status = AicMemWrite (W[I][0], W[I][1]);
      if (EFI_ERROR (Status)) {
        Print (L"  patch write %u (%08x = %08x): %r\n", I, W[I][0], W[I][1], Status);
        return Status;
      }
    }

    Print (L"  config patch: 14 writes confirmed\n");
    //
    // Start the firmware.
    //
    mVerbose = TRUE;
    Start[0] = AIC_FW_ADDR;
    Start[1] = 1;                 // HOST_START_APP_AUTO
    Len      = 0;
    Status   = AicCall (AIC_DBG_START_APP, AIC_TASK_DBG, Start, 8, AIC_DBG_START_APP + 1, Reply, sizeof (Reply), &Len, 3000);
    Print (L"  DBG_START_APP: %r, confirm %u bytes, bootstatus %08x\n", Status, Len, Reply[0]);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    //
    // Re-initialise the interface for the running firmware (crate vendor_setup_operation(reinitialize)).
    //
    Cmd52 (0, 0xF2, TRUE, 0x7F, NULL);
    Cmd52 (1, AIC_F1_BYTE_EN, TRUE, 1, NULL);
    Cmd52 (1, AIC_F1_WAKEUP, TRUE, AIC_WAKEUP_VALUE, NULL);
    MicroSecondDelay (5000);
    V = Rd52 (1, AIC_F1_SLEEP);
    Cmd52 (0, 0x04, TRUE, AIC_INTS_ENABLED, NULL);
    Cmd52 (1, AIC_F1_INT_ENABLE, TRUE, AIC_INTS_ENABLED, NULL);
    Print (L"  re-init: sleep status %02x (ready bit 4), credits %02x\n", V, Rd52 (1, AIC_F1_FLOW));
    //
    // First FullMAC messages.
    //
    {
      STATIC CONST UINT8  StackStart[4] = { 1, 0, 0x20, 0 };
      UINT8               Zero[4]       = { 0, 0, 0, 0 };
      UINT8               TxPwr[95];
      UINT32              Calib[6];
      UINT32              GetMac;
      STATIC CONST UINT8  Lvl[] = {
        20, 20, 20, 20, 20, 20, 20, 20, 18, 18, 16, 16,
        20, 20, 20, 20, 18, 18, 16, 16, 16, 16,
        20, 20, 20, 20, 18, 18, 16, 16, 16, 16, 15, 15,
        0x80, 0x80, 0x80, 0x80, 20, 20, 20, 20, 18, 18, 16, 16,
        20, 20, 20, 20, 18, 18, 16, 16, 16, 15,
        20, 20, 20, 20, 18, 18, 16, 16, 16, 15, 14, 14
      };

      ZeroMem (Out, sizeof (Out));
      Status = AicCall (AIC_MM_STACK_START, AIC_TASK_MM, StackStart, 4, AIC_MM_STACK_START + 1, Out, sizeof (Out), &Len, 3000);
      Print (L"  MM_SET_STACK_START: %r (5 GHz support %u, vendor info %02x)\n", Status, Out[0], Out[1]);
      ZeroMem (Out, sizeof (Out));
      Status = AicCall (AIC_MM_FW_VERSION, AIC_TASK_MM, Zero, 1, AIC_MM_FW_VERSION + 1, Out, sizeof (Out), &Len, 3000);
      Out[63] = 0;
      Print (L"  MM_GET_FW_VERSION: %r \"%a\"\n", Status, (CHAR8 *)(Out + 1));
      ZeroMem (TxPwr, sizeof (TxPwr));
      TxPwr[0] = 1;
      CopyMem (TxPwr + 1, Lvl, sizeof (Lvl));
      Status = AicCall (AIC_MM_TXPWR_LVL, AIC_TASK_MM, TxPwr, sizeof (TxPwr), AIC_MM_TXPWR_LVL + 1, NULL, 0, NULL, 3000);
      Print (L"  MM_SET_TXPWR_IDX_LVL: %r\n", Status);
      ZeroMem (Calib, sizeof (Calib));
      Calib[0] = 0x00000F8F;
      Calib[1] = 0x00000F0F;
      Calib[2] = 0x0C34C008;
      Calib[4] = 0x00264203;
      Status = AicCall (AIC_MM_SET_RF_CALIB, AIC_TASK_MM, Calib, sizeof (Calib), AIC_MM_SET_RF_CALIB + 1, Out, sizeof (Out), &Len, 5000);
      Print (L"  MM_SET_RF_CALIB: %r (%u bytes back)\n", Status, Len);
      GetMac = 1;
      ZeroMem (Out, sizeof (Out));
      Status = AicCall (AIC_MM_GET_MAC, AIC_TASK_MM, &GetMac, 4, AIC_MM_GET_MAC + 1, Out, sizeof (Out), &Len, 3000);
      Print (L"  MM_GET_MAC_ADDR: %r -> %02x:%02x:%02x:%02x:%02x:%02x\n", Status, Out[0], Out[1], Out[2], Out[3], Out[4], Out[5]);
      if (EFI_ERROR (Status)) {
        return Status;
      }

      //
      // 8. Milestone 3: finish the FullMAC configuration (vendor order: reset, ME config, channel list, MM_START,
      //    add a station interface) and scan 2.4 GHz channels 1-11 and the non-DFS 5 GHz channels.
      //
      {
        UINT8                Mac[6];
        STATIC UINT8         MeCfg[112];
        STATIC UINT8         Chans[254];
        STATIC UINT8         MmStart[72];
        UINT8                AddIf[10];
        STATIC UINT8         Scan[376];
        UINT8                Vif;
        UINTN                N;
        STATIC CONST UINT16  F24[] = { 2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462 };
        STATIC CONST UINT16  F5[]  = { 5180, 5200, 5220, 5240, 5745, 5765, 5785, 5805, 5825 };

        CopyMem (Mac, Out, 6);
        CopyMem (mOwnMac, Mac, 6);
        mSha1Ctx = AllocatePool (Sha1GetContextSize ());
        mAesCtx  = AllocatePool (AesGetContextSize ());
        if ((mSha1Ctx == NULL) || (mAesCtx == NULL) || !WpaSelfTest ()) {
          return EFI_DEVICE_ERROR;
        }

        //
        // The network to join: \aicfw\wifi.bin = SSID length, SSID (32 bytes), PMK (32 bytes). Derived on the board,
        // never printed.
        //
        {
          UINT8  *Wf;
          UINTN  WfSize;

          if (!EFI_ERROR (LoadEspFile (L"\\aicfw\\wifi.bin", &Wf, &WfSize)) && (WfSize == 65) && (Wf[0] >= 1) && (Wf[0] <= 32)) {
            CopyMem (mTargetSsid, Wf + 1, Wf[0]);
            mTargetSsid[Wf[0]] = 0;
            CopyMem (mPmk, Wf + 33, 32);
            ZeroMem (Wf, WfSize);
            FreePool (Wf);
            Print (L"  network to join: \"%a\" (key loaded)\n", mTargetSsid);
          } else {
            Print (L"  no \\aicfw\\wifi.bin: scan only\n");
          }
        }

        Status = AicCall (AIC_MM_RESET, AIC_TASK_MM, NULL, 0, AIC_MM_RESET + 1, NULL, 0, NULL, 3000);
        Print (L"  MM_RESET: %r\n", Status);
        ZeroMem (MeCfg, sizeof (MeCfg));
        WriteUnaligned16 ((UINT16 *)MeCfg, 1);            // HT: LDPC
        MeCfg[2]  = 3 | (7 << 2);                         // A-MPDU length/spacing
        MeCfg[3]  = 0xFF;                                 // MCS 0-7
        WriteUnaligned16 ((UINT16 *)(MeCfg + 13), 65);    // highest rx rate
        MeCfg[15] = 1;
        WriteUnaligned16 ((UINT16 *)(MeCfg + 100), 1000); // tx lifetime ms
        MeCfg[102] = 2;                                   // max bandwidth 80 MHz (vendor forces this for the D80)
        MeCfg[103] = 1;                                   // HT supported
        MeCfg[107] = 1;                                   // power save on (vendor and crate default)
        Status = AicCall (AIC_ME_CONFIG, AIC_TASK_ME, MeCfg, sizeof (MeCfg), AIC_ME_CONFIG + 1, NULL, 0, NULL, 3000);
        Print (L"  ME_CONFIG: %r\n", Status);
        ZeroMem (Chans, sizeof (Chans));
        for (N = 0; N < ARRAY_SIZE (F24); N++) {
          WriteUnaligned16 ((UINT16 *)(Chans + N * 6), F24[N]);
          Chans[N * 6 + 4] = 20;
        }

        for (N = 0; N < ARRAY_SIZE (F5); N++) {
          WriteUnaligned16 ((UINT16 *)(Chans + 84 + N * 6), F5[N]);
          Chans[84 + N * 6 + 2] = 1;                      // band 5 GHz
          Chans[84 + N * 6 + 4] = 20;
        }

        Chans[252] = (UINT8)ARRAY_SIZE (F24);
        Chans[253] = (UINT8)ARRAY_SIZE (F5);
        Status = AicCall (AIC_ME_CHAN_CONFIG, AIC_TASK_ME, Chans, sizeof (Chans), AIC_ME_CHAN_CONFIG + 1, NULL, 0, NULL, 3000);
        Print (L"  ME_CHAN_CONFIG: %r (%u + %u channels)\n", Status, ARRAY_SIZE (F24), ARRAY_SIZE (F5));
        ZeroMem (MmStart, sizeof (MmStart));
        WriteUnaligned32 ((UINT32 *)(MmStart + 64), 300); // uapsd timeout
        WriteUnaligned16 ((UINT16 *)(MmStart + 68), 20);  // low-power clock accuracy
        Status = AicCall (AIC_MM_START, AIC_TASK_MM, MmStart, sizeof (MmStart), AIC_MM_START + 1, NULL, 0, NULL, 3000);
        Print (L"  MM_START: %r\n", Status);
        ZeroMem (AddIf, sizeof (AddIf));
        AddIf[0] = 0;                                     // station
        CopyMem (AddIf + 2, Mac, 6);
        ZeroMem (Out, sizeof (Out));
        Status = AicCall (AIC_MM_ADD_IF, AIC_TASK_MM, AddIf, sizeof (AddIf), AIC_MM_ADD_IF + 1, Out, sizeof (Out), &Len, 3000);
        Vif    = Out[1];
        Print (L"  MM_ADD_IF: %r (status %u, interface %u)\n", Status, Out[0], Vif);
        if (EFI_ERROR (Status) || (Out[0] != 0)) {
          return EFI_DEVICE_ERROR;
        }

        ZeroMem (Scan, sizeof (Scan));
        for (N = 0; N < ARRAY_SIZE (F24); N++) {
          WriteUnaligned16 ((UINT16 *)(Scan + N * 6), F24[N]);
          Scan[N * 6 + 4] = 20;
        }

        for (N = 0; N < ARRAY_SIZE (F5); N++) {
          WriteUnaligned16 ((UINT16 *)(Scan + (ARRAY_SIZE (F24) + N) * 6), F5[N]);
          Scan[(ARRAY_SIZE (F24) + N) * 6 + 2] = 1;
          Scan[(ARRAY_SIZE (F24) + N) * 6 + 4] = 20;
        }

        SetMem (Scan + 352, 6, 0xFF);                     // any BSSID
        Scan[366] = Vif;
        Scan[367] = (UINT8)(ARRAY_SIZE (F24) + ARRAY_SIZE (F5));
        Scan[368] = 1;                                    // one SSID entry, empty = wildcard
        mVerbose   = FALSE;
        mSeenCount = 0;
        T0         = GetPerformanceCounter ();
        Status     = AicCall (AIC_SCANU_START, AIC_TASK_SCANU, Scan, sizeof (Scan), AIC_SCANU_STARTED, NULL, 0, NULL, 3000);
        Print (L"  SCANU_START: %r; networks:\n", Status);
        if (!EFI_ERROR (Status)) {
          ZeroMem (Out, sizeof (Out));
          if (AicRecvFor (AIC_SCANU_DONE, 15000, Out, sizeof (Out), &Len)) {
            Print (L"  scan finished in %lu ms: status %u, %u results, %u distinct BSSIDs listed\n",
                   DivU64x32 (GetTimeInNanoSecond (GetPerformanceCounter () - T0), 1000000), Out[1], Out[2], mSeenCount);
          }
        }

        //
        // 9. Milestone 4: join the target network with WPA2-PSK. SM_CONNECT (control port to the host, EAPOL
        //    ethertype, our RSN IE), wait for SM_CONNECT_IND, run the 4-way handshake, send M4, install the
        //    pairwise and group keys, open the control port, then prove the encrypted data path with ARP probes to
        //    the gateway (sender address 0.0.0.0, so no address is claimed).
        //
        if ((mTargetSsid[0] != 0) && (mTargetRsnLen != 0)) {
          STATIC UINT8   Conn[320];
          UINT8          Key[44];
          UINT8          Port[2];
          UINT8          Arp[42];
          UINT16         Freq;
          UINTN          Ms;
          UINTN          Try;
          EFI_RNG_PROTOCOL  *Rng;

          Print (L"  target \"%a\": strongest %d dBm at %u MHz\n", mTargetSsid, mTargetRssi, mTargetFreq);
          if (!RsnUsable (mTargetRsn, mTargetRsnLen)) {
            Print (L"  the target's security settings are not WPA2-PSK/CCMP compatible; stopping\n");
            return EFI_UNSUPPORTED;
          }

          if (!EFI_ERROR (gBS->LocateProtocol (&gEfiRngProtocolGuid, NULL, (VOID **)&Rng)) &&
              !EFI_ERROR (Rng->GetRNG (Rng, NULL, sizeof (mSNonce), mSNonce))) {
            Print (L"  SNonce from the RNG protocol\n");
          } else {
            UINT64  Seed[4];

            Seed[0] = GetPerformanceCounter ();
            Seed[1] = (UINT64)(UINTN)&Seed;
            Seed[2] = GetPerformanceCounter () * 0x9E3779B97F4A7C15ULL;
            Seed[3] = ReadUnaligned64 ((UINT64 *)mOwnMac);
            Sha1HashAll (Seed, sizeof (Seed), mSNonce);
            Seed[0] ^= GetPerformanceCounter ();
            Sha1HashAll (Seed, sizeof (Seed), mSNonce + 12);
            Print (L"  SNonce from timer entropy (no RNG protocol)\n");
          }

          mVif = Vif;
          ZeroMem (Conn, sizeof (Conn));
          Conn[0] = (UINT8)AsciiStrLen (mTargetSsid);
          CopyMem (Conn + 1, mTargetSsid, Conn[0]);
          SetMem (Conn + 34, 6, 0xFF);                    // any BSSID: the firmware picks from its scan
          WriteUnaligned16 ((UINT16 *)(Conn + 40), 0xFFFF);  // channel unknown
          WriteUnaligned32 ((UINT32 *)(Conn + 48), 0x0B); // control port to host | unencrypted control port | WPA/WPA2
          Conn[52] = 0x88;                                // EAPOL ethertype, network order
          Conn[53] = 0x8E;
          WriteUnaligned16 ((UINT16 *)(Conn + 54), sizeof (mRsnIe));
          Conn[59] = 0;                                   // open system authentication
          Conn[61] = Vif;
          CopyMem (Conn + 64, mRsnIe, sizeof (mRsnIe));
          mConnIndSeen = FALSE;
          mDiscSeen    = FALSE;
          mWpaState    = 0;
          mPendingLen  = 0;
          ZeroMem (Out, sizeof (Out));
          T0     = GetPerformanceCounter ();
          Status = AicCall (0x1800, 6, Conn, sizeof (Conn), 0x1801, Out, sizeof (Out), &Len, 5000);
          Print (L"  SM_CONNECT: %r, status %u\n", Status, Out[0]);
          if (EFI_ERROR (Status) || (Out[0] != 0)) {
            return EFI_DEVICE_ERROR;
          }

          for (Ms = 0; (Ms < 10000) && !mConnIndSeen && !mDiscSeen; Ms += 50) {
            AicRecvFor (AIC_WAIT_ANY, 50, NULL, 0, NULL);
          }

          if (!mConnIndSeen) {
            Print (L"  no SM_CONNECT_IND after %u ms\n", Ms);
            return EFI_TIMEOUT;
          }

          Freq = ReadUnaligned16 ((UINT16 *)(mConnInd + 824));
          CopyMem (mApMac, mConnInd + 2, 6);
          mStaIdx = mConnInd[10];
          Print (L"  SM_CONNECT_IND after %lu ms: 802.11 status %u, AP %02x:%02x:%02x:%02x:%02x:%02x, station %u, interface %u, AID %u, %u MHz\n",
                 DivU64x32 (GetTimeInNanoSecond (GetPerformanceCounter () - T0), 1000000),
                 ReadUnaligned16 ((UINT16 *)mConnInd), mApMac[0], mApMac[1], mApMac[2], mApMac[3], mApMac[4], mApMac[5],
                 mStaIdx, mConnInd[9], ReadUnaligned16 ((UINT16 *)(mConnInd + 820)) & 0x3FFF, Freq);
          {
            UINT16  ReqLen = ReadUnaligned16 ((UINT16 *)(mConnInd + 14));
            UINTN   O;

            for (O = 0; (O + 2 <= ReqLen) && (20 + O + 2 <= mConnIndLen); O += 2 + mConnInd[20 + O + 1]) {
              if (mConnInd[20 + O] == 48) {
                Print (L"  association request RSN IE %a the one in M2\n",
                       ((mConnInd[20 + O + 1] + 2 == sizeof (mRsnIe)) && (CompareMem (mConnInd + 20 + O, mRsnIe, sizeof (mRsnIe)) == 0)) ?
                       "matches" : "DIFFERS from");
              }
            }
          }

          if (ReadUnaligned16 ((UINT16 *)mConnInd) != 0) {
            return EFI_DEVICE_ERROR;
          }

          if (mPendingLen != 0) {
            WpaOnEapol (mApMac, mPending, mPendingLen);
          }

          for (Ms = 0; (Ms < 10000) && (mWpaState != 2) && (mWpaState != 9) && !mDiscSeen; Ms += 20) {
            AicRecvFor (AIC_WAIT_ANY, 20, NULL, 0, NULL);
          }

          if (mWpaState != 2) {
            Print (L"  handshake did not complete (state %u, disconnect %a reason %u)\n", mWpaState, mDiscSeen ? "yes" : "no", mDiscReason);
            return EFI_DEVICE_ERROR;
          }

          for (Ms = 0; (Ms < 200) && (mTxCfmCount < 2); Ms += 10) {
            AicRecvFor (AIC_WAIT_ANY, 10, NULL, 0, NULL);
          }

          Print (L"  handshake complete in %lu ms; %u TX confirms (last status %08x)\n",
                 DivU64x32 (GetTimeInNanoSecond (GetPerformanceCounter () - T0), 1000000), mTxCfmCount, mTxCfmStatus);
          ZeroMem (Key, sizeof (Key));
          Key[0]  = 0;
          Key[1]  = mStaIdx;
          Key[4]  = 16;
          CopyMem (Key + 8, mPtk + 32, 16);               // TK
          Key[40] = 2;                                    // CCMP
          Key[41] = Vif;
          Key[43] = 1;                                    // pairwise
          ZeroMem (Out, sizeof (Out));
          Status = AicCall (0x0024, AIC_TASK_MM, Key, sizeof (Key), 0x0025, Out, sizeof (Out), &Len, 3000);
          Print (L"  MM_KEY_ADD pairwise: %r, status %u, hardware key %u\n", Status, Out[0], Out[1]);
          ZeroMem (Key, sizeof (Key));
          Key[0]  = mGtkIdx;
          Key[1]  = 0xFF;
          Key[4]  = mGtkLen;
          CopyMem (Key + 8, mGtk, mGtkLen);
          Key[40] = 2;
          Key[41] = Vif;
          ZeroMem (Out, sizeof (Out));
          Status = AicCall (0x0024, AIC_TASK_MM, Key, sizeof (Key), 0x0025, Out, sizeof (Out), &Len, 3000);
          Print (L"  MM_KEY_ADD group: %r, status %u, hardware key %u\n", Status, Out[0], Out[1]);
          ZeroMem (Key, sizeof (Key));
          Port[0] = mStaIdx;
          Port[1] = 1;
          ZeroMem (Out, sizeof (Out));
          Status = AicCall (0x1404, AIC_TASK_ME, Port, 2, 0x1405, Out, sizeof (Out), &Len, 3000);
          Print (L"  ME_SET_CONTROL_PORT open: %r (%u bytes back)\n", Status, Len);
          //
          // Encrypted data path: ARP probes for the gateway, and count decrypted frames received meanwhile.
          //
          ZeroMem (Arp, sizeof (Arp));
          SetMem (Arp, 6, 0xFF);
          CopyMem (Arp + 6, mOwnMac, 6);
          Arp[12] = 0x08; Arp[13] = 0x06;
          Arp[14] = 0x00; Arp[15] = 0x01; Arp[16] = 0x08; Arp[17] = 0x00; Arp[18] = 6; Arp[19] = 4;
          Arp[20] = 0x00; Arp[21] = 0x01;                 // request
          CopyMem (Arp + 22, mOwnMac, 6);                 // sender MAC, sender IP 0.0.0.0
          Arp[38] = 192; Arp[39] = 168; Arp[40] = 0; Arp[41] = 1;
          mRxDataCount = 0;
          mRxDecrypted = 0;
          for (Try = 0; (Try < 3) && (mArpReplies == 0); Try++) {
            Status = AicSendEthernet (Arp, sizeof (Arp));
            Print (L"  ARP probe for 192.168.0.1: %r\n", Status);
            for (Ms = 0; (Ms < 1500) && (mArpReplies == 0); Ms += 20) {
              AicRecvFor (AIC_WAIT_ANY, 20, NULL, 0, NULL);
            }
          }

          for (Ms = 0; Ms < 2000; Ms += 20) {
            AicRecvFor (AIC_WAIT_ANY, 20, NULL, 0, NULL);
          }

          Print (L"  data path: %u ARP replies; %u data frames received, %u of them decrypted by the chip; disconnect %a\n",
                 mArpReplies, mRxDataCount, mRxDecrypted, mDiscSeen ? "SEEN" : "none");
          ZeroMem (Out, sizeof (Out));
          Port[0] = 3;                                    // reason: leaving
          Key[0]  = 3; Key[1] = 0; Key[2] = Vif; Key[3] = 0;
          Status = AicCall (0x1803, 6, Key, 4, 0x1804, Out, sizeof (Out), &Len, 3000);
          Print (L"  SM_DISCONNECT: %r\n", Status);
          ZeroMem (mPtk, sizeof (mPtk));
          ZeroMem (mGtk, sizeof (mGtk));
          ZeroMem (mPmk, sizeof (mPmk));
          ZeroMem (Key, sizeof (Key));
        }
      }
    }

    FreePool (Fw);
  }

  Print (L"SdioProbe: done\n");
  return EFI_SUCCESS;
}
