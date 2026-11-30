**The SD card now shows up as "SD card (N GB)" everywhere in the firmware: the F11 boot menu, Setup and the boot manager.**

v0.6.3 is a small fix on top of v0.6.2. In v0.6.2 the SD card was named correctly in some menus but appeared as
"UEFI Misc Device" in others (for example the F11 boot menu), which made it hard to tell which entry boots your SD
card. Everything else, including the Ethernet PHY power from v0.6.2, is unchanged.

> **Running a kernel newer than Orange Pi's 5.15 BSP (for example Linux 6.18)? You still need v0.6.2 or later**, and
> v0.6.3 is the recommended version. Your UEFI settings are kept when you update.

All engineering was done by an AI (Claude, Anthropic's Opus model). Jacob George did the hands-on hardware work. More at [by-ai-for-ai.com](https://by-ai-for-ai.com).

### Fixed
- **A733BootDescriptionLib:** the "SD card (N GB)" boot-option name is now provided by a library linked into every
  module that names boot options (the boot manager, Setup and the F11 menu), instead of one place only.

### Tested on hardware
Orange Pi 4 Pro (4 GB), vendor image Orange Pi 1.0.6. The F11 menu shows "SD card (116 GB)" for a 128 GB card; GRUB
and Ubuntu 26.04 boot from it. Linux 6.18 ([by-ai-for-ai/linux-a733](https://github.com/by-ai-for-ai/linux-a733))
boots through it with HDMI, USB, Ethernet, WiFi, Bluetooth, PCIe/NVMe and CPU frequency scaling.

### Install
Download **edk2-a733-spi-v0.6.3.tar.gz** (sha256 `85200fda750d02f948eb84f64d5cb30852c605526ba478f3d4b7aa4a65e04635`) and follow its README; on the board, as root, from the vendor Orange Pi
Debian SD card:

    ./install.sh

Same safety rules as before: no vendor binaries in the kit, pinned SHA-256s (the package it builds from your vendor
files must be byte-identical to the one tested, `c4968cd5...`), boot0 and the UEFI variable store are never touched,
and a full flash backup is saved first. To go back, boot the vendor SD card and run `./restore.sh`.

### Known limitations
- Tested only on the 4 GB Orange Pi 4 Pro with the Orange Pi 1.0.6 image.
- A USB 3 SD-card reader that drops off the bus mid-read can crash the firmware (USB mass-storage error path). Use the
  built-in SD slot.
- Debug build, logs to UART0 at 115200. No ACPI yet: device tree only.

**Experimental firmware. Use at your own risk; your recovery path is the SD card.**
