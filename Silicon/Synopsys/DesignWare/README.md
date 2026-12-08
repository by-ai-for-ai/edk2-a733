# Synopsys DesignWare (imported)

`Drivers/DwcEqosSnpDxe/` (Synopsys DesignWare Ethernet Quality-of-Service UEFI SNP driver) and
`Include/Protocol/DwcEqosPlatformDevice.h` are imported from
[edk2-porting/edk2-rk3588](https://github.com/edk2-porting/edk2-rk3588) at commit `2f3f8265590f`,
path `edk2-rockchip/Silicon/Synopsys/DesignWare/`.

Copyright (c) 2025 Mario Bălănică, (c) 2022 Jared McNeill. Licence: BSD-2-Clause-Patent (every file's SPDX header),
the same as edk2-a733. `DesignWarePkg.dec` is trimmed to the one protocol we use.

**Local changes** (nothing else is modified):
- `EqosUtil.c` `EqosIdentify()` also accepts Synopsys version 0x53 (the A733's GMAC0 reports 0x2053).
- `Eqos.h` `EQOS_RX_DESC_COUNT` 2 -> 256 (one slot is always withheld, since the tail pointer is set to the
  descriptor just re-armed).
- `EqosUtil.c`: DMA channel 0 TX/RX burst length set explicitly (PBL 8, x8 = 64 beats), and the RX queue's
  hardware flow control enabled (EHFC with RFA/RFD thresholds) so the MAC sends PAUSE before the RX FIFO
  overflows. Both match what Linux programs on the A733.
- Together with a 256 KiB `PcdHttpTransferBufferSize` in the board DSC these took a 100 MB HTTP download on the
  Cubie A7A from 6.6 % TCP retransmissions (and an occasional 20 s stall) to zero. See
  `research/boards/radxa-cubie-a7a/a7a-http-2026-12-08.txt`.

The A733 board glue (clocks, pins, PHY reset, MAC address) is ours: `Silicon/Allwinner/A733Pkg/Drivers/SunxiGmacPlatformDxe/`.
