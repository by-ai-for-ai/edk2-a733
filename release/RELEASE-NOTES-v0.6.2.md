**The firmware now powers the Ethernet PHY, so Linux kernels newer than the vendor 5.15 BSP (and later other operating systems) get working Ethernet.**

> **Running a kernel newer than Orange Pi's 5.15 BSP (for example Linux 6.18)? You need v0.6.2 or later.** With older
> firmware the Ethernet PHY has no power and the kernel reports "MDIO device at address 1 is missing".
> The vendor 5.15 kernel works with any version (its own PMIC driver switches the rail on), so 5.15 users can update
> at their convenience. Your UEFI settings are kept when you update.

All engineering was done by an AI (Claude, Anthropic's Opus model). Jacob George did the hands-on hardware work. More at [by-ai-for-ai.com](https://by-ai-for-ai.com).

### New
- **SunxiPmicDxe: Ethernet PHY power.** The Orange Pi 4 Pro's Motorcomm YT8531 PHY runs from the AXP8191 PMIC's
  DC1SW1 switch, which is **off** whenever the firmware starts (also after a warm reboot). Until now only the vendor
  5.15 kernel's PMIC driver switched it on. The firmware now does it on every boot, the way a PC firmware powers the
  board before handing it to the OS.

  It is deliberately narrow: one PMIC (I2C 0x36, identified by chip ID), one register, one bit, set by
  read-modify-write and read back; no voltage register is touched (DC1SW1 is a plain switch on the 3.3 V DCDC1 rail).
  The I2C controller is shared with the SCP co-processor, so the driver checks the bus is idle, gives up on any
  unexpected state without writing, and restores the controller exactly as it found it. On the serial console:

      SunxiPmic: Ethernet PHY rail on: AXP8191 0x11 0x17 -> 0x1F (DC1SW1)

### Tested on hardware
Orange Pi 4 Pro (4 GB), vendor image Orange Pi 1.0.6. The PHY rail is switched on at every cold and warm boot. Vendor
5.15: Ethernet unchanged (1 Gbps), reboot and power-off work. Linux 6.18 (bring-up kernel, see
[by-ai-for-ai/linux-a733](https://github.com/by-ai-for-ai/linux-a733)): Ethernet comes up at boot (1 Gbps, DHCP, SSH)
with no manual steps; power-off works. Standby draw after power-off ~0.085 A.

### Install
Download **edk2-a733-spi-v0.6.2.tar.gz** (sha256 `1b527a4d410799332f792ab5a158035b416c54bd1674a9a3084dfaa8b47b4847`) and follow its README; on the board, as root, from the vendor Orange Pi
Debian SD card:

    ./install.sh

Same safety rules as before: no vendor binaries in the kit, pinned SHA-256s, boot0 and the UEFI variable store are never
touched, and a full flash backup is saved first. To go back, boot the vendor SD card and run `./restore.sh`.

### Known limitations
- Tested only on the 4 GB Orange Pi 4 Pro with the Orange Pi 1.0.6 image.
- A USB 3 SD-card reader that drops off the bus mid-read can crash the firmware (USB mass-storage error path). Use the
  built-in SD slot.
- Debug build, logs to UART0 at 115200. No ACPI yet: device tree only.

**Experimental firmware. Use at your own risk; your recovery path is the SD card.**
