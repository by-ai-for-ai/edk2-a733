/** @file
  SunxiSpiDxe — native SPI master + SPI-NOR probe for the Allwinner A733.

  This is the first step toward a *true* EDK2 platform on the A733: EDK2
  driving its own SPI-NOR (16 MB, mtd0) instead of relying on U-Boot. Once
  EDK2 owns the SPI-NOR it can host a real UEFI variable store (and,
  eventually, the firmware image itself) in flash.

  Controller: SPI0 @ 0x02540000, "allwinner,sunxi-spi-v1.3" — the standard
  sunxi SPI master (same register layout as A64/H6/D1). Register offsets +
  the transfer sequence (MBC/MTC/BCC burst counts, TC.XCH exchange, FIFO_STA
  polling, PIO via TXDATA/RXDATA) are ported from the BSP spi-ng driver
  (bsp/drivers/spi-ng/spi-sunxi.{c,h}).

  STATE-REPLAY: U-Boot already initialised SPI0 (the board boots from this
  SPI-NOR via the BROM eGON chain), so we reuse the controller's clocks/pin
  state and only drive transfers. Same approach that worked for SunxiMmcDxe.

  This first revision is READ-ONLY: it issues SPI-NOR READ_ID (0x9F) and
  reads SFDP, proving the controller talks to the flash, with zero risk of
  touching the live boot chain. Erase/write + an EFI_SPI_HC_PROTOCOL that
  the generic MdeModulePkg SpiNorFlashJedecSfdp driver can bind come next.

  Copyright (c) 2026, carpi-os contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiRuntimeLib.h>
#include <Protocol/FirmwareVolumeBlock.h>
#include <Protocol/DevicePath.h>
#include <Guid/SystemNvDataGuid.h>
#include <Guid/VariableFormat.h>
#include <Guid/NvVarStoreFormatted.h>
#include <Guid/EventGroup.h>

//
// SPI0 controller base (DTB: spi@2540000, "allwinner,sunxi-spi-v1.3").
//
#define SUNXI_SPI0_BASE          0x02540000ULL

//
// CCU (clock-controller) — "allwinner,sun60iw2-ccu" @ 0x02002000.
// U-Boot reads boot0 via the SPIF/another path and leaves SPI0 UNCLOCKED, so
// (unlike SunxiMmcDxe) we must clock-enable + de-reset SPI0 before any MMIO —
// otherwise the controller block reads back all-zero (VER==0 is the tell).
//   spi0 module clock gate : 0x0F00 bit31
//   spi0 bus clock gate    : 0x0F04 bit0
//   spi0 bus reset         : 0x0F04 bit16
// (offsets from BSP ccu-sun60iw2.c)
//
//
// PIO (pin controller) — "allwinner,sun60iw2-pinctrl" @ 0x02000000.
// SPI0 uses Port C pins PC2/PC3/PC4 at alternate **function 5** (verified
// against the live, working Linux mux: PIO+0x40 PC_CFG0 has PC2..4 = 0x5).
// U-Boot doesn't leave these muxed for EDK2, so reads return 0 (controller
// clocks fine but MISO/MOSI/CLK aren't wired to the block). We mux them here.
//
// A733 PIO uses the "NCAT3" register frame (upstream Linux pinctrl-sunxi.c,
// A733_BANK_OFFSET/A733_BANK_MEM_SIZE): bank n sits at 0x80 + n*0x80, so
// PA=0x080 (not implemented), PB=0x100, PC=0x180. In a bank: MUX +0x00..0x0C
// (4 bits/pin), DATA +0x10, SET +0x14, CLR +0x18, DRV +0x20.. (4 bits/pin),
// PULL +0x30.. (2 bits/pin, 1 = pull-up). PIO+0x40 is POW_MOD_SEL (bank I/O
// voltage) - NEVER write pin values there (the pre-2026-11-28 bug).
#define SUNXI_PIO_BASE           0x02000000ULL
#define PIO_PC_BASE              (SUNXI_PIO_BASE + 0x180)
#define PIO_MUX(n)               (PIO_PC_BASE + 0x00 + ((n) / 8) * 4)
#define PIO_DRV(n)               (PIO_PC_BASE + 0x20 + ((n) / 8) * 4)
#define PIO_PULL(n)              (PIO_PC_BASE + 0x30 + ((n) / 16) * 4)
#define PIO_SPI0_FUNC            0x5      // spi0 = func 5 on PC2-4, PC7, PC12

#define SUNXI_CCU_BASE           0x02002000ULL
#define CCU_SPI0_CLK_REG         0x0F00
#define CCU_SPI0_BGR_REG         0x0F04   // bus gating + reset
#define CCU_SPI0_CLK_GATE        BIT31    // module clock enable
#define CCU_SPI0_BUS_GATE        BIT0     // bus clock gate enable
#define CCU_SPI0_BUS_RST         BIT16    // bus reset (1 = deasserted)

//
// The COMPLETE live CCU SPI0_CLK value read from the working Linux state via
// /dev/mem: 0x81000005 = gate(BIT31) | src=PLL_PERI(bits[26:24]=001) |
// N=1(bits[9:8]=0) | M=6(bits[3:0]=5). The crucial fix: the BSP driver sets
// the SPI module-clock *rate* through the CCU (clk_set_rate -> this very
// source+divider), it does NOT program the controller's CCR for the SCK
// frequency. We previously only OR'd in the gate bit and left the source mux
// and divider at reset defaults -> wrong/garbage SCK -> all-zero reads.
// Replicate the exact working register so SCK matches the flash's 50 MHz.
//
#define CCU_SPI0_CLK_LIVE        0x81000005

//
// Register offsets (from BSP spi-ng/spi-sunxi.h — standard sunxi SPI v1.3).
//
#define SPI_VER_REG              0x00
#define SPI_GC_REG               0x04   // global control
#define SPI_TC_REG               0x08   // transfer control
#define SPI_INT_CTL_REG          0x10
#define SPI_INT_STA_REG          0x14
#define SPI_FIFO_CTL_REG         0x18
#define SPI_FIFO_STA_REG         0x1C
#define SPI_WAIT_CNT_REG         0x20
#define SPI_CCR_REG              0x24   // clock rate control (divider)
#define SPI_SAMP_DL_REG          0x28   // sample delay (MISO latch timing)

//
// Values copied from the LIVE, working Linux SPI0 state (read via /dev/mem).
// SAMP_DL in particular is the key: wrong sample timing => MISO latched on
// the wrong edge => reads return 0 even with a correct transfer.
//
#define SPI_CCR_LIVE             0x00000002
#define SPI_SAMP_DL_LIVE         0x00002000
#define SPI_FIFO_CTL_LIVE        0x00200140
#define SPI_MBC_REG              0x30   // master burst count (total)
#define SPI_MTC_REG              0x34   // master transmit count
#define SPI_BCC_REG              0x38   // burst control (single-tx + dummy)
#define SPI_TXDATA_REG           0x200  // TX FIFO data port
#define SPI_RXDATA_REG           0x300  // RX FIFO data port

//
// Global Control bits.
//
#define SPI_GC_EN                BIT0   // SPI module enable
#define SPI_GC_MODE              BIT1   // 1 = master
#define SPI_GC_TP_EN             BIT7   // stop transmit when RX FIFO full
#define SPI_GC_SRST              BIT31  // soft reset

//
// Transfer Control bits.
//
#define SPI_TC_XCH               BIT31  // exchange burst (start)
#define SPI_TC_SS_OWNER          BIT6   // SS controlled by software level
#define SPI_TC_SS_LEVEL          BIT7   // SS output level (when SW owner)
#define SPI_TC_DHB               BIT8   // discard unused (half-duplex) burst
#define SPI_TC_SSCTL             BIT3   // 0=SS stays asserted between bursts (READ_ID)
#define SPI_TC_SS_SEL_MASK       (3U << 4)  // bits 5:4 select CS0..3
#define SPI_TC_SPOL              BIT2   // SS polarity (1 = active low, per live HW)
#define SPI_TC_CPOL              BIT1   // clock polarity
#define SPI_TC_CPHA              BIT0   // clock phase

//
// Burst-count register field masks (MTC.MWTC, BCC.STC) — 24-bit counts.
// BCC also holds DBC (dummy burst count, bits 27:24) and the dual/quad enables.
//
#define SPI_MWTC_MASK            0x00FFFFFF
#define SPI_BCC_STC_MASK         0x00FFFFFF
#define SPI_BCC_DBC_SHIFT        24
#define SPI_BCC_DBC_MASK         (0xFU << SPI_BCC_DBC_SHIFT)
#define SPI_BCC_QUAD_EN          BIT29
#define SPI_BCC_DRM              BIT28  // dual mode enable

//
// FIFO control bits.
//
#define SPI_FIFO_CTL_RX_RST      BIT15
#define SPI_FIFO_CTL_TX_RST      BIT31

//
// FIFO status fields (counts).
//
#define SPI_FIFO_STA_RX_CNT_SHIFT  0
#define SPI_FIFO_STA_RX_CNT_MASK   0x7F
#define SPI_FIFO_STA_TX_CNT_SHIFT  16
#define SPI_FIFO_STA_TX_CNT_MASK   0x7F

//
// SPI-NOR commands we use for the read-only probe.
//
#define NOR_CMD_READ_ID          0x9F  // JEDEC READ ID -> 3 bytes (mfr, type, cap)
#define NOR_CMD_RDSR             0x05  // read status register
#define NOR_CMD_SFDP             0x5A  // read SFDP (addr + 1 dummy)
#define NOR_CMD_RSTEN            0x66  // reset-enable (must precede RST)
#define NOR_CMD_RST              0x99  // software reset (return to defaults)
#define NOR_CMD_RELEASE_DPD      0xAB  // release from deep power-down / read electronic sig
#define NOR_CMD_EXIT_QPI         0xFF  // exit QPI / continuous-read reset (mode-bit clear)

STATIC UINTN  mSpiBase = SUNXI_SPI0_BASE;

// Per-burst register trace; turned off after the ID probe so bulk reads
// (blank checks, shadow loads) do not flood the 115200 UART.
STATIC BOOLEAN  mSpiVerbose = TRUE;

//
// Write guard (Fable plan 2026-11-28). The vendor boot-chain backup lives in
// 0x000000-0x190000; only these windows may EVER be erased or programmed:
//   [0xF00000, 0xF82000)  variable store + FTW working + FTW spare
//   [0xFFF000, 0x1000000) stage-A test sector
// Checked at the lowest erase/program level; anything else is refused.
//
#define NOR_GUARD_FLOOR       0x800000
#define NOR_NV_START          0xF00000
#define NOR_NV_END            0xF82000
#define NOR_TEST_START        0xFFF000
#define NOR_TEST_END          0x1000000
STATIC_ASSERT (NOR_NV_START >= NOR_GUARD_FLOOR, "NV window below guard floor");
STATIC_ASSERT (NOR_TEST_START >= NOR_GUARD_FLOOR, "test sector below guard floor");

STATIC
EFI_STATUS
NorGuard (
  IN UINT32  Addr,
  IN UINT32  Len
  )
{
  UINT64  End = (UINT64)Addr + Len;

  if ((Len != 0) &&
      (((Addr >= NOR_NV_START) && (End <= NOR_NV_END)) ||
       ((Addr >= NOR_TEST_START) && (End <= NOR_TEST_END))))
  {
    return EFI_SUCCESS;
  }
  DEBUG ((DEBUG_ERROR, "NORGUARD REFUSED %06x+%x\n", Addr, Len));
  return EFI_ACCESS_DENIED;
}

STATIC
UINT32
SpiRd (
  IN UINTN  Off
  )
{
  return MmioRead32 (mSpiBase + Off);
}

STATIC
VOID
SpiWr (
  IN UINTN   Off,
  IN UINT32  Val
  )
{
  MmioWrite32 (mSpiBase + Off, Val);
}

STATIC
VOID
PcField (
  IN UINTN   Reg,
  IN UINTN   Shift,
  IN UINT32  Mask,
  IN UINT32  Val
  )
{
  MmioWrite32 (Reg, (MmioRead32 (Reg) & ~(Mask << Shift)) | (Val << Shift));
}

STATIC
VOID
SpiDumpPc (
  IN CONST CHAR8  *When
  )
{
  DEBUG ((DEBUG_ERROR, "SunxiSpi: PC[%a] mux %08x %08x %08x drv %08x %08x %08x pull %08x %08x dat %08x pow %08x\n",
          When,
          MmioRead32 (PIO_PC_BASE + 0x00), MmioRead32 (PIO_PC_BASE + 0x04), MmioRead32 (PIO_PC_BASE + 0x08),
          MmioRead32 (PIO_PC_BASE + 0x20), MmioRead32 (PIO_PC_BASE + 0x24), MmioRead32 (PIO_PC_BASE + 0x28),
          MmioRead32 (PIO_PC_BASE + 0x30), MmioRead32 (PIO_PC_BASE + 0x34),
          MmioRead32 (PIO_PC_BASE + 0x10), MmioRead32 (SUNXI_PIO_BASE + 0x40)));
}

/**
  Put the SPI0 NOR pins in the exact state live Linux uses (2026-11-28 dump,
  pinmux-pins: PC2/PC3/PC4/PC12 -> spi0):
    MUX  PC2=MOSI PC3=CS0 PC4=MISO PC12=CLK  -> func 5
    DRV  those four                          -> 1
    PULL PC2/PC3/PC4 up, PC12 none
    PC15 = WP#, PC16 = HOLD#: input (func 0) with PULL-UP. The board has NO
    external pull-up on either; a floating HOLD# pauses the flash and it
    answers nothing - one candidate for the all-zero JEDEC reads.
  Linux values: mux f0055500/00050000/0, drv 11311133/11111111/1,
  pull 54555546/1.
**/
STATIC
VOID
SpiPinmux (
  VOID
  )
{
  STATIC CONST UINT8  SpiPins[] = { 2, 3, 4, 12 };
  UINTN               I;
  UINT8               N;

  SpiDumpPc ("before");
  for (I = 0; I < ARRAY_SIZE (SpiPins); I++) {
    N = SpiPins[I];
    PcField (PIO_MUX (N), (N % 8) * 4, 0xF, PIO_SPI0_FUNC);
    PcField (PIO_DRV (N), (N % 8) * 4, 0xF, 1);
    PcField (PIO_PULL (N), (N % 16) * 2, 0x3, (N == 12) ? 0 : 1);
  }
  // WP# (PC15) and HOLD# (PC16): input + pull-up, like Linux.
  PcField (PIO_MUX (15), (15 % 8) * 4, 0xF, 0);
  PcField (PIO_MUX (16), (16 % 8) * 4, 0xF, 0);
  PcField (PIO_PULL (15), (15 % 16) * 2, 0x3, 1);
  PcField (PIO_PULL (16), (16 % 16) * 2, 0x3, 1);
  gBS->Stall (100);
  SpiDumpPc ("after");
}

