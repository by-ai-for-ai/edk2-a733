/** @file
  Allwinner A733 GPIO output helper. See Include/Library/A733GpioLib.h for the
  register layout and where it was verified.

  Copyright (c) 2026, by-ai-for-ai contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/IoLib.h>
#include <Library/A733GpioLib.h>

#define A733_PIO_BASE        0x02000000UL
#define A733_RPIO_BASE       0x07025000UL
#define A733_PIO_DAT_OFFSET  0x10

STATIC
EFI_STATUS
A733GpioBankBase (
  IN  CONST A733_PIN  *Pin,
  OUT UINTN           *Base
  )
{
  if ((Pin == NULL) || !Pin->Present) {
    return EFI_NOT_FOUND;
  }
  if (Pin->Num > 31) {
    return EFI_INVALID_PARAMETER;
  }
  if ((Pin->Bank >= 'B') && (Pin->Bank <= 'K')) {
    *Base = A733_PIO_BASE + 0x80 + (UINTN)(Pin->Bank - 'A') * 0x80;
  } else if ((Pin->Bank == 'L') || (Pin->Bank == 'M')) {
    *Base = A733_RPIO_BASE + (UINTN)(Pin->Bank - 'L') * 0x30;
  } else {
    return EFI_INVALID_PARAMETER;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
A733GpioSetLevel (
  IN CONST A733_PIN  *Pin,
  IN UINT8           Level
  )
{
  UINTN       Base;
  EFI_STATUS  Status;

  Status = A733GpioBankBase (Pin, &Base);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (Level != 0) {
    MmioOr32 (Base + A733_PIO_DAT_OFFSET, (UINT32)1 << Pin->Num);
  } else {
    MmioAnd32 (Base + A733_PIO_DAT_OFFSET, ~((UINT32)1 << Pin->Num));
  }
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
A733GpioSetOutput (
  IN CONST A733_PIN  *Pin,
  IN UINT8           Level
  )
{
  UINTN       Base;
  UINTN       Cfg;
  UINTN       Shift;
  EFI_STATUS  Status;

  Status = A733GpioSetLevel (Pin, Level);         // data first: no glitch
  if (EFI_ERROR (Status)) {
    return Status;
  }
  A733GpioBankBase (Pin, &Base);
  Cfg   = Base + (Pin->Num / 8) * 4;
  Shift = (Pin->Num % 8) * 4;
  MmioWrite32 (Cfg, (MmioRead32 (Cfg) & ~((UINT32)0xF << Shift)) | ((UINT32)1 << Shift));   // 1 = output
  return EFI_SUCCESS;
}
