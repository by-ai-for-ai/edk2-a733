# Licensing

What is in this repository and in its releases, who wrote it, and under which licence. Audited 2026-11-29.

## This repository

| What | Licence | Notes |
|---|---|---|
| Firmware source (`Platform/`, `Silicon/`), tools, scripts | **BSD-2-Clause-Patent** ([LICENSE](LICENSE)) | Original work, the same licence as upstream TianoCore EDK2. Every source file carries an SPDX header (26 were added on 2026-11-30, when an audit found them missing). |
| Boot artwork (`Platform/.../Drivers/OrangePiLogoDxe/Logo.bmp`) | © Jacob George ([by-ai-for-ai.com](https://by-ai-for-ai.com)), used with permission | Original work made for this project. |
| Research notes, register facts (`research/`, the wiki) | BSD-2-Clause-Patent | Facts measured on our own board. No vendor documents, datasheets or schematics are copied here; the wiki links to the official ones. |

**How vendor GPL sources were used.** The vendor U-Boot and Linux BSP sources (Orange Pi's kernel, and
[alexcaoys/allwinner-bsp](https://github.com/alexcaoys/allwinner-bsp)) were read for hardware facts: register addresses,
bit meanings, the order of initialisation steps, and register/value tables. These facts are used as data in our own
code; no vendor functions, code structure or comments were copied. Files that contain register/value tables or init
sequences obtained this way say so in their header and name the source file:

- `Drivers/SunxiUsbDxe/Combo0UsbTables.h` and `SunxiUsbDxe.c`: USB3 combo-PHY register/value tables
- `Drivers/SunxiPcieDxe/SunxiPcieDxe.c`: PCIe combo-PHY and root-complex bring-up sequence
- `Drivers/SunxiHdmiDxe/SunxiHdmiDxe.c`: HDMI PHY/PLL values (mostly measured live on the board), DDC register layout and timing
- `Library/A733HdmiModeLib/A733HdmiModeLib.c`: HDMI PLL register layout (`phy_top.c`) and Synopsys PHY register values (`phy_snps.c`); the PLL solver is our own
- `Drivers/SunxiRegDumpDxe/SunxiRegDumpDxe.c`: a diagnostic driver, same PCIe sequence

Register values are facts about the hardware; we document their origin so readers can judge for themselves.

## Firmware releases (`release/vX.Y`)

| File | Source | Licence |
|---|---|---|
| `ORANGEPI4PRO_EFI.fd` | built from this repository and upstream [TianoCore EDK2](https://github.com/tianocore/edk2) | BSD-2-Clause-Patent |
| `stub.bin` | assembled from `tools/spi-release/stub.S` | BSD-2-Clause-Patent |
| `install.sh`, `restore.sh`, `flash-spi.sh`, `mkpackage.py` | this repository | BSD-2-Clause-Patent |

**The kits contain no vendor binaries.** boot0, ATF/BL31, the SCP firmware and its device tree stay on the board or come
from the user's own Orange Pi image; `install.sh` checks them against pinned SHA-256s.

## Ubuntu images

The images are **unofficial**: "Ubuntu 26.04 for Orange Pi 4 Pro (EDK2)". They are not made, endorsed or supported by
Canonical, Orange Pi (Shenzhen Xunlong) or Allwinner. Ubuntu is a trademark of Canonical Ltd.; Orange Pi and Allwinner
are trademarks of their owners.

| Part | Source | Licence |
|---|---|---|
| Ubuntu packages | the Ubuntu archive (`ports.ubuntu.com`), unmodified | each package's own licence; see `/usr/share/doc/*/copyright` in the image |
| Linux kernel 5.15.147-sun60iw2 and its modules | [orangepi-xunlong/linux-orangepi](https://github.com/orangepi-xunlong/linux-orangepi), branch `orange-pi-5.15-sun60iw2`, commit `3de7a14a69f9e1fcbfec914c972a5398f0abd6d9`, **unmodified**, built with the published `.config` | **GPL-2.0**. The exact source and `.config` are attached to every image release (see below). |
| Device tree `a733.dtb` | Orange Pi's `sun60i-a733-orangepi-4-pro.dts` from the same commit **with two edits**: PCIe slot power (`power-gpios`, PL3) enabled, and UFS left disabled (no module fitted; probing it cost ~35 s per boot) | GPL-2.0+ or MIT (the file's own dual licence). The edits are published as `0001-orangepi-4-pro-dts-edk2-a733.patch`; applied to the source they rebuild the shipped DTB exactly. |
| Board scripts (`a733-*`, the dispatcher hook) | `scripts/image/rootfs/` in this repository | BSD-2-Clause-Patent |
| GRUB | the Ubuntu `grub-efi-arm64-bin` package | GPL-3.0 (source: the Ubuntu archive) |

### Not in the images: fetched on first boot

The AIC8800 WiFi/Bluetooth firmware's redistribution terms are unresolved upstream, so **we do not ship it**, and we do
not ship Orange Pi's `hciattach_opi` helper either. On first boot `a733-wifi-firmware` downloads both from Orange Pi's
own public repositories at pinned commits and checks every file against a pinned SHA-256:

- firmware: `https://github.com/orangepi-xunlong/firmware/raw/dc163b0ed2e0272d9ee31977a0e0a04884f0ae61/aic8800d80/<file>`
  (8 files, listed with their checksums in `scripts/image/rootfs/a733-wifi-firmware`)
- `https://github.com/orangepi-xunlong/orangepi-build/raw/7f24222b928eab94780f2af03289ce527e07241e/external/packages/blobs/bt/hciattach/hciattach_opi_arm64`

Without a network the user can copy the same files into the `aic8800d80` folder on the image's `UBUNTU-EFI` partition;
they are installed from there and checked against the same checksums.

### GPL source for the kernel

Each image release carries, as release assets:

- `linux-orangepi-5.15-sun60iw2-3de7a14a.tar.xz`: the complete kernel source the binaries were built from
- `config-5.15.147-sun60iw2`: the exact build configuration
- `0001-orangepi-4-pro-dts-edk2-a733.patch`: our two edits to the board device tree

Build: `make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- O=out olddefconfig Image modules` with that config as
`out/.config` (see `scripts/ubuntu/kernel-a733.md`).