/**
  Clock-enable + de-reset SPI0 in the CCU. Required because U-Boot leaves
  SPI0 unclocked — without this the controller MMIO reads all-zero.
**/
STATIC
VOID
SpiCcuEnable (
  VOID
  )
{
  UINT32  V;

  // 1. Program the SPI0 module clock to the COMPLETE working value
  //    (gate + PLL_PERI source + /6 divider). U-Boot leaves SPI0 unclocked
  //    and we must NOT just gate the reset-default mux/divider (which gave a
  //    wrong SCK and all-zero reads) — write the exact live register instead.
  MmioWrite32 (SUNXI_CCU_BASE + CCU_SPI0_CLK_REG, CCU_SPI0_CLK_LIVE);

  // 2. Bus gate ON, then 3. deassert bus reset (BGR register holds both).
  V  = MmioRead32 (SUNXI_CCU_BASE + CCU_SPI0_BGR_REG);
  V |= CCU_SPI0_BUS_GATE;          // enable bus clock
  MmioWrite32 (SUNXI_CCU_BASE + CCU_SPI0_BGR_REG, V);

  V  = MmioRead32 (SUNXI_CCU_BASE + CCU_SPI0_BGR_REG);
  V |= CCU_SPI0_BUS_RST;           // 1 = reset deasserted
  MmioWrite32 (SUNXI_CCU_BASE + CCU_SPI0_BGR_REG, V);

  DEBUG ((DEBUG_ERROR,
    "SunxiSpi: CCU SPI0 clk=0x%08x bgr=0x%08x (expect clk=0x81000005)\n",
    MmioRead32 (SUNXI_CCU_BASE + CCU_SPI0_CLK_REG),
    MmioRead32 (SUNXI_CCU_BASE + CCU_SPI0_BGR_REG)));
}

