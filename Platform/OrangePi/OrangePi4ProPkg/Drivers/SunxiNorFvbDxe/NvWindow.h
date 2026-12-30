/** @file
  State of the variable window in the SPI-NOR after a power loss, and how to finish what was interrupted.

  Pure logic over a RAM copy of the window plus two flash operations, so it is host-tested with a simulated flash.

  The window holds the variable volume, the fault-tolerant-write working area and the spare area, in that order.

  Copyright (c) 2026, carpi-os contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef NV_WINDOW_H_
#define NV_WINDOW_H_

#include <Uefi.h>
#include <Pi/PiFirmwareVolume.h>

typedef struct _NV_WINDOW NV_WINDOW;

///
/// Both keep the RAM copy equal to the flash when they succeed. Programming only clears bits.
///
typedef EFI_STATUS (*NV_WINDOW_ERASE) (IN EFI_LBA  Lba);
typedef EFI_STATUS (*NV_WINDOW_PROGRAM) (IN UINTN  Off, IN CONST UINT8  *Data, IN UINTN  Len);

struct _NV_WINDOW {
  UINT8                   *Base;           ///< RAM copy of the window
  UINT32                  BlockSize;
  UINT32                  Blocks;
  UINT32                  VariableSize;    ///< variable volume, also the size of its copy in the spare area
  UINT32                  WorkingSize;
  EFI_FVB_ATTRIBUTES_2    Attributes;      ///< for the volume header
  NV_WINDOW_ERASE         Erase;
  NV_WINDOW_PROGRAM       Program;
};

typedef enum {
  NvWindowGood,          ///< the variable volume has a valid header
  NvWindowRestore,       ///< no valid header, but a complete copy of the volume sits in the spare area
  NvWindowFormat,        ///< blank, or our own with nothing left to restore
  NvWindowForeign        ///< not provably ours: must not be erased
} NV_WINDOW_STATE;

NV_WINDOW_STATE
NvWindowClassify (
  IN CONST NV_WINDOW  *Window
  );

/**
  Copy the volume in the spare area back. The spare area is only read, and the header that makes the volume valid is
  written last, so after another power loss NvWindowClassify gives NvWindowRestore again.
**/
EFI_STATUS
NvWindowDoRestore (
  IN CONST NV_WINDOW  *Window
  );

/**
  Write an empty variable volume and erase the rest. Call only for NvWindowFormat. At every step the window stays
  recognisable as ours, so after another power loss NvWindowClassify gives NvWindowFormat again.
**/
EFI_STATUS
NvWindowDoFormat (
  IN CONST NV_WINDOW  *Window
  );

#endif
