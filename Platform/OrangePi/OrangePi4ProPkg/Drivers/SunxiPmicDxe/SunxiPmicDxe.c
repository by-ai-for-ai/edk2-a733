/** @file
  SunxiPmicDxe - switch on the Ethernet PHY's 3.3 V rail (AXP8191 DC1SW1) before the OS starts.

  The Orange Pi 4 Pro's Motorcomm YT8531 PHY is powered by the AXP8191 load switch DC1SW1 (fed from DCDC1, 3.3 V).
  It is OFF when the firmware gets control, also after a warm reset (AXP8191 reg 0x11 = 0x17 measured at hand-off).
  The vendor 5.15 kernel switches it on from its PMIC driver; any other OS (Linux 6.18+, Windows) cannot, so the
  firmware does it, like the rest of the board power-up a PC firmware performs.

  This driver does exactly ONE thing, and refuses to do it unless everything checks out:
    - one PMIC (I2C address 0x36), one register (0x11), one bit (3, DC1SW1); no generic register-write function;
    - the PMIC must identify as AXP8191 (reg 0x0E = 0x03, read twice) and reg 0x11 must look sane
      (not 0x00/0xFF, DC1SW2 = bit 4 already on: the SD card's rail, which proves we read the right register);
    - the write is a read-modify-write that sets ONLY bit 3 (new ^ old == 0x08), skipped if the bit is already set,
      then read back and compared;
    - no voltage register is touched: DC1SW1 is a plain switch on the already-running 3.3 V DCDC1.
  The R_TWI0 controller is shared with the SCP firmware, so it behaves as a guest: the controller must be idle before
  a transfer starts, every bus state is checked, any surprise sends STOP and gives up without writing, every wait is
  bounded, and the clock gate / reset / divider are restored if this driver had to change them.

  Facts (verified, not assumed): R_TWI0 @ 0x07083000 (Allwinner "sun6i-a31" mv64xxx TWI: IFLG is cleared by writing
  1; offsets addr 0x00, data 0x08, control 0x0C, status 0x10, clock 0x14); R-CCU 0x0701019C bit 0 gate, bit 16 reset;
  PL0/PL1 function 2 (s_twi0); TWI clock 24 MHz, divider 0x59 = 100 kHz
  (24 MHz / (10 * (11 + 1) * 2^1)). Sources: Linux 6.18 i2c-mv64xxx.c, the A733 BSP R-CCU/pinctrl tables, and
  reads on the board under Linux. The state at firmware time is logged ("found ..."), not assumed: the gate, pin mux,
  divider and controller enable are set only if needed and restored afterwards.

  Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/A733BoardLib.h>

#define RCCU_TWI0         0x0701019CUL     // R_TWI0 bus gate (bit 0) and reset (bit 16)
#define RCCU_TWI0_GATE    BIT0
#define RCCU_TWI0_RST     BIT16
#define RPIO_PL_CFG0      0x07025000UL     // PL0/PL1 nibbles = 2 (s_twi0)

#define TWI_BASE          0x07083000UL
#define TWI_DATA          (TWI_BASE + 0x08)
#define TWI_CNTR          (TWI_BASE + 0x0C)
#define TWI_STAT          (TWI_BASE + 0x10)
#define TWI_CCR           (TWI_BASE + 0x14)
#define TWI_LCR           (TWI_BASE + 0x20)
#define TWI_DRV_CTRL      (TWI_BASE + 0x200)

#define CNTR_ACK          BIT2
#define CNTR_IFLG         BIT3             // sun6i: write 1 to clear
#define CNTR_STOP         BIT4
#define CNTR_START        BIT5
#define CNTR_TWSIEN       BIT6

#define ST_START          0x08
#define ST_RESTART        0x10
#define ST_ADDR_W_ACK     0x18
#define ST_DATA_W_ACK     0x28
#define ST_ADDR_R_ACK     0x40
#define ST_DATA_R_NACK    0x58
#define ST_IDLE           0xF8

#define TWI_CCR_100KHZ    0x59             // M = 11, N = 1 at 24 MHz

#define AXP_ADDR          0x36
#define AXP_REG_CHIP_ID   0x0E
#define AXP8191_CHIP_ID   0x03
#define AXP_REG_DCDC_CTL2 0x11
#define AXP_DUMP_FIRST    0x10   // rail enable + voltage registers (same window as opi4pro-ref/axp8191-handoff)
#define AXP_DUMP_LAST     0x3F
#define DC1SW1            BIT3             // Ethernet PHY 3.3 V
#define DC1SW2            BIT4             // SD card 3.3 V (must already be on)

STATIC
EFI_STATUS
TwiWaitFlag (
  IN UINT8  Expect
  )
{
  UINTN   Us;
  UINT32  Status;

  MicroSecondDelay (10);                     // one bit time at 100 kHz: no stale flag/status
  for (Us = 0; Us < 20000; Us += 10) {       // 20 ms; one byte at 100 kHz is ~90 us
    if (MmioRead32 (TWI_CNTR) & CNTR_IFLG) {
      MicroSecondDelay (10);
      Status = MmioRead32 (TWI_STAT) & 0xFF;
      if (Status == Expect) {
        return EFI_SUCCESS;
      }
      DEBUG ((DEBUG_ERROR, "SunxiPmic: TWI status 0x%02x, expected 0x%02x\n", Status, Expect));
      return EFI_DEVICE_ERROR;
    }
    MicroSecondDelay (10);
  }
  DEBUG ((DEBUG_ERROR, "SunxiPmic: TWI timeout waiting for 0x%02x (status 0x%02x)\n", Expect,
          MmioRead32 (TWI_STAT) & 0xFF));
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
  DEBUG ((DEBUG_ERROR, "SunxiPmic: bus not idle after STOP (status 0x%02x)\n", MmioRead32 (TWI_STAT) & 0xFF));
}

// Clock one step of the state machine: write DATA (if any), clear IFLG, wait for the expected status.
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
AxpRead (
  IN  UINT8  Reg,
  OUT UINT8  *Value
  )
{
  EFI_STATUS  Status;

  if ((MmioRead32 (TWI_STAT) & 0xFF) != ST_IDLE) {
    DEBUG ((DEBUG_ERROR, "SunxiPmic: TWI busy (status 0x%02x), not starting\n", MmioRead32 (TWI_STAT) & 0xFF));
    return EFI_NOT_READY;
  }
  Status = TwiStep (CNTR_START | CNTR_ACK, -1, ST_START);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, AXP_ADDR << 1, ST_ADDR_W_ACK);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, Reg, ST_DATA_W_ACK);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_START | CNTR_ACK, -1, ST_RESTART);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, (AXP_ADDR << 1) | 1, ST_ADDR_R_ACK);
  if (!EFI_ERROR (Status)) Status = TwiStep (0, -1, ST_DATA_R_NACK);   // no ACK: last byte
  if (!EFI_ERROR (Status)) {
    *Value = (UINT8)(MmioRead32 (TWI_DATA) & 0xFF);
  }
  TwiStop ();
  return Status;
}

// The only write this driver can do: AXP8191 reg 0x11 |= DC1SW1, given the value just read.
STATIC
EFI_STATUS
AxpSetDc1sw1 (
  IN UINT8  Old
  )
{
  EFI_STATUS  Status;
  UINT8       New;

  New = Old | DC1SW1;
  if ((UINT8)(New ^ Old) != DC1SW1) {
    return EFI_INVALID_PARAMETER;
  }
  if ((MmioRead32 (TWI_STAT) & 0xFF) != ST_IDLE) {
    return EFI_NOT_READY;
  }
  Status = TwiStep (CNTR_START | CNTR_ACK, -1, ST_START);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, AXP_ADDR << 1, ST_ADDR_W_ACK);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, AXP_REG_DCDC_CTL2, ST_DATA_W_ACK);
  if (!EFI_ERROR (Status)) Status = TwiStep (CNTR_ACK, New, ST_DATA_W_ACK);
  TwiStop ();
  return Status;
}

EFI_STATUS
EFIAPI
SunxiPmicEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  UINT32      Gate;
  UINT32      Ccr;
  UINT32      PlCfg;
  BOOLEAN     GateChanged;
  BOOLEAN     CcrChanged;
  BOOLEAN     MuxChanged;
  UINT32      OrigCntr;
  UINT8       Id1;
  UINT8       Id2;
  UINT8       Ctl;
  UINT8       Back;
  UINT8       Dump[AXP_DUMP_LAST - AXP_DUMP_FIRST + 1];
  UINTN       Index;
  BOOLEAN     WriteAllowed;
  EFI_STATUS  Status;

  // Every board: identify the PMIC and log the rail registers exactly as the kernel will inherit them (read-only).
  // Only boards whose table asks for DC1SW1 get the one write below.
  WriteAllowed = A733GetBoardDesc ()->EnableDc1Sw1;

  Id1 = Id2 = Ctl = Back = 0;
  CcrChanged = FALSE;
  MuxChanged = FALSE;
  Gate  = MmioRead32 (RCCU_TWI0);
  PlCfg = MmioRead32 (RPIO_PL_CFG0);
  DEBUG ((DEBUG_ERROR, "SunxiPmic: found RCCU_TWI0=0x%08x PL_CFG0=0x%08x\n", Gate, PlCfg));

  if ((PlCfg & 0xFF) != 0x22) {
    MmioWrite32 (RPIO_PL_CFG0, (PlCfg & ~0xFFU) | 0x22);   // PL0/PL1 -> s_twi0 for the transfer
    MuxChanged = TRUE;
  }

  GateChanged = FALSE;
  if ((Gate & (RCCU_TWI0_GATE | RCCU_TWI0_RST)) != (RCCU_TWI0_GATE | RCCU_TWI0_RST)) {
    MmioWrite32 (RCCU_TWI0, Gate | RCCU_TWI0_GATE | RCCU_TWI0_RST);
    GateChanged = TRUE;
    MicroSecondDelay (10);
  }

  Ccr      = MmioRead32 (TWI_CCR);
  OrigCntr = MmioRead32 (TWI_CNTR);
  DEBUG ((DEBUG_ERROR, "SunxiPmic: TWI CCR=0x%08x CNTR=0x%08x STAT=0x%08x LCR=0x%08x DRV_CTRL=0x%08x\n",
          Ccr, MmioRead32 (TWI_CNTR), MmioRead32 (TWI_STAT), MmioRead32 (TWI_LCR), MmioRead32 (TWI_DRV_CTRL)));

  if (MmioRead32 (TWI_DRV_CTRL) & BIT0) {
    DEBUG ((DEBUG_ERROR, "SunxiPmic: TWI is in driver (engine) mode, leaving it alone\n"));
    Status = EFI_ACCESS_DENIED;
    goto Restore;
  }

  if ((Ccr & 0x7F) == 0) {
    MmioWrite32 (TWI_CCR, TWI_CCR_100KHZ);
    CcrChanged = TRUE;
  }
  MmioWrite32 (TWI_CNTR, CNTR_TWSIEN);

  // Identify the PMIC twice; anything else and nothing is written.
  Status = AxpRead (AXP_REG_CHIP_ID, &Id1);
  if (!EFI_ERROR (Status)) Status = AxpRead (AXP_REG_CHIP_ID, &Id2);
  if (EFI_ERROR (Status) || Id1 != AXP8191_CHIP_ID || Id2 != AXP8191_CHIP_ID) {
    DEBUG ((DEBUG_ERROR, "SunxiPmic: no AXP8191 at 0x36 (%r, id 0x%02x/0x%02x), nothing written\n",
            Status, Id1, Id2));
    goto RestoreCcr;
  }

  // Hand-off dump of the rail enable/voltage registers, one line, for comparing against the OS device tree.
  for (Index = 0; Index < sizeof (Dump); Index++) {
    Dump[Index] = 0;
    if (EFI_ERROR (AxpRead ((UINT8)(AXP_DUMP_FIRST + Index), &Dump[Index]))) {
      DEBUG ((DEBUG_ERROR, "SunxiPmic: dump stopped at reg 0x%02x\n", (UINT32)(AXP_DUMP_FIRST + Index)));
      break;
    }
  }
  DEBUG ((DEBUG_ERROR, "SunxiPmic: AXP8191 hand-off 0x%02x-0x%02x:", AXP_DUMP_FIRST, AXP_DUMP_LAST));
  for (Index = 0; Index < sizeof (Dump); Index++) {
    DEBUG ((DEBUG_ERROR, " %02x", Dump[Index]));
  }
  DEBUG ((DEBUG_ERROR, "\n"));

  if (!WriteAllowed) {
    DEBUG ((DEBUG_ERROR, "SunxiPmic: %a does not use DC1SW1, nothing written\n", A733GetBoardDesc ()->Name));
    goto RestoreCcr;
  }

  Status = AxpRead (AXP_REG_DCDC_CTL2, &Ctl);
  if (EFI_ERROR (Status) || Ctl == 0x00 || Ctl == 0xFF || !(Ctl & DC1SW2)) {
    DEBUG ((DEBUG_ERROR, "SunxiPmic: reg 0x11 = 0x%02x looks wrong (%r), nothing written\n", Ctl, Status));
    goto RestoreCcr;
  }

  if (Ctl & DC1SW1) {
    DEBUG ((DEBUG_ERROR, "SunxiPmic: AXP8191 0x11 = 0x%02x, Ethernet PHY rail (DC1SW1) already on\n", Ctl));
    goto RestoreCcr;
  }

  Status = AxpSetDc1sw1 (Ctl);
  {
    EFI_STATUS  ReadStatus;
    ReadStatus = AxpRead (AXP_REG_DCDC_CTL2, &Back);    // always read back, also after a failed write
    if (!EFI_ERROR (Status)) {
      Status = ReadStatus;
    }
  }
  if (EFI_ERROR (Status) || Back != (UINT8)(Ctl | DC1SW1)) {
    DEBUG ((DEBUG_ERROR, "SunxiPmic: DC1SW1 write failed (%r), 0x11 was 0x%02x, now 0x%02x\n", Status, Ctl, Back));
  } else {
    DEBUG ((DEBUG_ERROR, "SunxiPmic: Ethernet PHY rail on: AXP8191 0x11 0x%02x -> 0x%02x (DC1SW1)\n", Ctl, Back));
  }

RestoreCcr:
  // Give the controller back as found: only the persistent bits (interrupt enable, bus enable, ACK).
  MmioWrite32 (TWI_CNTR, OrigCntr & (BIT7 | CNTR_TWSIEN | CNTR_ACK));
  if (CcrChanged) {
    MmioWrite32 (TWI_CCR, Ccr);
  }
Restore:
  if (MuxChanged) {
    MmioWrite32 (RPIO_PL_CFG0, PlCfg);
  }
  if (GateChanged) {
    MmioWrite32 (RCCU_TWI0, Gate);
  }
  return EFI_SUCCESS;                          // never fail the boot over this
}
