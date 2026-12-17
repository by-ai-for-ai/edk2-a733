**Ubuntu 26.04.1 LTS server for A733 boards with the edk2-a733 firmware: no desktop, console and SSH.** A 177 MB download. Same kernel (Linux 6.18, linux-a733), same boot path (EDK2, GRUB, the board's device tree chosen from the name the firmware reports) and same board support as the Ubuntu desktop images.

> Unofficial: "Ubuntu 26.04 for Allwinner A733 boards (EDK2)". Not made, endorsed or supported by Canonical, Orange Pi, Radxa or Allwinner. Ubuntu is a trademark of Canonical Ltd.

### The image
| Image | Download | On the drive |
|---|---|---|
| `ubuntu-26.04-a733-edk2-server-r8.img.xz` | 177 MB | 3.2 GB, then it grows to the whole drive |

- **Login:** `ubuntu` / `ubuntu`, on the console or over SSH. The first login asks for a new password and ends the session; log in again with the new one.
- **Finding it on the network:** the board takes its host name from its model and answers to `orangepizero4.local`, `orangepizero3w.local`, `cubiea7a.local` or `orangepi4pro.local`.
- **Network:** Ethernet comes up by itself with DHCP. Wi-Fi: `sudo nmtui`. On the Orange Pi boards the Wi-Fi chip's firmware is fetched on the first start with a network connection. Without a cable (Zero 3W): put the 8 firmware files and `hciattach_opi_arm64` (the list and URLs are at the top of `/usr/local/sbin/a733-wifi-firmware`) in a folder `aic8800d80` on the drive's UBUNTU-EFI partition before the first start.
- **Updates:** security updates install themselves (`unattended-upgrades`). The image ships with every update up to 2026-12-17.
- **Inside:** SSH server, NetworkManager, chrony, zram swap, QEMU/KVM (no window: use `-nographic` or VNC), the NPU runtime with `a733-npu-demo`, `a733-config`, and the usual console tools (htop, rsync, vim, nano, lspci, lsusb). 312 packages, 1.2 GB.

### If you run an older Ubuntu image (r7 or earlier, GNOME or XFCE): turn updates on
Those images have a mistake: their only package source is the original Ubuntu 26.04 release, so `apt` never offered a single update or security fix. This adds the two missing sources:

```
sudo tee /etc/apt/sources.list.d/ubuntu-updates.sources <<'EOF'
Types: deb
URIs: http://ports.ubuntu.com/ubuntu-ports
Suites: resolute-updates resolute-security
Components: main restricted universe multiverse
Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg
EOF
sudo apt update && sudo apt full-upgrade
```

What was checked: on an Orange Pi Zero 4 running r7 XFCE from its SD card, 373 updates installed, then a cold power cycle back into a running system; in a virtual machine on the r7 GNOME image, 491 updates, nothing removed, and the login screen service started after a restart. Not checked: the desktop on a monitor after the upgrade. Our PowerVR graphics build in `/usr/local` is not touched by it. The A733 kernel is not touched: it does not come from a package. The Debian 13 images have the right sources.

### Install it from the firmware
Since list serial 11 (2026-12-17) the firmware's **Install an OS** offers it on the Cubie A7A, Zero 4 and Zero 3W ("Ubuntu 26.04 server (no desktop)"): press **I** at power-on. Tested through the installer on the Orange Pi Zero 4 onto a USB drive, with the installer of firmware v1.2.0 and of v1.3.0-beta.10: 48 pieces checked, the drive read back, 7 min 11 s and 7 min 16 s over Ethernet; the installed system started with its own disk ID and set Wi-Fi up offline from the copy the installer made.

### Tested
- **Radxa Cubie A7A** (4 GB, firmware v1.2.0 started from its SPI flash), this image written to an NVMe drive: first start 11.7 s (kernel + userspace), `running` with no failed units, root grown to 457 GB, its own disk ID, `cubiea7a.local` on the first start, Ethernet with DHCP, SSH, network time, `apt update` with nothing to upgrade, a KVM guest started (UEFI), `a733-npu-demo` on the NPU (25 ms per picture, 68 ms on the CPU).
- **Orange Pi Zero 4** (6 GB, firmware v1.3.0-beta.10, an unreleased build from main), from a USB drive (Start from a drive): `running`, `orangepizero4.local` on the first start, Ethernet, the Wi-Fi chip's firmware fetched on the first start and Wi-Fi scanning, a KVM guest started, `apt update`, Bluetooth up.
- **Orange Pi Zero 3W** (4 GB, firmware v1.3.0-beta.10, unreleased), from a USB drive: `running`, the right name on the first start, 289 MB of memory in use. Without a network cable it has no network until the Wi-Fi firmware is there. On the previous build of this image the offline way was tested on this board (the 9 files in `aic8800d80` on the drive's UBUNTU-EFI partition): the firmware installed, Wi-Fi joined and `apt update` worked.
- Earlier builds of this image were also started several times on these boards; what they found is fixed here (the first start announced `a733.local`; login sessions; graphics libraries a server does not need).
- **In a virtual machine with 1 GB of memory** (the previous build, same packages, with Ubuntu's own arm64 kernel instead of ours, so this covers the system, not the board support): first login and password change over SSH, the disk grown, its own disk and filesystem IDs and SSH host keys, `.local` name, time from the network, package sources, no update pending, 223 MB of memory in use.

### Known limitations
- **Radxa Cubie A7A: Ethernet only in Linux.** Its Wi-Fi driver is not in this image yet.
- **Orange Pi 4 Pro: expect it not to start.** A tester reports that images with this kernel do not start Linux on their 4 Pro (firmware v0.6.5).
- **Bluetooth on the Orange Pi boards does not always start** (the AIC8800 controller does not answer after the attach; the service tries four times, then gives up). Zero 4 from a USB drive: failed on 2 of 4 starts. Zero 3W from a USB drive: failed on the first start (a manual restart failed too) and came up by itself on the second. `sudo systemctl restart a733-bluetooth` sometimes helps; a restart of the board did on the Zero 3W.
- **AppArmor is not active:** the A733 kernel does not start it. Ubuntu's kernel does.

### Write it
```
xz -dc ubuntu-26.04-a733-edk2-server-r8.img.xz | sudo dd of=/dev/sdX bs=4M conv=fsync status=progress
```
For a board whose firmware is on the SD card (Orange Pi Zero 3W, Zero 4), write the image to a USB drive like this, or make one card with both using the card maker from [v1.2.0](https://github.com/by-ai-for-ai/edk2-a733/releases/tag/v1.2.0). Writing the image straight onto the firmware's own card with `dd` overwrites the firmware.

### Sources
Built from edk2-a733 commit `c0ed8b8` (branch `ubuntu-server`) with `scripts/image/build-ubuntu-image.sh server`.
- Kernel, modules and device trees: the r7 files; their GPL sources are in the [v1.2.0 release](https://github.com/by-ai-for-ai/edk2-a733/releases/tag/v1.2.0) and [linux-a733](https://github.com/by-ai-for-ai/linux-a733).
- Graphics in `/usr/local`: Mesa 26.3.1 with the patches in [linux-a733 `mesa/`](https://github.com/by-ai-for-ai/linux-a733/tree/main/mesa) (0001 to 0008), built for Ubuntu 26.04 with `mesa/chroot-build.sh` (linux-a733 `c2cfe7f`). This is newer than the Mesa in r7.
- NPU: `libteflon.so` (Mesa Teflon, as in r7). GPU firmware: Imagination's `rogue_36.56.104.183_v1.fw`, unmodified, with its licence in `/usr/share/doc/a733-powervr-firmware`.
