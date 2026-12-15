// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  TypecDp.c - USB-C DisplayPort for the firmware on the Orange Pi Zero 3W: USB PD source + DisplayPort alt mode on
  the FUSB302-compatible controller (R_TWI1 0x22), then the Cadence combo PHY, the DP controller, link training and
  1080p60 from TCON-TV1 fed by the Display Engine framebuffer that SunxiHdmiDxe set up.

  Shared by SunxiTypecDpDxe (boot) and the DpProbe development harness (which #includes this file). Every wait is
  bounded; the caller arms the SoC watchdog around it. Facts and their sources are listed next to each block below;
  hardware evidence is in research/boards/orangepi-zero3w/ (dpprobe-*.txt, dp-live-*.txt).
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>

#define WDT_BASE        0x02050000UL
#define WDT_CTRL        (WDT_BASE + 0x0C)
#define WDT_CFG         (WDT_BASE + 0x10)
#define WDT_MODE        (WDT_BASE + 0x14)
#define WDT_KEY         0x16AA0000U
#define WDT_CTRL_RELOAD ((0x0A57U << 1) | 1U)  // key 0xA57 in bits 12:1, bit 0 = restart (sun6i-family layout)

#define RCCU_TWI        0x0701019CUL
#define RCCU_TWI1_GATE  BIT1
#define RCCU_TWI1_RST   BIT17
#define RPIO_PL_CFG1    0x07025004UL         // PL8..PL15, 4 bits per pin
#define PL12_13_MASK    0x00FF0000U
#define PL12_13_TWI1    0x00330000U

#define TWI_BASE        0x07084000UL
#define TWI_DATA        (TWI_BASE + 0x08)
#define TWI_CNTR        (TWI_BASE + 0x0C)
#define TWI_STAT        (TWI_BASE + 0x10)
#define TWI_CCR         (TWI_BASE + 0x14)
#define TWI_SRST        (TWI_BASE + 0x18)
#define CNTR_ACK        BIT2
#define CNTR_IFLG       BIT3
#define CNTR_STOP       BIT4
#define CNTR_START      BIT5
#define CNTR_TWSIEN     BIT6
#define ST_START        0x08
#define ST_RESTART      0x10
#define ST_ADDR_W_ACK   0x18
#define ST_DATA_W_ACK   0x28
#define ST_ADDR_R_ACK   0x40
#define ST_DATA_R_ACK   0x50
#define ST_DATA_R_NACK  0x58
#define ST_IDLE         0xF8
#define TWI_CCR_100KHZ  0x59

#define FUSB_ADDR       0x22

STATIC
VOID
WdtArm (
  IN UINT32  Interval        // MODE bits 7:4 code
  )
{
  MmioWrite32 (WDT_CFG, WDT_KEY | 1);
  MmioWrite32 (WDT_MODE, WDT_KEY | (Interval << 4) | 1);
  MmioWrite32 (WDT_CTRL, WDT_CTRL_RELOAD);
}

STATIC
VOID
WdtStop (
  VOID
  )
{
  MmioWrite32 (WDT_MODE, WDT_KEY | (MmioRead32 (WDT_MODE) & 0xF0));
}

STATIC
EFI_STATUS
TwiWaitFlag (
  IN UINT8  Expect
  )
{
  UINTN   Us;
  UINT32  Status;

  MicroSecondDelay (10);
  for (Us = 0; Us < 20000; Us += 10) {
    if (MmioRead32 (TWI_CNTR) & CNTR_IFLG) {
      MicroSecondDelay (10);
      Status = MmioRead32 (TWI_STAT) & 0xFF;
      if (Status == Expect) {
        return EFI_SUCCESS;
      }
      DEBUG ((DEBUG_ERROR, "DpProbe: TWI status 0x%02x, expected 0x%02x\n", Status, Expect));
      return EFI_DEVICE_ERROR;
    }
    MicroSecondDelay (10);
  }
  DEBUG ((DEBUG_ERROR, "DpProbe: TWI timeout waiting for 0x%02x (status 0x%02x)\n", Expect, MmioRead32 (TWI_STAT) & 0xFF));
  return EFI_TIMEOUT;
}

STATIC
VOID
TwiStop (
  VOID
  )
{
  UINTN  Us;

  MmioWrite32 (TWI_CNTR, CNTR_TWSIEN | CNTR_STOP | CNTR_IFLG);
  for (Us = 0; Us < 20000; Us += 10) {
    MicroSecondDelay (10);
    if (!(MmioRead32 (TWI_CNTR) & CNTR_STOP) && ((MmioRead32 (TWI_STAT) & 0xFF) == ST_IDLE)) {
      return;
    }
  }
  DEBUG ((DEBUG_ERROR, "DpProbe: bus not idle after STOP (status 0x%02x)\n", MmioRead32 (TWI_STAT) & 0xFF));
}

STATIC
EFI_STATUS
TwiStep (
  IN UINT32  ExtraCntr,
  IN INTN    Data,
  IN UINT8   Expect
  )
{
  if (Data >= 0) {
    MmioWrite32 (TWI_DATA, (UINT32)Data);
  }
  MmioWrite32 (TWI_CNTR, CNTR_TWSIEN | CNTR_IFLG | ExtraCntr);
  return TwiWaitFlag (Expect);
}

STATIC
EFI_STATUS
FusbRead (
  IN  UINT8  Reg,
  OUT UINT8  *Value
  )
{
  EFI_STATUS  Status;

  if ((MmioRead32 (TWI_STAT) & 0xFF) != ST_IDLE) {
    DEBUG ((DEBUG_ERROR, "DpProbe: TWI busy (status 0x%02x)\n", MmioRead32 (TWI_STAT) & 0xFF));
    return EFI_NOT_READY;
  }
  Status = TwiStep (CNTR_START | CNTR_ACK, -1, ST_START);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, FUSB_ADDR << 1, ST_ADDR_W_ACK);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, Reg, ST_DATA_W_ACK);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_START | CNTR_ACK, -1, ST_RESTART);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, (FUSB_ADDR << 1) | 1, ST_ADDR_R_ACK);
  if (!EFI_ERROR (Status)) Status = TwiStep (0, -1, ST_DATA_R_NACK);
  if (!EFI_ERROR (Status)) {
    *Value = (UINT8)(MmioRead32 (TWI_DATA) & 0xFF);
  }
  TwiStop ();
  return Status;
}

STATIC
EFI_STATUS
TwiInit (
  VOID
  )
{
  UINT32  Cfg;

  DEBUG ((DEBUG_ERROR, "DpProbe: R-CCU TWI 0x%08x, PL_CFG1 0x%08x (before)\n", MmioRead32 (RCCU_TWI),
          MmioRead32 (RPIO_PL_CFG1)));
  MmioOr32 (RCCU_TWI, RCCU_TWI1_GATE | RCCU_TWI1_RST);
  MicroSecondDelay (100);
  Cfg = MmioRead32 (RPIO_PL_CFG1);
  if ((Cfg & PL12_13_MASK) != PL12_13_TWI1) {
    MmioWrite32 (RPIO_PL_CFG1, (Cfg & ~PL12_13_MASK) | PL12_13_TWI1);
  }
  MmioWrite32 (TWI_SRST, 1);                 // soft reset of the controller
  MicroSecondDelay (100);
  MmioWrite32 (TWI_CCR, TWI_CCR_100KHZ);
  MmioWrite32 (TWI_CNTR, CNTR_TWSIEN);
  MicroSecondDelay (100);
  DEBUG ((DEBUG_ERROR, "DpProbe: R-CCU TWI 0x%08x, PL_CFG1 0x%08x, TWI STAT 0x%02x (after init)\n",
          MmioRead32 (RCCU_TWI), MmioRead32 (RPIO_PL_CFG1), MmioRead32 (TWI_STAT) & 0xFF));
  return ((MmioRead32 (TWI_STAT) & 0xFF) == ST_IDLE) ? EFI_SUCCESS : EFI_NOT_READY;
}

STATIC
EFI_STATUS
FusbWrite (
  IN UINT8        Reg,
  IN CONST UINT8  *Data,
  IN UINTN        Len
  )
{
  EFI_STATUS  Status;
  UINTN       Index;

  if ((MmioRead32 (TWI_STAT) & 0xFF) != ST_IDLE) {
    return EFI_NOT_READY;
  }
  Status = TwiStep (CNTR_START | CNTR_ACK, -1, ST_START);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, FUSB_ADDR << 1, ST_ADDR_W_ACK);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, Reg, ST_DATA_W_ACK);
  for (Index = 0; Index < Len && !EFI_ERROR (Status); Index++) {
    Status = TwiStep (CNTR_ACK, Data[Index], ST_DATA_W_ACK);   // FIFO register (0x43) does not auto-increment
  }
  TwiStop ();
  return Status;
}

