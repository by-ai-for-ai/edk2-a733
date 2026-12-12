// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  SMHC1 as an SDIO host for the AIC8800D80 on the Orange Pi Zero 3W, PIO only.

  Pins PG0-PG5 (function 2, pull-ups on CMD/DATA), the module clock and bus gate as SunxiMmcDxe programs SMHC0
  (store AHB/MBUS gates and msi-lite1 are shared), 2x timing mode, 400 kHz for identification and 12 MHz with a
  4-bit bus afterwards. The chip is held in reset through the board's WifiReset pin while the host comes up and is
  released for 200 ms before the first command, as the board's DT power sequence does. Proven by SdioProbe
  (milestones 1-4).
**/

#include "Aic8800Dxe.h"
#include "AicTransport.h"

#define SMHC1_BASE          0x04021000UL
#define A733_CCU            0x02002000UL
#define A733_PIO_PG         (0x02000000UL + 0x80UL + 6UL * 0x80UL)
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
#define GCTRL_FIFO_RESET  BIT1
#define GCTRL_AHB         BIT31
#define CLKCR_CARD_ON     BIT16
#define CMD_RESP_EXPIRE   BIT6
#define CMD_CHECK_CRC     BIT8
#define CMD_DATA_EXPIRE   BIT9
#define CMD_WRITE         BIT10
#define CMD_WAIT_PRE_OVER BIT13
#define CMD_SEND_INIT     BIT15
#define CMD_UPCLK_ONLY    BIT21
#define CMD_START         BIT31
#define RINT_CMD_DONE     BIT2
#define RINT_DATA_OVER    BIT3
#define RINT_RESP_TIMEOUT BIT8
#define RINT_ERRORS       0xbbc2U
#define STATUS_FIFO_EMPTY BIT2
#define STATUS_FIFO_FULL  BIT3
#define STATUS_CARD_BUSY  BIT9

#define R_SHORT_CRC    (CMD_RESP_EXPIRE | CMD_CHECK_CRC)     // R1, R5, R6
#define R_SHORT_NOCRC  (CMD_RESP_EXPIRE)                     // R4 (CMD5)
#define CCU_IDENT      (BIT31 | 29)    // 24 MHz / 30 -> 400 kHz card clock in 2x timing mode
#define CCU_TRANSFER   (BIT31 | 0)     // 24 MHz -> 12 MHz card clock
//
// Faster card clocks from pll-peri0-400m (SMHC module clock mux 1; M = bits 4:0, divide by M + 1; N = bits 12:8,
// divide by 2^N; parents per the vendor clock table). The card clock is half the module clock in 2x timing mode.
//
#define CCU_PERI400(M) (BIT31 | (1U << 24) | (M))
#define CCU_25MHZ      CCU_PERI400 (7)   // 400 / 8 = 50 MHz -> 25 MHz card clock (default speed, no mode switch)
#define CCU_50MHZ      CCU_PERI400 (3)   // 400 / 4 = 100 MHz -> 50 MHz card clock (SDIO high speed)
#define STATUS_FIFO_LEVEL(x)  (((x) >> 17) & 0x3FFF)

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

