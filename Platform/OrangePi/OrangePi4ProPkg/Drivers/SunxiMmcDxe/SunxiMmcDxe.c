/** @file
  SunxiMmcDxe - EFI_BLOCK_IO driver for the Allwinner A733 SMHC0 controller
  (the SD card slot).

  Self-sufficient: it cold-initialises the controller (clocks, reset, pins,
  2x timing mode) and identifies the card itself (CMD0/8, ACMD41, CMD2/3/9/7,
  ACMD6 4-bit), reading the real capacity from the card's CSD. It needs no
  U-Boot state, so it works when EDK2 boots straight from SPI-NOR.
  Data path: PIO through the FIFO, CMD17/CMD18 with auto-stop, CMD12 recovery
  and retries on transient errors. An 8 MB read self-test runs at boot.
  Card clock: 400 kHz for identification, 12 MHz for data (24 MHz source).

  Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/SunxiSdNv.h>
#include <Protocol/DevicePath.h>
#include <Library/DevicePathLib.h>

//
// SMHC0 controller — the SD card slot on the Orange Pi 4 Pro (A733).
//
#define SMHC0_BASE              0x04020000ULL

//
// SMHC register offsets (from the Allwinner SMHC block, cross-checked against
// the SyterKit reg-smhc.h port).
//
#define SMHC_GCTRL              0x00    // global control
#define SMHC_CLKCR              0x04    // clock control
#define SMHC_TMOUT              0x08    // timeout
#define SMHC_WIDTH              0x0C    // bus width
#define SMHC_BLKSZ              0x10    // block size
#define SMHC_BYTECNT            0x14    // byte count
#define SMHC_CMDR               0x18    // command register
#define SMHC_CARG               0x1C    // command argument
#define SMHC_RESP0              0x20
#define SMHC_RESP1              0x24
#define SMHC_RESP2              0x28
#define SMHC_RESP3              0x2C
#define SMHC_IMASK              0x30    // interrupt mask
#define SMHC_MISTA              0x34    // masked interrupt status
#define SMHC_RINT               0x38    // raw interrupt status
#define SMHC_STATUS             0x3C    // status
#define SMHC_FIFO               0x200   // PIO data FIFO window

//
// GCTRL bits
//
#define SMHC_GCTRL_SOFT_RESET   (1U << 0)
#define SMHC_GCTRL_FIFO_RESET   (1U << 1)
#define SMHC_GCTRL_DMA_RESET    (1U << 2)
#define SMHC_GCTRL_ACCESS_BY_AHB (1U << 31)   // PIO mode: FIFO via AHB
#define SMHC_GCTRL_HW_RESET     (SMHC_GCTRL_SOFT_RESET | \
                                 SMHC_GCTRL_FIFO_RESET | \
                                 SMHC_GCTRL_DMA_RESET)

//
// CMDR bits
//
#define SMHC_CMD_RESP_EXPIRE    (1U << 6)
#define SMHC_CMD_LONG_RESPONSE  (1U << 7)
#define SMHC_CMD_CHECK_CRC      (1U << 8)
#define SMHC_CMD_DATA_EXPIRE    (1U << 9)
#define SMHC_CMD_WRITE          (1U << 10)    // 0 = read, 1 = write
#define SMHC_CMD_AUTO_STOP      (1U << 12)    // controller issues CMD12
#define SMHC_CMD_WAIT_PRE_OVER  (1U << 13)
#define SMHC_CMD_START          (1U << 31)

//
// RINT (raw interrupt) bits
//
#define SMHC_RINT_RESP_ERROR        (1U << 1)
#define SMHC_RINT_COMMAND_DONE      (1U << 2)
#define SMHC_RINT_DATA_OVER         (1U << 3)
#define SMHC_RINT_TX_REQUEST        (1U << 4)
#define SMHC_RINT_RX_REQUEST        (1U << 5)
#define SMHC_RINT_RESP_CRC_ERROR    (1U << 6)
#define SMHC_RINT_DATA_CRC_ERROR    (1U << 7)
#define SMHC_RINT_RESP_TIMEOUT      (1U << 8)
#define SMHC_RINT_DATA_TIMEOUT      (1U << 9)
#define SMHC_RINT_AUTO_CMD_DONE     (1U << 14)
// Aggregate of all the error bits worth aborting on.
#define SMHC_RINT_ERROR_MASK        0xbbc2U

//
// STATUS bits
//
#define SMHC_STATUS_FIFO_EMPTY      (1U << 2)
#define SMHC_STATUS_FIFO_FULL       (1U << 3)
#define SMHC_STATUS_CARD_BUSY       (1U << 9)
#define SMHC_STATUS_FIFO_LEVEL(x)   (((x) >> 17) & 0x3FFF)

//
// SD commands we use.
//
#define MMC_CMD_READ_SINGLE_BLOCK   17
#define MMC_CMD_READ_MULTIPLE_BLOCK 18
#define MMC_CMD_WRITE_BLOCK          24
#define MMC_CMD_WRITE_MULTIPLE_BLOCK 25

#define MMC_BLOCK_SIZE              512

//
// Card geometry (probed on the running board).
//
#define SD_LAST_BLOCK              (1000243200ULL - 1ULL)

//
// Bound a single CMD18 burst so BYTECNT and the PIO loop stay sane.
//
#define MAX_BLOCKS_PER_XFER        1024

//
// Spin budgets. These are raw busy-loop counts, not time — generous enough to
// cover a slow card without wedging the boot if something is wrong.
//
#define FIFO_SPIN_LIMIT            10000000U
#define DONE_SPIN_LIMIT            10000000U

#define SUNXI_MMC_SIGNATURE        SIGNATURE_32 ('s', 'm', 'm', 'c')

typedef struct {
  UINT32                      Signature;
  EFI_HANDLE                  Handle;
  EFI_BLOCK_IO_PROTOCOL       BlockIo;
  EFI_BLOCK_IO_MEDIA          Media;
  UINTN                       RegBase;
  BOOLEAN                     HighCapacity;   // SDHC/SDXC: block addressing
  UINT32                      Rca;
} SUNXI_MMC_PRIVATE;

#define SUNXI_MMC_FROM_BLOCKIO(a) \
  BASE_CR (a, SUNXI_MMC_PRIVATE, BlockIo)

//
// A vendor-defined device path so PartitionDxe / the FS stack can hang off us.
//
#pragma pack(1)
typedef struct {
  VENDOR_DEVICE_PATH        Vendor;
  EFI_DEVICE_PATH_PROTOCOL  End;
} SUNXI_MMC_DEVICE_PATH;
#pragma pack()

// {7B9C3E1A-2D4F-4A6B-9C8E-1F0A3B5C7D9E}
#define SUNXI_MMC_DP_GUID \
  { 0x7b9c3e1a, 0x2d4f, 0x4a6b, { 0x9c, 0x8e, 0x1f, 0x0a, 0x3b, 0x5c, 0x7d, 0x9e } }

STATIC SUNXI_MMC_DEVICE_PATH mSunxiMmcDevicePath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP,
      { (UINT8)(sizeof (VENDOR_DEVICE_PATH)),
        (UINT8)((sizeof (VENDOR_DEVICE_PATH)) >> 8) } },
    SUNXI_MMC_DP_GUID
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE,
    { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

STATIC
UINT32
MmcRead (
  IN SUNXI_MMC_PRIVATE  *Priv,
  IN UINTN              Offset
  )
{
  return MmioRead32 (Priv->RegBase + Offset);
}

STATIC
VOID
MmcWrite (
  IN SUNXI_MMC_PRIVATE  *Priv,
  IN UINTN              Offset,
  IN UINT32             Value
  )
{
  MmioWrite32 (Priv->RegBase + Offset, Value);
}

/**
  Read up to MAX_BLOCKS_PER_XFER contiguous blocks via PIO.

  Assumes the controller/card are already initialised and idle. Uses CMD17 for
  a single block and CMD18 (with hardware auto-stop) for a burst.
**/
STATIC
EFI_STATUS
MmcReadBurst (
  IN  SUNXI_MMC_PRIVATE  *Priv,
  IN  UINT64             Lba,
  IN  UINTN              BlockCount,
  OUT UINT32             *Buffer
  )
{
  UINT32  Cmd;
  UINT32  Rint;
  UINT32  Status;
  UINTN   TotalWords;
  UINTN   Word;
  UINT32  Spin;
  BOOLEAN Multi;

  if (BlockCount == 0 || BlockCount > MAX_BLOCKS_PER_XFER) {
    return EFI_INVALID_PARAMETER;
  }
  Multi      = (BOOLEAN)(BlockCount > 1);
  TotalWords = (BlockCount * MMC_BLOCK_SIZE) / sizeof (UINT32);

  //
  // Make sure the FIFO is empty and switch to AHB/PIO access for the data path.
  //
  MmcWrite (Priv, SMHC_GCTRL,
    MmcRead (Priv, SMHC_GCTRL) | SMHC_GCTRL_FIFO_RESET);
  Spin = FIFO_SPIN_LIMIT;
  while ((MmcRead (Priv, SMHC_GCTRL) & SMHC_GCTRL_FIFO_RESET) != 0 &&
         (--Spin) != 0) {
  }
  MmcWrite (Priv, SMHC_GCTRL,
    MmcRead (Priv, SMHC_GCTRL) | SMHC_GCTRL_ACCESS_BY_AHB);

  //
  // Program the transfer and clear any stale interrupt bits.
  //
  MmcWrite (Priv, SMHC_BLKSZ, MMC_BLOCK_SIZE);
  MmcWrite (Priv, SMHC_BYTECNT, (UINT32)(BlockCount * MMC_BLOCK_SIZE));
  MmcWrite (Priv, SMHC_RINT, 0xFFFFFFFF);

  //
  // Issue the read command. Argument is the LBA (high-capacity card).
  //
  MmcWrite (Priv, SMHC_CARG, Priv->HighCapacity ? (UINT32)Lba : (UINT32)(Lba * MMC_BLOCK_SIZE));

  Cmd = (Multi ? MMC_CMD_READ_MULTIPLE_BLOCK : MMC_CMD_READ_SINGLE_BLOCK)
        | SMHC_CMD_RESP_EXPIRE
        | SMHC_CMD_CHECK_CRC
        | SMHC_CMD_DATA_EXPIRE
        | SMHC_CMD_WAIT_PRE_OVER
        | SMHC_CMD_START;
  if (Multi) {
    Cmd |= SMHC_CMD_AUTO_STOP;
  }
  MmcWrite (Priv, SMHC_CMDR, Cmd);

  //
  // Drain the FIFO word by word. The card streams data as soon as the command
  // is accepted; we wait for each word to appear (FIFO not empty) and bail on
  // any error bit.
  //
  for (Word = 0; Word < TotalWords; Word++) {
    Spin = FIFO_SPIN_LIMIT;
    for (;;) {
      Status = MmcRead (Priv, SMHC_STATUS);
      if ((Status & SMHC_STATUS_FIFO_EMPTY) == 0) {
        break;  // data available
      }
      Rint = MmcRead (Priv, SMHC_RINT);
      if ((Rint & SMHC_RINT_ERROR_MASK) != 0) {
        DEBUG ((DEBUG_ERROR,
          "SunxiMmc: read error LBA %lu RINT=0x%08x (draining)\n",
          Lba, Rint));
        return EFI_DEVICE_ERROR;
      }
      if ((--Spin) == 0) {
        DEBUG ((DEBUG_ERROR,
          "SunxiMmc: FIFO timeout LBA %lu word %u/%u STATUS=0x%08x\n",
          Lba, (UINT32)Word, (UINT32)TotalWords, Status));
        return EFI_TIMEOUT;
      }
    }
    Buffer[Word] = MmcRead (Priv, SMHC_FIFO);
  }

  //
  // Wait for the data-complete (and auto-stop, for multi-block) interrupts.
  //
  Spin = DONE_SPIN_LIMIT;
  for (;;) {
    Rint = MmcRead (Priv, SMHC_RINT);
    if ((Rint & SMHC_RINT_ERROR_MASK) != 0) {
      DEBUG ((DEBUG_ERROR,
        "SunxiMmc: post-read error LBA %lu RINT=0x%08x\n", Lba, Rint));
      return EFI_DEVICE_ERROR;
    }
    if ((Rint & SMHC_RINT_DATA_OVER) != 0) {
      if (!Multi || (Rint & SMHC_RINT_AUTO_CMD_DONE) != 0) {
        break;
      }
    }
    if ((--Spin) == 0) {
      DEBUG ((DEBUG_ERROR,
        "SunxiMmc: completion timeout LBA %lu RINT=0x%08x\n", Lba, Rint));
      return EFI_TIMEOUT;
    }
  }

  return EFI_SUCCESS;
}

