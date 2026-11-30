> **This release replaces `ubuntu-26.04-images-2026.11.30`.** The board-init script in that release triggered a bug in
> Orange Pi's USB driver that **overwrote kernel memory on every boot** (a 35-byte status message written into a 16-byte
> buffer when the Type-C port is set to host mode). It usually went unnoticed, but it can crash the kernel at random.
> These images carry the fixed script. **Already installed the earlier image?** Fix it in place, then reboot:
>
>     sudo curl -fsSL -o /usr/local/sbin/a733-board-init https://raw.githubusercontent.com/by-ai-for-ai/edk2-a733/bdb40811a1a7b1a84eaf95446e30f7521f6bcd1f/scripts/image/rootfs/a733-board-init
>     sudo chmod 755 /usr/local/sbin/a733-board-init
>
> (The bug was found while bringing up Linux 6.18 with the kernel's memory checker `slub_debug`; the fix was A/B tested
> on the board: the old write produces a corruption report, the new one does not.)

**Unofficial Ubuntu 26.04 desktop images for the Orange Pi 4 Pro (Allwinner A733) that boot through the edk2-a733 UEFI firmware.** Two flavours: **GNOME** and **XFCE**.

> Unofficial: "Ubuntu 26.04 for Orange Pi 4 Pro (EDK2)". Not made, endorsed or supported by Canonical, Orange Pi or
> Allwinner. Ubuntu is a trademark of Canonical Ltd.

    Boot ROM -> boot0 -> ATF -> EDK2 UEFI v0.6.1 (SPI flash) -> GRUB (SD card) -> Linux 5.15 -> Ubuntu 26.04 desktop

### You need
- An Orange Pi 4 Pro with **edk2-a733 v0.6.1** in its SPI flash ([release v0.6.1](https://github.com/by-ai-for-ai/edk2-a733/releases/tag/v0.6.1)). v0.6 cannot boot from SD cards.
- A microSD card of 8 GB or more. The root partition grows to fill the card on first boot.

### Install
1. Download the image for your desktop and check it against `SHA256SUMS`.
2. Write it to the card with balenaEtcher or Raspberry Pi Imager (both read `.img.xz` directly), or:

       xz -dc ubuntu-26.04-orangepi4pro-edk2-gnome.img.xz | sudo dd of=/dev/sdX bs=4M conv=fsync status=progress

3. Put the card in the board, connect **Ethernet** if you can, and power on. At the boot screen press **F11** and pick
   **SD card**. To make SD the default, change the boot order in Setup (ESC).
4. Log in as **`ubuntu` / `ubuntu`**. You must choose a new password at the first login.

On first boot the image grows its root partition, creates fresh SSH host keys and machine ID, and sets the clock over
NTP (the board has no RTC battery).

### WiFi and Bluetooth (first boot)
The AIC8800 WiFi/Bluetooth firmware is **not in the image**: its redistribution terms are unresolved upstream. On first
boot the image downloads it, and Orange Pi's `hciattach_opi` helper, from Orange Pi's own GitHub at pinned commits, and
checks every file against a pinned SHA-256. With Ethernet connected this takes a few seconds; WiFi and Bluetooth then
turn on by themselves.

**No network on first boot?** Nothing breaks. The board boots normally with WiFi and Bluetooth off, and the download
starts by itself the moment any network connection comes up (no reboot needed).

**WiFi only, no Ethernet at all?** Before the first boot, put the files on the card from any PC: the card's
`UBUNTU-EFI` partition is FAT and opens on Windows, macOS and Linux. Create a folder `aic8800d80` on it and download into
it these 8 files from
[orangepi-xunlong/firmware @ dc163b0](https://github.com/orangepi-xunlong/firmware/tree/dc163b0ed2e0272d9ee31977a0e0a04884f0ae61/aic8800d80):
`aic_userconfig_8800d80.txt`, `fmacfw_8800d80_h_u02.bin`, `fmacfw_8800d80_u02.bin`, `fmacfwbt_8800d80_u02.bin`,
`fw_adid_8800d80_u02.bin`, `fw_patch_8800d80_u02.bin`, `fw_patch_table_8800d80_u02.bin`, `lmacfw_rf_8800d80_u02.bin`,
plus [`hciattach_opi_arm64`](https://github.com/orangepi-xunlong/orangepi-build/raw/7f24222b928eab94780f2af03289ce527e07241e/external/packages/blobs/bt/hciattach/hciattach_opi_arm64).
The board installs them from the card at boot, after checking the same pinned checksums.

### Tested on hardware
The results below are from the first build of these images. This release is the same build with one line changed in
`a733-board-init` (the fix above); both images were checked file by file, and the fix itself was tested on the board.

Orange Pi 4 Pro (4 GB), firmware v0.6.1, 128 GB and 512 GB SDXC cards.
- **GNOME:** boot from SD to the desktop on HDMI (a 3440x1440 monitor), Ethernet, WiFi, Bluetooth, USB keyboard and
  mouse, clock sync, first-boot resize. Offline path tested by blocking GitHub: boot finished in 19 s, and WiFi/Bluetooth
  came up about 6 s after the network returned, with no reboot.
- **XFCE:** first boot with **no network at all**, to the XFCE desktop on LightDM; once Ethernet came up, the firmware
  was fetched and WiFi/Bluetooth turned on by themselves; clock sync and first-boot resize. This test found that
  NetworkManager managed no devices on XFCE; the fix (the netplan file GNOME gets from `ubuntu-settings`) was verified
  on the board and is built into this image.

### Known limitations
- The kernel is Orange Pi's 5.15 BSP kernel; mainline Linux has no drivers for the A733's controllers yet. `apt` is
  pinned so it never installs a generic Ubuntu kernel, which would not boot on this board.
- The Bluetooth address is a fixed placeholder (`10:11:12:13:14:15`) on every board.
- Tested only on the 4 GB board.

### Licences and source
Ubuntu packages come unmodified from the Ubuntu archive. The kernel is GPL-2.0: its **complete source**
(`linux-orangepi-5.15-sun60iw2-3de7a14a.tar.xz`, Orange Pi's tree at commit `3de7a14a`, unmodified) and the exact
**build configuration** (`config-5.15.147-sun60iw2`) are attached to this release. The device tree is Orange Pi's with
two edits (PCIe slot power on, UFS off), published as `0001-orangepi-4-pro-dts-edk2-a733.patch`. See
[LICENSING.md](https://github.com/by-ai-for-ai/edk2-a733/blob/main/LICENSING.md) for the full list.

All engineering was done by an AI (Claude, Anthropic's Opus model). Jacob George did the hands-on hardware work. More at [by-ai-for-ai.com](https://by-ai-for-ai.com).

**Experimental. Use at your own risk.**
