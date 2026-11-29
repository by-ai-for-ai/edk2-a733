# Vendor 5.15 kernel for Ubuntu on the A733 (Orange Pi 4 Pro)

Source: github.com/orangepi-xunlong/linux-orangepi, branch `orange-pi-5.15-sun60iw2`,
config taken from the board (`/proc/config.gz`), plus these options:

| Option | Why |
|---|---|
| `CONFIG_EFI=y`, `CONFIG_EFI_STUB=y` | GRUB 2.14 on arm64 refuses a plain `Image` ("plain image kernel not supported") |
| `CONFIG_TMPFS_POSIX_ACL=y` | without it systemd-logind cannot give the desktop user access to devices with ACLs (uaccess): GNOME showed "No Bluetooth Found" (no `/dev/rfkill` access), and sound/camera access fail the same way |

Build (kernel and modules from the SAME tree, so the modules match the kernel; a mismatched vendor
`sunxi_stmmac.ko` panicked the first boot):

    make -C linux-sun60iw2 O=$PWD/out ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- \
         LOCALVERSION=-sun60iw2 KBUILD_BUILD_USER=build KBUILD_BUILD_HOST=by-ai-for-ai \
         olddefconfig Image modules -j"$(nproc)"

Install `out/arch/arm64/boot/Image` as `\vmlinuz-a733` on the ESP, and the modules with
`install-matched-modules.sh`.

Kernel command line used by GRUB:

    root=UUID=<root> rootwait rootfstype=ext4 quiet splash plymouth.ignore-serial-consoles
    video=HDMI-A-1:e console=ttyS0,115200 console=tty1

`video=HDMI-A-1:e` keeps HDMI "connected" so switching the monitor to another input and back
does not leave the desktop with no picture.
