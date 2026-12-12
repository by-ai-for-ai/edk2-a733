// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  AIC8800D80: the SDIO transport (function 1, V3 register map), on top of the SMHC1 host code in AicSdio.c.
  Moved here unchanged from AicChip.c when the chip layer was made bus-independent.
**/

#include "Aic8800Dxe.h"

STATIC UINTN  mOtherInts;

STATIC
VOID
SdioInterfaceSetup (
  VOID
  )
{
  AicCmd52 (0, 0xF2, TRUE, 0x7F, NULL);
  AicCmd52 (1, AIC_F1_BYTE_EN, TRUE, 1, NULL);
  AicCmd52 (1, AIC_F1_WAKEUP, TRUE, AIC_WAKEUP_VALUE, NULL);
}

STATIC
EFI_STATUS
SdioUp (
  IN UINTN  Speed
  )
{
  EFI_STATUS  Status;
  UINTN       I;

  Status = AicSdioInit ();
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Aic8800: SDIO bring-up failed: %r\n", Status));
    return Status;
  }

  Speed = AicSdioSetSpeed (Speed);
  DEBUG ((DEBUG_ERROR, "Aic8800: SDIO card clock %a\n", (Speed == 2) ? "50 MHz (high speed)" : (Speed == 1) ? "25 MHz" : "12 MHz"));

  SdioInterfaceSetup ();
  AicCmd52 (1, AIC_F1_INT_ENABLE, TRUE, AIC_INTS_ENABLED, NULL);
  for (I = 0; (I < 100) && ((AicRd52 (1, AIC_F1_SLEEP) & 0x10) == 0); I++) {
    MicroSecondDelay (10000);
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
SdioStarted (
  VOID
  )
{
  SdioInterfaceSetup ();
  MicroSecondDelay (5000);
  AicCmd52 (0, 0x04, TRUE, AIC_INTS_ENABLED, NULL);
  AicCmd52 (1, AIC_F1_INT_ENABLE, TRUE, AIC_INTS_ENABLED, NULL);
  return EFI_SUCCESS;
}

STATIC
BOOLEAN
SdioCommandRoom (
  VOID
  )
{
  return (BOOLEAN)(AicRd52 (1, AIC_F1_FLOW) != 0);
}

//
// Data only goes out while the chip has more than 2 free buffers (vendor DATA_FLOW_CTRL_THRESH); each frame takes
// one. Commands keep the last two.
//
STATIC
BOOLEAN
SdioDataRoom (
  VOID
  )
{
  return (BOOLEAN)(AicRd52 (1, AIC_F1_FLOW) > 2);
}

STATIC
EFI_STATUS
SdioSend (
  IN UINT8    *Frame,
  IN UINT32   Len,
  IN BOOLEAN  Command
  )
{
  return AicCmd53 (1, AIC_F1_WR_FIFO, TRUE, (UINT32 *)Frame, Len);
}

STATIC
AIC_RECV_RESULT
SdioRecv (
  OUT UINT32  *Buffer,
  IN  UINT32  Max,
  OUT UINT32  *Bytes,
  IN  UINTN   WaitMs,
  IN  BOOLEAN ForMessage
  )
{
  UINT8  V;

  V = AicRd52 (1, AIC_F1_MISC_INT);
  if (V == 0) {
    return AicRecvNothing;
  }

  if ((V & 0x80) != 0) {
    //
    // "Other interrupt": clear bit 0 of reg 0x01 (vendor handler). Bounded like every other path: if the flag
    // does not clear, the caller's timeout ends the wait rather than spinning at TPL_CALLBACK.
    //
    AicCmd52 (1, AIC_F1_SLEEP, TRUE, (UINT8)(AicRd52 (1, AIC_F1_SLEEP) & ~1), NULL);
    if ((++mOtherInts & 0x3FF) == 1) {
      DEBUG ((DEBUG_INFO, "Aic8800: other-interrupt status %02x (%u so far)\n", V, mOtherInts));
    }

    return AicRecvNothing;
  }

  if ((V == 120) || ((V | 8) == 127)) {
    *Bytes = (UINT32)AicRd52 (1, AIC_F1_BYTE_LEN);
    if ((*Bytes == 0) || (*Bytes > 128)) {
      DEBUG ((DEBUG_ERROR, "Aic8800: byte-mode length %u units rejected\n", *Bytes));
      return AicRecvError;
    }

    *Bytes *= 4;
  } else if ((V | 8) > 120) {
    *Bytes = (V & 0x07) * AIC_BLOCK;
  } else {
    *Bytes = (V & 0x7F) * AIC_BLOCK;
  }

  if ((*Bytes == 0) || (*Bytes > Max)) {
    DEBUG ((DEBUG_ERROR, "Aic8800: receive status %02x (%u bytes) ignored\n", V, *Bytes));
    return AicRecvError;
  }

  if (EFI_ERROR (AicCmd53 (1, AIC_F1_RD_FIFO, FALSE, Buffer, *Bytes))) {
    return AicRecvError;
  }

  return AicRecvData;
}

CONST AIC_TRANSPORT  gAicSdioBus = {
  "SDIO",
  L"aic8800d80",      // FwDir
  TRUE,               // BlockFramed
  TRUE,               // RxDataAligned
  200,                // PollGapUs
  100000,             // IdleGapNs: one CMD52 at most every 100 us
  SdioUp,
  SdioStarted,
  SdioCommandRoom,
  SdioDataRoom,
  SdioSend,
  SdioRecv,
  NULL                // Reset: AicChipResetPulse pulses the reset line itself
};