/**
  CMD52 IO_RW_DIRECT. R5 flags checked: COM_CRC_ERROR, ILLEGAL_COMMAND, ERROR, FUNCTION_NUMBER, OUT_OF_RANGE.
**/
EFI_STATUS
AicCmd52 (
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

UINT8
AicRd52 (
  IN UINT8   Func,
  IN UINT32  Addr
  )
{
  UINT8  V;

  V = 0;
  if (EFI_ERROR (AicCmd52 (Func, Addr, FALSE, 0, &V))) {
    DEBUG ((DEBUG_ERROR, "Aic8800: CMD52 read f%u 0x%05x failed\n", Func, Addr));
    return 0;
  }

  return V;
}

/**
  CMD53 IO_RW_EXTENDED on a fixed address (a FIFO register): block mode for multiples of 512 bytes, byte mode for
  1-512 bytes. PIO through the controller FIFO.
**/
EFI_STATUS
AicCmd53 (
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

  if ((Bytes == 0) || ((Bytes > AIC_BLOCK) && ((Bytes % AIC_BLOCK) != 0))) {
    return EFI_INVALID_PARAMETER;
  }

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
  Wr (SMHC_CMDR, CMD_START | CMD_WAIT_PRE_OVER | R_SHORT_CRC | CMD_DATA_EXPIRE | (Write ? CMD_WRITE : 0) | 53);
  if (!Write) {
    //
    // Reads: take as many words as the FIFO holds per status check.
    //
    for (W = 0, Spin = 0; W < Words; ) {
      UINT32  Level;

      Level = STATUS_FIFO_LEVEL (Rd (SMHC_STATUS));
      if (Level == 0) {
        Rint = Rd (SMHC_RINT);
        if (((Rint & RINT_ERRORS) != 0) || (++Spin > 2000000)) {
          DEBUG ((DEBUG_ERROR, "Aic8800: CMD53 read %u bytes stuck at word %u, RINT %08x STATUS %08x\n",
                  Bytes, W, Rint, Rd (SMHC_STATUS)));
          Wr (SMHC_RINT, 0xFFFFFFFF);
          return EFI_DEVICE_ERROR;
        }

        continue;
      }

      if (Level > Words - W) {
        Level = Words - W;
      }

      while (Level-- > 0) {
        Buf[W++] = MmioRead32 (SMHC1_BASE + SMHC_FIFO);
      }
    }

    Words = 0;                    // done: skip the word-by-word loop below
  }

  for (W = 0; W < Words; W++) {
    for (Spin = 0; ; Spin++) {
      if ((Rd (SMHC_STATUS) & (Write ? STATUS_FIFO_FULL : STATUS_FIFO_EMPTY)) == 0) {
        break;
      }

      Rint = Rd (SMHC_RINT);
      if (((Rint & RINT_ERRORS) != 0) || (Spin > 2000000)) {
        DEBUG ((DEBUG_ERROR, "Aic8800: CMD53 %a %u bytes stuck at word %u, RINT %08x STATUS %08x\n",
                Write ? "write" : "read", Bytes, W, Rint, Rd (SMHC_STATUS)));
        Wr (SMHC_RINT, 0xFFFFFFFF);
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
      DEBUG ((DEBUG_ERROR, "Aic8800: CMD53 %a: RINT %08x after data\n", Write ? "write" : "read", Rint));
      Wr (SMHC_RINT, 0xFFFFFFFF);
      return EFI_DEVICE_ERROR;
    }

    if ((Rint & RINT_DATA_OVER) != 0) {
      break;
    }

    if (Spin > 2000000) {
      return EFI_TIMEOUT;
    }
  }

  Wr (SMHC_RINT, 0xFFFFFFFF);
  return EFI_SUCCESS;
}

/**
  Raise the card clock: Speed 2 = 50 MHz high speed (CCCR EHS set, when the card reports SHS), 1 = 25 MHz,
  0 = 12 MHz. Checked with repeated CCCR reads; returns the speed actually in use.
**/
UINTN
AicSdioSetSpeed (
  IN UINTN  Speed
  )
{
  UINT8  Hs;
  UINTN  I;

  for ( ; Speed > 0; Speed--) {
    Hs = AicRd52 (0, 0x13);
    if (Speed == 2) {
      if ((Hs & BIT0) == 0) {
        continue;                 // no SHS: high speed not supported
      }

      AicCmd52 (0, 0x13, TRUE, (UINT8)(Hs | BIT1), NULL);
    }

    if (EFI_ERROR (SetClock ((Speed == 2) ? CCU_50MHZ : CCU_25MHZ))) {
      continue;
    }

    for (I = 0; I < 16; I++) {
      if ((AicRd52 (0, 0x00) != 0x43) || ((AicRd52 (0, 0x07) & 0x03) != 0x02)) {
        break;
      }
    }

    if (I == 16) {
      return Speed;
    }

    SetClock (CCU_TRANSFER);
    if (Speed == 2) {
      AicCmd52 (0, 0x13, TRUE, (UINT8)(Hs & ~BIT1), NULL);
    }
  }

  SetClock (CCU_TRANSFER);
  return 0;
}

/**
  Put the chip back to its power-on state: reset asserted for 10 ms, then released. Used before bring-up and at
  ExitBootServices, so the OS driver (which does no power sequencing) always meets a chip in its boot ROM. Never
  leaves reset asserted: a chip held in reset does not enumerate for the OS.
**/
VOID
AicChipResetPulse (
  VOID
  )
{
  if (gAicBus->Reset != NULL) {
    gAicBus->Reset ();
    return;
  }

  A733GpioSetOutput (&gAicBoard->WifiReset, gAicBoard->WifiReset.Level);
  MicroSecondDelay (10000);
  A733GpioSetLevel (&gAicBoard->WifiReset, (UINT8)!gAicBoard->WifiReset.Level);
}

/**
  Host bring-up and SDIO enumeration, ending with functions 1 and 2 enabled, a 4-bit bus at 12 MHz and function 1
  set to 512-byte blocks.
**/
EFI_STATUS
AicSdioInit (
  VOID
  )
{
  EFI_STATUS  Status;
  UINT32      Ocr;
  UINT32      Resp;
  UINT32      Rca;
  UINTN       Try;
  UINTN       Spin;
  UINT8       V;

  //
  // Chip in reset; pins and clocks; release reset and give the chip 200 ms (the DT's power sequence).
  //
  A733GpioSetOutput (&gAicBoard->WifiReset, gAicBoard->WifiReset.Level);
  MmioAndThenOr32 (A733_PIO_PG + 0x00, ~(UINT32)0x00FFFFFF, 0x00222222);   // PG0-PG5 sdc1
  MmioAndThenOr32 (A733_PIO_PG + 0x30, ~(UINT32)0x00000FFF, 0x00000554);   // pull-ups on PG1-PG5
  MmioWrite32 (A733_CCU + 0x05C0, MmioRead32 (A733_CCU + 0x05C0) | 0x010000FF | BIT24);   // store AHB (key)
  MmioWrite32 (A733_CCU + 0x05E0, MmioRead32 (A733_CCU + 0x05E0) | 0x41055800 | BIT30);   // store MBUS (key)
  MmioOr32 (A733_CCU + 0x059C, BIT0);                                                       // msi-lite1
  MmioAnd32 (A733_CCU + CCU_SMHC1_BGR, ~(UINT32)(BIT0 | BIT16));
  MmioWrite32 (A733_CCU + CCU_SMHC1_CLK, BIT31);
  MicroSecondDelay (10);
  MmioOr32 (A733_CCU + CCU_SMHC1_BGR, BIT16);
  MmioOr32 (A733_CCU + CCU_SMHC1_BGR, BIT0);
  MicroSecondDelay (50000);
  A733GpioSetLevel (&gAicBoard->WifiReset, (UINT8)!gAicBoard->WifiReset.Level);
  MicroSecondDelay (200000);

  //
  // Controller: reset, PIO over AHB, 2x timing mode, 1-bit bus, 400 kHz.
  //
  Wr (SMHC_GCTRL, GCTRL_HW_RESET);
  for (Spin = 0; (Rd (SMHC_GCTRL) & GCTRL_HW_RESET) != 0; Spin++) {
    if (Spin > 10000) {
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
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // Identification: 80 clocks, CMD5 until ready, CMD3, CMD7.
  //
  Command (0, 0, CMD_SEND_INIT, NULL);
  MicroSecondDelay (1000);
  Status = Command (5, 0, R_SHORT_NOCRC, &Ocr);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Aic8800: no SDIO card answered CMD5: %r\n", Status));
    return Status;
  }

  Resp = 0;
  for (Try = 0; Try < 200; Try++) {
    Status = Command (5, Ocr & 0x00FFFF00, R_SHORT_NOCRC, &Resp);
    if (!EFI_ERROR (Status) && ((Resp & BIT31) != 0)) {
      break;
    }

    MicroSecondDelay (5000);
  }

  if ((Resp & BIT31) == 0) {
    return EFI_DEVICE_ERROR;
  }

  Status = Command (3, 0, R_SHORT_CRC, &Resp);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Rca    = Resp >> 16;
  Status = Command (7, Rca << 16, R_SHORT_CRC, &Resp);
  for (Spin = 0; ((Rd (SMHC_STATUS) & STATUS_CARD_BUSY) != 0) && (Spin < 100000); Spin++) {
    MicroSecondDelay (10);
  }

  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // Enable functions 1 and 2, 4-bit bus, 12 MHz, function 1 block size 512.
  //
  AicCmd52 (0, 0x02, TRUE, 0x06, NULL);
  for (Try = 0; Try < 100; Try++) {
    if ((AicRd52 (0, 0x03) & 0x06) == 0x06) {
      break;
    }

    MicroSecondDelay (10000);
  }

  V      = AicRd52 (0, 0x07);
  Status = AicCmd52 (0, 0x07, TRUE, (UINT8)((V & ~0x03) | 0x02), NULL);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Wr (SMHC_WIDTH, 1);
  Status = SetClock (CCU_TRANSFER);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  AicCmd52 (0, 0x110, TRUE, (UINT8)(AIC_BLOCK & 0xFF), NULL);
  AicCmd52 (0, 0x111, TRUE, (UINT8)(AIC_BLOCK >> 8), NULL);
  if ((AicRd52 (0, 0x110) | (AicRd52 (0, 0x111) << 8)) != AIC_BLOCK) {
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}
