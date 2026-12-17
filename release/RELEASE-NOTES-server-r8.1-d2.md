**Server images with a picture on the screen: Ubuntu 26.04 server r8.1 and Debian 13 server d2.** Both are console-and-SSH images for A733 boards with the edk2-a733 firmware.

> Unofficial: "Ubuntu 26.04 / Debian 13 for Allwinner A733 boards (EDK2)". Not made, endorsed or supported by Canonical, the Debian Project, Orange Pi, Radxa or Allwinner. Ubuntu is a trademark of Canonical Ltd. Debian is a trademark of Software in the Public Interest, Inc.

### What changed
- **The HDMI screen no longer goes black after GRUB** (reported on the forum, thank you). The server images have no desktop, so the only thing on the screen is the text console, and our kernel had none on the display: the console stayed on the firmware's framebuffer, which disappears when Linux takes over HDMI. Linux 6.18 now gets a text console from the display driver (linux-a733 patch 0031). The boards always kept running; only the screen was dark.
- **Ubuntu server r8.1** is r8 with that kernel. Nothing else changed.
- **Debian 13 server d2** replaces d1 and gets everything the Ubuntu server image has: the board answers to its name on the network (`orangepizero4.local`, `orangepizero3w.local`, `cubiea7a.local`), security updates install themselves (`unattended-upgrades`), cron, logrotate and the usual console tools, and no graphics libraries a server does not need (163 MB instead of 326 MB).

| Image | Download | Login |
|---|---|---|
| `ubuntu-26.04-a733-edk2-server-r8.1.img.xz` | 180 MB | `ubuntu` / `ubuntu`, new password at first login |
| `debian-13-a733-edk2-server-d2.img.xz` | 163 MB | `debian` / `debian`, new password at first login |

Both are in the firmware's **Install an OS** list (serial 12) in place of r8 and d1.

### Already running r8 or d1? Fix the screen without reinstalling
The kernel is two files, so on a system that already runs you can swap them (Ubuntu server r8 and Debian server d1; the r7 desktop images use the same kernel, but this swap is not tested there yet):
```
cd /tmp
for f in Image-6.18.65-a733 modules-6.18.65-a733.tgz SHA256SUMS; do
  curl -fLO https://github.com/by-ai-for-ai/edk2-a733/releases/download/server-images-2026.12.17-r8.1-d2/$f; done
sha256sum -c --ignore-missing SHA256SUMS
sudo cp /boot/efi/vmlinuz-618 /boot/efi/vmlinuz-618.old
sudo mv /usr/lib/modules/6.18.65-a733 /usr/lib/modules/6.18.65-a733.old
sudo tar -C /usr/lib/modules -xzf modules-6.18.65-a733.tgz
sudo cp Image-6.18.65-a733 /boot/efi/vmlinuz-618 && sudo depmod 6.18.65-a733 && sync
sudo reboot
```
If the board does not come back, put the drive in another computer and copy `vmlinuz-618.old` back to `vmlinuz-618` on its UBUNTU-EFI partition (FAT32).

### Tested
- **Orange Pi Zero 3W, HDMI captured** (firmware v1.3.0-beta.10, unreleased), both images from a USB drive: the login prompt on the screen on `tty1`, where r8 went black after GRUB on the same board and cable. `running`, no failed units, the console on the display driver's framebuffer. Debian's first start still shows the generic name `a733` on the screen while first-boot setup finishes; from the second start it says `orangepizero3w`. This is also the first Debian 13 start we checked on a Zero 3W, so the installer now offers Debian server there too.
- **The kernel swap above, on a running system:** the commands as written on a Radxa Cubie A7A running Ubuntu server r8 from an NVMe drive (the three files fetched from a local copy of this release before it was published). Both files checked OK, the board restarted into the new kernel, `running`, no failed units, Ethernet up, root still on the NVMe. No screen was attached to the A7A, so its display was not looked at. The fix was first tested on the Zero 3W by replacing the same two files with its drive mounted from another system.
- **Through the firmware's installer** (list serial 12, the installer of the released firmware v1.2.0) on an Orange Pi Zero 4: Debian server d2 onto a USB drive over Ethernet in 7 min 24 s, 51 pieces checked, the drive read back; the installed system started (`running`, its own disk ID, Ethernet, `orangepizero4.local`). Ubuntu r8.1 has the same layout as r8, which was installed the same way.
- **From the live list:** the installer of the released firmware v1.2.0, started from the UEFI Shell on an Orange Pi Zero 4 (firmware v1.3.0-beta.10) with the public list address, which is its built-in default (serial 12), installed Ubuntu server r8.1 onto a USB drive in 7 min 26 s (48 pieces checked, drive read back); the installed system started: `running`, no failed units, root on the USB drive, Ethernet, the r8.1 kernel.
- Not tested with these builds: the Cubie A7A and Zero 4 on a screen (same display driver), Debian d2's Wi-Fi.

### Known limitations
Unchanged from r8: Bluetooth on the Orange Pi boards does not always start (`sudo systemctl restart a733-bluetooth` sometimes helps); the Cubie A7A has Ethernet only in Linux; the Orange Pi 4 Pro is not supported by these images yet; AppArmor is not active in the A733 kernel. The desktop images (r7) are not rebuilt with this kernel yet.

### Sources
- Images: edk2-a733 commit `21e60c3` (branch `ubuntu-server`), `scripts/image/build-ubuntu-image.sh server` (Debian: `DISTRO=debian`).
- Kernel: Linux 6.18.65 with [linux-a733](https://github.com/by-ai-for-ai/linux-a733) at `661bb94`; its build scripts, patches and device trees are in `linux-a733-661bb94-build-scripts-patches-dts.tar.xz` here, the kernel configuration in `config-6.18.65-a733-r8.1`. The upstream sources it pins (Linux, the Allwinner BSP, the AIC8800 driver) are unchanged and in the v0.7.1 release.
- Graphics and NPU files in `/usr/local` are the r8 ones (see the r8 notes).
