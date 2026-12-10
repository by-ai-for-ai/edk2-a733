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
STATIC UINT32      mRx[2048];     // 8 KB: up to 16 blocks
STATIC BOOLEAN mVerbose = TRUE;

//
// Scan results (SCANU_RESULT_IND 0x1004): 12-byte header {length u16, framectrl u16, center_freq u16, band, sta_idx,
// inst_nbr, rssi s8, pad 2} then the received beacon/probe response; BSSID at frame +16, capability at +34, IEs at +36.
// Each BSSID is printed once.
//
#define AIC_SCANU_RESULT_IND  0x1004
STATIC UINT8   mSeen[64][6];
STATIC UINTN   mSeenCount;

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
      return FALSE;
    }

    if (EFI_ERROR (Cmd53 (1, AIC_F1_RD_FIFO, FALSE, mRx, Bytes))) {
      return FALSE;
    }

    B = (UINT8 *)mRx;
    for (Off = 0; Off + 4 <= Bytes; Off += 4 + ((PktLen + 3) & ~3U)) {
      PktLen = B[Off] | (B[Off + 1] << 8);
      if (PktLen == 0) {
        break;
      }

      Type = B[Off + 2] & 0x7F;
      if ((Type == AIC_TYPE_CMD_RSP) && (Off + 4 + 12 <= Bytes)) {
        Id   = ReadUnaligned16 ((UINT16 *)(B + Off + 4));
        Plen = ReadUnaligned16 ((UINT16 *)(B + Off + 4 + 6));
        if (Id == Want) {
          Found = TRUE;
          if (Param != NULL) {
            CopyMem (Param, B + Off + 4 + 12, MIN (Plen, ParamMax));
          }

          if (ParamLen != NULL) {
            *ParamLen = Plen;
          }
        }

        if ((Id == AIC_SCANU_RESULT_IND) && (Id != Want)) {
          AicScanResult (B + Off + 4 + 12, Plen);
        } else if (mVerbose || (Id != Want)) {
          Print (L"    message %04x%a, %u parameter bytes:", Id, (Id == Want) ? "" : " (not the one awaited)", Plen);
          for (I = 0; (I < Plen) && (I < 24); I++) {
            Print (L" %02x", B[Off + 4 + 12 + I]);
          }

          Print (L"\n");
        }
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
    }

    if (Found) {
      return TRUE;
    }
  }

  Print (L"    receive: message %04x did not arrive within %u ms\n", Want, TimeoutMs);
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
      }
    }

    FreePool (Fw);
  }

  Print (L"SdioProbe: done\n");
  return EFI_SUCCESS;
}