STATIC
EFI_STATUS
FusbW (
  IN UINT8  Reg,
  IN UINT8  Value
  )
{
  return FusbWrite (Reg, &Value, 1);
}

STATIC
UINT8
FusbR (
  IN UINT8  Reg
  )
{
  UINT8  Value = 0xEE;

  FusbRead (Reg, &Value);
  return Value;
}

STATIC
EFI_STATUS
FusbReadBurst (
  IN  UINT8  Reg,
  OUT UINT8  *Data,
  IN  UINTN  Len
  )
{
  EFI_STATUS  Status;
  UINTN       Index;

  if ((MmioRead32 (TWI_STAT) & 0xFF) != ST_IDLE) {
    return EFI_NOT_READY;
  }
  Status = TwiStep (CNTR_START | CNTR_ACK, -1, ST_START);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, FUSB_ADDR << 1, ST_ADDR_W_ACK);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, Reg, ST_DATA_W_ACK);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_START | CNTR_ACK, -1, ST_RESTART);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, (FUSB_ADDR << 1) | 1, ST_ADDR_R_ACK);
  for (Index = 0; Index < Len && !EFI_ERROR (Status); Index++) {
    if (Index + 1 < Len) {
      Status = TwiStep (CNTR_ACK, -1, ST_DATA_R_ACK);
    } else {
      Status = TwiStep (0, -1, ST_DATA_R_NACK);
    }
    if (!EFI_ERROR (Status)) {
      Data[Index] = (UINT8)(MmioRead32 (TWI_DATA) & 0xFF);
    }
  }
  TwiStop ();
  return Status;
}

//
// USB-C / USB PD source + DisplayPort alt-mode entry (stage 2).
// FUSB302 registers and FIFO tokens: FUSB302 datasheet (public). The register values for this port are the
// ones Linux's tcpm/fusb302 left on this board with the glasses in DP mode (read live): SWITCHES0 0x88
// (PU_EN2 | MEAS_CC2), SWITCHES1 0xB6 (source, DFP, spec rev 2.0, AUTO_CRC, TXCC2), CONTROL0 0x08 (host current
// 1.5 A), POWER 0x0F. Source PDOs from the board DT (connector source-pdos): 0x22019032, 0x86419078.
// PD message layouts: USB PD 2.0/3.0 specification; DP alt-mode VDOs: VESA DisplayPort Alt Mode on USB Type-C.
//
#define R_SWITCHES0   0x02
#define R_SWITCHES1   0x03
#define R_MEASURE     0x04
#define R_CONTROL0    0x06
#define R_CONTROL1    0x07
#define R_CONTROL2    0x08
#define R_CONTROL3    0x09
#define R_MASK        0x0A
#define R_POWER       0x0B
#define R_RESET       0x0C
#define R_MASKA       0x0E
#define R_MASKB       0x0F
#define R_INTA        0x3E
#define R_INTB        0x3F
#define R_STATUS0     0x40
#define R_STATUS1     0x41
#define R_INT         0x42
#define R_FIFO        0x43

#define TK_SOP1       0x12
#define TK_SOP2       0x13
#define TK_PACKSYM    0x80
#define TK_JAMCRC     0xFF
#define TK_EOP        0x14
#define TK_TXOFF      0xFE
#define TK_TXON       0xA1

#define PD_SRC_CAP    1
#define PD_REQUEST    2
#define PD_ACCEPT     3
#define PD_REJECT     4
#define PD_PS_RDY     6
#define PD_GET_SRC    7
#define PD_GET_SNK    8
#define PD_DR_SWAP    9
#define PD_PR_SWAP    10
#define PD_VCONN_SWAP 11
#define PD_WAIT       12
#define PD_SOFT_RESET 13
#define PD_NOT_SUPP   16     // PD 3.0
#define PD_SNK_CAP    4      // data message
#define PD_VDM        15
#define PD_GOODCRC    1      // control message

#define RPIO_PL_DAT   0x07025010UL           // PL data register (bit n = PLn)
#define PL8_CFG_MASK  0x0000000FU            // PL_CFG1 nibble 0 = PL8
#define PL8_BIT       BIT8

STATIC UINT8   mTxId;
STATIC UINT16  mHdrRoles = (1 << 5) | (1 << 8);   // message header: data role DFP (bit 5), power role source (bit 8)

STATIC
VOID
WdtPet (
  VOID
  )
{
  MmioWrite32 (WDT_CTRL, WDT_CTRL_RELOAD);
}

STATIC
EFI_STATUS
PdSend (
  IN UINT8         Type,
  IN UINTN         NumObj,
  IN CONST UINT32  *Obj
  )
{
  UINT8       Buf[5 + 2 + 28 + 4];
  UINTN       Len;
  UINTN       Index;
  UINT16      Hdr;
  UINTN       Us;
  UINT8       IntA;
  UINT8       IntB;

  Hdr = (UINT16)(Type | mHdrRoles | (1 << 6) | ((mTxId & 7) << 9) | ((NumObj & 7) << 12));
  Len = 0;
  Buf[Len++] = TK_SOP1; Buf[Len++] = TK_SOP1; Buf[Len++] = TK_SOP1; Buf[Len++] = TK_SOP2;
  Buf[Len++] = (UINT8)(TK_PACKSYM | (2 + 4 * NumObj));
  Buf[Len++] = (UINT8)(Hdr & 0xFF); Buf[Len++] = (UINT8)(Hdr >> 8);
  for (Index = 0; Index < NumObj; Index++) {
    Buf[Len++] = (UINT8)(Obj[Index]); Buf[Len++] = (UINT8)(Obj[Index] >> 8);
    Buf[Len++] = (UINT8)(Obj[Index] >> 16); Buf[Len++] = (UINT8)(Obj[Index] >> 24);
  }
  Buf[Len++] = TK_JAMCRC; Buf[Len++] = TK_EOP; Buf[Len++] = TK_TXOFF; Buf[Len++] = TK_TXON;
  FusbR (R_INTA); FusbR (R_INTB);                             // clear stale TX flags
  FusbWrite (R_FIFO, Buf, Len);
  for (Us = 0; Us < 30000; Us += 200) {                       // GoodCRC within ~1 ms; retries by the chip
    MicroSecondDelay (200);
    IntA = FusbR (R_INTA);
    IntB = FusbR (R_INTB);
    if (IntA & BIT2) {                                        // I_TXSENT: GoodCRC received
      DEBUG ((DEBUG_ERROR, "DpProbe: PD TX type %u id %u obj %u: sent (GoodCRC)\n", Type, mTxId & 7, NumObj));
      mTxId++;
      return EFI_SUCCESS;
    }
    if (IntA & BIT4) {                                        // I_RETRYFAIL
      DEBUG ((DEBUG_ERROR, "DpProbe: PD TX type %u id %u: no GoodCRC (retries failed)\n", Type, mTxId & 7));
      return EFI_NO_RESPONSE;
    }
  }
  (VOID)IntB;
  DEBUG ((DEBUG_ERROR, "DpProbe: PD TX type %u: timeout\n", Type));
  return EFI_TIMEOUT;
}

// Receive one message (not GoodCRC). Returns type, count, objects; data messages have Count > 0.
STATIC
EFI_STATUS
PdRecv (
  IN  UINTN   TimeoutMs,
  OUT UINT16  *Header,
  OUT UINT32  *Obj,
  OUT UINTN   *Count
  )
{
  UINTN   Ms;
  UINT8   Tok;
  UINT8   H[2];
  UINT8   D[28 + 4];
  UINTN   N;
  UINTN   Index;

  for (Ms = 0; Ms < TimeoutMs; Ms++) {
    if (!(FusbR (R_STATUS1) & BIT5)) {                        // RX_EMPTY clear: a message is waiting
      FusbReadBurst (R_FIFO, &Tok, 1);
      FusbReadBurst (R_FIFO, H, 2);
      *Header = (UINT16)(H[0] | (H[1] << 8));
      N       = (*Header >> 12) & 7;
      FusbReadBurst (R_FIFO, D, 4 * N + 4);                   // objects + CRC
      for (Index = 0; Index < N; Index++) {
        Obj[Index] = D[4 * Index] | (D[4 * Index + 1] << 8) | (D[4 * Index + 2] << 16) | ((UINT32)D[4 * Index + 3] << 24);
      }
      *Count = N;
      DEBUG ((DEBUG_ERROR, "DpProbe: PD RX tok 0x%02x hdr 0x%04x type %u obj %u%a", Tok, *Header, *Header & 0x1F, N,
              N ? ":" : "\n"));
      for (Index = 0; Index < N; Index++) {
        DEBUG ((DEBUG_ERROR, " %08x%a", Obj[Index], (Index + 1 == N) ? "\n" : ""));
      }
      if ((N == 0) && ((*Header & 0x1F) == PD_GOODCRC)) {
        continue;                                             // GoodCRC for our TX: not a message for us
      }
      return EFI_SUCCESS;
    }
    MicroSecondDelay (1000);
    if ((Ms % 500) == 0) {
      WdtPet ();
    }
  }
  return EFI_TIMEOUT;
}

