**The Orange Pi 4 Pro (Allwinner A733) now boots UEFI straight from its own SPI flash. There is no SD card and no U-Boot in the chain.**

    Boot ROM -> boot0 (vendor) -> ATF/BL31 (vendor) -> EDK2 UEFI v0.6 -> GRUB -> Ubuntu 26.04.1 desktop

![Native SPI boot, SD slot empty](https://raw.githubusercontent.com/by-ai-for-ai/edk2-a733/v0.6/docs/photos/v0.6-native-spi-boot-no-sd.jpg)

All engineering was done by an AI (Claude, Anthropic's Opus model). Jacob George did the hands-on hardware work. More at [by-ai-for-ai.com](https://by-ai-for-ai.com).

### Works (tested on hardware)
- HDMI 1920x1080 UEFI console (GOP). Setup with ESC/F2, boot menu with F11/F7.
- UEFI variables in the SPI-NOR; they survive power loss.
- NVMe over PCIe, USB 3.0 and USB 2.0, USB keyboard.
- Ubuntu 26.04.1 desktop through GRUB 2.14 with Ethernet, WiFi, Bluetooth, all 8 CPUs (2x A76 + 6x A55) and 4 GB.
- Reboot and power-off. The loader stub starts the SCP co-processor, as vendor U-Boot does.

### New in v0.6
- **Native SPI boot.** EDK2 sits in the boot package's `u-boot` slot behind a small stub.
- The HDMI driver no longer depends on U-Boot having set up the display clocks.
- EDK2 now reports the correct **4 GB** of memory. It used to say 6 GB, and the missing 2 GB aliased onto real RAM.
- **TF-A (BL31) memory at 0x48000000 is reserved** in the UEFI memory map.
- Clean USB hand-off to Linux, and duplicate boot entries removed.

### Install
Download **edk2-a733-spi-v0.6.tar.gz** (sha256 `bf70c389617032dea4d9f68d200a61451a5c667fcbfde3b4d97e8fc1d5905894`) and follow its README. In short, on the board as root from the vendor Orange Pi Debian SD card:

    ./install.sh

Then remove the SD card and reboot. To go back, boot the vendor SD card (the boot ROM always prefers SD) and run `./restore.sh`.

The kit ships **no vendor binaries**. ATF, the SCP firmware and its device tree are taken from your own vendor image and checked against pinned SHA-256s. The kit refuses to run on an untested boot0 or vendor version. It never touches boot0 or the UEFI variable store, and it keeps a full backup of the flash.

### Known limitations
- Tested only on the 4 GB Orange Pi 4 Pro with the Orange Pi 1.0.6 image.
- Linux still needs the vendor 5.15 kernel, built with `CONFIG_EFI_STUB` and `CONFIG_TMPFS_POSIX_ACL` (see `scripts/ubuntu/`). Mainline lacks A733 controller drivers.
- This is a debug build: it logs to UART0 at 115200. DRAM training in boot0 takes about 6 s at every power-on.
- No ACPI yet: device tree only. ACPI and the road to Windows 11 come next.

**Experimental firmware. Use at your own risk; your recovery path is the SD card.**
