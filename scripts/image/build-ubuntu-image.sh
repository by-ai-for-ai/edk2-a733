#!/bin/bash
# build-ubuntu-image.sh <gnome|xfce> [bsp.tar]
#
# Builds an unofficial Ubuntu 26.04 (resolute) disk image for the Orange Pi 4 Pro
# that boots through the edk2-a733 UEFI firmware (EDK2 -> GRUB -> kernel).
# Run as root ON THE BOARD (arm64, native) from a working Ubuntu or Debian.
#
#   bsp.tar  board support: kernel, dtb, matched modules (all GPL). Made by
#            `build-ubuntu-image.sh bsp` from a running, working system (see collect_bsp).
#            The AIC8800 firmware and hciattach_opi are NOT in it and NOT in the image:
#            a733-wifi-firmware fetches them from Orange Pi's repos on first boot.
#
# Output: /var/tmp/a733-img/ubuntu-26.04-orangepi4pro-edk2-<flavor>.img(.xz)
#   GPT: p1 ESP (FAT32, 512 MB): \EFI\BOOT\BOOTAA64.EFI (GRUB), kernel, initrd, dtb
#        p2 root (ext4), grown to fill the disk on first boot.
#
# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail
FLAVOR=${1:?usage: build-ubuntu-image.sh <gnome|xfce|bsp> [bsp.tar]}
KVER=5.15.147-sun60iw2
SUITE=resolute
MIRROR=http://ports.ubuntu.com/ubuntu-ports
OUT=/var/tmp/a733-img
ROOT_UUID=2b0f4a73-a733-4e2d-9c1a-0e6d6b2d0001     # fixed, so grub.cfg/fstab are static
ESP_ID=A7330001
HERE=$(dirname "$(readlink -f "$0")")
mkdir -p $OUT

collect_bsp() {   # from a running board where everything works
  local T=$(mktemp -d)
  mkdir -p $T/bsp/{boot,modules}
  cp /boot/efi/vmlinuz-a733 /boot/efi/a733.dtb $T/bsp/boot/
  cp -a /usr/lib/modules/$KVER $T/bsp/modules/
  rm -f $T/bsp/modules/$KVER/build $T/bsp/modules/$KVER/source   # links into the build host
  tar -C $T -cf $OUT/bsp-$KVER.tar bsp; rm -rf $T
  echo "BSP: $OUT/bsp-$KVER.tar"; sha256sum $OUT/bsp-$KVER.tar
}
[ "$FLAVOR" = bsp ] && { collect_bsp; exit 0; }

case $FLAVOR in
  gnome) DESKTOP="ubuntu-desktop-minimal gdm3"; DM=gdm3 ;;
  xfce)  DESKTOP="xubuntu-desktop-minimal lightdm blueman"; DM=lightdm ;;
  *) echo "flavor must be gnome or xfce"; exit 1 ;;
esac
BSP=${2:-$OUT/bsp-$KVER.tar}
[ -f "$BSP" ] || { echo "missing $BSP (run: build-ubuntu-image.sh bsp)"; exit 1; }

W=$OUT/$FLAVOR; R=$W/rootfs
umount -R $R 2>/dev/null || true
if [ "${RESUME:-0}" = 1 ] && [ -x $R/usr/bin/apt-get ]; then
  echo "== 1. RESUME: reusing $R"
else
  rm -rf $W; mkdir -p $W
  echo "== 1. base system ($SUITE arm64)"
  mmdebstrap --variant=minbase --components="main restricted universe multiverse" \
  --include=systemd-sysv,sudo,locales,tzdata,ca-certificates,initramfs-tools,grub-efi-arm64-bin,dosfstools,e2fsprogs,cloud-guest-utils,gdisk,openssh-server,network-manager,bluez,rfkill,mtd-utils,nano,less,curl,chrony \
  $SUITE $R $MIRROR
fi

