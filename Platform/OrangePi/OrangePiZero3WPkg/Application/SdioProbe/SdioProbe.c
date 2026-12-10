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
  Print (L"SdioProbe: done\n");
  return EFI_SUCCESS;
}