//
// ---------------------------------------------------------------------------
// Cold initialisation: no U-Boot needed (native SPI boot).
//
// Hardware facts (vendor DT sdmmc@4020000 + sun60iw2 clock/reset tables, used
// as data): SMHC0 module clock CCU 0x0D00 (b31 gate, b26:24 mux 0 = 24 MHz,
// N/M dividers), bus gate 0x0D0C b0, reset 0x0D0C b16, msi-lite1 0x059C b0,
// store AHB gate 0x05C0 b24 and store MBUS gate 0x05E0 b30 (both written
// together with their key values). Pins PF0-PF5 function 2 (sdc0), pull-up;
// card power vmmc = PMIC dc1sw2, regulator-always-on (no PMIC writes here).
// ---------------------------------------------------------------------------
//
#define A733_CCU                 0x02002000UL
#define A733_PIO_PF              (0x02000000UL + 0x80UL + 5UL * 0x80UL)   // bank F
#define A733_PIO_POW_MOD_SEL     0x02000040UL

#define SMHC_RESP0               0x20
#define SMHC_RESP1               0x24
#define SMHC_RESP2               0x28
#define SMHC_RESP3               0x2C
#define SMHC_NTSR                0x5C
#define SMHC_CLKCR_CARD_ON       (1U << 16)
#define SMHC_CMD_SEND_INIT_SEQ   (1U << 15)
#define SMHC_CMD_UPCLK_ONLY      (1U << 21)
#define SMHC_CMD_STOP_ABORT      (1U << 14)
#define SMHC_STATUS_CARD_PRESENT (1U << 8)