echo "== 2. board support"
rm -rf $W/bsp; tar -C $W -xf "$BSP"
mkdir -p $R/usr/lib/modules; rm -rf $R/usr/lib/modules/$KVER
cp -a $W/bsp/modules/$KVER $R/usr/lib/modules/$KVER
rm -f $R/usr/lib/modules/$KVER/build $R/usr/lib/modules/$KVER/source   # links into the build host
# AIC8800 WiFi/BT firmware is NOT shipped (redistribution licence unresolved upstream):
# a733-wifi-firmware.service downloads it from Orange Pi's public repo on first boot.
rm -rf $R/usr/lib/firmware/aic8800d80
install -m 755 $HERE/rootfs/a733-wifi-firmware $R/usr/local/sbin/a733-wifi-firmware
mkdir -p $R/etc/NetworkManager/dispatcher.d
install -m 755 $HERE/rootfs/90-a733-wifi-firmware $R/etc/NetworkManager/dispatcher.d/90-a733-wifi-firmware
# Ethernet jack LEDs (Linux 6.18+ only; a no-op on the 5.15 BSP kernel, which sets them itself).
install -m 755 $HERE/rootfs/a733-ethernet-leds $R/usr/local/sbin/a733-ethernet-leds
install -m 755 $HERE/rootfs/90-a733-ethernet-leds $R/etc/NetworkManager/dispatcher.d/90-a733-ethernet-leds
# hciattach_opi (Orange Pi binary, GPL-2.0) is fetched on first boot as well, not shipped.
rm -f $R/usr/local/bin/hciattach_opi
install -m 755 $HERE/rootfs/a733-board-init $R/usr/local/sbin/a733-board-init
install -m 755 $HERE/rootfs/a733-bt-addr $R/usr/local/sbin/a733-bt-addr
install -m 755 $HERE/rootfs/a733-bt-reset $R/usr/local/sbin/a733-bt-reset
install -m 755 $HERE/rootfs/a733-firstboot $R/usr/local/sbin/a733-firstboot
cp $HERE/rootfs/*.service $R/etc/systemd/system/
cp $HERE/rootfs/70-a733-no-acl.rules $R/etc/udev/rules.d/
install -m 644 $HERE/rootfs/61-a733-gpu-name.rules $R/etc/udev/rules.d/61-a733-gpu-name.rules
mkdir -p $R/etc/systemd/system.conf.d && install -m 644 $HERE/rootfs/60-a733-watchdog.conf $R/etc/systemd/system.conf.d/60-a733-watchdog.conf   # reset by itself if the board ever hangs
mkdir -p $R/etc/X11/xorg.conf.d && install -m 644 $HERE/rootfs/20-a733-display.conf $R/etc/X11/xorg.conf.d/20-a733-display.conf
printf 'aic8800_fdrv\naic8800_btlpm\n' > $R/etc/modules-load.d/aic8800.conf
cat > $R/etc/apt/preferences.d/no-generic-kernel <<'EOF'
# The A733 needs the vendor 5.15 kernel shipped in this image (mainline has no drivers yet).
Package: linux-image-* linux-modules-* linux-generic* linux-headers-* linux-image linux-virtual* flash-kernel
Pin: release *
Pin-Priority: -1
EOF

echo "== 3. desktop: $FLAVOR"
for d in dev dev/pts proc sys run; do mount --bind /$d $R/$d; done
trap 'umount -R $R/dev $R/proc $R/sys $R/run 2>/dev/null || true' EXIT
chroot $R bash -euxc "
  export DEBIAN_FRONTEND=noninteractive
  apt-get update
  apt-get install -y $DESKTOP chrony   # no RTC battery: the clock must come from NTP
  # 4 GB boards running a desktop had no swap at all (OOM killed the session under load): compressed swap in RAM.
  apt-get install -y systemd-zram-generator
  printf '[zram0]\\nzram-size = min(ram / 2, 4096)\\ncompression-algorithm = lzo-rle\\nswap-priority = 100\\n' > /etc/systemd/zram-generator.conf
  apt-get -y purge 'linux-image-*' 'linux-modules-*' 2>/dev/null || true
  if [ $FLAVOR = xfce ]; then   # Recommends pull in gnome-shell, which brings gdm3 as the login screen
    if apt-get -s purge gdm3 gnome-shell | grep -E '^Purg (xubuntu|xfce4-session|lightdm)'; then echo 'ABORT: would remove XFCE'; exit 1; fi
    apt-get -y purge gdm3 gnome-shell; apt-get -y autoremove --purge
    echo /usr/sbin/lightdm > /etc/X11/default-display-manager
    ln -sf /lib/systemd/system/lightdm.service /etc/systemd/system/display-manager.service
  fi
  depmod -a $KVER
  echo 'orangepi4pro' > /etc/hostname
  printf '127.0.0.1 localhost\n127.0.1.1 orangepi4pro\n' > /etc/hosts
  locale-gen en_US.UTF-8; update-locale LANG=en_US.UTF-8
  useradd -m -s /bin/bash -G sudo,adm,audio,video,render,input,plugdev,netdev,bluetooth ubuntu || true
  echo ubuntu:ubuntu | chpasswd; chage -d 0 ubuntu          # must change at first login
  systemctl enable a733-board-init.service a733-bluetooth.service a733-firstboot.service a733-wifi-firmware.service
  systemctl set-default graphical.target
  update-initramfs -c -k $KVER
  apt-get clean; rm -rf /var/lib/apt/lists/*
  rm -f /etc/ssh/ssh_host_*; : > /etc/machine-id; rm -f /var/lib/dbus/machine-id
"
umount -R $R/dev $R/proc $R/sys $R/run; trap - EXIT

# NetworkManager must own the network devices. GNOME's ubuntu-settings ships this netplan file; XFCE has no
# equivalent (the Xubuntu installer writes it), so without it every device stays 'unmanaged' and nothing connects.
if ! grep -qs 'renderer: NetworkManager' $R/usr/lib/netplan/*.yaml $R/etc/netplan/*.yaml; then
  printf 'network:\n  version: 2\n  renderer: NetworkManager\n' > $R/etc/netplan/01-network-manager-all.yaml
  chmod 600 $R/etc/netplan/01-network-manager-all.yaml
fi

cat > $R/etc/fstab <<EOF
UUID=$ROOT_UUID  /          ext4  errors=remount-ro  0 1
UUID=${ESP_ID:0:4}-${ESP_ID:4:4}  /boot/efi  vfat  umask=0077  0 1
EOF
mkdir -p $R/boot/efi

echo "== 4. disk image"
ROOT_MB=$(( $(du -sm $R | cut -f1) * 13 / 10 + 512 ))
IMG=$OUT/ubuntu-26.04-orangepi4pro-edk2-$FLAVOR.img
rm -f $IMG; truncate -s $(( ROOT_MB + 512 + 2 ))M $IMG
sgdisk -Z -n1:2048:+512M -t1:ef00 -c1:EFI -n2:0:0 -t2:8300 -c2:ubuntu-root $IMG >/dev/null
LOOP=$(losetup -Pf --show $IMG)
mkfs.vfat -F32 -n UBUNTU-EFI -i $ESP_ID ${LOOP}p1 >/dev/null
mkfs.ext4 -q -L ubuntu-root -U $ROOT_UUID ${LOOP}p2
M=$W/mnt; mkdir -p $M; mount ${LOOP}p2 $M; mkdir -p $M/boot/efi; mount ${LOOP}p1 $M/boot/efi
cp -a $R/. $M/
cp $W/bsp/boot/vmlinuz-a733 $W/bsp/boot/a733.dtb $M/boot/efi/
cp $R/boot/initrd.img-$KVER $M/boot/efi/initrd-a733
for d in dev proc sys; do mount --bind /$d $M/$d; done
chroot $M grub-install --target=arm64-efi --removable --no-nvram --efi-directory=/boot/efi \
  --boot-directory=/boot/efi/boot >/dev/null
for d in dev proc sys; do umount $M/$d; done
CMD="root=UUID=$ROOT_UUID rootwait rootfstype=ext4 quiet splash plymouth.ignore-serial-consoles video=HDMI-A-1:e console=ttyS0,115200 console=tty1"
for G in $M/boot/efi/boot/grub/grub.cfg $M/boot/efi/EFI/BOOT/grub.cfg; do
  mkdir -p $(dirname $G)
  cat > $G <<EOF
set timeout=3
set default=0
menuentry "Ubuntu 26.04 ($FLAVOR) - Orange Pi 4 Pro (EDK2)" {
    linux /vmlinuz-a733 $CMD
    initrd /initrd-a733
    devicetree /a733.dtb
}
EOF
done
sync; umount $M/boot/efi $M; losetup -d $LOOP
[ "${NO_XZ:-0}" = 1 ] && { ls -lh $IMG; echo "NO_XZ=1: not compressed"; exit 0; }   # compress elsewhere (faster PC)
echo "== 5. compress"
xz -T0 -6 -k -f $IMG
ls -lh $IMG $IMG.xz; sha256sum $IMG.xz