/**
  Reset both FIFOs and wait for the reset bits to self-clear.
**/
STATIC
VOID
SpiResetFifo (
  VOID
  )
{
  UINT32  V;
  UINTN   Timeout;

  V  = SpiRd (SPI_FIFO_CTL_REG);
  V |= (SPI_FIFO_CTL_RX_RST | SPI_FIFO_CTL_TX_RST);
  SpiWr (SPI_FIFO_CTL_REG, V);

  for (Timeout = 0; Timeout < 100000; Timeout++) {
    if ((SpiRd (SPI_FIFO_CTL_REG) &
         (SPI_FIFO_CTL_RX_RST | SPI_FIFO_CTL_TX_RST)) == 0) {
      break;
    }
  }
}

/**
  Ensure the controller is enabled in master mode (state-replay friendly:
  U-Boot left it configured; we just assert EN | master and SW-controlled SS
  low for the duration of a transfer).
**/
STATIC
VOID
SpiMasterEnable (
  VOID
  )
{
  UINT32  V;

  V  = SpiRd (SPI_GC_REG);
  V |= (SPI_GC_EN | SPI_GC_MODE | SPI_GC_TP_EN);
  SpiWr (SPI_GC_REG, V);

  // Match the live working Linux TC: SPI mode 0 (CPOL=0, CPHA=0), SPOL=1
  // (SS active-low), software-owned SS, idle/deasserted = SS_LEVEL HIGH.
  // (Our earlier bug: CPOL/CPHA were set => mode 3 => flash returned zeros.)
  V  = SpiRd (SPI_TC_REG);
  V &= ~(SPI_TC_CPOL | SPI_TC_CPHA);     // mode 0
  V |=  SPI_TC_SPOL;                      // SS active low
  V |= (SPI_TC_SS_OWNER | SPI_TC_SS_LEVEL); // SW owns SS, idle high
  V &= ~SPI_TC_SS_SEL_MASK;              // CS0
  SpiWr (SPI_TC_REG, V);

  // Clock divider, sample-delay and FIFO trigger levels — copied from the
  // live working Linux config. SAMP_DL is essential: it sets when MISO is
  // latched; the wrong value reads all-zero (our remaining bug).
  SpiWr (SPI_CCR_REG,      SPI_CCR_LIVE);
  SpiWr (SPI_SAMP_DL_REG,  SPI_SAMP_DL_LIVE);
  SpiWr (SPI_FIFO_CTL_REG, SPI_FIFO_CTL_LIVE);

  DEBUG ((DEBUG_ERROR, "SunxiSpi: CCR=0x%08x SAMP_DL=0x%08x FIFO_CTL=0x%08x\n",
          SpiRd (SPI_CCR_REG), SpiRd (SPI_SAMP_DL_REG), SpiRd (SPI_FIFO_CTL_REG)));
}

/**
  Program the burst-count registers exactly as the BSP's
  sunxi_spi_set_bc_tc_stc() does:
    MBC      = tx_len + rx_len + dummy   (total bytes clocked on the bus)
    MTC.MWTC = tx_len                    (bytes actually DRIVEN on MOSI)
    BCC.STC  = stc_len                   (single-mode transmit count)
    BCC.DBC  = dummy                     (dummy burst count)
  Single-bit mode only here (no dual/quad), so clear those enables.
**/
STATIC
VOID
SpiSetBurst (
  IN UINTN  TxLen,
  IN UINTN  RxLen,
  IN UINTN  StcLen,
  IN UINTN  Dummy
  )
{
  UINT32  V;

  SpiWr (SPI_MBC_REG, (UINT32)(TxLen + RxLen + Dummy));
  SpiWr (SPI_MTC_REG, (UINT32)TxLen & SPI_MWTC_MASK);

  V  = SpiRd (SPI_BCC_REG);
  V &= ~(SPI_BCC_STC_MASK | SPI_BCC_DBC_MASK | SPI_BCC_QUAD_EN | SPI_BCC_DRM);
  V |= ((UINT32)StcLen & SPI_BCC_STC_MASK);
  V |= (((UINT32)Dummy << SPI_BCC_DBC_SHIFT) & SPI_BCC_DBC_MASK);
  SpiWr (SPI_BCC_REG, V);
}

/**
  Run one single-mode burst and wait for XCH to self-clear.

  @retval EFI_SUCCESS  Burst completed (XCH cleared).
  @retval EFI_TIMEOUT  XCH never cleared.
**/
STATIC
EFI_STATUS
SpiRunBurst (
  IN CONST CHAR8  *Tag
  )
{
  UINTN   Timeout;
  UINT32  V;

  if (mSpiVerbose) DEBUG ((DEBUG_ERROR,
    "SunxiSpi:  %a pre-XCH TC=0x%08x MBC=0x%x MTC=0x%x BCC=0x%x FIFO_STA=0x%08x\n",
    Tag, SpiRd (SPI_TC_REG), SpiRd (SPI_MBC_REG), SpiRd (SPI_MTC_REG),
    SpiRd (SPI_BCC_REG), SpiRd (SPI_FIFO_STA_REG)));

  V  = SpiRd (SPI_TC_REG);
  V |= SPI_TC_XCH;
  SpiWr (SPI_TC_REG, V);

  for (Timeout = 0; Timeout < 1000000; Timeout++) {
    if ((SpiRd (SPI_TC_REG) & SPI_TC_XCH) == 0) {
      break;
    }
  }

  if (mSpiVerbose) DEBUG ((DEBUG_ERROR,
    "SunxiSpi:  %a post-XCH (to=%u) TC=0x%08x FIFO_STA=0x%08x INT_STA=0x%08x\n",
    Tag, (UINT32)Timeout, SpiRd (SPI_TC_REG), SpiRd (SPI_FIFO_STA_REG),
    SpiRd (SPI_INT_STA_REG)));

  return (Timeout >= 1000000) ? EFI_TIMEOUT : EFI_SUCCESS;
}

