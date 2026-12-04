/** @file
  Minimal GPIO output helper for the Allwinner A733 (sun60iw2) pin controllers.

  Register layout (verified against the BSP pinctrl driver tables, 2026-12-03):
    - Main PIO @ 0x02000000 ("HW_TYPE_4", and "HW_TYPE_10" on B-version silicon):
      bank X at 0x80 + (X - 'A') * 0x80; CFG0..3 at +0x00..+0x0C (4 bits per pin,
      8 pins per register); DAT at +0x10. B-version silicon adds set/clear registers
      but keeps DAT at +0x10, so read-modify-write on DAT works on both.
      e.g. PB = 0x02000100, PD = 0x02000200, PF = 0x02000300.
    - R_PIO @ 0x07025000 ("HW_TYPE_1"): bank L at +0x00, bank M at +0x30 (stride 0x30);
      CFG at +0x00.., DAT at +0x10.

  Copyright (c) 2026, by-ai-for-ai contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef A733_GPIO_LIB_H_
#define A733_GPIO_LIB_H_

#include <Uefi.h>

///
/// One board pin. Bank is the ASCII letter ('B'..'K' main PIO, 'L'/'M' R_PIO).
/// Level is the electrical level that means "on" for this pin's job (e.g. 0 for an
/// active-low VBUS enable, 0 for "PERST# asserted"). Present = FALSE means the board
/// does not wire this function; users must then skip it entirely.
///
typedef struct {
  BOOLEAN  Present;
  CHAR8    Bank;
  UINT8    Num;
  UINT8    Level;
} A733_PIN;

#define A733_PIN_NONE           { FALSE, 0, 0, 0 }
#define A733_PIN_DEF(B, N, L)   { TRUE, (B), (N), (L) }

/**
  Drive Pin to Level as a GPIO output: the data bit is written first, then the pin
  is switched to output mode, so the pin never glitches to the opposite level.

  @retval EFI_SUCCESS            Pin driven.
  @retval EFI_NOT_FOUND          Pin->Present is FALSE (nothing written).
  @retval EFI_INVALID_PARAMETER  Bank or pin number outside the A733's banks.
**/
EFI_STATUS
EFIAPI
A733GpioSetOutput (
  IN CONST A733_PIN  *Pin,
  IN UINT8           Level
  );

/**
  Set only the data bit of a pin that is already an output (e.g. release PERST#).
**/
EFI_STATUS
EFIAPI
A733GpioSetLevel (
  IN CONST A733_PIN  *Pin,
  IN UINT8           Level
  );

#endif
