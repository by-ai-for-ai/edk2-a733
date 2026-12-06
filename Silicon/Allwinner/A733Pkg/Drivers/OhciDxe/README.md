# OhciDxe - USB 1.1 (OHCI) host controller driver

Imported unchanged in logic from **edk2-porting/edk2-rk3588**, `edk2-rockchip/Silicon/Rockchip/Drivers/OhciDxe`,
commit `49dbee8d7cf0f55ccc7a26975bebfd92f0e09e70` (Copyright (c) 2025 Mario Bălănică; Copyright (c) 2013-2016 Intel Corporation;
SPDX-License-Identifier: BSD-2-Clause-Patent - the same licence as this repository). Thank you.

Changes for the A733: the INF uses A733Pkg.dec instead of RockchipPkg.dec and drops the unused RockchipPlatformLib;
`gOhciDeviceProtocolGuid` is declared by A733Pkg with its own GUID. SunxiUsbDxe installs one OHCI_DEVICE_PROTOCOL per
OHCI companion (OHCI0 0x04101400, OHCI1 0x04200400). DMA goes through NonCoherentDmaLib limited to 32-bit addresses.

Why: EDK2 (MdeModulePkg) has no OHCI driver. Low/full-speed devices (most keyboards and mice) on a USB2-only port are
handed by EHCI to its OHCI companion; without OHCI they never enumerate (Radxa Cubie A7A, 2026-12-06).