/**
  Half-duplex command + read, done as the BSP does it: TWO separate single-mode
  bursts with chip-select held low across both.

    1. TX burst : set_bc_tc_stc(tx=TxLen, rx=0, stc=TxLen, dummy=0). DHB set so
       the bytes clocked-in during the command are discarded by hardware.
    2. RX burst : set_bc_tc_stc(tx=0, rx=RxLen, stc=0, dummy=0). MTC=0 means
       NOTHING is driven on MOSI; the controller clocks RxLen bytes purely to
       receive, and they land in the RX FIFO.

  Our previous single combined burst (MBC=total, MTC=TxLen, DHB) is what made
  reads return 0: with DHB the received bytes are discarded, and there was no
  pure-RX (MTC=0) phase to actually capture the response.

  @retval EFI_SUCCESS      Exchange completed.
  @retval EFI_TIMEOUT      A burst did not complete.
**/
STATIC
EFI_STATUS
SpiXfer (
  IN  CONST UINT8  *Tx,
  IN  UINTN        TxLen,
  OUT UINT8        *Rx,
  IN  UINTN        RxLen
  )
{
  UINTN       i;
  UINT32      V;
  EFI_STATUS  Status;

  if (((TxLen + RxLen) == 0) || (TxLen > 64) || (RxLen > 64)) {
    return EFI_INVALID_PARAMETER;
  }

  SpiResetFifo ();

  // Chip-select setup: SW owns SS, CS0, mode 0, SPOL=1, DHB on. Assert SS LOW
  // and hold it low for the WHOLE single-XCH exchange (cmd + read in one frame).
  V  = SpiRd (SPI_TC_REG);
  V |= SPI_TC_SS_OWNER;
  V &= ~SPI_TC_SS_SEL_MASK;            // CS0
  V &= ~(SPI_TC_CPOL | SPI_TC_CPHA);   // mode 0
  V |=  SPI_TC_SPOL;                   // SS active low
  V |=  SPI_TC_DHB;                    // discard the TxLen echo bytes in RX FIFO
  V &= ~SPI_TC_SSCTL;                  // CS stays asserted BETWEEN the 2 bursts
  V &= ~SPI_TC_SS_LEVEL;               // SS low = asserted
  SpiWr (SPI_TC_REG, V);

  // ---- TWO transfers, ONE CS frame (matches the VENDOR DRIVER exactly) ----
  // spi-sunxi.c sunxi_spi_mode_check(): a half-duplex command+read is TWO
  // spi_transfers, each its own set_bc_tc_stc + start_xfer (XCH), with CS held
  // low across both by the framework. Replicated here:
  //   TX (cmd): set_bc_tc_stc(tx, 0, tx, 0)  -> MBC=tx MTC=tx STC=tx
  //   RX (data): set_bc_tc_stc(0, rx, 0, 0)  -> MBC=rx MTC=0  STC=0  (pure rx)
  // CS is already asserted (SS_LEVEL low) above and stays low until Done.

  // --- Transfer 1: drive the command bytes ---
  if (TxLen > 0) {
    SpiSetBurst (TxLen, 0, TxLen, 0);          // MBC=tx MTC=tx STC=tx
    for (i = 0; i < TxLen; i++) {
      MmioWrite8 (mSpiBase + SPI_TXDATA_REG, Tx[i]);
    }
    Status = SpiRunBurst ("TX");
    if (EFI_ERROR (Status)) {
      goto Done;
    }
  }

  // --- Transfer 2: pure receive (MTC=0 => MOSI idle, clock RxLen bytes in) ---
  if (RxLen > 0) {
    SpiSetBurst (0, RxLen, 0, 0);              // MBC=rx MTC=0 STC=0
    Status = SpiRunBurst ("RX");
    if (EFI_ERROR (Status)) {
      goto Done;
    }
    for (i = 0; i < RxLen; i++) {
      UINTN  Guard;
      for (Guard = 0; Guard < 1000000; Guard++) {
        UINT32  Sta = SpiRd (SPI_FIFO_STA_REG);
        if (((Sta >> SPI_FIFO_STA_RX_CNT_SHIFT) & SPI_FIFO_STA_RX_CNT_MASK) != 0) {
          break;
        }
      }
      if (Rx != NULL) {
        Rx[i] = MmioRead8 (mSpiBase + SPI_RXDATA_REG);
      } else {
        (VOID)MmioRead8 (mSpiBase + SPI_RXDATA_REG);
      }
    }
  }

  Status = EFI_SUCCESS;

Done:
  // Deassert chip select.
  V  = SpiRd (SPI_TC_REG);
  V |= SPI_TC_SS_LEVEL;
  SpiWr (SPI_TC_REG, V);
  return Status;
}

/**
  Send a single command byte (no data phase). Used for state-reset opcodes.
**/
STATIC
VOID
NorCmd1 (
  IN UINT8  Cmd
  )
{
  UINT8  C[1];

  C[0] = Cmd;
  SpiXfer (C, 1, NULL, 0);
}

/**
  Coax the flash out of whatever non-default state U-Boot may have left it in
  before the first READ_ID. All of these are safe, standard, read-only-effect
  recovery opcodes:
    - 0xFF  exit QPI / clear continuous-read "mode bits" (if the chip was left
            in a fast-read-continuous state it ignores normal commands).
    - 0xAB  release from deep power-down (if U-Boot put it to sleep, it won't
            answer READ_ID until released).
    - 0x66 + 0x99  software reset-enable + reset (return registers/mode to POR).
  Each opcode is a single-byte, CS-framed transfer with a brief settle between.
**/
STATIC
VOID
NorRecover (
  VOID
  )
{
  UINTN  d;

  NorCmd1 (NOR_CMD_EXIT_QPI);
  for (d = 0; d < 10000; d++) { MmioRead32 (mSpiBase + SPI_VER_REG); }

  NorCmd1 (NOR_CMD_RELEASE_DPD);
  for (d = 0; d < 50000; d++) { MmioRead32 (mSpiBase + SPI_VER_REG); }  // tRES > 3us

  NorCmd1 (NOR_CMD_RSTEN);
  NorCmd1 (NOR_CMD_RST);
  for (d = 0; d < 200000; d++) { MmioRead32 (mSpiBase + SPI_VER_REG); } // tRST > 30us

  DEBUG ((DEBUG_ERROR, "SunxiSpi: flash recovery (FF/AB/66+99) issued\n"));
}

/**
  Issue JEDEC READ_ID (0x9F) and return the 3 identity bytes.
**/
STATIC
EFI_STATUS
NorReadId (
  OUT UINT8  Id[3]
  )
{
  UINT8       Cmd[1];
  EFI_STATUS  Status;

  Cmd[0] = NOR_CMD_READ_ID;
  Status = SpiXfer (Cmd, 1, Id, 3);
  return Status;
}

