**Debian 13 "trixie" for A733 boards with the edk2-a733 firmware: a server image and an XFCE desktop image.** Same kernel (Linux 6.18, linux-a733), same boot path (EDK2, GRUB, the board's device tree chosen from the name the firmware reports) and same board support as the Ubuntu r7 images. Both are also in the firmware's **Install an OS** list, in the Debian tab.

> Unofficial: "Debian 13 for Allwinner A733 boards (EDK2)". Not made, endorsed or supported by the Debian Project, Orange Pi, Radxa or Allwinner. Debian is a trademark of Software in the Public Interest, Inc.

### The two images
| Image | Download | For |
|---|---|---|
| `debian-13-a733-edk2-server-d1.img.xz` | 326 MB (4.1 GB on the drive before it grows) | Console and SSH. NetworkManager, chrony, QEMU/KVM. |
| `debian-13-a733-edk2-xfce-d1.img.xz` | 753 MB (6.6 GB on the drive before it grows) | Debian's standard XFCE desktop (without LibreOffice: `sudo apt install libreoffice` adds it), LightDM, Firefox ESR. |

- **Login:** `debian` / `debian`. The first login asks for a new password.
- The first boot grows the root filesystem to the whole drive, makes new SSH host keys and sets the host name from the board.
- Package sources: `trixie`, `trixie-updates` and `trixie-security`, with `main contrib non-free non-free-firmware`.
- Virtual machines: `/dev/kvm` is there when the firmware is v1.1.0 or newer (it starts Linux at EL2).

### What is different from the Ubuntu images
- **The desktop is drawn by the CPU** (Mesa llvmpipe). The GPU build these boards need exists only for Ubuntu so far, so there is no 3D acceleration and no NPU demo in the Debian images yet. The XFCE desktop itself is usable; games and video in a browser are not what this image is for.
- **Radxa Cubie A7A: Ethernet only in Linux.** The A7A's Wi-Fi chip is on USB and its Linux driver is not in these images yet. (The firmware's installer can still download over the A7A's Wi-Fi.)

### Tested on hardware
- **Radxa Cubie A7A** (firmware v1.3.0-beta.9), NVMe drive on the PCIe ribbon:
  - Both images written to the drive and compared byte for byte, then started: login prompt after 18 to 19 s, `systemctl is-system-running` = `running`, no failed units, root grown to the whole 500 GB drive, `/dev/kvm` present.
  - Server: `apt-get update` against all three package sources, run inside the image on the drive from another system. **The final images never had a network connection of their own in this test**: the A7A's Ethernet cable was out and Debian has no Wi-Fi driver for that board. Ethernet, DHCP and an SSH login were seen on the first test build earlier the same day; the final build adds packages and a display setting but changes nothing in networking.
  - XFCE: LightDM and its greeter up on the first boot; a full XFCE session (panel, window manager, desktop, network and Bluetooth applets) started under a test login. Checked over the serial console: **nobody has looked at the picture on a monitor yet.**
  - **Through the firmware's installer:** the signed list from the public mirror, Debian server onto the NVMe drive over the board's Wi-Fi in **7 min 29 s** (165 pieces verified and read back, its own disk ID), and the installed system started.
- **Orange Pi Zero 4** (6 GB, firmware v1.3.0-beta.8), USB drive behind a USB-C hub, installed through the firmware's installer over Ethernet:
  - Server in **7 min 23 s** and XFCE in **13 min 31 s** (two failed downloads of a piece were retried by the installer), each verified and read back, each started afterwards: `running`, no failed units, Ethernet up.
  - Server: **Wi-Fi works** (the chip firmware the installer copied was set up offline; joined a 5 GHz network, 50 MB downloaded over it at 1.8 MB/s), the Bluetooth controller is up, `apt-get update` works, SSH login.
  - XFCE: LightDM and its greeter up. No monitor was connected: **not looked at on a screen here either.**
- The list with the Debian entries was also read with the parser from firmware v0.7.1 and v1.2.0: boards on older firmware see the same Ubuntu entries as before, unchanged.

### Not tested
- **Orange Pi Zero 3W:** the images carry its device tree and board support (the same kernel runs Ubuntu r7 on it), but Debian has not been started on it. That is why the installer offers Debian on the Cubie A7A and the Zero 4 only; the Zero 3W is added to the list once it is tested. If you write the image to a drive by hand on a Zero 3W, please report on [issue #6](https://github.com/by-ai-for-ai/edk2-a733/issues/6).
- **Orange Pi 4 Pro: expect it not to start.** A tester reports that the Ubuntu images with this same kernel do not start Linux on their 4 Pro (firmware v0.6.5). Until that is understood, do not use these images on a 4 Pro.
- Wi-Fi in Debian on the A7A (no driver in the image). Bluetooth beyond "the controller is up" (no pairing was tried). Wi-Fi speed was not compared with Ubuntu's on the same board.
- HDMI output seen on a monitor, sound, a long desktop session.

### Write it by hand
```
xz -dc debian-13-a733-edk2-server-d1.img.xz | sudo dd of=/dev/sdX bs=4M conv=fsync status=progress
```
The drive must not be the SD card your board's firmware starts from, unless you know that card's layout: the image leaves the first 32 MB empty for the firmware, but `dd` of a whole image overwrites that area with zeros. The firmware's installer handles this for you.

### Checksums
See `SHA256SUMS` in this release.
