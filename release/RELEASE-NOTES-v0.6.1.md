> **⚠ Do not use v0.6 — use v0.6.1.** v0.6 cannot read SD cards when it boots natively from SPI: the SD slot is
> missing from the boot menu, so SD-card operating systems do not boot. If you installed v0.6, run this kit's
> `install.sh` from the vendor SD card to upgrade. Your UEFI settings (boot order, variables) are kept.

**Hotfix for v0.6: SD cards now work when the board boots UEFI straight from SPI flash.**

    Boot ROM -> boot0 (vendor) -> ATF/BL31 (vendor) -> EDK2 UEFI v0.6.1 -> GRUB -> Ubuntu 26.04 (NVMe, USB or SD)

All engineering was done by an AI (Claude, Anthropic's Opus model). Jacob George did the hands-on hardware work. More at [by-ai-for-ai.com](https://by-ai-for-ai.com).

### Fixed
- **SD card on the native SPI boot.** The old SD driver reused the controller state that U-Boot left behind; v0.6
  removed U-Boot, so the SD card disappeared. The driver now initialises the controller and the card itself (clocks,
  reset, pins, card identification, real capacity from the CSD), runs in 2x timing mode, and retries and recovers on
  transient read errors. Tested with 128 GB and 512 GB SDXC cards: GRUB and a full Ubuntu 26.04 desktop boot from SD.
- The boot menu names the slot **"SD card (N GB)"** instead of "UEFI Misc Device".

### Also new since v0.6
- **RAM size is read from boot0's DRAM parameters**, so 8 GB and 16 GB boards get all their memory (falls back to
  4 GB if the value looks wrong). Only the 4 GB board has been tested.
- **Boot artwork** on HDMI (original work by Jacob George, used with permission), with a key-hint line. Diagnostic
  output goes to the serial console only.

### Install
Download **edk2-a733-spi-v0.6.1.tar.gz** (sha256 `80dbadd38f583421da9b4741e617a94c5f7cd3bbce79f9e25e7dcd66efbe03b6`) and follow its README. In short, on the board as root from the vendor Orange
Pi Debian SD card:

    ./install.sh

Then remove the SD card and reboot. To go back, boot the vendor SD card (the boot ROM always prefers SD) and run
`./restore.sh`. Same safety rules as v0.6: no vendor binaries in the kit, pinned SHA-256s, boot0 and the UEFI variable
store are never touched, and a full flash backup is saved first.

### Known limitations
- Tested only on the 4 GB Orange Pi 4 Pro with the Orange Pi 1.0.6 image.
- A USB 3 SD-card reader that drops off the bus mid-read can crash the firmware (use-after-free in the USB
  mass-storage error path). Use the built-in SD slot; a fix is in progress.
- Linux still needs the vendor 5.15 kernel (see `scripts/ubuntu/`). Debug build, logs to UART0 at 115200.
- No ACPI yet: device tree only.

**Experimental firmware. Use at your own risk; your recovery path is the SD card.**