//
// Clocking as the vendor driver runs this controller (v5p3x): "2x timing
// mode" (NTSR bit 31), controller divider 0, so card clock = module clock / 2.
// The module clock (CCU 0x0D00) comes from the 24 MHz oscillator via M.
//
#define SD_CCU_IDENT             (BIT31 | 29)   // 24 MHz / 30 = 800 kHz -> 400 kHz card clock
#define SD_CCU_TRANSFER          (BIT31 | 0)    // 24 MHz            -> 12 MHz card clock

STATIC
EFI_STATUS
MmcUpdateClock (
  IN SUNXI_MMC_PRIVATE  *Priv
  )
{
  UINTN  Spin;

  MmcWrite (Priv, SMHC_CMDR, SMHC_CMD_START | SMHC_CMD_UPCLK_ONLY | SMHC_CMD_WAIT_PRE_OVER);
  for (Spin = 0; Spin < 100000; Spin++) {
    if ((MmcRead (Priv, SMHC_CMDR) & SMHC_CMD_START) == 0) {
      MmcWrite (Priv, SMHC_RINT, 0xFFFFFFFF);
      return EFI_SUCCESS;
    }
    MicroSecondDelay (10);
  }
  DEBUG ((DEBUG_ERROR, "SunxiMmc: clock update timed out\n"));
  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
MmcSetClock (
  IN SUNXI_MMC_PRIVATE  *Priv,
  IN UINT32             CcuValue
  )
{
  EFI_STATUS  Status;

  MmcWrite (Priv, SMHC_CLKCR, MmcRead (Priv, SMHC_CLKCR) & ~SMHC_CLKCR_CARD_ON);
  Status = MmcUpdateClock (Priv);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  MmioWrite32 (A733_CCU + 0x0D00, CcuValue);                    // module clock
  MicroSecondDelay (100);
  MmcWrite (Priv, SMHC_CLKCR, MmcRead (Priv, SMHC_CLKCR) & ~0xFFU);   // divider 0
  Status = MmcUpdateClock (Priv);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  MmcWrite (Priv, SMHC_CLKCR, MmcRead (Priv, SMHC_CLKCR) | SMHC_CLKCR_CARD_ON);
  return MmcUpdateClock (Priv);
}

//
// Send one command (no data phase). Flags: SMHC_CMD_RESP_EXPIRE / _LONG_RESPONSE
// / _CHECK_CRC. Resp[0] = bits 127:96 of a long response (RESP3), as in the
// SD specification's register layout.
//
STATIC
EFI_STATUS
MmcCommand (
  IN  SUNXI_MMC_PRIVATE  *Priv,
  IN  UINT32             Index,
  IN  UINT32             Arg,
  IN  UINT32             Flags,
  OUT UINT32             *Resp     OPTIONAL
  )
{
  UINT32  Rint;
  UINTN   Spin;

  MmcWrite (Priv, SMHC_RINT, 0xFFFFFFFF);
  MmcWrite (Priv, SMHC_CARG, Arg);
  MmcWrite (Priv, SMHC_CMDR, SMHC_CMD_START | SMHC_CMD_WAIT_PRE_OVER | Flags | (Index & 0x3F));
  for (Spin = 0; ; Spin++) {
    Rint = MmcRead (Priv, SMHC_RINT);
    if ((Rint & SMHC_RINT_ERROR_MASK) != 0) {
      MmcWrite (Priv, SMHC_RINT, 0xFFFFFFFF);
      return (Rint & SMHC_RINT_RESP_TIMEOUT) ? EFI_TIMEOUT : EFI_DEVICE_ERROR;
    }
    if ((Rint & SMHC_RINT_COMMAND_DONE) != 0) {
      break;
    }
    if (Spin >= 100000) {            // ~1 s
      return EFI_TIMEOUT;
    }
    MicroSecondDelay (10);
  }
  if (Resp != NULL) {
    if ((Flags & SMHC_CMD_LONG_RESPONSE) != 0) {
      Resp[0] = MmcRead (Priv, SMHC_RESP3);
      Resp[1] = MmcRead (Priv, SMHC_RESP2);
      Resp[2] = MmcRead (Priv, SMHC_RESP1);
      Resp[3] = MmcRead (Priv, SMHC_RESP0);
    } else {
      Resp[0] = MmcRead (Priv, SMHC_RESP0);
    }
  }
  MmcWrite (Priv, SMHC_RINT, 0xFFFFFFFF);
  return EFI_SUCCESS;
}

#define R1   (SMHC_CMD_RESP_EXPIRE | SMHC_CMD_CHECK_CRC)
#define R2   (SMHC_CMD_RESP_EXPIRE | SMHC_CMD_LONG_RESPONSE | SMHC_CMD_CHECK_CRC)
#define R3   (SMHC_CMD_RESP_EXPIRE)             // OCR: no CRC

STATIC
EFI_STATUS
SunxiMmcColdInit (
  IN OUT SUNXI_MMC_PRIVATE  *Priv
  )
{
  EFI_STATUS  Status;
  UINT32      Resp[4];
  UINT32      Ocr;
  UINTN       Try;
  BOOLEAN     V2;
  UINT64      Blocks;
  UINTN       Spin;

  //
  // 1. Clocks and reset. Bus gate + reset off, module clock = 24 MHz, then on.
  //
  MmioWrite32 (A733_CCU + 0x05C0, MmioRead32 (A733_CCU + 0x05C0) | 0x010000FF | BIT24);   // store AHB (key)
  MmioWrite32 (A733_CCU + 0x05E0, MmioRead32 (A733_CCU + 0x05E0) | 0x41055800 | BIT30);   // store MBUS (key)
  MmioOr32 (A733_CCU + 0x059C, BIT0);                                                       // msi-lite1
  MmioAnd32 (A733_CCU + 0x0D0C, ~(UINT32)(BIT0 | BIT16));
  MmioWrite32 (A733_CCU + 0x0D00, BIT31);                 // gate on, mux 0 (24 MHz), N = M = 0
  MicroSecondDelay (10);
  MmioOr32 (A733_CCU + 0x0D0C, BIT16);                    // release reset
  MmioOr32 (A733_CCU + 0x0D0C, BIT0);                     // bus gate on
  MicroSecondDelay (10);

  //
  // 2. Pins PF0-PF5 -> function 2 (sdc0) with pull-up. PF6 (card detect) input.
  //
  MmioAndThenOr32 (A733_PIO_PF + 0x00, ~(UINT32)0x0FFFFFFF, 0x00222222);
  MmioAndThenOr32 (A733_PIO_PF + 0x30, ~(UINT32)0x00003FFF, 0x00001555);
  DEBUG ((DEBUG_ERROR, "SunxiMmc: cold init: PF cfg0=%08x pull=%08x dat=%08x pow_mod_sel=%08x\n",
          MmioRead32 (A733_PIO_PF + 0x00), MmioRead32 (A733_PIO_PF + 0x30),
          MmioRead32 (A733_PIO_PF + 0x10), MmioRead32 (A733_PIO_POW_MOD_SEL)));

  //
  // 3. Controller: soft reset, PIO via AHB, no interrupts, max timeouts,
  //    2x timing mode, 1-bit bus, identification clock.
  //
  MmcWrite (Priv, SMHC_GCTRL, SMHC_GCTRL_HW_RESET);
  for (Spin = 0; (MmcRead (Priv, SMHC_GCTRL) & SMHC_GCTRL_HW_RESET) != 0; Spin++) {
    if (Spin > 10000) {
      DEBUG ((DEBUG_ERROR, "SunxiMmc: controller reset timed out\n"));
      return EFI_DEVICE_ERROR;
    }
    MicroSecondDelay (10);
  }
  MmcWrite (Priv, SMHC_GCTRL, SMHC_GCTRL_ACCESS_BY_AHB);
  MmcWrite (Priv, SMHC_IMASK, 0);
  MmcWrite (Priv, SMHC_RINT, 0xFFFFFFFF);
  MmcWrite (Priv, SMHC_TMOUT, 0xFFFFFFFF);
  MmcWrite (Priv, SMHC_NTSR, MmcRead (Priv, SMHC_NTSR) | BIT31);       // 2x timing mode
  MmcWrite (Priv, SMHC_WIDTH, 0);
  Status = MmcSetClock (Priv, SD_CCU_IDENT);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  DEBUG ((DEBUG_ERROR, "SunxiMmc: controller up, STATUS=%08x (card present bit8=%u)\n",
          MmcRead (Priv, SMHC_STATUS), (MmcRead (Priv, SMHC_STATUS) >> 8) & 1));

  //
  // 4. SD identification.
  //
  MmcCommand (Priv, 0, 0, SMHC_CMD_SEND_INIT_SEQ, NULL);        // GO_IDLE (+80 clocks)
  MicroSecondDelay (1000);
  Status = MmcCommand (Priv, 8, 0x1AA, R1, Resp);               // SEND_IF_COND
  V2 = (!EFI_ERROR (Status) && ((Resp[0] & 0xFFF) == 0x1AA));
  for (Try = 0; Try < 1000; Try++) {                            // up to ~1 s
    Status = MmcCommand (Priv, 55, 0, R1, Resp);                // APP_CMD
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "SunxiMmc: no card (CMD55: %r)\n", Status));
      return EFI_NO_MEDIA;
    }
    Status = MmcCommand (Priv, 41, (V2 ? BIT30 : 0) | 0x00FF8000, R3, &Ocr);   // SD_SEND_OP_COND
    if (!EFI_ERROR (Status) && ((Ocr & BIT31) != 0)) {
      break;
    }
    MicroSecondDelay (1000);
  }
  if ((Ocr & BIT31) == 0) {
    DEBUG ((DEBUG_ERROR, "SunxiMmc: card never left busy (OCR=%08x)\n", Ocr));
    return EFI_DEVICE_ERROR;
  }
  Priv->HighCapacity = (BOOLEAN)((Ocr & BIT30) != 0);
  Status = MmcCommand (Priv, 2, 0, R2, Resp);                   // ALL_SEND_CID
  if (EFI_ERROR (Status)) { return Status; }
  Status = MmcCommand (Priv, 3, 0, R1, Resp);                   // SEND_RELATIVE_ADDR
  if (EFI_ERROR (Status)) { return Status; }
  Priv->Rca = Resp[0] & 0xFFFF0000;
  Status = MmcCommand (Priv, 9, Priv->Rca, R2, Resp);           // SEND_CSD
  if (EFI_ERROR (Status)) { return Status; }
  if ((Resp[0] >> 30) == 1) {                                   // CSD 2.0 (SDHC/SDXC)
    UINT32  CSize = ((Resp[1] & 0x3F) << 16) | (Resp[2] >> 16);
    Blocks = ((UINT64)CSize + 1) * 1024;
  } else {                                                      // CSD 1.0 (SDSC)
    UINT32  ReadBlLen = (Resp[1] >> 16) & 0xF;
    UINT32  CSize     = ((Resp[1] & 0x3FF) << 2) | (Resp[2] >> 30);
    UINT32  CSizeMult = (Resp[2] >> 15) & 0x7;
    Blocks = (((UINT64)CSize + 1) << (CSizeMult + 2)) << ReadBlLen;
    Blocks /= MMC_BLOCK_SIZE;
  }
  Status = MmcCommand (Priv, 7, Priv->Rca, R1, Resp);           // SELECT_CARD
  if (EFI_ERROR (Status)) { return Status; }
  for (Spin = 0; (MmcRead (Priv, SMHC_STATUS) & SMHC_STATUS_CARD_BUSY) != 0 && Spin < 100000; Spin++) {
    MicroSecondDelay (10);
  }
  Status = MmcCommand (Priv, 55, Priv->Rca, R1, Resp);
  if (!EFI_ERROR (Status)) {
    Status = MmcCommand (Priv, 6, 2, R1, Resp);                 // SET_BUS_WIDTH 4-bit
  }
  if (!EFI_ERROR (Status)) {
    MmcWrite (Priv, SMHC_WIDTH, 1);
  } else {
    DEBUG ((DEBUG_ERROR, "SunxiMmc: 4-bit bus not accepted (%r), staying 1-bit\n", Status));
  }
  MmcCommand (Priv, 16, MMC_BLOCK_SIZE, R1, Resp);              // SET_BLOCKLEN (SDSC)
  Status = MmcSetClock (Priv, SD_CCU_TRANSFER);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Priv->Media.LastBlock = Blocks - 1;
  DEBUG ((DEBUG_ERROR, "SunxiMmc: card ready: %a, %lu blocks (%lu MB), RCA %04x, %u-bit\n",
          Priv->HighCapacity ? "SDHC/SDXC" : "SDSC", Blocks, Blocks >> 11, Priv->Rca >> 16,
          MmcRead (Priv, SMHC_WIDTH) ? 4 : 1));
  return EFI_SUCCESS;
}

