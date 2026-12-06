// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  DpProbe - development harness for USB-C DisplayPort in the firmware (Orange Pi Zero 3W).

  Started from GRUB over the serial console ("chainloader /dpprobe.efi <command>"), never from the boot path. Every
  command first arms the SoC watchdog, so a hang or an exception in the code under test resets the board into its
  normal boot (GRUB -> Linux) instead of leaving it stuck; the watchdog is stopped again before returning.

  Commands (the first word of the load options):
    wdt-check   arm the watchdog for 16 s, read it back, stop it
    wdt-hang    arm the watchdog for 8 s and spin forever (the board must reset by itself)
    fusb-id     read the FUSB302-compatible USB-C controller (R_TWI1, 0x22): device ID and status (read-only)
    pd-dp       USB-C source: detect a sink, VBUS on, USB PD contract, enter DisplayPort alt mode (logs every message)

  Facts (verified, not assumed):
  - Watchdog 0x02050000, A523 layout (Linux sunxi_wdt.c "allwinner,sun55i-a523-wdt"): CTRL 0x0c, CFG 0x10, MODE 0x14,
    key 0x16aa0000 in CFG/MODE writes; MODE bits 7:4 = interval (0xB = 16 s, 0x7 = 8 s), bit 0 = enable;
    CFG bits 1:0 = 1 -> system reset. Linux on this board leaves CFG=0x00000001 MODE=0x000000b1 (read live).
  - R_TWI1 0x07084000 (same mv64xxx/sun6i TWI as R_TWI0, see SunxiPmicDxe): R-CCU 0x0701019C gate bit 1, reset
    bit 17 (A733 BSP ccu-sun60iw2-r.c); pins PL12/PL13 function 3 (read live: PL_CFG1 0x07025004 = 0x0033ffe1);
    USB-C controller at 0x22 (DT r_i2c1/typec@22, "fcs,fusb302").
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/LoadedImage.h>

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
#define PD_VDM        15
#define PD_GOODCRC    1      // control message

#define RPIO_PL_DAT   0x07025010UL           // PL data register (bit n = PLn)
#define PL8_CFG_MASK  0x0000000FU            // PL_CFG1 nibble 0 = PL8
#define PL8_BIT       BIT8

STATIC UINT8  mTxId;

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

  Hdr = (UINT16)(Type | (1 << 5) | (1 << 6) | (1 << 8) | ((mTxId & 7) << 9) | ((NumObj & 7) << 12));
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

STATIC
VOID
CmdPdDp (
  VOID
  )
{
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
    return;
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
    DEBUG ((DEBUG_ERROR, "DpProbe: VBUS already present (a source is attached): not driving VBUS, stop\n"));
    return;
  }
  if (!(Cc1 & BIT5) && (Cc2 & BIT5)) {
    Sw0 = BIT6 | BIT2; TxCc = BIT0;            // sink on CC1
  } else if ((Cc1 & BIT5) && !(Cc2 & BIT5)) {
    Sw0 = BIT7 | BIT3; TxCc = BIT1;            // sink on CC2
  } else {
    DEBUG ((DEBUG_ERROR, "DpProbe: no single Rd seen (nothing attached, or Ra/audio): stop\n"));
    return;
  }
  // Rd (not Ra): at ~0.2 V threshold the CC must read ABOVE (Ra pulls it below).
  FusbW (R_SWITCHES0, Sw0);
  FusbW (R_MEASURE, 0x05);
  MicroSecondDelay (5000);
  if (!(FusbR (R_STATUS0) & BIT5)) {
    DEBUG ((DEBUG_ERROR, "DpProbe: CC below 0.2 V: Ra (cable/accessory), not a sink: stop\n"));
    return;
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
  for (Try = 0; Try < 20 && EFI_ERROR (Status); Try++) {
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
    return;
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
    return;
  }
  Status = PdVdm (0xFF01, 4, 1, 0, 0, Obj, &N);
  DEBUG ((DEBUG_ERROR, "DpProbe: Enter Mode: %r\n", Status));
  if (EFI_ERROR (Status)) {
    return;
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
      break;
    }
  }
  DEBUG ((DEBUG_ERROR, "DpProbe: PD/DP alt-mode sequence finished (VBUS left on; Linux takes the port over)\n"));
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

EFI_STATUS
EFIAPI
DpProbeMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_LOADED_IMAGE_PROTOCOL  *Loaded;
  CHAR16                     *Cmd;
  UINTN                      Index;
  UINT32                     Mode;

  Cmd = L"";
  if (!EFI_ERROR (gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Loaded)) &&
      (Loaded->LoadOptions != NULL) && (Loaded->LoadOptionsSize >= sizeof (CHAR16)))
  {
    Cmd = (CHAR16 *)Loaded->LoadOptions;
    for (Index = 0; Index < Loaded->LoadOptionsSize / sizeof (CHAR16) && Cmd[Index] != L'\0'; Index++) {
      if (Cmd[Index] == L' ') {
        Cmd = &Cmd[Index + 1];               // GRUB passes "<path> <args>": skip the path
        break;
      }
    }
  }
  DEBUG ((DEBUG_ERROR, "DpProbe: command '%s'; watchdog before: CFG 0x%08x MODE 0x%08x\n", Cmd,
          MmioRead32 (WDT_CFG), MmioRead32 (WDT_MODE)));

  if (StrnCmp (Cmd, L"wdt-hang", 8) == 0) {
    WdtArm (0x7);                            // 8 s
    DEBUG ((DEBUG_ERROR, "DpProbe: watchdog armed 8 s (MODE 0x%08x); spinning - the board must reset itself\n",
            MmioRead32 (WDT_MODE)));
    for ( ; ; ) {
      CpuPause ();
    }
  }

  WdtArm (0xB);                              // 16 s for everything else
  Mode = MmioRead32 (WDT_MODE);
  DEBUG ((DEBUG_ERROR, "DpProbe: watchdog armed: CFG 0x%08x MODE 0x%08x\n", MmioRead32 (WDT_CFG), Mode));

  if (StrnCmp (Cmd, L"fusb-id", 7) == 0) {
    CmdFusbId ();
  } else if (StrnCmp (Cmd, L"pd-dp", 5) == 0) {
    CmdPdDp ();
  } else if (StrnCmp (Cmd, L"wdt-check", 9) != 0) {
    DEBUG ((DEBUG_ERROR, "DpProbe: unknown command\n"));
  }

  WdtStop ();
  DEBUG ((DEBUG_ERROR, "DpProbe: watchdog stopped: MODE 0x%08x. Done.\n", MmioRead32 (WDT_MODE)));
  return EFI_SUCCESS;
}