/**
  READ (0x03) Len bytes from 24-bit Addr, in 64-byte chunks (FIFO limit).
**/
STATIC
EFI_STATUS
NorRead (
  IN  UINT32  Addr,
  OUT UINT8   *Buf,
  IN  UINTN   Len
  )
{
  UINT8       Cmd[4];
  UINTN       Chunk;
  EFI_STATUS  Status;

  while (Len > 0) {
    Chunk  = (Len > 64) ? 64 : Len;
    Cmd[0] = 0x03;
    Cmd[1] = (UINT8)(Addr >> 16);
    Cmd[2] = (UINT8)(Addr >> 8);
    Cmd[3] = (UINT8)Addr;
    Status = SpiXfer (Cmd, 4, Buf, Chunk);
    if (EFI_ERROR (Status)) {
      return Status;
    }
    Addr += (UINT32)Chunk;
    Buf  += Chunk;
    Len  -= Chunk;
  }
  return EFI_SUCCESS;
}

/**
  Stage A0 helper: read one status/config register.
**/
STATIC
UINT8
NorRdReg (
  IN UINT8  Cmd
  )
{
  UINT8  V = 0xA5;

  SpiXfer (&Cmd, 1, &V, 1);
  return V;
}

//
// ---- Erase / program primitives (all writes pass NorGuard first) ----------
//
#define NOR_SR1_WIP  BIT0
#define NOR_SR1_WEL  BIT1

STATIC
EFI_STATUS
NorWaitIdle (
  IN  UINTN  TimeoutUs,
  OUT UINTN  *ElapsedUs OPTIONAL
  )
{
  UINTN  T;

  for (T = 0; T <= TimeoutUs; T += 10) {
    if ((NorRdReg (NOR_CMD_RDSR) & NOR_SR1_WIP) == 0) {
      if (ElapsedUs != NULL) {
        *ElapsedUs = T;
      }
      return EFI_SUCCESS;
    }
    gBS->Stall (10);
  }
  DEBUG ((DEBUG_ERROR, "NOR WIP timeout after %u us\n", (UINT32)TimeoutUs));
  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
NorWriteEnable (
  VOID
  )
{
  UINT8  Sr;

  NorCmd1 (0x06);                      // WREN
  Sr = NorRdReg (NOR_CMD_RDSR);
  if ((Sr & NOR_SR1_WEL) == 0) {
    DEBUG ((DEBUG_ERROR, "NOR WREN failed, SR1=%02x\n", Sr));
    return EFI_DEVICE_ERROR;
  }
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
NorErase4k (
  IN UINT32  Addr
  )
{
  UINT8       Cmd[4];
  UINTN       Us;
  EFI_STATUS  Status;

  if ((Addr & 0xFFF) != 0) {
    return EFI_INVALID_PARAMETER;
  }
  Status = NorGuard (Addr, 0x1000);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = NorWriteEnable ();
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Cmd[0] = 0x20;                       // SE 4K
  Cmd[1] = (UINT8)(Addr >> 16);
  Cmd[2] = (UINT8)(Addr >> 8);
  Cmd[3] = (UINT8)Addr;
  SpiXfer (Cmd, 4, NULL, 0);
  Status = NorWaitIdle (1000000, &Us);  // datasheet max is well under 1 s
  DEBUG ((DEBUG_ERROR, "NOR ERASE %06x %r in %u us\n", Addr, Status, (UINT32)Us));
  return Status;
}

STATIC
EFI_STATUS
NorProgram (
  IN UINT32       Addr,
  IN CONST UINT8  *Data,
  IN UINTN        Len
  )
{
  UINT8       Tx[64];
  UINTN       Chunk;
  UINTN       PageLeft;
  EFI_STATUS  Status;

  Status = NorGuard (Addr, (UINT32)Len);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  while (Len > 0) {
    PageLeft = 0x100 - (Addr & 0xFF);  // never cross a 256-byte page
    Chunk    = MIN (MIN (Len, (UINTN)60), PageLeft);
    Status   = NorWriteEnable ();
    if (EFI_ERROR (Status)) {
      return Status;
    }
    Tx[0] = 0x02;                      // PP
    Tx[1] = (UINT8)(Addr >> 16);
    Tx[2] = (UINT8)(Addr >> 8);
    Tx[3] = (UINT8)Addr;
    CopyMem (&Tx[4], Data, Chunk);
    SpiXfer (Tx, 4 + Chunk, NULL, 0);
    Status = NorWaitIdle (100000, NULL);
    if (EFI_ERROR (Status)) {
      return Status;
    }
    Addr += (UINT32)Chunk;
    Data += Chunk;
    Len  -= Chunk;
  }
  return EFI_SUCCESS;
}

/**
  Stage 0 proof: the memory-map entry covering the NV shadow window.
**/
STATIC
VOID
ShowNvShadowMemType (
  VOID
  )
{
  EFI_MEMORY_DESCRIPTOR  *Map;
  EFI_MEMORY_DESCRIPTOR  *D;
  UINTN                  Size;
  UINTN                  Key;
  UINTN                  DescSize;
  UINT32                 DescVer;
  UINTN                  Off;
  EFI_PHYSICAL_ADDRESS   Want;

  Want = FixedPcdGet64 (PcdFlashNvStorageVariableBase64);
  Size = 0;
  Map  = NULL;
  if (gBS->GetMemoryMap (&Size, Map, &Key, &DescSize, &DescVer) != EFI_BUFFER_TOO_SMALL) {
    return;
  }
  Size += 4 * DescSize;
  if (EFI_ERROR (gBS->AllocatePool (EfiBootServicesData, Size, (VOID **)&Map))) {
    return;
  }
  if (!EFI_ERROR (gBS->GetMemoryMap (&Size, Map, &Key, &DescSize, &DescVer))) {
    for (Off = 0; Off < Size; Off += DescSize) {
      D = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Map + Off);
      if ((Want >= D->PhysicalStart) && (Want < D->PhysicalStart + EFI_PAGES_TO_SIZE (D->NumberOfPages))) {
        DEBUG ((DEBUG_ERROR, "MEMMAP NV shadow %lx: type %u (%a) %lx-%lx attr %lx\n",
                Want, D->Type, (D->Type == EfiRuntimeServicesData) ? "RT_Data OK" : "NOT RUNTIME",
                D->PhysicalStart, D->PhysicalStart + EFI_PAGES_TO_SIZE (D->NumberOfPages) - 1,
                D->Attribute));
      }
    }
  }
  gBS->FreePool (Map);
}


// ===========================================================================
// FVB over the SPI-NOR (boot-time persistence; Fable plan 2026-11-28, stage B)
//
//  flash  [NOR_NV_START, NOR_NV_END)  = 0xF00000..0xF82000, 130 x 4 KiB blocks
//  shadow PcdFlashNvStorageVariableBase64 (0x412C0000, EfiRuntimeServicesData
//         via OrangePiMemoryInitPeiLib) holds an exact copy:
//           +0x00000 variable store (FV header + VARIABLE_STORE_HEADER)
//           +0x40000 FTW working    +0x42000 FTW spare
//  Before ExitBootServices: Write/Erase go to flash, verified by read-back,
//  and only then into the shadow. After it: Read serves the shadow, Write and
//  Erase return EFI_WRITE_PROTECTED and no MMIO is ever touched (Linux's
//  spi-sunxi owns SPI0 by then). If the flash path fails at any point the
//  driver keeps going RAM-only ("DEGRADED") so boot never stalls.
// ===========================================================================

#define FVB_BLOCK_SIZE   0x1000
#define FVB_NUM_BLOCKS   ((NOR_NV_END - NOR_NV_START) / FVB_BLOCK_SIZE)
#define FVB_LENGTH       (NOR_NV_END - NOR_NV_START)
#define FVB_ATTRIBUTES   (EFI_FVB2_READ_ENABLED_CAP | EFI_FVB2_READ_STATUS |   \
                          EFI_FVB2_WRITE_ENABLED_CAP | EFI_FVB2_WRITE_STATUS | \
                          EFI_FVB2_STICKY_WRITE | EFI_FVB2_MEMORY_MAPPED |     \
                          EFI_FVB2_ERASE_POLARITY | EFI_FVB2_ALIGNMENT_16)