// Send a structured VDM request and wait for its ACK (skipping other messages). Returns the response VDOs.
STATIC
EFI_STATUS
PdVdm (
  IN  UINT16  Svid,
  IN  UINT8   Cmd,
  IN  UINT8   ObjPos,
  IN  UINTN   NumVdo,
  IN  UINT32  Vdo0,
  OUT UINT32  *Resp,
  OUT UINTN   *RespCount
  )
{
  UINT32      Out[2];
  UINT16      Hdr;
  UINTN       Try;
  EFI_STATUS  Status;

  Out[0] = ((UINT32)Svid << 16) | BIT15 | ((UINT32)(ObjPos & 7) << 8) | Cmd;   // structured, VDM v1.0, REQ
  Out[1] = Vdo0;
  Status = PdSend (PD_VDM, 1 + NumVdo, Out);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  for (Try = 0; Try < 4; Try++) {
    Status = PdRecv (500, &Hdr, Resp, RespCount);
    if (EFI_ERROR (Status)) {
      return Status;
    }
    if (((Hdr & 0x1F) == PD_VDM) && (*RespCount > 0) && ((Resp[0] & 0x1F) == Cmd)) {
      return (((Resp[0] >> 6) & 3) == 1) ? EFI_SUCCESS : EFI_PROTOCOL_ERROR;   // 1 = ACK
    }
  }
  return EFI_NOT_FOUND;
}

/**
  The partner is a power SOURCE (a hub or dock with its own power supply, or a charger): attach as a sink so that it
  turns VBUS on and starts its upstream port, then keep the USB host role.

  A source shows Rp on one CC. With this port's own Rp switched on (the probe in CmdPdDp) that pin reads like an open
  one, so a powered hub looked like "nothing attached" and was left alone: no VBUS from the hub, no USB devices. Here
  the port presents Rd on both CCs (what Linux's tcpm does as a dual-role port), waits for VBUS, takes the source's 5 V
  offer over USB PD and asks for the data-role swap that makes this side the USB host (DFP) while it stays the power
  sink. A source without PD still attaches: USB 2.0 needs only the Rd.

  @retval TRUE   A source is attached (VBUS seen).
**/
STATIC
BOOLEAN
SinkAttach (
  VOID
  )
{
  UINT8       L1;
  UINT8       L2;
  UINT8       Meas;
  UINT8       TxCc;
  UINTN       Ms;
  UINT16      Hdr;
  UINT32      Obj[7];
  UINT32      Rdo;
  UINT32      Cap;
  UINT32      Ma;
  UINTN       N;
  UINTN       Idle;
  BOOLEAN     Requested;
  BOOLEAN     Contract;
  BOOLEAN     SwapSent;
  BOOLEAN     Host;
  EFI_STATUS  Status;

  // Never feed VBUS into a source: the port's own source switch (PL8) stays off.
  MmioWrite32 (RPIO_PL_DAT, MmioRead32 (RPIO_PL_DAT) & ~PL8_BIT);
  // Rd on both CCs; BC_LVL (STATUS0 bits 1:0) above 0 on a CC = the source's Rp is on that pin.
  FusbW (R_SWITCHES0, BIT0 | BIT1 | BIT2);     // PDWN1 | PDWN2 | MEAS_CC1
  MicroSecondDelay (5000);
  L1 = FusbR (R_STATUS0) & 3;
  FusbW (R_SWITCHES0, BIT0 | BIT1 | BIT3);     // PDWN1 | PDWN2 | MEAS_CC2
  MicroSecondDelay (5000);
  L2 = FusbR (R_STATUS0) & 3;
  DEBUG ((DEBUG_ERROR, "DpProbe: as a sink: CC1 level %u, CC2 level %u (0 = no Rp)\n", L1, L2));
  if ((L1 == 0) && (L2 == 0)) {
    // Some sources switch Rp on only after they have seen Rd for a while: look once more.
    for (Ms = 0; (Ms < 400) && (L1 == 0) && (L2 == 0); Ms += 20) {
      FusbW (R_SWITCHES0, BIT0 | BIT1 | BIT2);
      MicroSecondDelay (10000);
      L1 = FusbR (R_STATUS0) & 3;
      FusbW (R_SWITCHES0, BIT0 | BIT1 | BIT3);
      MicroSecondDelay (10000);
      L2 = FusbR (R_STATUS0) & 3;
    }

    if ((L1 == 0) && (L2 == 0)) {
      DEBUG ((DEBUG_ERROR, "DpProbe: no source either: nothing attached (Rd left on, as after reset)\n"));
      FusbW (R_SWITCHES0, BIT0 | BIT1);
      return FALSE;
    }

    DEBUG ((DEBUG_ERROR, "DpProbe: source showed up: CC1 level %u, CC2 level %u\n", L1, L2));
  }

  if (L1 >= L2) {
    Meas = BIT2; TxCc = BIT0;
  } else {
    Meas = BIT3; TxCc = BIT1;
  }

  FusbW (R_SWITCHES0, (UINT8)(BIT0 | BIT1 | Meas));
  for (Ms = 0; (Ms < 1500) && !(FusbR (R_STATUS0) & BIT7); Ms += 10) {   // the source debounces Rd, then VBUS on
    MicroSecondDelay (10000);
    if ((Ms % 500) == 0) {
      WdtPet ();
    }
  }

  if (!(FusbR (R_STATUS0) & BIT7)) {
    DEBUG ((DEBUG_ERROR, "DpProbe: source on CC%u but no VBUS after 1.5 s: stop (Rd left on)\n", (TxCc == BIT0) ? 1 : 2));
    return FALSE;
  }

  DEBUG ((DEBUG_ERROR, "DpProbe: sink attached on CC%u, VBUS from the partner after %u ms\n", (TxCc == BIT0) ? 1 : 2, (UINT32)Ms));

  // PD as sink + UFP: auto GoodCRC, rev 2.0, transmit on the source's CC.
  mHdrRoles = 0;
  FusbW (R_SWITCHES1, (UINT8)(BIT5 | BIT2 | TxCc));
  FusbW (R_CONTROL3, 0x07);
  FusbW (R_CONTROL0, 0x08 | BIT5 | BIT6);
  FusbW (R_CONTROL1, BIT2);
  FusbW (R_RESET, 0x02);
  mTxId     = 0;
  Requested = FALSE;
  Contract  = FALSE;
  SwapSent  = FALSE;
  Host      = FALSE;
  Idle      = 0;
  for (Ms = 0; (Ms < 4000) && (Idle < (Contract ? 2 : 6)); Ms += 300) {
    WdtPet ();
    Status = PdRecv (300, &Hdr, Obj, &N);
    if (EFI_ERROR (Status)) {
      Idle++;
      if (Contract && !SwapSent) {
        SwapSent = TRUE;                       // quiet after the contract: ask to be the USB host
        Idle     = 0;
        if (EFI_ERROR (PdSend (PD_DR_SWAP, 0, NULL))) {
          break;
        }
      }

      continue;
    }

    Idle = 0;
    if (N > 0) {
      if ((Hdr & 0x1F) == PD_SRC_CAP) {
        Cap = Obj[0];
        Ma  = (Cap & 0x3FF) * 10;
        if (Ma > 3000) {
          Ma = 3000;
        }

        // Fixed 5 V (object 1): operating = maximum = what it offers (up to 3 A), USB communications capable, no suspend.
        Rdo = (1U << 28) | BIT25 | BIT24 | ((Ma / 10) << 10) | (Ma / 10);
        DEBUG ((DEBUG_ERROR, "DpProbe: Source_Capabilities: PDO1 0x%08x (%u mA%a) -> Request 0x%08x\n", Cap, Ma,
                (Cap & BIT25) ? ", dual-role data" : "", Rdo));
        Requested = !EFI_ERROR (PdSend (PD_REQUEST, 1, &Rdo));
        Contract  = FALSE;
      }

      // VDMs and other data messages: not answered (no alternate mode as a sink).
      continue;
    }

    switch (Hdr & 0x1F) {
      case PD_ACCEPT:
        if (SwapSent && Contract && !Host) {
          Host       = TRUE;
          mHdrRoles |= (1 << 5);
          FusbW (R_SWITCHES1, (UINT8)(FusbR (R_SWITCHES1) | BIT4));
          DEBUG ((DEBUG_ERROR, "DpProbe: data-role swap accepted: this port is the USB host (power sink)\n"));
        }

        break;
      case PD_PS_RDY:
        if (Requested) {
          Contract = TRUE;
          DEBUG ((DEBUG_ERROR, "DpProbe: PD contract as sink (5 V)\n"));
        }

        break;
      case PD_DR_SWAP:                         // the partner asks for the same swap
        PdSend (PD_ACCEPT, 0, NULL);
        Host       = (BOOLEAN)!Host;
        mHdrRoles ^= (1 << 5);
        FusbW (R_SWITCHES1, (UINT8)(FusbR (R_SWITCHES1) ^ BIT4));
        SwapSent = TRUE;
        DEBUG ((DEBUG_ERROR, "DpProbe: partner's data-role swap accepted: this port is the USB %a\n", Host ? "host" : "device"));
        break;
      case PD_GET_SNK:
        Cap = BIT26 | BIT25 | (100U << 10) | 300;   // fixed 5 V 3 A, USB communications capable, dual-role data
        PdSend (PD_SNK_CAP, 1, &Cap);
        break;
      case PD_PR_SWAP:
      case PD_VCONN_SWAP:
      case PD_GET_SRC:
        PdSend (PD_REJECT, 0, NULL);
        break;
      case PD_SOFT_RESET:
        mTxId = 0;
        PdSend (PD_ACCEPT, 0, NULL);
        Requested = FALSE;
        Contract  = FALSE;
        break;
      case PD_REJECT:
      case PD_WAIT:
      case PD_NOT_SUPP:
        if (SwapSent && !Host) {
          DEBUG ((DEBUG_ERROR, "DpProbe: data-role swap not granted (type %u): roles left as they are\n", Hdr & 0x1F));
        }

        break;
      default:
        break;
    }
  }

  DEBUG ((DEBUG_ERROR, "DpProbe: sink attach done: PD contract %u, USB host role by swap %u (VBUS %u)\n", Contract, Host,
          (FusbR (R_STATUS0) >> 7) & 1));
  return TRUE;
}

