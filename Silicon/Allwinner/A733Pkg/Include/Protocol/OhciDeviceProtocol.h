/** @file
  OHCI device protocol: one instance per memory-mapped OHCI controller, consumed by OhciDxe.
  Interface as in edk2-rk3588 (BSD-2-Clause-Patent); A733 uses its own GUID.

  Copyright (c) 2026, by-ai-for-ai contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef OHCI_DEVICE_PROTOCOL_H_
#define OHCI_DEVICE_PROTOCOL_H_

typedef struct {
  UINT32    BaseAddress;
} OHCI_DEVICE_PROTOCOL;

extern EFI_GUID  gOhciDeviceProtocolGuid;

#endif
