/** @file
  ByaiGfxLib: the display side of the firmware's graphical screens. Opens the screen (Graphics Output Protocol),
  keeps the RAM surface ByaiUi draws into, copies what changed to the display, and writes plain text to the
  serial terminals only, so a screen drawn here is never painted over by the text console.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef BYAI_GFX_LIB_H_
#define BYAI_GFX_LIB_H_

#include <Uefi.h>
#include <Library/ByaiUi.h>

/**
  Open the display for graphical screens. EFI_UNSUPPORTED when there is no usable display (none, or smaller than
  1280x720): the caller then stays in text mode.
**/
EFI_STATUS
EFIAPI
ByaiGfxOpen (
  OUT BYAI_SURFACE    **Surface,
  OUT BYAI_UI_CHROME  *Chrome
  );

/**
  The opening transition, first half: the boot artwork, then light blooming out of its chip until the screen is
  white. Does nothing (and returns FALSE) when the firmware has no artwork. The caller then draws its first
  screen into the surface and calls ByaiGfxIntroIn, which fades the white into it.
  The artwork is held for HoldMs milliseconds before the bloom starts; any key ends the hold early (the key is
  used up, so it does not also act on the menu).
**/
BOOLEAN
EFIAPI
ByaiGfxIntroOut (
  IN UINTN  HoldMs
  );

VOID
EFIAPI
ByaiGfxIntroIn (
  VOID
  );

/**
  The way out, before handing the display to a boot loader or an operating system: the screen fades up to white,
  the white fades down to black, and the surface is freed with the text console cleared (as ByaiGfxClose (TRUE)).
**/
VOID
EFIAPI
ByaiGfxOutro (
  VOID
  );

/**
  Copy the part of the surface that changed since the last call to the display.
**/
VOID
EFIAPI
ByaiGfxPresent (
  VOID
  );

/**
  Free the surface. Clear = TRUE also clears the text console, for handing the screen to a text program; FALSE
  leaves the last picture up, for handing over to another graphical program without a black flash.
**/
VOID
EFIAPI
ByaiGfxClose (
  IN BOOLEAN  Clear
  );

/**
  Write text to every serial terminal (not to the display). With no terminal at all, nothing is written.
**/
VOID
EFIAPI
ByaiGfxSerialWrite (
  IN CONST CHAR16  *Text
  );

VOID
EFIAPI
ByaiGfxSerialAttribute (
  IN UINTN  Attribute
  );

/**
  Save what is on the display now as a 24-bit BMP named Name in the root of the volume ImageHandle was loaded
  from (for checking the screens on a board nobody is looking at). EFI_NOT_FOUND: not loaded from a volume.
**/
EFI_STATUS
EFIAPI
ByaiGfxScreenshot (
  IN EFI_HANDLE    ImageHandle,
  IN CONST CHAR16  *Name
  );

#endif