STATIC
BOOLEAN
CmdPdDp (
  VOID
  )
{
  BOOLEAN              Hpd = FALSE;
  STATIC CONST UINT32  SrcPdo[] = { 0x22019032, 0x86419078 };   // board DT connector source-pdos
  UINT8                Cc1;
  UINT8                Cc2;
  UINT8                Sw0;
  UINT8                TxCc;
  UINT32               Obj[7];
  UINTN                N;
  UINT16               Hdr;
  UINTN                Try;
  EFI_STATUS           Status;
  UINT32               ModeVdo;
  UINT32               Pins;
  UINT32               Conf;

  if (EFI_ERROR (TwiInit ())) {
    DEBUG ((DEBUG_ERROR, "DpProbe: R_TWI1 not idle after init\n"));
    return FALSE;
  }
  // 1. Reset the controller, power everything, source with 1.5 A Rp; measure each CC for a sink's Rd.
  FusbW (R_RESET, 0x01);                       // SW_RES
  MicroSecondDelay (1000);
  FusbW (R_POWER, 0x0F);
  FusbW (R_CONTROL0, 0x08 | BIT5);             // HOST_CUR 1.5 A, interrupts masked (polled)
  FusbW (R_CONTROL2, 0x00);                    // no hardware toggling
  FusbW (R_MEASURE, 0x26);                     // MDAC ~1.6 V: Rd/Ra pull a 1.5 A Rp below this, open CC does not
  FusbW (R_SWITCHES0, BIT6 | BIT2);            // PU_EN1 | MEAS_CC1
  MicroSecondDelay (5000);
  Cc1 = FusbR (R_STATUS0);
  FusbW (R_SWITCHES0, BIT7 | BIT3);            // PU_EN2 | MEAS_CC2
  MicroSecondDelay (5000);
  Cc2 = FusbR (R_STATUS0);
  DEBUG ((DEBUG_ERROR, "DpProbe: CC1 STATUS0 0x%02x (COMP %u), CC2 STATUS0 0x%02x (COMP %u), VBUSOK %u\n", Cc1,
          (Cc1 >> 5) & 1, Cc2, (Cc2 >> 5) & 1, (Cc2 >> 7) & 1));
  if (Cc2 & BIT7) {
    DEBUG ((DEBUG_ERROR, "DpProbe: VBUS already present (a source is attached): not driving VBUS\n"));
    SinkAttach ();
    return FALSE;
  }
  if (!(Cc1 & BIT5) && (Cc2 & BIT5)) {
    Sw0 = BIT6 | BIT2; TxCc = BIT0;            // sink on CC1
  } else if ((Cc1 & BIT5) && !(Cc2 & BIT5)) {
    Sw0 = BIT7 | BIT3; TxCc = BIT1;            // sink on CC2
  } else if (!(Cc1 & BIT5) && !(Cc2 & BIT5)) {
    // Both CCs below 1.6 V. A sink behind a powered (e-marked) cable shows Rd on one CC and the cable's Ra on the
    // other; many USB-C hubs look like this (seen on the Orange Pi Zero 4 with a Genesys hub: Linux powered it, this
    // driver did not). Tell Rd from Ra at the ~0.25 V threshold: Ra reads below it, Rd above (Type-C spec, Rp 1.5 A).
    // Both Rd = debug accessory, both Ra = audio adapter: neither gets VBUS.
    BOOLEAN  Rd1;
    BOOLEAN  Rd2;

    FusbW (R_MEASURE, 0x05);
    FusbW (R_SWITCHES0, BIT6 | BIT2);
    MicroSecondDelay (5000);
    Rd1 = (FusbR (R_STATUS0) & BIT5) != 0;
    FusbW (R_SWITCHES0, BIT7 | BIT3);
    MicroSecondDelay (5000);
    Rd2 = (FusbR (R_STATUS0) & BIT5) != 0;
    DEBUG ((DEBUG_ERROR, "DpProbe: both CC low: CC1 %a, CC2 %a\n", Rd1 ? "Rd" : "Ra", Rd2 ? "Rd" : "Ra"));
    if (Rd1 && !Rd2) {
      Sw0 = BIT6 | BIT2; TxCc = BIT0;          // sink on CC1, powered cable on CC2
    } else if (!Rd1 && Rd2) {
      Sw0 = BIT7 | BIT3; TxCc = BIT1;          // sink on CC2, powered cable on CC1
    } else {
      DEBUG ((DEBUG_ERROR, "DpProbe: not a sink (both %a): stop\n", Rd1 ? "Rd: debug accessory" : "Ra: audio adapter"));
      return FALSE;
    }
  } else {
    DEBUG ((DEBUG_ERROR, "DpProbe: no sink on either CC (both read open)\n"));
    SinkAttach ();
    return FALSE;
  }
  // Rd (not Ra): at ~0.2 V threshold the CC must read ABOVE (Ra pulls it below).
  FusbW (R_SWITCHES0, Sw0);
  FusbW (R_MEASURE, 0x05);
  MicroSecondDelay (5000);
  if (!(FusbR (R_STATUS0) & BIT5)) {
    DEBUG ((DEBUG_ERROR, "DpProbe: CC below 0.2 V: Ra (powered cable), not a sink\n"));
    SinkAttach ();
    return FALSE;
  }
  DEBUG ((DEBUG_ERROR, "DpProbe: sink (Rd) on CC%u -> VBUS on (PL8)\n", (TxCc == BIT0) ? 1 : 2));

  // 2. VBUS on: PL8 output high (the port's source switch; Linux drives the same pin for usb0-vbus).
  MmioWrite32 (RPIO_PL_DAT, MmioRead32 (RPIO_PL_DAT) | PL8_BIT);
  MmioWrite32 (RPIO_PL_CFG1, (MmioRead32 (RPIO_PL_CFG1) & ~PL8_CFG_MASK) | 0x1);
  MicroSecondDelay (50000);
  DEBUG ((DEBUG_ERROR, "DpProbe: VBUSOK %u after VBUS on\n", (FusbR (R_STATUS0) >> 7) & 1));

  // 3. PD: source + DFP, rev 2.0, auto GoodCRC, transmit on the sink's CC; flush FIFOs, reset the PD logic.
  FusbW (R_SWITCHES0, Sw0);
  FusbW (R_SWITCHES1, (UINT8)(BIT7 | BIT5 | BIT4 | BIT2 | TxCc));
  FusbW (R_CONTROL3, 0x07);                    // AUTO_RETRY, 3 retries
  FusbW (R_CONTROL0, 0x08 | BIT5 | BIT6);      // + TX_FLUSH
  FusbW (R_CONTROL1, BIT2);                    // RX_FLUSH
  FusbW (R_RESET, 0x02);                       // PD_RESET
  mTxId = 0;
  DEBUG ((DEBUG_ERROR, "DpProbe: SWITCHES0 0x%02x SWITCHES1 0x%02x CONTROL0 0x%02x\n", FusbR (R_SWITCHES0),
          FusbR (R_SWITCHES1), FusbR (R_CONTROL0)));

  // 4. Source_Capabilities until the sink answers with a Request (spec: every 150 ms, up to 50 times).
  Status = EFI_NOT_FOUND;
  for (Try = 0; Try < 8 && EFI_ERROR (Status); Try++) {   // ~1.5 s: a sink that never answers is not PD
    WdtPet ();
    if (!EFI_ERROR (PdSend (PD_SRC_CAP, 2, SrcPdo))) {
      Status = PdRecv (150, &Hdr, Obj, &N);
      if (!EFI_ERROR (Status) && ((Hdr & 0x1F) != PD_REQUEST || N != 1)) {
        Status = EFI_PROTOCOL_ERROR;
      }
    } else {
      MicroSecondDelay (150000);
    }
  }
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "DpProbe: no Request from the sink: stop\n"));
    return FALSE;
  }
  DEBUG ((DEBUG_ERROR, "DpProbe: Request RDO 0x%08x (object position %u)\n", Obj[0], (Obj[0] >> 28) & 7));
  PdSend (PD_ACCEPT, 0, NULL);
  MicroSecondDelay (30000);                    // tSrcTransition (5 V stays 5 V)
  PdSend (PD_PS_RDY, 0, NULL);

  // 5. DisplayPort alt mode: Discover Identity, SVIDs, Modes, Enter Mode, Status Update, Configure.
  Status = PdVdm (0xFF00, 1, 0, 0, 0, Obj, &N);
  DEBUG ((DEBUG_ERROR, "DpProbe: Discover Identity: %r\n", Status));
  Status = PdVdm (0xFF00, 2, 0, 0, 0, Obj, &N);
  DEBUG ((DEBUG_ERROR, "DpProbe: Discover SVIDs: %r (VDO1 0x%08x)\n", Status, (N > 1) ? Obj[1] : 0));
  Status = PdVdm (0xFF01, 3, 0, 0, 0, Obj, &N);
  ModeVdo = (N > 1) ? Obj[1] : 0;
  DEBUG ((DEBUG_ERROR, "DpProbe: Discover Modes (DP): %r, mode VDO 0x%08x\n", Status, ModeVdo));
  if (EFI_ERROR (Status)) {
    return FALSE;
  }
  Status = PdVdm (0xFF01, 4, 1, 0, 0, Obj, &N);
  DEBUG ((DEBUG_ERROR, "DpProbe: Enter Mode: %r\n", Status));
  if (EFI_ERROR (Status)) {
    return FALSE;
  }
  Status = PdVdm (0xFF01, 0x10, 1, 1, 0x00000001, Obj, &N);   // Status Update: DFP_D connected
  DEBUG ((DEBUG_ERROR, "DpProbe: DP Status: %r, sink status 0x%08x\n", Status, (N > 1) ? Obj[1] : 0));
  // Pin assignments the UFP_D side supports: bits 23:16 if the mode VDO says receptacle (bit 6), else 15:8.
  Pins = (ModeVdo & BIT6) ? ((ModeVdo >> 16) & 0xFF) : ((ModeVdo >> 8) & 0xFF);
  Conf = (Pins & BIT2) ? (BIT2 << 8) : (BIT3 << 8);             // pin assignment C (4 lanes DP) if offered, else D
  Conf |= (1 << 2) | 2;                                         // signalling DP 1.3, configure partner as UFP_D
  Status = PdVdm (0xFF01, 0x11, 1, 1, Conf, Obj, &N);
  DEBUG ((DEBUG_ERROR, "DpProbe: DP Configure 0x%08x (pins 0x%02x): %r\n", Conf, Pins, Status));
  // 6. HPD arrives in an Attention (cmd 6) status VDO: bit 7 = HPD state.
  for (Try = 0; Try < 4; Try++) {
    if (EFI_ERROR (PdRecv (1000, &Hdr, Obj, &N))) {
      break;
    }
    if (((Hdr & 0x1F) == PD_VDM) && (N > 1) && ((Obj[0] & 0x1F) == 6)) {
      DEBUG ((DEBUG_ERROR, "DpProbe: Attention: status 0x%08x, HPD %u\n", Obj[1], (Obj[1] >> 7) & 1));
      Hpd = ((Obj[1] >> 7) & 1) != 0;
      break;
    }
  }
  DEBUG ((DEBUG_ERROR, "DpProbe: PD/DP alt-mode sequence finished, HPD %u (VBUS left on; Linux takes the port over)\n", Hpd));
  return Hpd;
}