//
// Recover after a failed transfer: stop the card (CMD12, R1b), reset the FIFO
// and DMA state, clear the status bits and wait until the card is idle.
//
STATIC UINTN  mRetries;     // statistics for the self-test / log

STATIC
VOID
MmcRecover (
  IN SUNXI_MMC_PRIVATE  *Priv
  )
{
  UINTN  Spin;

  MmcWrite (Priv, SMHC_GCTRL, MmcRead (Priv, SMHC_GCTRL) | SMHC_GCTRL_FIFO_RESET | SMHC_GCTRL_DMA_RESET);
  for (Spin = 0; (MmcRead (Priv, SMHC_GCTRL) & (SMHC_GCTRL_FIFO_RESET | SMHC_GCTRL_DMA_RESET)) != 0 && Spin < 10000; Spin++) {
    MicroSecondDelay (10);
  }
  MmcWrite (Priv, SMHC_RINT, 0xFFFFFFFF);
  MmcCommand (Priv, 12, 0, R1 | SMHC_CMD_STOP_ABORT, NULL);     // STOP_TRANSMISSION
  for (Spin = 0; (MmcRead (Priv, SMHC_STATUS) & SMHC_STATUS_CARD_BUSY) != 0 && Spin < 100000; Spin++) {
    MicroSecondDelay (10);
  }
  MmcWrite (Priv, SMHC_RINT, 0xFFFFFFFF);
}

