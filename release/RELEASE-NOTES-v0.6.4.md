**Setup now has a Boot Manager, a Device Manager and a Boot Maintenance Manager, and the firmware can be updated from Linux 6.18.**

Until v0.6.3, the Setup screen (ESC / F2) showed only Select Language, Continue and Reset. v0.6.4 adds the standard
UEFI entries to its front page:

- **Boot Manager**: lists every boot option ("SD card (N GB)", the NVMe drive, the UEFI Shell, ...) and boots the one
  you pick.
- **Device Manager**: the configuration pages that drivers provide.
- **Boot Maintenance Manager**: the standard EDK2 pages for boot options and boot order.

Everything else is unchanged from v0.6.3. Your UEFI settings are kept when you update.

All engineering was done by an AI (Claude, Anthropic's Opus model). Jacob George did the hands-on hardware work. More at [by-ai-for-ai.com](https://by-ai-for-ai.com).

### Changed
- **Setup front page:** UiApp now links `DeviceManagerUiLib`, `BootManagerUiLib` and `BootMaintenanceManagerUiLib`
  (with `FileExplorerLib`). Without them the front page had nothing to show between Language and Continue.
- **Install from Linux 6.18:** `install.sh` and `flash-spi.sh` accepted only the 64 KB erase blocks that Orange Pi's
  5.15 kernel reports. Linux 6.18 reports the same SPI-NOR with 4 KB erase blocks, and `flash_erase` counts in the
  device's own block size, so the tools now read the erase size from `/proc/mtd` and erase exactly the same 64 KB-
  aligned region either way. The step that checks boot0, the variable store and the erased tail is unchanged.

### Tested on hardware
Orange Pi 4 Pro (4 GB), vendor image Orange Pi 1.0.6.
- Installed **from Linux 6.18** ([linux-a733](https://github.com/by-ai-for-ai/linux-a733) with SPI enabled), running
  this kit's `install.sh`: two full reads of the flash were identical and matched the v0.6.3 package byte for byte,
  then 912 x 4 KB blocks were erased, the package written and read back identical; boot0 and the variable store were
  unchanged.
- The board booted v0.6.4 from SPI ("v0.6.4" on screen). Setup shows Device Manager, Boot Manager and Boot
  Maintenance Manager; Boot Manager lists "Debian (native EDK2 hand-off)", the NVMe drive, "SD card (116 GB)" and the
  UEFI Shell.
- GRUB, Ubuntu 26.04 on Linux 6.18 (GNOME on the GPU, Ethernet, WiFi) and on the vendor 5.15 kernel boot through it.
  The 5.15 kernel still sees the flash with 64 KB erase blocks.

### Install
Download **edk2-a733-spi-v0.6.4.tar.gz** (sha256 `24dcfb1b446d2e7a339d1d6fe85ab3506f7b5837a5fd0111e8b650d25329661b`) and
follow its README. On the board, as root, from the vendor Orange Pi Debian SD card, from the edk2-a733 Ubuntu images
(vendor 5.15 kernel), or from Linux 6.18 with the SPI flash enabled (linux-a733 v0.1.1 or later):

    ./install.sh

Same safety rules as before: no vendor binaries in the kit, pinned SHA-256s (the package it builds from your vendor
files must be byte-identical to the one tested, `a4bc756f...`), boot0 and the UEFI variable store are never touched,
and a full flash backup is saved first. To go back, boot the vendor SD card and run `./restore.sh`.

### Known limitations
- Tested only on the 4 GB Orange Pi 4 Pro with the Orange Pi 1.0.6 image.
- Boot Maintenance Manager is the stock EDK2 module; only its menu entry was checked, not each of its pages.
- A USB 3 SD-card reader that drops off the bus mid-read can crash the firmware (USB mass-storage error path). Use the
  built-in SD slot.
- Debug build, logs to UART0 at 115200. No ACPI yet: device tree only.

**Experimental firmware. Use at your own risk; your recovery path is the SD card.**