//
// Stage 3: DisplayPort video. Combo PHY 0 in DP mode (tables in DpPhyTables.h), the DP controller (Xilinx DPTX-style
// register map, A733 "trilinear dp14"), DPCD link training per the DisplayPort 1.2 spec, the 1080p60 stream from
// TCON-TV1, and the Display Engine switched from TV0 (HDMI) to TV1.
// Addresses and live values: research/boards/orangepi-zero3w/dp-live-*.txt (Linux with the glasses in DP mode) and
// the A733 BSP register tables (ccu-sun60iw2.c, tcon_top_type.h, trilinear_dp14.h, sunxi-cadence-combophy.c).
//
#include "DpPhyTables.h"

#define CCU                0x02002000UL
#define CCU_AHB_GATE       (CCU + 0x05C0)      // key 0x010000FF; serdes AHB gate bit 8
#define CCU_MBUS_GATE      (CCU + 0x05E0)      // key 0x41055800; serdes MBUS gate bit 28
#define CCU_PLL_VIDEO1     (CCU + 0x0140)      // live 0xFD726200: 2376 MHz, /8 = 297 MHz ("video1-4x"), lock bit 28
#define CCU_SERDES_CFG     (CCU + 0x13C0)      // live 0x81000005: pll-peri0-600m / 6
#define CCU_SERDES_RST     (CCU + 0x13C4)      // bit 16
#define CCU_TCONTV1        (CCU + 0x160C)      // gate bit 0, reset bit 16
#define CCU_EDP_TV         (CCU + 0x1640)      // live 0x81000001: video1-4x / 2 = 148.5 MHz
#define CCU_EDP            (CCU + 0x164C)      // gate bit 0, reset bit 16
#define CCU_DPSS_TOP1      (CCU + 0x16CC)      // gate bit 0, reset bit 16
#define RTC_CCU_DCXO       0x0709016CUL        // dcxo-serdes0 gate bit 4

#define TCON_TOP1          0x05510000UL        // +0x00 bit 5 tv1 -> eDP; +0x20 bit 21 tv1 clock gate
#define TCON_TV0           0x05730000UL
#define TCON_TV1           0x05731000UL
#define DE_TOP             0x05008000UL        // DP (TV1) live: +0x10 0xfff5, +0x30 0xa810, +0x94 0x01000004

#define COMBO_TOP          0x06C01000UL        // +0x0 reset/link ctl (bit 12 Type-C direction), +0x8 IDDQ, +0xC, +0x900 status
#define SERDES_TOP         0x06C06000UL        // +0x4 lane/clock enables (live 0xff1), +0xc24 lane map (live 0x3210)
#define AUX_PHY            0x06C01E00UL        // live +0 0x03331131, +4 0x00010e0d
#define CPHY               0x06C80000UL        // 16-bit registers at byte offset (index << 1)

#define DPTX               0x05740000UL
#define DPTX_TOP           0x05760000UL
#define TX_LINK_BW         0x000
#define TX_LANE_CNT        0x004
#define TX_ENH_FRAME       0x008
#define TX_TPS             0x00C
#define TX_SCRAMBLE_DIS    0x014
#define TX_CAPS_CFG        0x01C
#define TX_OUTPUT_EN       0x080
#define TX_SOFT_RESET      0x090
#define TX_SRC_EN          0x094
#define TX_AUX_CMD         0x100
#define TX_AUX_WFIFO       0x104
#define TX_AUX_ADDR        0x108
#define TX_AUX_CLKDIV      0x10C
#define TX_AUX_TIMEOUT     0x110
#define TX_HPD_STATE       0x128
#define TX_INT_STATE       0x130
#define TX_AUX_RDATA       0x134
#define TX_AUX_RCODE       0x138
#define TX_INT_MASK        0x144
#define TX_AUX_STATUS      0x14C