//
// A read that survives transient errors: up to 3 attempts of the whole burst,
// then block-by-block, each block with up to 3 attempts.
//
STATIC
EFI_STATUS
MmcReadRetry (
  IN  SUNXI_MMC_PRIVATE  *Priv,
  IN  UINT64             Lba,
  IN  UINTN              Count,
  OUT UINT32             *Buffer
  )
{
  EFI_STATUS  Status;
  UINTN       Try;
  UINTN       Block;

  for (Try = 0; Try < 3; Try++) {
    Status = MmcReadBurst (Priv, Lba, Count, Buffer);
    if (!EFI_ERROR (Status)) {
      return EFI_SUCCESS;
    }
    mRetries++;
    MmcRecover (Priv);
  }
  for (Block = 0; Block < Count; Block++) {
    for (Try = 0; Try < 3; Try++) {
      Status = MmcReadBurst (Priv, Lba + Block, 1, Buffer + Block * (MMC_BLOCK_SIZE / sizeof (UINT32)));
      if (!EFI_ERROR (Status)) {
        break;
      }
      mRetries++;
      MmcRecover (Priv);
    }
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "SunxiMmc: LBA %lu unreadable after retries: %r\n", Lba + Block, Status));
      return Status;
    }
  }
  return EFI_SUCCESS;
}

//
// ---------------------------------------------------------------------------
// The settings window (SUNXI_SD_NV_PROTOCOL).
//
// BlockIo stays read-only. The only sectors this driver will ever write are
// the settings window in the gap before the first partition, and only on a
// card that carries our firmware and has no partition in that gap. The window
// bounds are checked in MmcWriteBurst itself, below every caller.
// ---------------------------------------------------------------------------
//
STATIC_ASSERT (SUNXI_SD_NV_FIRST_SECTOR + SUNXI_SD_NV_SECTORS <= SUNXI_SD_FIRST_PARTITION, "settings window reaches the first partition");

STATIC SUNXI_MMC_PRIVATE  *mNvPriv;

