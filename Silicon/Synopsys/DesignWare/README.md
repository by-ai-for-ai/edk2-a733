# Synopsys DesignWare (imported)

`Drivers/DwcEqosSnpDxe/` (Synopsys DesignWare Ethernet Quality-of-Service UEFI SNP driver) and
`Include/Protocol/DwcEqosPlatformDevice.h` are imported from
[edk2-porting/edk2-rk3588](https://github.com/edk2-porting/edk2-rk3588) at commit `2f3f8265590f`,
path `edk2-rockchip/Silicon/Synopsys/DesignWare/`.

Copyright (c) 2025 Mario Bălănică, (c) 2022 Jared McNeill. Licence: BSD-2-Clause-Patent (every file's SPDX header),
the same as edk2-a733. `DesignWarePkg.dec` is trimmed to the one protocol we use.

**Local change:** `EqosUtil.c` `EqosIdentify()` also accepts Synopsys version 0x53 (the A733's GMAC0 reports
0x2053). Nothing else is modified.

The A733 board glue (clocks, pins, PHY reset, MAC address) is ours: `Silicon/Allwinner/A733Pkg/Drivers/SunxiGmacPlatformDxe/`.