STATIC_ASSERT ((NOR_NV_END - NOR_NV_START) == 0x82000, "NV window must match the PCD sizes");

STATIC UINT8                 *mShadow;          // converted at SetVirtualAddressMap
STATIC EFI_PHYSICAL_ADDRESS  mShadowPhys;       // physical, for GetPhysicalAddress
STATIC BOOLEAN               mAtRuntime;
STATIC BOOLEAN               mFlashOk;
STATIC EFI_EVENT             mExitBsEvent;
STATIC EFI_EVENT             mVirtEvent;

#pragma pack(1)
typedef struct {
  MEMMAP_DEVICE_PATH          MemMap;
  EFI_DEVICE_PATH_PROTOCOL    End;
} FVB_DEVICE_PATH;
#pragma pack()

STATIC FVB_DEVICE_PATH  mFvbDevicePath = {
  {
    { HARDWARE_DEVICE_PATH, HW_MEMMAP_DP, { sizeof (MEMMAP_DEVICE_PATH), 0 } },
    EfiMemoryMappedIO,
    0,                                   // filled in at entry
    0
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

STATIC
EFI_STATUS
FvbCheckRange (
  IN     EFI_LBA  Lba,
  IN     UINTN    Offset,
  IN OUT UINTN    *NumBytes
  )
{
  if ((NumBytes == NULL) || (Lba >= FVB_NUM_BLOCKS) || (Offset >= FVB_BLOCK_SIZE)) {
    return EFI_INVALID_PARAMETER;
  }
  if (*NumBytes == 0) {
    return EFI_INVALID_PARAMETER;
  }
  if (Offset + *NumBytes > FVB_BLOCK_SIZE) {
    *NumBytes = FVB_BLOCK_SIZE - Offset;   // spec: transfer what fits, report it
    return EFI_BAD_BUFFER_SIZE;
  }
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
FvbGetAttributes (
  IN CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *This,
  OUT      EFI_FVB_ATTRIBUTES_2                 *Attributes
  )
{
  *Attributes = FVB_ATTRIBUTES;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
FvbSetAttributes (
  IN CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *This,
  IN OUT   EFI_FVB_ATTRIBUTES_2                 *Attributes
  )
{
  return EFI_UNSUPPORTED;
}

STATIC
EFI_STATUS
EFIAPI
FvbGetPhysicalAddress (
  IN CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *This,
  OUT      EFI_PHYSICAL_ADDRESS                 *Address
  )
{
  *Address = mShadowPhys;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
FvbGetBlockSize (
  IN CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *This,
  IN       EFI_LBA                              Lba,
  OUT      UINTN                                *BlockSize,
  OUT      UINTN                                *NumberOfBlocks
  )
{
  if (Lba >= FVB_NUM_BLOCKS) {
    return EFI_INVALID_PARAMETER;
  }
  *BlockSize      = FVB_BLOCK_SIZE;
  *NumberOfBlocks = (UINTN)(FVB_NUM_BLOCKS - Lba);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
FvbRead (
  IN CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *This,
  IN       EFI_LBA                              Lba,
  IN       UINTN                                Offset,
  IN OUT   UINTN                                *NumBytes,
  IN OUT   UINT8                                *Buffer
  )
{
  EFI_STATUS  Status;

  if (Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  Status = FvbCheckRange (Lba, Offset, NumBytes);
  if (Status == EFI_INVALID_PARAMETER) {
    return Status;
  }
  CopyMem (Buffer, mShadow + (UINTN)Lba * FVB_BLOCK_SIZE + Offset, *NumBytes);
  return Status;
}

/**
  Program Len bytes at shadow offset Off. NOR semantics: bits only go 1->0,
  so the resulting content is old AND new; the shadow is updated the same way
  only after the flash read-back matches.
**/
STATIC
EFI_STATUS
FvbProgram (
  IN UINTN        Off,
  IN CONST UINT8  *Data,
  IN UINTN        Len
  )
{
  UINT8       Want[64];
  UINT8       Got[64];
  UINTN       Done;
  UINTN       N;
  UINTN       I;
  EFI_STATUS  Status;

  if (mFlashOk) {
    Status = NorProgram ((UINT32)(NOR_NV_START + Off), Data, Len);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "NORFVB: program %x+%x failed: %r\n", (UINT32)Off, (UINT32)Len, Status));
      return EFI_DEVICE_ERROR;
    }
    for (Done = 0; Done < Len; Done += N) {
      N = MIN (Len - Done, sizeof (Got));
      for (I = 0; I < N; I++) {
        Want[I] = mShadow[Off + Done + I] & Data[Done + I];
      }
      NorRead ((UINT32)(NOR_NV_START + Off + Done), Got, N);
      if (CompareMem (Want, Got, N) != 0) {
        DEBUG ((DEBUG_ERROR, "NORFVB: VERIFY MISMATCH near %x\n", (UINT32)(Off + Done)));
        return EFI_DEVICE_ERROR;
      }
    }
  }
  for (I = 0; I < Len; I++) {
    mShadow[Off + I] &= Data[I];
  }
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
FvbWrite (
  IN CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *This,
  IN       EFI_LBA                              Lba,
  IN       UINTN                                Offset,
  IN OUT   UINTN                                *NumBytes,
  IN       UINT8                                *Buffer
  )
{
  EFI_STATUS  Status;
  EFI_STATUS  Range;

  if (mAtRuntime) {
    return EFI_WRITE_PROTECTED;          // boot-time persistence only
  }
  if (Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  Range = FvbCheckRange (Lba, Offset, NumBytes);
  if (Range == EFI_INVALID_PARAMETER) {
    return Range;
  }
  Status = FvbProgram ((UINTN)Lba * FVB_BLOCK_SIZE + Offset, Buffer, *NumBytes);
  return EFI_ERROR (Status) ? Status : Range;
}

STATIC
EFI_STATUS
FvbEraseOne (
  IN EFI_LBA  Lba
  )
{
  UINT8       *Blk;
  UINT8       Got[64];
  UINTN       I;
  UINTN       J;
  BOOLEAN     Blank;
  EFI_STATUS  Status;

  Blk   = mShadow + (UINTN)Lba * FVB_BLOCK_SIZE;
  Blank = TRUE;
  for (I = 0; I < FVB_BLOCK_SIZE; I++) {
    if (Blk[I] != 0xFF) {
      Blank = FALSE;
      break;
    }
  }
  if (Blank) {
    return EFI_SUCCESS;                  // shadow mirrors flash; nothing to do
  }
  if (mFlashOk) {
    Status = NorErase4k ((UINT32)(NOR_NV_START + Lba * FVB_BLOCK_SIZE));
    if (EFI_ERROR (Status)) {
      return EFI_DEVICE_ERROR;
    }
    for (I = 0; I < FVB_BLOCK_SIZE; I += sizeof (Got)) {
      NorRead ((UINT32)(NOR_NV_START + Lba * FVB_BLOCK_SIZE + I), Got, sizeof (Got));
      for (J = 0; J < sizeof (Got); J++) {
        if (Got[J] != 0xFF) {
          DEBUG ((DEBUG_ERROR, "NORFVB: block %u not blank after erase\n", (UINT32)Lba));
          return EFI_DEVICE_ERROR;
        }
      }
    }
  }
  SetMem (Blk, FVB_BLOCK_SIZE, 0xFF);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
FvbEraseBlocks (
  IN CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *This,
  ...
  )
{
  VA_LIST     Args;
  EFI_LBA     Start;
  UINTN       Count;
  EFI_STATUS  Status;

  if (mAtRuntime) {
    return EFI_WRITE_PROTECTED;
  }
  // Validate every (Lba, Count) pair before erasing anything (spec).
  VA_START (Args, This);
  for (Start = VA_ARG (Args, EFI_LBA); Start != EFI_LBA_LIST_TERMINATOR; Start = VA_ARG (Args, EFI_LBA)) {
    Count = VA_ARG (Args, UINTN);
    if ((Count == 0) || (Start + Count > FVB_NUM_BLOCKS)) {
      VA_END (Args);
      return EFI_INVALID_PARAMETER;
    }
  }
  VA_END (Args);

  VA_START (Args, This);
  for (Start = VA_ARG (Args, EFI_LBA); Start != EFI_LBA_LIST_TERMINATOR; Start = VA_ARG (Args, EFI_LBA)) {
    Count = VA_ARG (Args, UINTN);
    DEBUG ((DEBUG_ERROR, "NORFVB: erase lba %u x%u\n", (UINT32)Start, (UINT32)Count));
    for ( ; Count > 0; Count--, Start++) {
      Status = FvbEraseOne (Start);
      if (EFI_ERROR (Status)) {
        VA_END (Args);
        return Status;
      }
    }
  }
  VA_END (Args);
  return EFI_SUCCESS;
}

STATIC EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  mFvb = {
  FvbGetAttributes,
  FvbSetAttributes,
  FvbGetPhysicalAddress,
  FvbGetBlockSize,
  FvbRead,
  FvbWrite,
  FvbEraseBlocks,
  NULL
};

/**
  TRUE when the shadow holds a store this driver formatted (same checks as
  VirtNorFlashDxe ValidateFvHeader + the variable driver's own asserts).
**/
STATIC
BOOLEAN
FvbHeaderValid (
  VOID
  )
{
  EFI_FIRMWARE_VOLUME_HEADER  *Fv;
  VARIABLE_STORE_HEADER       *Vs;

  Fv = (EFI_FIRMWARE_VOLUME_HEADER *)mShadow;
  if ((Fv->Signature != EFI_FVH_SIGNATURE) || (Fv->Revision != EFI_FVH_REVISION) ||
      (Fv->FvLength != FVB_LENGTH) || !CompareGuid (&Fv->FileSystemGuid, &gEfiSystemNvDataFvGuid) ||
      (Fv->HeaderLength != sizeof (EFI_FIRMWARE_VOLUME_HEADER) + sizeof (EFI_FV_BLOCK_MAP_ENTRY)) ||
      (CalculateSum16 ((UINT16 *)Fv, Fv->HeaderLength) != 0))
  {
    return FALSE;
  }
  Vs = (VARIABLE_STORE_HEADER *)(mShadow + Fv->HeaderLength);
  return CompareGuid (&Vs->Signature, &gEfiAuthenticatedVariableGuid) &&
         (Vs->Size == PcdGet32 (PcdFlashNvStorageVariableSize) - Fv->HeaderLength) &&
         (Vs->Format == VARIABLE_STORE_FORMATTED) && (Vs->State == VARIABLE_STORE_HEALTHY);
}

#define FVB_HEADER_SIZE  (sizeof (EFI_FIRMWARE_VOLUME_HEADER) + sizeof (EFI_FV_BLOCK_MAP_ENTRY) + \
                          sizeof (VARIABLE_STORE_HEADER))

/**
  The FV header + empty variable store header that FvbFormat writes at the start of the window.
**/
STATIC
VOID
FvbBuildHeader (
  OUT UINT8  *Hdr
  )
{
  EFI_FIRMWARE_VOLUME_HEADER  *Fv;
  VARIABLE_STORE_HEADER       *Vs;

  ZeroMem (Hdr, FVB_HEADER_SIZE);
  Fv = (EFI_FIRMWARE_VOLUME_HEADER *)Hdr;
  CopyGuid (&Fv->FileSystemGuid, &gEfiSystemNvDataFvGuid);
  Fv->FvLength                = FVB_LENGTH;
  Fv->Signature               = EFI_FVH_SIGNATURE;
  Fv->Attributes              = FVB_ATTRIBUTES;
  Fv->HeaderLength            = sizeof (EFI_FIRMWARE_VOLUME_HEADER) + sizeof (EFI_FV_BLOCK_MAP_ENTRY);
  Fv->Revision                = EFI_FVH_REVISION;
  Fv->BlockMap[0].NumBlocks   = FVB_NUM_BLOCKS;
  Fv->BlockMap[0].Length      = FVB_BLOCK_SIZE;
  Fv->BlockMap[1].NumBlocks   = 0;
  Fv->BlockMap[1].Length      = 0;
  Fv->Checksum                = CalculateCheckSum16 ((UINT16 *)Fv, Fv->HeaderLength);

  Vs = (VARIABLE_STORE_HEADER *)(Hdr + Fv->HeaderLength);
  CopyGuid (&Vs->Signature, &gEfiAuthenticatedVariableGuid);
  Vs->Size   = PcdGet32 (PcdFlashNvStorageVariableSize) - Fv->HeaderLength;
  Vs->Format = VARIABLE_STORE_FORMATTED;
  Vs->State  = VARIABLE_STORE_HEALTHY;
}

/**
  TRUE when a non-blank window without a valid header is provably this firmware's own, left by a power loss:

  - our header, partly programmed, in an otherwise blank window. Programming only clears bits, so every bit of the
    finished header that is 1 must still be 1; or
  - the fault-tolerant-write working block, or its copy at the start of the spare area, carries its signature, or the
    spare area starts with a copy of our variable volume: only our variable stack writes those.
**/
STATIC
BOOLEAN
FvbWindowIsOurs (
  VOID
  )
{
  UINT8                       Hdr[FVB_HEADER_SIZE];
  UINT8                       *Working;
  UINT8                       *Spare;
  EFI_FIRMWARE_VOLUME_HEADER  *Fv;
  UINTN                       I;

  Working = mShadow + PcdGet32 (PcdFlashNvStorageVariableSize);
  Spare   = Working + PcdGet32 (PcdFlashNvStorageFtwWorkingSize);
  Fv      = (EFI_FIRMWARE_VOLUME_HEADER *)Spare;
  if (CompareGuid ((EFI_GUID *)Working, &gEdkiiWorkingBlockSignatureGuid) ||
      CompareGuid ((EFI_GUID *)Spare, &gEdkiiWorkingBlockSignatureGuid) ||
      ((Fv->Signature == EFI_FVH_SIGNATURE) && CompareGuid (&Fv->FileSystemGuid, &gEfiSystemNvDataFvGuid)))
  {
    return TRUE;
  }
  FvbBuildHeader (Hdr);
  for (I = 0; I < sizeof (Hdr); I++) {
    if ((mShadow[I] & Hdr[I]) != Hdr[I]) {
      return FALSE;
    }
  }
  for ( ; I < FVB_LENGTH; I++) {
    if (mShadow[I] != 0xFF) {
      return FALSE;
    }
  }
  return TRUE;
}

/**
  Erase the whole NV window and write a fresh FV header + empty variable store.

  The fault-tolerant-write working block goes last: until then its signature marks the window as ours, so a format
  that loses power half way is finished on the next boot.
**/
STATIC
EFI_STATUS
FvbFormat (
  VOID
  )
{
  UINT8       Hdr[FVB_HEADER_SIZE];
  EFI_LBA     Lba;
  EFI_LBA     Working;
  EFI_STATUS  Status;

  Working = PcdGet32 (PcdFlashNvStorageVariableSize) / FVB_BLOCK_SIZE;
  for (Lba = 0; Lba < FVB_NUM_BLOCKS; Lba++) {
    if (Lba == Working) {
      continue;
    }
    Status = FvbEraseOne (Lba);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }
  Status = FvbEraseOne (Working);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  FvbBuildHeader (Hdr);
  return FvbProgram (0, Hdr, sizeof (Hdr));
}

STATIC
VOID
EFIAPI
FvbOnExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  mAtRuntime = TRUE;                     // from here on: no MMIO, no prints
}

STATIC
VOID
EFIAPI
FvbOnVirtualAddressChange (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EfiConvertPointer (0x0, (VOID **)&mShadow);
}

/**
  Bring up SPI0 + the NOR. Returns TRUE only if the chip answers and none of
  its write-protect bits are set (we never write the status registers).
**/
STATIC
BOOLEAN
NorBringUp (
  VOID
  )
{
  UINT8  Id[3];
  UINT8  Sr1;
  UINT8  Sr2;
  UINT8  Sr3;
  UINTN  Try;

  SpiCcuEnable ();
  SpiPinmux ();
  SpiMasterEnable ();
  NorRecover ();

  SetMem (Id, sizeof (Id), 0);
  for (Try = 0; Try < 3; Try++) {
    if (!EFI_ERROR (NorReadId (Id)) && (Id[0] != 0x00) && (Id[0] != 0xFF)) {
      break;
    }
  }
  mSpiVerbose = FALSE;
  Sr1 = NorRdReg (0x05);
  Sr2 = NorRdReg (0x35);
  Sr3 = NorRdReg (0x15);
  DEBUG ((DEBUG_ERROR, "NORFVB: JEDEC %02x %02x %02x SR1=%02x SR2=%02x SR3=%02x\n",
          Id[0], Id[1], Id[2], Sr1, Sr2, Sr3));
  if ((Id[0] == 0x00) || (Id[0] == 0xFF)) {
    return FALSE;
  }
  // The guard windows sit at 0xF00000 and 0xFFF000: only valid on a flash of at least 16 MB (JEDEC capacity
  // byte 0x18 = 2^24). On a smaller part the 24-bit address wraps and an erase would land on the boot code.
  if (Id[2] < 0x18) {
    DEBUG ((DEBUG_ERROR, "NORFVB: JEDEC capacity %02x is below 16 MB, not touching the flash\n", Id[2]));
    return FALSE;
  }
  // Winbond-style layout (verified): BP2..0 = SR1[4:2], CMP = SR2[6], WPS = SR3[2].
  if (((Sr1 & 0x1C) != 0) || ((Sr2 & BIT6) != 0) || ((Sr3 & BIT2) != 0)) {
    DEBUG ((DEBUG_ERROR, "NORFVB: flash is write-protected, not touching it\n"));
    return FALSE;
  }
  return TRUE;
}

EFI_STATUS
EFIAPI
SunxiNorFvbDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_HANDLE  Handle;
  UINTN       Off;
  BOOLEAN     Blank;
  EFI_STATUS  Status;

  mShadowPhys = FixedPcdGet64 (PcdFlashNvStorageVariableBase64);
  mShadow     = (UINT8 *)(UINTN)mShadowPhys;
  ASSERT (FixedPcdGet64 (PcdFlashNvStorageFtwWorkingBase64) == mShadowPhys + PcdGet32 (PcdFlashNvStorageVariableSize));
  ASSERT (FixedPcdGet64 (PcdFlashNvStorageFtwSpareBase64) ==
          FixedPcdGet64 (PcdFlashNvStorageFtwWorkingBase64) + PcdGet32 (PcdFlashNvStorageFtwWorkingSize));
  ASSERT (PcdGet32 (PcdFlashNvStorageVariableSize) + PcdGet32 (PcdFlashNvStorageFtwWorkingSize) +
          PcdGet32 (PcdFlashNvStorageFtwSpareSize) == FVB_LENGTH);

  ShowNvShadowMemType ();
  mFlashOk = NorBringUp ();

  // Load the whole window into the shadow.
  Blank = TRUE;
  if (mFlashOk) {
    for (Off = 0; Off < FVB_LENGTH; Off += 64) {
      if (EFI_ERROR (NorRead ((UINT32)(NOR_NV_START + Off), mShadow + Off, 64))) {
        mFlashOk = FALSE;
        break;
      }
    }
  }
  if (!mFlashOk) {
    SetMem (mShadow, FVB_LENGTH, 0xFF);
  }
  for (Off = 0; Off < FVB_LENGTH; Off++) {
    if (mShadow[Off] != 0xFF) {
      Blank = FALSE;
      break;
    }
  }

  if (FvbHeaderValid ()) {
    DEBUG ((DEBUG_ERROR, "NORFVB: header valid, no format\n"));
  } else {
    // Format a blank window, and our own after a power loss. Never erase what is not provably ours: anything else
    // could be another program's data. The variables then stay in RAM until the window is erased by hand.
    if (mFlashOk && !Blank && !FvbWindowIsOurs ()) {
      DEBUG ((DEBUG_ERROR, "NORFVB: flash %06x-%06x holds data that is not ours: left alone, not formatted\n",
              NOR_NV_START, NOR_NV_END - 1));
      mFlashOk = FALSE;
      SetMem (mShadow, FVB_LENGTH, 0xFF);
    }
    if (mFlashOk) {
      DEBUG ((DEBUG_ERROR, "NORFVB: %a -> formatting\n", Blank ? "blank" : "our own, interrupted by a power loss"));
    }
    Status = FvbFormat ();
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "NORFVB: format failed (%r)\n", Status));
      mFlashOk = FALSE;
      SetMem (mShadow, FVB_LENGTH, 0xFF);
      FvbFormat ();                      // RAM-only
    } else if (mFlashOk) {
      DEBUG ((DEBUG_ERROR, "NORFVB: formatted\n"));
    }
  }
  if (!mFlashOk) {
    DEBUG ((DEBUG_ERROR, "NORFVB: DEGRADED RAM-ONLY\n"));
  }

  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, FvbOnExitBootServices,
                               NULL, &gEfiEventExitBootServicesGuid, &mExitBsEvent);
  ASSERT_EFI_ERROR (Status);
  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, FvbOnVirtualAddressChange,
                               NULL, &gEfiEventVirtualAddressChangeGuid, &mVirtEvent);
  ASSERT_EFI_ERROR (Status);

  mFvbDevicePath.MemMap.StartingAddress = mShadowPhys;
  mFvbDevicePath.MemMap.EndingAddress   = mShadowPhys + FVB_LENGTH - 1;
  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gEfiFirmwareVolumeBlock2ProtocolGuid, &mFvb,
                  &gEfiDevicePathProtocolGuid,           &mFvbDevicePath,
                  &gEdkiiNvVarStoreFormattedGuid,        NULL,
                  NULL
                  );
  DEBUG ((DEBUG_ERROR, "NORFVB: FVB installed (%r), flash %06x-%06x, shadow %lx, %a\n",
          Status, NOR_NV_START, NOR_NV_END - 1, mShadowPhys, mFlashOk ? "PERSISTENT" : "RAM-ONLY"));
  return Status;
}
