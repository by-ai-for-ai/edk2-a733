# EDK2 UEFI for the Orange Pi 4 Pro (Allwinner A733): SPI release v0.6.5

> **New in v0.6.5:** the firmware hands the **NPU** its 512 KB SRAM at boot, as Orange Pi's U-Boot does. Before, the
> SRAM stayed mapped to the CPU and every NPU job hung, under Orange Pi's own NPU driver on 5.15 and under mainline
> etnaviv on Linux 6.18. With v0.6.5 Orange Pi's NPU samples run through this firmware (ShuffleNetV2: 2.9 ms).
>
> **Since v0.6.4:** Setup's front page has **Device Manager, Boot Manager and Boot Maintenance Manager** (before, it
> showed only Language, Continue and Reset). Boot Manager lists every boot option, including "SD card (N GB)". The
> flash tools now also work on Linux 6.18, which reports the SPI-NOR with 4 KB erase blocks instead of 64 KB.
>
> **Since v0.6.2:** the firmware switches on the Ethernet PHY's power (AXP8191 DC1SW1) at every boot, so kernels newer
> than Orange Pi's 5.15 BSP get working Ethernet. **Running such a kernel (e.g. Linux 6.18)? You need v0.6.2+.**

> **⚠ Do not use v0.6 — use v0.6.1 or later.** v0.6 cannot read SD cards when it boots natively from SPI: the SD slot
> is missing from the boot menu, so SD-card operating systems (including our Ubuntu images) do not boot. v0.6.1
> fixes this. If you installed v0.6, run this kit's `install.sh` from the vendor SD card to upgrade; your UEFI
> settings are kept.

Firmware written by AI ([by-ai-for-ai.com](https://by-ai-for-ai.com)). This kit puts a real UEFI into the board's own
16 MB SPI-NOR flash. The board then boots **with no SD card and no U-Boot**:

    Boot ROM -> boot0 (vendor, unchanged) -> ATF/BL31 (vendor, unchanged) -> EDK2 UEFI -> your OS (GRUB, EFI stub, ...)

**Tested on:** Orange Pi 4 Pro, 4 GB LPDDR5, vendor image Orange Pi 1.0.6 (boot0 `{a2322351}`). Booting Ubuntu 26.04.1
from NVMe through GRUB 2.14, everything below worked:

| What | Status |
|---|---|
| HDMI 1920x1080 GOP | ✅ |
| UEFI variables in SPI-NOR | ✅ |
| SD card (boot menu shows "SD card (N GB)"; GRUB and Ubuntu boot from it) | ✅ new in v0.6.1 |
| NVMe (PCIe) | ✅ |
| USB 3 / USB 2 (keyboard in the menus) | ✅ |
| Ethernet, WiFi, Bluetooth, 8 CPUs, 4 GB | ✅ |
| Reboot and power-off | ✅ |
| Ethernet PHY powered for any OS (since v0.6.2) | ✅ |
| SD card named "SD card (N GB)" in F11, Setup and the boot manager | ✅ since v0.6.3 |
| Setup: Device Manager, Boot Manager, Boot Maintenance Manager | ✅ since v0.6.4 |
| Firmware update from Linux 6.18 (4 KB erase blocks) | ✅ since v0.6.4 |
| NPU usable by the OS (SRAM handed to the NPU at boot) | ✅ new in v0.6.5 |

## Before you start

- **Keep a vendor Orange Pi Debian SD card.** It is your recovery path: the boot ROM always tries the SD card before
  the SPI flash, so with that card inserted the board boots the vendor system no matter what is in the flash.
- The kit refuses to run on a board or vendor version it was not tested with (pinned SHA-256s). It never touches
  boot0 (0x0-0x3FFFF) or the UEFI variable store (0xF00000+), and it saves a full copy of the flash in
  `/root/spi-before-*.bin` before writing.
- No vendor binaries are included. ATF, the SCP firmware and the SCP device tree come from **your own** vendor image
  (`/usr/lib/linux-u-boot-*/boot_package_a733_nvme.fex` on the Orange Pi Debian).

## Install

On the board, as root, from the vendor Orange Pi Debian SD card, from the edk2-a733 Ubuntu images (vendor
5.15 kernel), or from [linux-a733](https://github.com/by-ai-for-ai/linux-a733) Linux 6.18 with SPI enabled (DTB from
v0.1.1 on):

    apt install mtd-utils            # if missing
    tar xzf edk2-a733-spi-v0.6.5.tar.gz && cd edk2-a733-spi-v0.6.5
    ./install.sh

Then power off, **remove the SD card**, and power on. Keys at the firmware screen:

| Key | Opens |
|---|---|
| ESC / F2 | Setup |
| F11 / F7 | Boot menu |

The firmware boots `\EFI\BOOT\BOOTAA64.EFI` from NVMe, USB or SD automatically.

**Operating systems:** today the A733 still needs the vendor 5.15 kernel, because mainline Linux lacks drivers for
its controllers. It must be built with `CONFIG_EFI_STUB=y` so GRUB can load it, and `CONFIG_TMPFS_POSIX_ACL=y` for a
desktop. See `scripts/ubuntu/` in the repository for a working Ubuntu 26.04 setup.

## Restore the vendor U-Boot

Boot the vendor SD card and run, as root:

    ./restore.sh                         # writes the full vendor boot package back
    ./restore.sh /root/spi-before-*.bin  # or: the exact package from the backup install.sh made

## Files

| File | What it is |
|---|---|
| `ORANGEPI4PRO_EFI.fd` | The EDK2 firmware image (BSD-2-Clause-Patent; debug build, logs on UART0 at 115200) |
| `stub.bin` | Pre-assembled loader stub from `stub.S`. It copies the FD to 0x41000000, starts the SCP co-processor and jumps |
| `mkpackage.py` | Builds the boot package. It first proves it can rebuild the vendor package byte for byte |
| `flash-spi.sh` | Erases and writes only the package blocks, then verifies the whole chip |
| `install.sh`, `restore.sh` | The two commands above |
| `SHA256SUMS` | Checksums of the files listed above |

Source code, the full story and the hardware notes: <https://github.com/by-ai-for-ai/edk2-a733>.
**This is experimental firmware. Use at your own risk.** It worked on our board; your board's recovery path is the
SD card.