STATIC
VOID
PhyW (
  IN UINT16  Index,
  IN UINT16  Value
  )
{
  MmioWrite16 (CPHY + ((UINTN)Index << 1), Value);
}

STATIC
BOOLEAN
WaitBits (
  IN UINTN   Addr,
  IN UINT32  Mask,
  IN UINTN   TimeoutUs
  )
{
  UINTN  Us;

  for (Us = 0; Us < TimeoutUs; Us += 5) {
    if (MmioRead32 (Addr) & Mask) {
      return TRUE;
    }
    MicroSecondDelay (5);
  }
  return FALSE;
}

// combo0_dp_phy_reset(false)
STATIC
VOID
PhyHoldReset (
  VOID
  )
{
  MmioWrite32 (COMBO_TOP + 0x0, 0);
  MmioWrite32 (SERDES_TOP + 0x4, 0);
  MmioWrite32 (COMBO_TOP + 0xC, 0);
  MicroSecondDelay (1000);
}

// combo0_dp_phy_reset(true): release the PHY and the DP link, wait for the PLLs and lanes.
STATIC
VOID
PhyRelease (
  VOID
  )
{
  BOOLEAN  A;
  BOOLEAN  B;
  BOOLEAN  C;

  MmioAnd32 (COMBO_TOP + 0x8, ~(UINT32)(BIT0 | BIT1));
  MmioWrite32 (COMBO_TOP + 0x0, 0x000);
  MmioWrite32 (COMBO_TOP + 0x0, 0x001);
  MicroSecondDelay (1000);
  MmioWrite32 (COMBO_TOP + 0x0, 0x101);
  MicroSecondDelay (1000);
  MmioWrite32 (COMBO_TOP + 0x0, 0x131);
  MicroSecondDelay (1000);
  MmioOr32 (COMBO_TOP + 0x0, BIT12);             // Type-C orientation REVERSE
  MicroSecondDelay (1000);
  A = WaitBits (COMBO_TOP + 0x900, BIT0, 5000);
  MmioAndThenOr32 (SERDES_TOP + 0x4, ~(UINT32)0xFF1, 0xFF1);
  MmioOr32 (COMBO_TOP + 0xC, BIT0);
  B = WaitBits (COMBO_TOP + 0x900, BIT4, 5000);
  MicroSecondDelay (1000);
  MmioAndThenOr32 (COMBO_TOP + 0xC, ~(UINT32)(0x3F << 4), 1 << 4);
  C = WaitBits (COMBO_TOP + 0x900, 0x3F << 8, 500000);
  DEBUG ((DEBUG_ERROR, "DpProbe: PHY release: cmn ready %u, pll %u, lanes %u; top0 %08x top900 %08x serdes4 %08x\n",
          A, B, C, MmioRead32 (COMBO_TOP), MmioRead32 (COMBO_TOP + 0x900), MmioRead32 (SERDES_TOP + 0x4)));
}

STATIC
VOID
PhySetLevel (
  IN UINT8  Sw,
  IN UINT8  Pre
  )
{
  UINTN  Lane;

  Sw  = (Sw > 3) ? 3 : Sw;
  Pre = (Pre > 3) ? 3 : Pre;
  for (Lane = 0; Lane < 4; Lane++) {
    PhyW ((UINT16)(0x41E7 + Lane * 0x200), 0x0001);
  }
  MicroSecondDelay (10);
  for (Lane = 0; Lane < 4; Lane++) {
    PhyW ((UINT16)(0x4040 + Lane * 0x200), 0x08A4);
  }
  for (Lane = 0; Lane < 4; Lane++) {
    MmioWrite16 (CPHY + 0x818C + Lane * 0x400, mDpLevelHbr[Sw][Pre][0][Lane]);
    MmioWrite16 (CPHY + 0x80A0 + Lane * 0x400, mDpLevelHbr[Sw][Pre][1][Lane]);
    MmioWrite16 (CPHY + 0x8098 + Lane * 0x400, mDpLevelHbr[Sw][Pre][2][Lane]);
  }
  MicroSecondDelay (10);
  for (Lane = 0; Lane < 4; Lane++) {
    PhyW ((UINT16)(0x41E7 + Lane * 0x200), 0x0000);
  }
}

STATIC
VOID
PhyBringUp (
  VOID
  )
{
  UINTN  Index;
  UINTN  Lane;

  // set_lanes(4): reset, lane/mux setup for REVERSE, release, all four lanes on
  PhyHoldReset ();
  MmioAnd32 (COMBO_TOP + 0x8, ~(UINT32)(BIT0 | BIT1));
  for (Index = 0; Index < ARRAY_SIZE (mDpPhyMuxReverse); Index++) {
    if (mDpPhyMuxReverse[Index][0] == PHY_MARK_TOP4) {
      MmioWrite32 (COMBO_TOP + 0x4, 0x01100001);
    } else if (mDpPhyMuxReverse[Index][0] == PHY_MARK_DIR) {
      MmioOr32 (COMBO_TOP + 0x0, BIT12);
    } else {
      PhyW (mDpPhyMuxReverse[Index][0], mDpPhyMuxReverse[Index][1]);
    }
  }
  PhyRelease ();
  PhyW (0x4011, 0x0100);
  // set_rate(2700): reset, HBR table, release
  PhyHoldReset ();
  MmioAnd32 (COMBO_TOP + 0x8, ~(UINT32)(BIT0 | BIT1));
  MmioWrite32 (COMBO_TOP + 0x4, 0x01100001);
  for (Index = 0; Index < ARRAY_SIZE (mDpPhyHbr); Index++) {
    PhyW (mDpPhyHbr[Index][0], mDpPhyHbr[Index][1]);
  }
  PhyRelease ();
  // lane map controller -> PHY: identity (DT lane_remap = 0 1 2 3; Linux leaves 0x3210, reset value 0xffff = unmapped)
  MmioWrite32 (SERDES_TOP + 0xC24, 0x3210);
  // lane polarity: all four inverted on this board (DT lane_invert = 1 1 1 1)
  for (Lane = 0; Lane < 4; Lane++) {
    MmioOr16 (CPHY + ((0xF000 + Lane * 0x100) << 1), BIT8);
  }
  PhySetLevel (0, 0);
}

STATIC
VOID
AuxPhyOn (
  VOID
  )
{
  MmioWrite32 (AUX_PHY + 0x4, 0x00010E0D);
  MmioWrite32 (AUX_PHY + 0x8, 0);
  MmioWrite32 (AUX_PHY + 0x0, 0x03331100);
  MicroSecondDelay (100);
  MmioOr32 (AUX_PHY + 0x0, BIT4 | BIT5 | BIT0);
  DEBUG ((DEBUG_ERROR, "DpProbe: AUX PHY +0 %08x +4 %08x\n", MmioRead32 (AUX_PHY), MmioRead32 (AUX_PHY + 4)));
}

// One AUX transaction. Cmd 0x9 native read, 0x8 native write. Returns the reply code (0 = ACK) or -1.
STATIC
INTN
DpAux (
  IN     UINT8   Cmd,
  IN     UINT32  Addr,
  IN OUT UINT8   *Data,
  IN     UINTN   Len
  )
{
  UINTN   Index;
  UINTN   Us;
  UINT32  St;
  UINTN   Try;

  for (Try = 0; Try < 7; Try++) {
    for (Us = 0; (MmioRead32 (DPTX + TX_AUX_STATUS) & BIT2) && Us < 20000; Us += 10) {   // request in progress
      MicroSecondDelay (10);
    }
    MmioRead32 (DPTX + TX_INT_STATE);                                   // clear stale reply/timeout flags
    MmioWrite32 (DPTX + TX_AUX_ADDR, Addr);
    if (Cmd == 0x8) {
      for (Index = 0; Index < Len; Index++) {
        MmioWrite32 (DPTX + TX_AUX_WFIFO, Data[Index]);
      }
    }
    MmioWrite32 (DPTX + TX_AUX_CMD, ((UINT32)Cmd << 8) | (UINT32)(Len - 1));
    for (Us = 0; Us < 20000; Us += 10) {
      MicroSecondDelay (10);
      St = MmioRead32 (DPTX + TX_AUX_STATUS);
      if (St & BIT3) {                                                  // reply error
        break;
      }
      if (St & BIT0) {                                                  // reply received
        St = MmioRead32 (DPTX + TX_AUX_RCODE);
        if (St == 0) {
          if (Cmd == 0x9) {
            for (Index = 0; Index < Len; Index++) {
              Data[Index] = (UINT8)MmioRead32 (DPTX + TX_AUX_RDATA);
            }
          }
          return 0;
        }
        if (St == 2) {                                                  // DEFER: retry
          break;
        }
        return (INTN)St;                                                // NACK
      }
      if (MmioRead32 (DPTX + TX_INT_STATE) & BIT3) {                    // reply timeout
        break;
      }
    }
    MicroSecondDelay (500);
  }
  return -1;
}