STATIC
EFI_STATUS
MmcWaitReady (
  IN SUNXI_MMC_PRIVATE  *Priv
  )
{
  UINT32      Resp[4];
  UINTN       Ms;
  EFI_STATUS  Status;

  // Programming can take hundreds of ms: wait for DAT0 to be released, then
  // for the card to report "transfer state, ready for data" with no error.
  for (Ms = 0; Ms < 3000; Ms++) {
    if ((MmcRead (Priv, SMHC_STATUS) & SMHC_STATUS_CARD_BUSY) == 0) {
      Status = MmcCommand (Priv, 13, Priv->Rca, R1, Resp);          // SEND_STATUS
      if (!EFI_ERROR (Status)) {
        if ((Resp[0] & 0xFDF90008U) != 0) {
          DEBUG ((DEBUG_ERROR, "SunxiMmc: card status %08x after write\n", Resp[0]));
          return EFI_DEVICE_ERROR;
        }
        if (((Resp[0] >> 9) & 0xF) == 4 && (Resp[0] & BIT8) != 0) {
          return EFI_SUCCESS;
        }
      }
    }
    MicroSecondDelay (1000);
  }
  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
MmcWriteBurst (
  IN SUNXI_MMC_PRIVATE  *Priv,
  IN UINT64             Lba,
  IN UINTN              BlockCount,
  IN CONST UINT32       *Buffer
  )
{
  UINT32   Cmd;
  UINT32   Rint;
  UINTN    TotalWords;
  UINTN    Word;
  UINTN    Us;
  BOOLEAN  Multi;

  if (BlockCount == 0 || BlockCount > SUNXI_SD_NV_MAX_WRITE) {
    return EFI_INVALID_PARAMETER;
  }
  if (Lba < SUNXI_SD_NV_FIRST_SECTOR ||
      Lba + BlockCount > SUNXI_SD_NV_FIRST_SECTOR + SUNXI_SD_NV_SECTORS) {
    DEBUG ((DEBUG_ERROR, "SunxiMmc: REFUSED write outside the settings window (LBA %lu x%u)\n", Lba, (UINT32)BlockCount));
    return EFI_ACCESS_DENIED;
  }
  Multi      = (BOOLEAN)(BlockCount > 1);
  TotalWords = (BlockCount * MMC_BLOCK_SIZE) / sizeof (UINT32);

  MmcWrite (Priv, SMHC_GCTRL, MmcRead (Priv, SMHC_GCTRL) | SMHC_GCTRL_FIFO_RESET);
  for (Us = 0; (MmcRead (Priv, SMHC_GCTRL) & SMHC_GCTRL_FIFO_RESET) != 0 && Us < 100000; Us += 10) {
    MicroSecondDelay (10);
  }
  MmcWrite (Priv, SMHC_GCTRL, MmcRead (Priv, SMHC_GCTRL) | SMHC_GCTRL_ACCESS_BY_AHB);
  MmcWrite (Priv, SMHC_BLKSZ, MMC_BLOCK_SIZE);
  MmcWrite (Priv, SMHC_BYTECNT, (UINT32)(BlockCount * MMC_BLOCK_SIZE));
  MmcWrite (Priv, SMHC_RINT, 0xFFFFFFFF);
  MmcWrite (Priv, SMHC_CARG, Priv->HighCapacity ? (UINT32)Lba : (UINT32)(Lba * MMC_BLOCK_SIZE));

  Cmd = (Multi ? MMC_CMD_WRITE_MULTIPLE_BLOCK : MMC_CMD_WRITE_BLOCK)
        | SMHC_CMD_RESP_EXPIRE | SMHC_CMD_CHECK_CRC | SMHC_CMD_DATA_EXPIRE
        | SMHC_CMD_WRITE | SMHC_CMD_WAIT_PRE_OVER | SMHC_CMD_START;
  if (Multi) {
    Cmd |= SMHC_CMD_AUTO_STOP;
  }
  MmcWrite (Priv, SMHC_CMDR, Cmd);

  for (Word = 0; Word < TotalWords; Word++) {
    for (Us = 0; (MmcRead (Priv, SMHC_STATUS) & SMHC_STATUS_FIFO_FULL) != 0; Us++) {
      Rint = MmcRead (Priv, SMHC_RINT);
      if ((Rint & SMHC_RINT_ERROR_MASK) != 0) {
        DEBUG ((DEBUG_ERROR, "SunxiMmc: write error LBA %lu RINT=0x%08x\n", Lba, Rint));
        return EFI_DEVICE_ERROR;
      }
      if (Us >= 1000000) {
        DEBUG ((DEBUG_ERROR, "SunxiMmc: write FIFO timeout LBA %lu word %u\n", Lba, (UINT32)Word));
        return EFI_TIMEOUT;
      }
      MicroSecondDelay (1);
    }
    MmcWrite (Priv, SMHC_FIFO, Buffer[Word]);
  }

  for (Us = 0; ; Us += 10) {
    Rint = MmcRead (Priv, SMHC_RINT);
    if ((Rint & SMHC_RINT_ERROR_MASK) != 0) {
      DEBUG ((DEBUG_ERROR, "SunxiMmc: post-write error LBA %lu RINT=0x%08x\n", Lba, Rint));
      return EFI_DEVICE_ERROR;
    }
    if ((Rint & SMHC_RINT_DATA_OVER) != 0 && (!Multi || (Rint & SMHC_RINT_AUTO_CMD_DONE) != 0)) {
      break;
    }
    if (Us >= 3000000) {
      DEBUG ((DEBUG_ERROR, "SunxiMmc: write completion timeout LBA %lu RINT=0x%08x\n", Lba, Rint));
      return EFI_TIMEOUT;
    }
    MicroSecondDelay (10);
  }
  MmcWrite (Priv, SMHC_RINT, 0xFFFFFFFF);
  return MmcWaitReady (Priv);
}

STATIC
EFI_STATUS
EFIAPI
SdNvRead (
  IN  SUNXI_SD_NV_PROTOCOL  *This,
  IN  UINT32                Sector,
  IN  UINT32                Count,
  OUT VOID                  *Buffer
  )
{
  if (!This->Usable || mNvPriv == NULL || Buffer == NULL || Count == 0 || Count > MAX_BLOCKS_PER_XFER ||
      Sector >= SUNXI_SD_NV_SECTORS || Count > SUNXI_SD_NV_SECTORS - Sector) {
    return EFI_INVALID_PARAMETER;
  }
  return MmcReadRetry (mNvPriv, (UINT64)SUNXI_SD_NV_FIRST_SECTOR + Sector, Count, (UINT32 *)Buffer);
}

STATIC
EFI_STATUS
EFIAPI
SdNvWrite (
  IN SUNXI_SD_NV_PROTOCOL  *This,
  IN UINT32                Sector,
  IN UINT32                Count,
  IN CONST VOID            *Buffer
  )
{
  STATIC UINT32  Check[SUNXI_SD_NV_MAX_WRITE * MMC_BLOCK_SIZE / sizeof (UINT32)];
  EFI_STATUS     Status;
  UINTN          Try;
  UINT64         Lba;

  if (!This->Usable || mNvPriv == NULL || Buffer == NULL || Count == 0 || Count > SUNXI_SD_NV_MAX_WRITE ||
      Sector >= SUNXI_SD_NV_SECTORS || Count > SUNXI_SD_NV_SECTORS - Sector) {
    return EFI_INVALID_PARAMETER;
  }
  Lba    = (UINT64)SUNXI_SD_NV_FIRST_SECTOR + Sector;
  Status = EFI_DEVICE_ERROR;
  for (Try = 0; Try < 3; Try++) {
    Status = MmcWriteBurst (mNvPriv, Lba, Count, (CONST UINT32 *)Buffer);
    if (Status == EFI_ACCESS_DENIED) {
      return Status;
    }
    if (EFI_ERROR (Status)) {
      MmcRecover (mNvPriv);
      continue;
    }
    Status = MmcReadRetry (mNvPriv, Lba, Count, Check);
    if (!EFI_ERROR (Status) && CompareMem (Check, Buffer, (UINTN)Count * MMC_BLOCK_SIZE) == 0) {
      return EFI_SUCCESS;
    }
    DEBUG ((DEBUG_ERROR, "SunxiMmc: settings write at LBA %lu did not read back (try %u)\n", Lba, (UINT32)Try));
    Status = EFI_DEVICE_ERROR;
  }
  return Status;
}

STATIC SUNXI_SD_NV_PROTOCOL  mSdNv = { FALSE, SdNvRead, SdNvWrite };

/**
  TRUE when the card carries our firmware (Allwinner boot0 at sector 16 or 256)
  and its MBR has no partition below sector 65536, so the window is free.
**/
STATIC
BOOLEAN
MmcSettingsWindowFree (
  IN SUNXI_MMC_PRIVATE  *Priv
  )
{
  STATIC UINT32  Sec[MMC_BLOCK_SIZE / sizeof (UINT32)];
  UINT8          *B;
  UINTN          I;
  UINT32         Start;
  BOOLEAN        Boot0;

  B = (UINT8 *)Sec;
  if (Priv->Media.LastBlock < SUNXI_SD_FIRST_PARTITION) {
    return FALSE;
  }
  if (EFI_ERROR (MmcReadRetry (Priv, 0, 1, Sec)) || B[510] != 0x55 || B[511] != 0xAA) {
    return FALSE;
  }
  for (I = 0; I < 4; I++) {
    UINT8  *E = B + 446 + I * 16;
    Start = E[8] | ((UINT32)E[9] << 8) | ((UINT32)E[10] << 16) | ((UINT32)E[11] << 24);
    if (E[4] == 0xEE) {
      DEBUG ((DEBUG_ERROR, "SunxiMmc: GPT card, settings stay in RAM\n"));
      return FALSE;
    }
    if (E[4] != 0 && Start < SUNXI_SD_FIRST_PARTITION) {
      DEBUG ((DEBUG_ERROR, "SunxiMmc: partition %u starts at sector %u, settings stay in RAM\n", (UINT32)I + 1, Start));
      return FALSE;
    }
  }
  Boot0 = FALSE;
  if (!EFI_ERROR (MmcReadRetry (Priv, 16, 1, Sec)) && CompareMem (B + 4, "eGON.BT0", 8) == 0) {
    Boot0 = TRUE;
  }
  if (!Boot0 && !EFI_ERROR (MmcReadRetry (Priv, 256, 1, Sec)) && CompareMem (B + 4, "eGON.BT0", 8) == 0) {
    Boot0 = TRUE;
  }
  if (!Boot0) {
    DEBUG ((DEBUG_ERROR, "SunxiMmc: not a firmware card, settings stay in RAM\n"));
  }
  return Boot0;
}

STATIC
EFI_STATUS
InstallSdNv (
  VOID
  )
{
  EFI_HANDLE  Handle = NULL;

  return gBS->InstallMultipleProtocolInterfaces (&Handle, &gSunxiSdNvProtocolGuid, &mSdNv, NULL);
}

/**
  EFI_BLOCK_IO_PROTOCOL.ReadBlocks — chunk the request into bursts.
**/
STATIC
EFI_STATUS
EFIAPI
SunxiMmcReadBlocks (
  IN  EFI_BLOCK_IO_PROTOCOL  *This,
  IN  UINT32                 MediaId,
  IN  EFI_LBA                Lba,
  IN  UINTN                  BufferSize,
  OUT VOID                   *Buffer
  )
{
  SUNXI_MMC_PRIVATE  *Priv;
  EFI_STATUS         Status;
  UINTN              Blocks;
  UINTN              Chunk;
  UINT8              *Ptr;

  Priv = SUNXI_MMC_FROM_BLOCKIO (This);

  if (Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  if (BufferSize == 0) {
    return EFI_SUCCESS;
  }
  if ((BufferSize % MMC_BLOCK_SIZE) != 0) {
    return EFI_BAD_BUFFER_SIZE;
  }
  if (MediaId != Priv->Media.MediaId) {
    return EFI_MEDIA_CHANGED;
  }

  Blocks = BufferSize / MMC_BLOCK_SIZE;
  if (Lba > Priv->Media.LastBlock ||
      (Lba + Blocks - 1) > Priv->Media.LastBlock) {
    return EFI_INVALID_PARAMETER;
  }

  Ptr = (UINT8 *)Buffer;
  while (Blocks > 0) {
    Chunk = (Blocks > MAX_BLOCKS_PER_XFER) ? MAX_BLOCKS_PER_XFER : Blocks;
    Status = MmcReadRetry (Priv, (UINT64)Lba, Chunk, (UINT32 *)Ptr);
    if (EFI_ERROR (Status)) {
      return Status;
    }
    Lba    += Chunk;
    Ptr    += Chunk * MMC_BLOCK_SIZE;
    Blocks -= Chunk;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
SunxiMmcWriteBlocks (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN UINT32                 MediaId,
  IN EFI_LBA                Lba,
  IN UINTN                  BufferSize,
  IN VOID                   *Buffer
  )
{
  // Read-only driver — boot files are never written from firmware.
  return EFI_WRITE_PROTECTED;
}

STATIC
EFI_STATUS
EFIAPI
SunxiMmcFlushBlocks (
  IN EFI_BLOCK_IO_PROTOCOL  *This
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
SunxiMmcReset (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN BOOLEAN                ExtendedVerification
  )
{
  // Controller is left in U-Boot's initialised state; nothing to do.
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
SunxiMmcDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS         Status;
  SUNXI_MMC_PRIVATE  *Priv;
  UINT8              *Probe;

  // NOTE: this port runs with PcdDebugPrintErrorLevel = 0x80000000, so ONLY
  // DEBUG_ERROR survives to the serial console. Bring-up/self-test lines use
  // DEBUG_ERROR deliberately (same convention as SunxiUsbDxe) so they show.
  DEBUG ((DEBUG_ERROR, "SunxiMmc: init (SMHC0 @ 0x%lx)\n", (UINT64)SMHC0_BASE));

  Priv = AllocateZeroPool (sizeof (SUNXI_MMC_PRIVATE));
  if (Priv == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Priv->Signature = SUNXI_MMC_SIGNATURE;
  Priv->RegBase   = (UINTN)SMHC0_BASE;

  Priv->Media.MediaId          = 0;
  Priv->Media.RemovableMedia   = TRUE;
  Priv->Media.MediaPresent     = TRUE;
  Priv->Media.LogicalPartition = FALSE;
  Priv->Media.ReadOnly         = TRUE;
  Priv->Media.WriteCaching     = FALSE;
  Priv->Media.BlockSize        = MMC_BLOCK_SIZE;
  Priv->Media.IoAlign          = 4;
  Priv->Media.LastBlock        = SD_LAST_BLOCK;

  Priv->BlockIo.Revision    = EFI_BLOCK_IO_PROTOCOL_REVISION;
  Priv->BlockIo.Media       = &Priv->Media;
  Priv->BlockIo.Reset       = SunxiMmcReset;
  Priv->BlockIo.ReadBlocks  = SunxiMmcReadBlocks;
  Priv->BlockIo.WriteBlocks = SunxiMmcWriteBlocks;
  Priv->BlockIo.FlushBlocks = SunxiMmcFlushBlocks;

  //
  // Identify the card ourselves (no dependence on what U-Boot left behind):
  // this also gives the real capacity from the card's CSD.
  //
  Status = SunxiMmcColdInit (Priv);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SunxiMmc: no usable SD card (%r)\n", Status));
    FreePool (Priv);
    // Stay loaded and say "no settings window", so the variable store driver
    // (which waits for this protocol) starts RAM-only instead of never.
    return InstallSdNv ();
  }

  //
  // Self-test: read LBA 0 and confirm the MBR boot signature (0x55AA).
  // This proves we can actually pull data off the SD before we install the
  // protocol the rest of the boot path will rely on.
  //
  Probe = AllocateZeroPool (MMC_BLOCK_SIZE);
  if (Probe == NULL) {
    FreePool (Priv);
    return EFI_OUT_OF_RESOURCES;
  }
  Status = MmcReadBurst (Priv, 0, 1, (UINT32 *)Probe);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SunxiMmc: block-0 self-test FAILED: %r\n", Status));
    FreePool (Probe);
    FreePool (Priv);
    return InstallSdNv ();
  }
  DEBUG ((DEBUG_ERROR,
    "SunxiMmc: block-0 read OK — MBR sig=0x%02x%02x (expect 0x55AA), "
    "bytes[0..3]=%02x %02x %02x %02x\n",
    Probe[511], Probe[510], Probe[0], Probe[1], Probe[2], Probe[3]));
  if (!(Probe[510] == 0x55 && Probe[511] == 0xAA)) {
    DEBUG ((DEBUG_ERROR,
      "SunxiMmc: MBR signature mismatch — continuing anyway\n"));
  }
  FreePool (Probe);

  //
  // Read self-test: 8 MB from the start of the card, reported on serial, so
  // timing problems show up on every boot without needing the OS.
  //
  {
    UINT32      *Buf = AllocatePool (MAX_BLOCKS_PER_XFER * MMC_BLOCK_SIZE);
    UINTN       Done;
    EFI_STATUS  TestStatus = EFI_SUCCESS;

    if (Buf != NULL) {
      mRetries = 0;
      for (Done = 0; Done < 16384 && !EFI_ERROR (TestStatus); Done += MAX_BLOCKS_PER_XFER) {
        TestStatus = MmcReadRetry (Priv, Done, MAX_BLOCKS_PER_XFER, Buf);
      }
      DEBUG ((DEBUG_ERROR, "SunxiMmc: self-test 8 MB read: %r, %u retries\n", TestStatus, (UINT32)mRetries));
      FreePool (Buf);
    }
  }

  //
  // Publish BlockIo + a device path so PartitionDxe can enumerate p1.
  //
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Priv->Handle,
                  &gEfiDevicePathProtocolGuid, &mSunxiMmcDevicePath,
                  &gEfiBlockIoProtocolGuid,    &Priv->BlockIo,
                  NULL);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SunxiMmc: InstallMultipleProtocolInterfaces: %r\n",
      Status));
    FreePool (Priv);
    return Status;
  }

  DEBUG ((DEBUG_ERROR, "SunxiMmc: BlockIo installed (handle %p)\n",
    Priv->Handle));

  mNvPriv      = Priv;
  mSdNv.Usable = MmcSettingsWindowFree (Priv);
  DEBUG ((DEBUG_ERROR, "SunxiMmc: settings window (sectors %u-%u): %a\n", SUNXI_SD_NV_FIRST_SECTOR,
          SUNXI_SD_NV_FIRST_SECTOR + SUNXI_SD_NV_SECTORS - 1, mSdNv.Usable ? "usable" : "not used"));
  return InstallSdNv ();
}