STATIC
VOID
DumpRange (
  IN CONST CHAR8  *Name,
  IN UINTN        Base,
  IN UINTN        Size
  )
{
  UINTN   Off;
  UINT32  W[4];

  DEBUG ((DEBUG_ERROR, "### %a %08lx+%lx\n", Name, (UINT64)Base, (UINT64)Size));
  for (Off = 0; Off < Size; Off += 16) {
    W[0] = MmioRead32 (Base + Off);      W[1] = MmioRead32 (Base + Off + 4);
    W[2] = MmioRead32 (Base + Off + 8);  W[3] = MmioRead32 (Base + Off + 12);
    if (W[0] | W[1] | W[2] | W[3]) {
      DEBUG ((DEBUG_ERROR, "%08lx: %08x %08x %08x %08x\n", (UINT64)(Base + Off), W[0], W[1], W[2], W[3]));
    }
    if ((Off & 0x3FFF) == 0) {
      WdtPet ();
    }
  }
}

STATIC
BOOLEAN
CmdDpVideo (
  IN BOOLEAN  Dump
  )
{
  BOOLEAN  Trained = FALSE;
  BOOLEAN  InSync  = FALSE;
  UINT8    Caps[16];
  UINT8    St[8];
  UINT8    B[4];
  UINTN    Try;
  UINTN    Lane;
  UINT8    Sw;
  UINT8    Pre;
  UINT8    ReqSw;
  UINT8    ReqPre;
  BOOLEAN  Done;
  INTN     Rc;
  UINTN    Off;

  // TCON-TV0 must already carry SunxiHdmiDxe's 1080p60 timing: TV1 copies it.
  if (MmioRead32 (TCON_TV0 + 0x09C) != 0x077F0437) {
    DEBUG ((DEBUG_ERROR, "DpProbe: TCON-TV0 not set up by the HDMI driver (+9c %08x): no DP\n", MmioRead32 (TCON_TV0 + 0x09C)));
    return FALSE;
  }
  // 0. USB-C: power contract + DP alt mode (stage 2); the sink must report HPD.
  if (!CmdPdDp ()) {
    return FALSE;
  }
  // An HDMI monitor already showing the firmware keeps it: one Display Engine output, HDMI was there first.
  if (MmioRead8 (0x05520000UL + 0x3004) & BIT1) {
    DEBUG ((DEBUG_ERROR, "DpProbe: HDMI monitor connected (HPD): staying on HDMI, USB-C DP not used\n"));
    return FALSE;
  }

  // 1. Clocks and resets.
  DEBUG ((DEBUG_ERROR, "DpProbe: clocks before: ahb %08x mbus %08x pllv1 %08x serdescfg %08x rst %08x tv1 %08x edptv %08x edp %08x dpss1 %08x dcxo %08x\n",
          MmioRead32 (CCU_AHB_GATE), MmioRead32 (CCU_MBUS_GATE), MmioRead32 (CCU_PLL_VIDEO1), MmioRead32 (CCU_SERDES_CFG),
          MmioRead32 (CCU_SERDES_RST), MmioRead32 (CCU_TCONTV1), MmioRead32 (CCU_EDP_TV), MmioRead32 (CCU_EDP),
          MmioRead32 (CCU_DPSS_TOP1), MmioRead32 (RTC_CCU_DCXO)));
  MmioOr32 (RTC_CCU_DCXO, BIT4);
  MmioWrite32 (CCU_AHB_GATE, MmioRead32 (CCU_AHB_GATE) | 0x010000FF | BIT8);
  MmioWrite32 (CCU_MBUS_GATE, MmioRead32 (CCU_MBUS_GATE) | 0x41055800 | BIT28);
  MmioWrite32 (CCU_SERDES_CFG, 0x81000005);
  MmioOr32 (CCU_SERDES_RST, BIT16);
  if (!(MmioRead32 (CCU_PLL_VIDEO1) & BIT28)) {
    MmioWrite32 (CCU_PLL_VIDEO1, 0xED726200);              // Linux live value 0xFD726200 without the read-only lock bit
    WaitBits (CCU_PLL_VIDEO1, BIT28, 20000);
  }
  MmioWrite32 (CCU_EDP_TV, 0x81000001);
  MmioWrite32 (CCU_EDP, 0x00010001);
  MmioWrite32 (CCU_TCONTV1, 0x00010001);
  MmioWrite32 (CCU_DPSS_TOP1, 0x00010001);
  MicroSecondDelay (100);
  DEBUG ((DEBUG_ERROR, "DpProbe: clocks after: ahb %08x mbus %08x pllv1 %08x serdescfg %08x rst %08x edp %08x\n",
          MmioRead32 (CCU_AHB_GATE), MmioRead32 (CCU_MBUS_GATE), MmioRead32 (CCU_PLL_VIDEO1), MmioRead32 (CCU_SERDES_CFG),
          MmioRead32 (CCU_SERDES_RST), MmioRead32 (CCU_EDP)));
  WdtPet ();

  // 2. PHY + AUX PHY.
  PhyBringUp ();
  AuxPhyOn ();
  WdtPet ();

  // 3. DP controller: top, AUX (DP mode, divider 200, timeout 440), interrupts unmasked (polled), SST channel 0.
  MmioWrite32 (DPTX_TOP + 0x0, 1);
  MmioWrite32 (DPTX_TOP + 0x4, 1);
  MmioAnd32 (DPTX + TX_CAPS_CFG, ~(UINT32)BIT1);
  MmioWrite32 (DPTX + TX_AUX_CLKDIV, 200);
  MmioWrite32 (DPTX + TX_AUX_TIMEOUT, 440);
  MmioAnd32 (DPTX + TX_INT_MASK, ~(UINT32)0x7F);
  MmioAndThenOr32 (DPTX + TX_SRC_EN, ~(UINT32)0x7, 0x1);
  MmioOr32 (DPTX + TX_OUTPUT_EN, BIT0);
  MicroSecondDelay (1000);
  DEBUG ((DEBUG_ERROR, "DpProbe: DPTX core id %08x caps %08x hpd %08x\n", MmioRead32 (DPTX + 0xFC),
          MmioRead32 (DPTX + 0xF8), MmioRead32 (DPTX + TX_HPD_STATE)));

  // 4. DPCD capabilities.
  ZeroMem (Caps, sizeof (Caps));
  Rc = DpAux (0x9, 0x000, Caps, 16);
  DEBUG ((DEBUG_ERROR, "DpProbe: DPCD 000-00f (%d): %02x %02x %02x %02x %02x %02x %02x %02x ...\n", Rc, Caps[0], Caps[1],
          Caps[2], Caps[3], Caps[4], Caps[5], Caps[6], Caps[7]));
  if (Rc != 0) {
    return FALSE;
  }
  B[0] = 1;
  DpAux (0x8, 0x600, B, 1);                                  // sink power D0

  // 5. Link training at 2.7 Gbps x 4 (DP 1.2 spec 3.5.1).
  MmioWrite32 (DPTX + TX_SCRAMBLE_DIS, 1);
  MmioWrite32 (DPTX + TX_LINK_BW, 0x0A);
  MmioWrite32 (DPTX + TX_LANE_CNT, 4);
  MmioWrite32 (DPTX + TX_ENH_FRAME, (Caps[2] & BIT7) ? 1 : 0);
  B[0] = 0x0A; B[1] = (UINT8)(4 | (Caps[2] & BIT7));
  DpAux (0x8, 0x100, B, 2);
  B[0] = 0x00; B[1] = 0x01;
  DpAux (0x8, 0x107, B, 2);                                  // no SSC, 8b/10b
  MmioOr32 (DPTX + TX_SOFT_RESET, BIT4);                     // link soft reset
  MicroSecondDelay (5000);
  Sw = 0; Pre = 0;
  PhySetLevel (Sw, Pre);

  MmioWrite32 (DPTX + TX_TPS, 1);
  MicroSecondDelay (2000);
  B[0] = 0x21;
  DpAux (0x8, 0x102, B, 1);                                  // TPS1, scrambling disabled
  Done = FALSE;
  for (Try = 0; Try < 10 && !Done; Try++) {
    B[0] = B[1] = B[2] = B[3] = (UINT8)(Sw | (Pre << 3) | ((Sw == 3) ? BIT2 : 0) | ((Pre == 3) ? BIT5 : 0));
    DpAux (0x8, 0x103, B, 4);
    MicroSecondDelay (500);
    DpAux (0x9, 0x202, St, 6);
    Done = ((St[0] & 0x11) == 0x11) && ((St[1] & 0x11) == 0x11);
    DEBUG ((DEBUG_ERROR, "DpProbe: CR try %u sw %u pre %u: 202..207 %02x %02x %02x %02x %02x %02x\n", Try, Sw, Pre,
            St[0], St[1], St[2], St[3], St[4], St[5]));
    ReqSw  = St[4] & 3;                                      // lane 0 adjust request (all lanes driven alike)
    ReqPre = (St[4] >> 2) & 3;
    if (!Done && (ReqSw != Sw || ReqPre != Pre)) {
      Sw = ReqSw; Pre = ReqPre;
      PhySetLevel (Sw, Pre);
    }
    WdtPet ();
  }
  DEBUG ((DEBUG_ERROR, "DpProbe: clock recovery %a\n", Done ? "DONE" : "FAILED"));

  if (Done) {
    MmioWrite32 (DPTX + TX_TPS, 2);
    B[0] = 0x22;
    DpAux (0x8, 0x102, B, 1);                                // TPS2
    Done = FALSE;
    for (Try = 0; Try < 10 && !Done; Try++) {
      MicroSecondDelay (500);
      DpAux (0x9, 0x202, St, 6);
      Done = ((St[0] & 0x77) == 0x77) && ((St[1] & 0x77) == 0x77) && (St[2] & BIT0);
      DEBUG ((DEBUG_ERROR, "DpProbe: EQ try %u sw %u pre %u: 202..207 %02x %02x %02x %02x %02x %02x\n", Try, Sw, Pre,
              St[0], St[1], St[2], St[3], St[4], St[5]));
      ReqSw  = St[4] & 3;
      ReqPre = (St[4] >> 2) & 3;
      if (!Done && (ReqSw != Sw || ReqPre != Pre)) {
        Sw = ReqSw; Pre = ReqPre;
        PhySetLevel (Sw, Pre);
        B[0] = B[1] = B[2] = B[3] = (UINT8)(Sw | (Pre << 3));
        DpAux (0x8, 0x103, B, 4);
      }
    }
    DEBUG ((DEBUG_ERROR, "DpProbe: channel equalisation %a\n", Done ? "DONE" : "FAILED"));
    Trained = Done;
  }
  if (!Trained) {
    MmioWrite32 (DPTX + TX_TPS, 0);
    B[0] = 0x00;
    DpAux (0x8, 0x102, B, 1);
    return FALSE;                                            // keep HDMI: the DE is not switched
  }
  MmioWrite32 (DPTX + TX_TPS, 0);
  B[0] = 0x00;
  DpAux (0x8, 0x102, B, 1);
  MmioWrite32 (DPTX + TX_SCRAMBLE_DIS, 0);
  WdtPet ();

  // 6. Video: CEA 1920x1080p60 (148.5 MHz), RGB 8 bpc; Linux's live values for this mode.
  MmioWrite32 (DPTX + 0x820, 2200);  MmioWrite32 (DPTX + 0x824, 1125);  MmioWrite32 (DPTX + 0x828, 3);
  MmioWrite32 (DPTX + 0x82C, 44);    MmioWrite32 (DPTX + 0x830, 5);     MmioWrite32 (DPTX + 0x834, 1920);
  MmioWrite32 (DPTX + 0x838, 1080);  MmioWrite32 (DPTX + 0x83C, 192);   MmioWrite32 (DPTX + 0x840, 41);
  MmioWrite32 (DPTX + 0x844, 0x20);  MmioWrite32 (DPTX + 0x848, 0);     MmioWrite32 (DPTX + 0x84C, 0x4666);
  MmioWrite32 (DPTX + 0x850, 0x061A0040); MmioWrite32 (DPTX + 0x854, 0x8000);
  MmioWrite32 (DPTX + 0x858, 1);     MmioWrite32 (DPTX + 0x85C, 0x5A0); MmioWrite32 (DPTX + 0x860, 0);
  MmioWrite32 (DPTX + 0x864, 0xF);   MmioWrite32 (DPTX + 0x810, 0x2004); MmioWrite32 (DPTX + 0x808, 0xAE);

  // 7. TCON-TV1 = TCON-TV0's 1080p60 timing; TV1 -> eDP, TV1 clock gate; DE output from TV0 to TV1.
  MmioOr32 (TCON_TOP1 + 0x00, BIT5);
  MmioOr32 (TCON_TOP1 + 0x20, BIT21);
  for (Off = 0x004; Off < 0x100; Off += 4) {
    if (Off != 0x090) {
      MmioWrite32 (TCON_TV1 + Off, MmioRead32 (TCON_TV0 + Off));
    }
  }
  MmioWrite32 (TCON_TV1 + 0x304, MmioRead32 (TCON_TV0 + 0x304));
  MmioWrite32 (TCON_TV1 + 0x308, MmioRead32 (TCON_TV0 + 0x308));
  MmioWrite32 (TCON_TV1 + 0x338, 0);
  MmioWrite32 (TCON_TV1 + 0x33C, 0);
  MmioWrite32 (TCON_TV1 + 0x000, 0x80000000);
  MmioWrite32 (TCON_TV1 + 0x090, MmioRead32 (TCON_TV0 + 0x090));
  MmioWrite32 (DE_TOP + 0x010, 0x0000FFF5);
  MmioWrite32 (DE_TOP + 0x030, 0x0000A810);
  MmioWrite32 (DE_TOP + 0x094, 0x01000004);
  DEBUG ((DEBUG_ERROR, "DpProbe: TCON-TV1 +90 %08x +9c %08x, top1 +0 %08x +20 %08x\n", MmioRead32 (TCON_TV1 + 0x90),
          MmioRead32 (TCON_TV1 + 0x9C), MmioRead32 (TCON_TOP1), MmioRead32 (TCON_TOP1 + 0x20)));

  // 8. Stream on, then read what the sink says.
  MmioWrite32 (DPTX + 0x800, 1);
  MmioWrite32 (DPTX + 0x804, 1);
  // The sink needs about a second after the stream starts to lock (DPCD 0x205 bit 0); poll up to 3 s.
  for (Try = 0; Try < 15; Try++) {
    MicroSecondDelay (200000);
    WdtPet ();
    DpAux (0x9, 0x200, St, 8);
    InSync = InSync || ((St[5] & BIT0) != 0);
    if (Dump || InSync || (Try % 5) == 4) {
      DEBUG ((DEBUG_ERROR, "DpProbe: %u ms: sink 200..207 %02x %02x %02x %02x %02x %02x %02x %02x (205 bit0 = in sync)\n",
              (UINT32)((Try + 1) * 200), St[0], St[1], St[2], St[3], St[4], St[5], St[6], St[7]));
    }
    if (InSync && !Dump) {
      break;
    }
  }
  if (Dump) {
    DumpRange ("cdns_phy", CPHY, 0x20000);
    DumpRange ("edp", DPTX, 0x1000);
    DumpRange ("combo0_page", COMBO_TOP, 0x1000);
    DumpRange ("serdes_top", SERDES_TOP, 0x1000);
  }
  (VOID)Lane;
  DEBUG ((DEBUG_ERROR, "DpProbe: USB-C DisplayPort %a\n", InSync ? "UP: sink in sync, firmware display on DP" :
          "trained, display moved to DP, but the sink did not report sync within 3 s"));
  return TRUE;                                               // the Display Engine is on DP from here on
}

STATIC
VOID
CmdFusbId (
  VOID
  )
{
  STATIC CONST UINT8  Regs[] = { 0x01, 0x02, 0x03, 0x06, 0x07, 0x0B, 0x3C, 0x3D, 0x40, 0x41 };
  UINTN               Index;
  UINT8               Value;
  EFI_STATUS          Status;

  if (EFI_ERROR (TwiInit ())) {
    DEBUG ((DEBUG_ERROR, "DpProbe: R_TWI1 not idle after init, not reading\n"));
    return;
  }
  for (Index = 0; Index < ARRAY_SIZE (Regs); Index++) {
    Value  = 0;
    Status = FusbRead (Regs[Index], &Value);
    DEBUG ((DEBUG_ERROR, "DpProbe: fusb reg 0x%02x = 0x%02x (%r)\n", Regs[Index], Value, Status));
  }
}

