#!/bin/bash
# build-ubuntu-image.sh <gnome|xfce|server>          Ubuntu 26.04 (default)
# DISTRO=debian build-ubuntu-image.sh <xfce|server>   Debian 13 "trixie", same kernel, boot path and board support
# [DISTRO=debian] build-ubuntu-image.sh retro         a console: boots straight into RetroArch (see step 3b)
#
# Builds the unofficial Ubuntu 26.04 (resolute) image for every A733 board that runs edk2-a733:
# Orange Pi 4 Pro, Orange Pi Zero 3W, Orange Pi Zero 4, Radxa Cubie A7A. EDK2 -> GRUB -> Linux 6.18 (linux-a733).
# GRUB reads the board name the firmware reports (SMBIOS) and picks that board's device tree;
# an unknown board gets no boot entry (scripts/image/grub/grub.cfg).
# Run as root, on an arm64 machine or on x86-64 with qemu-user-static (binfmt with the F flag).
#
#   ART=<dir> (env, default /mnt/hdd-raid/r4-artifacts): source-built linux-a733 outputs, checked against
#       $ART/SHA256SUMS: Image-<v>, modules-<v>.tgz, the three DTBs, libteflon.so (Mesa Teflon, NPU);
#       $ART/gpu: mesa-*-a733-arm64.tar.xz (linux-a733 release, PowerVR), rogue_36.56.104.183_v1.fw +
#       LICENSE.powervr (Imagination, redistributable, unmodified, pinned SHA-256 below).
#   No vendor binaries: the AIC8800 WiFi/BT firmware is fetched on first boot (a733-wifi-firmware).
#
# Output: $OUT/ubuntu-26.04-a733-edk2-<flavor>.img(.xz)
#   MBR, label-id 0xa7330005 (see DISK_ID below). Sectors 1-65535 stay empty: boards whose firmware lives on the SD card
#   (Zero 3W, Cubie A7A) get boot0 + boot package there from tools/sdcard-maker/a733-make-card.
#   p1 ESP (FAT32, 1 GB) at sector 65536: \EFI\BOOT\BOOTAA64.EFI (GRUB) + grub.cfg, vmlinuz-618, \dtb\*.dtb,
#      the firmware's install logs, and room for future firmware-side files
#   p2 root (ext4), grown to fill the disk on first boot.
#   Every install gets its own disk ID and filesystem IDs (installer / a733-firstboot); nothing in the image names
#   a filesystem by ID: GRUB reads the boot disk's PARTUUID at boot, a733-esp-generator mounts that disk's ESP.
#
# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail
FLAVOR=${1:?usage: [DISTRO=debian] build-ubuntu-image.sh <gnome|xfce|server|retro>}
DISTRO=${DISTRO:-ubuntu}
KVER=6.18.65-a733
# 0xa7330005 marks an image that takes its root from the disk GRUB booted from. The edk2-a733 installer replaces it
# with a random disk ID while installing (only for this value: older images had 0xa7330004 written into grub.cfg);
# a733-firstboot replaces it on cards written any other way. Defaults kept: ROOT_UUID/ESP_ID, replaced on first boot.
DISK_ID=a7330005
ROOT_PARTUUID=$DISK_ID-02          # GRUB's fallback only; Linux 6.18 boots without an initrd: root=PARTUUID
ROOT_UUID=2b0f4a73-a733-4e2d-9c1a-0e6d6b2d0001
ESP_ID=A7330001
ESP_START=65536                    # sectors; a733-make-card refuses images whose first partition starts earlier
ESP_MB=1024                        # the ESP cannot grow after install (root follows it), so leave headroom now
case $DISTRO in
  ubuntu) SUITE=resolute; MIRROR=http://ports.ubuntu.com/ubuntu-ports; COMPONENTS="main restricted universe multiverse"
          NAME=Ubuntu; IMGNAME=ubuntu-26.04; LOGIN=ubuntu; KEYRING= ;;
  # Debian: its own PowerVR Mesa build ($ART/gpu/mesa-*-trixie-arm64). libteflon is built against Ubuntu 26.04's
  # libraries only, so there is no NPU demo in a Debian image yet.
  debian) SUITE=trixie; MIRROR=http://deb.debian.org/debian; COMPONENTS="main contrib non-free non-free-firmware"
          NAME=Debian; IMGNAME=debian-13; LOGIN=debian; KEYRING=--keyring=/usr/share/keyrings/debian-archive-keyring.gpg ;;
  *) echo "DISTRO must be ubuntu or debian"; exit 1 ;;
esac
ART=${ART:-/mnt/hdd-raid/r4-artifacts}
OUT=${OUT:-/var/tmp/a733-img}
HERE=$(dirname "$(readlink -f "$0")")
DTBS="sun60i-a733-orangepi-4-pro.dtb sun60i-a733-orangepi-zero3w.dtb sun60i-a733-orangepi-zero4.dtb sun60i-a733-cubie-a7a-bya.dtb"
GPU_FW=rogue_36.56.104.183_v1.fw
GPU_FW_SHA=1db1c399c17401d1f79d46c880db81c724d748c784d4639433b076aba2f9c0d2
NPU_PIP="ai-edge-litert==2.4.1 numpy==2.5.5 pillow==13.0.0"   # the versions tested with libteflon on the boards
CORAL_COMMIT=104342d2d3480b3e66203073dac24f4e2dbb4c41    # google-coral/test_data, pinned
# Retro image: RetroArch's controller profiles (libretro/retroarch-joypad-autoconfig, MIT), pinned by commit and SHA-256.
# RETRO_LICENCE_GATE=0 and RETRO_EXTRA_CORES="pkg ..." are for forks: see scripts/image/retro/cores.conf.
JOYPAD_COMMIT=054056810fc306ab307498511d0c2971cadd7420
JOYPAD_SHA=2d146eb5e4f0d6d39a6046bda8e2161e82b1493577591d44fadde5ebd350818e
RETRO_LICENCE_GATE=${RETRO_LICENCE_GATE:-1}
RETRO_EXTRA_CORES=${RETRO_EXTRA_CORES:-}

case $DISTRO-$FLAVOR in
  ubuntu-gnome) DESKTOP="ubuntu-desktop-minimal gdm3" ;;
  ubuntu-xfce)  DESKTOP="xubuntu-desktop-minimal lightdm blueman labwc xwayland wlr-randr swaylock" ;;
  # Debian's standard XFCE task, without the office suite it recommends (about 400 MB; "apt install libreoffice" adds it)
  debian-xfce)  DESKTOP="task-xfce-desktop lightdm blueman network-manager-gnome labwc xwayland wlr-randr swaylock libreoffice-core- libreoffice-common-" ;;
  # no desktop: console and SSH. The board answers to <hostname>.local (avahi), security updates install themselves.
  # libpam-systemd, dbus-user-session and polkitd give a login its session and nmcli its permissions; in the desktop images
  # they come with the desktop.
  *-server|*-retro) DESKTOP="libpam-systemd libnss-systemd dbus-user-session polkitd avahi-daemon libnss-mdns unattended-upgrades cron logrotate man-db bash-completion vim-tiny htop rsync usbutils pciutils file zstd" ;;
  *) echo "no such image: $DISTRO $FLAVOR (ubuntu: gnome xfce server retro; debian: xfce server retro)"; exit 1 ;;
esac
# retro = the server system plus RetroArch in a kiosk. cage is the one-window Wayland compositor, libvulkan1 the Vulkan
# loader (the driver is this image's own Mesa), PipeWire carries the sound to HDMI.
[ $FLAVOR = retro ] && DESKTOP="$DESKTOP retroarch retroarch-assets libretro-core-info cage libvulkan1 pipewire pipewire-pulse wireplumber alsa-utils"
# SLIM: images with no desktop (server, retro). Every test below that used to ask "is this the server image?" asks this.
SLIM=0; case $FLAVOR in server|retro) SLIM=1 ;; esac
[ $FLAVOR = server ] && BOOT_TARGET=multi-user.target || BOOT_TARGET=graphical.target   # retro: the kiosk is its "desktop"
# A server has no use for glxinfo and QEMU's windows (GTK, Spice, OpenGL): together they bring GTK, LLVM and Mesa, about
# 500 MB. Virtual machines use -nographic or VNC; "apt install qemu-system-gui" brings the window back.
[ $SLIM = 1 ] && GUI_TOOLS="" || GUI_TOOLS=mesa-utils         # mesa-utils = glxinfo -B, to see the GPU in use
[ $FLAVOR = server ] && QEMU_LESS="qemu-system-gui- qemu-system-modules-spice- qemu-system-modules-opengl- qemu-block-extra-" || QEMU_LESS=""
KVM=1; [ $FLAVOR = retro ] && KVM=0     # a games console has no use for virtual machines: no QEMU in the retro image
# cron, logrotate and unattended-upgrades recommend "a mail server or a mail program". Left to itself apt installs
# exim4 (22 s of the first boot and a listening service on a games console); with exim4 excluded it picked sendmail
# instead. So on the retro image these three go in first WITHOUT their recommendations; apt does not come back for
# the recommendations of a package that is already installed.
NO_MTA_FIRST=; [ $FLAVOR = retro ] && NO_MTA_FIRST="cron logrotate unattended-upgrades"
# The installer list holds one entry of about 255 bytes per xz block and may not pass 256 KB; the server image uses the
# largest block every released installer accepts (64 MiB raw, 32 MiB compressed: MAX_BLOCK_* in InstallOsImage.c).
[ $SLIM = 1 ] && XZ_BLOCK=64MiB || XZ_BLOCK=24MiB
case $FLAVOR in
  server) EXTRA_ARGS="" ;;
  retro)  EXTRA_ARGS="quiet" ;;      # no boot text over the picture; there is no splash package to show instead
  *)      EXTRA_ARGS="quiet splash plymouth.ignore-serial-consoles" ;;
esac
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 1; }
if [ "$(uname -m)" != aarch64 ] && ! grep -qs '^flags:.*F' /proc/sys/fs/binfmt_misc/qemu-aarch64; then
  echo "not arm64 and no qemu-aarch64 binfmt with the F flag: install qemu-user-static"; exit 1
fi

echo "== 0. inputs"
(cd $ART && sha256sum -c --quiet SHA256SUMS)
for f in Image-$KVER modules-$KVER.tgz $DTBS; do
  grep -q " $f\$" $ART/SHA256SUMS || { echo "$f is not listed in $ART/SHA256SUMS"; exit 1; }; done
echo "$GPU_FW_SHA  $ART/gpu/$GPU_FW" | sha256sum -c --quiet
[ -f $ART/gpu/LICENSE.powervr ] || { echo "missing $ART/gpu/LICENSE.powervr"; exit 1; }
if [ $DISTRO = ubuntu ]; then
  grep -q " libteflon.so\$" $ART/SHA256SUMS || { echo "libteflon.so is not listed in $ART/SHA256SUMS"; exit 1; }
fi
MESA_TAR=$(ls $ART/gpu/mesa-*-a733-$SUITE-arm64.tar.xz | head -1)   # built against this release's libraries
[ -f "$MESA_TAR" ] || { echo "missing the PowerVR Mesa tarball for $SUITE in $ART/gpu"; exit 1; }
for f in $HERE/grub/grub.cfg $HERE/rootfs/a733-firstboot $HERE/rootfs/a733-esp-generator; do [ -f $f ] || { echo "missing $f"; exit 1; }; done

mkdir -p $OUT
W=$OUT/$([ $DISTRO = ubuntu ] || echo $DISTRO-)$FLAVOR; R=$W/rootfs
umount -R $R 2>/dev/null || true
# The build machine's /dev is bind-mounted in here while packages install. Deleting this folder with that mount still in
# place would delete the machine's own device files, so stop if anything is left mounted.
if grep -q " $(readlink -f $W 2>/dev/null || echo $W)/" /proc/mounts; then echo "still mounted below $W: unmount it first"; exit 1; fi
if [ "${RESUME:-0}" = 1 ] && [ -x $R/usr/bin/apt-get ]; then
  echo "== 1. RESUME: reusing $R"
else
  rm -rf --one-file-system $W; mkdir -p $W
  echo "== 1. base system ($SUITE arm64)"
  mmdebstrap --arch=arm64 --variant=minbase --components="$COMPONENTS" $KEYRING \
  --include=apt,systemd-sysv,sudo,locales,tzdata,ca-certificates,grub-efi-arm64-bin,dosfstools,e2fsprogs,cloud-guest-utils,gdisk,openssh-server,network-manager,wpasupplicant,wireless-regdb,iw,bluez,rfkill,mtd-utils,nano,less,curl,chrony,libdrm2,libexpat1 \
  $SUITE $R $MIRROR
fi

# mmdebstrap writes only the release suite: add updates and security. (The Ubuntu images up to r7 lacked this: they never
# saw an update.)
if [ $DISTRO = ubuntu ]; then
  cat > $R/etc/apt/sources.list.d/ubuntu.sources <<EOF
Types: deb
URIs: $MIRROR
Suites: $SUITE $SUITE-updates $SUITE-security
Components: $COMPONENTS
Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg
EOF
  echo "# Ubuntu's package sources are in /etc/apt/sources.list.d/ubuntu.sources" > $R/etc/apt/sources.list
  rm -f $R/etc/apt/sources.list.d/0000*.list
fi
if [ $DISTRO = debian ]; then
  cat > $R/etc/apt/sources.list <<EOF
deb http://deb.debian.org/debian $SUITE $COMPONENTS
deb http://deb.debian.org/debian $SUITE-updates $COMPONENTS
deb http://deb.debian.org/debian-security $SUITE-security $COMPONENTS
EOF
  rm -f $R/etc/apt/sources.list.d/0000*.list
fi

echo "== 2. board support"
# Linux 6.18 modules (linux-a733, source-built; etnaviv carries the NPU hwdb entry)
mkdir -p $R/usr/lib/modules; rm -rf $R/usr/lib/modules/$KVER
tar -C $R/usr/lib/modules -xzf $ART/modules-$KVER.tgz
rm -f $R/usr/lib/modules/$KVER/build $R/usr/lib/modules/$KVER/source   # links into the build host
# GPU: Mesa with the PowerVR fixes (/usr/local and /etc/glvnd) + Imagination's firmware and its licence
tar -C $R -xpJf "$MESA_TAR"
install -D -m 644 $ART/gpu/$GPU_FW $R/usr/lib/firmware/powervr/$GPU_FW
install -D -m 644 $ART/gpu/LICENSE.powervr $R/usr/share/doc/a733-powervr-firmware/LICENSE.powervr
# NPU: Mesa Teflon delegate for TensorFlow Lite / LiteRT (libteflon.so; source: Mesa 3978c342 + linux-a733 mesa/npu)
NPU=0; [ $DISTRO = ubuntu ] && NPU=1
[ $NPU = 1 ] && install -D -m 755 $ART/libteflon.so $R/usr/local/lib/aarch64-linux-gnu/libteflon.so
# NPU demo: a733-npu-demo (MobileDet, CPU vs NPU) + sample models and picture from google-coral/test_data (Apache-2.0),
# downloaded here and pinned by SHA-256. The LiteRT runtime goes into /opt/a733-npu in step 3.
if [ $NPU = 1 ]; then
NPU_SHARE=$R/usr/local/share/a733-npu; mkdir -p $NPU_SHARE
CORAL=https://github.com/google-coral/test_data/raw/$CORAL_COMMIT
while read -r sha f; do
  curl -sfL --retry 3 -o $NPU_SHARE/$f "$CORAL/$f"
  echo "$sha  $NPU_SHARE/$f" | sha256sum -c --quiet || { echo "NPU sample $f: checksum mismatch"; exit 1; }
done <<'SUMS'
42fb3d70ffb7bb37dd518f730f7be784b831c2078f30c497d0019cc2e987fa26 ssd_mobilenet_v2_coco_quant_postprocess.tflite
32c486140391eb4dc43fca7113ad392be632dc5366687f2731f73d740678693f ssdlite_mobiledet_coco_qat_postprocess.tflite
c43444bf3b1b1e3080551ca194bd231da4b67f20fc91454502915a6b806b614f grace_hopper.bmp
dc183f003fc753c4c43fae6fdf7f387559449573f13fa32e517fb7453fd380f1 coco_labels.txt
SUMS
printf '%s\n' "Sample models, picture and labels from https://github.com/google-coral/test_data ($CORAL_COMMIT)," \
  "Copyright Google LLC, Apache License 2.0: https://www.apache.org/licenses/LICENSE-2.0" > $NPU_SHARE/NOTICE
install -m 755 $HERE/rootfs/a733-npu-demo $R/usr/local/bin/a733-npu-demo
fi
# AIC8800 WiFi/BT firmware is NOT shipped (redistribution licence unresolved upstream):
# a733-wifi-firmware downloads it from Orange Pi's public repo on first boot.
rm -rf $R/usr/lib/firmware/aic8800d80 $R/usr/local/bin/hciattach_opi
install -m 755 $HERE/rootfs/a733-wifi-firmware $R/usr/local/sbin/a733-wifi-firmware
mkdir -p $R/etc/NetworkManager/dispatcher.d
install -m 755 $HERE/rootfs/90-a733-wifi-firmware $R/etc/NetworkManager/dispatcher.d/90-a733-wifi-firmware
install -m 755 $HERE/rootfs/a733-ethernet-leds $R/usr/local/sbin/a733-ethernet-leds
install -m 755 $HERE/rootfs/90-a733-ethernet-leds $R/etc/NetworkManager/dispatcher.d/90-a733-ethernet-leds
for s in a733-board-init a733-bt-addr a733-bt-reset a733-firstboot; do install -m 755 $HERE/rootfs/$s $R/usr/local/sbin/$s; done
sed -i -e "s/@DISK_ID@/$DISK_ID/" -e "s/@ROOT_UUID@/$ROOT_UUID/" -e "s/@ESP_UUID@/${ESP_ID:0:4}-${ESP_ID:4:4}/" \
  $R/usr/local/sbin/a733-firstboot
grep -q '@' $R/usr/local/sbin/a733-firstboot && { echo "unfilled placeholder in a733-firstboot"; exit 1; }
mkdir -p $R/etc/systemd/system-generators
install -m 755 $HERE/rootfs/a733-esp-generator $R/etc/systemd/system-generators/a733-esp-generator
cp $HERE/rootfs/*.service $R/etc/systemd/system/
cp $HERE/rootfs/70-a733-no-acl.rules $R/etc/udev/rules.d/
install -m 644 $HERE/rootfs/61-a733-gpu-name.rules $R/etc/udev/rules.d/61-a733-gpu-name.rules
# The hardware watchdog is NOT armed in the image: a733-firstboot switches it on only on boards where a watchdog reset
# is known to restart the board (see the comment in 60-a733-watchdog.conf).
install -D -m 644 $HERE/rootfs/60-a733-watchdog.conf $R/usr/local/share/a733/60-a733-watchdog.conf
mkdir -p $R/etc/X11/xorg.conf.d && install -m 644 $HERE/rootfs/20-a733-display.conf $R/etc/X11/xorg.conf.d/20-a733-display.conf
if [ $FLAVOR = xfce ]; then
  # Xorg (login screen, and the X11 session as the fallback) draws with the CPU: glamor on zink is 10 to 30 times slower.
  sed -i 's|^\tDriver     "modesetting"$|&\n\tOption     "AccelMethod" "none"|' $R/etc/X11/xorg.conf.d/20-a733-display.conf
  grep -q 'AccelMethod' $R/etc/X11/xorg.conf.d/20-a733-display.conf || { echo "display config: AccelMethod not inserted"; exit 1; }
  install -m 644 $HERE/rootfs/62-a733-display-link.rules $R/etc/udev/rules.d/62-a733-display-link.rules
fi
for t in man-db fstrim e2scrub_all apt-daily apt-daily-upgrade fwupd-refresh; do
  install -D -m 644 $HERE/rootfs/a733-after-boot.conf $R/etc/systemd/system/$t.timer.d/a733-after-boot.conf
done
printf 'aic8800_fdrv\n' > $R/etc/modules-load.d/aic8800.conf
# a733-config: SPI firmware status/backup/update (Orange Pi 4 Pro only; refuses other boards by compatible)
install -m 755 $HERE/../../tools/a733-config/a733-config $R/usr/local/sbin/a733-config
install -D -m 755 $HERE/../../tools/spi-release/flash-spi.sh $R/usr/local/lib/a733-config/flash-spi.sh
if [ $FLAVOR = retro ]; then
  RS=$HERE/rootfs/retro
  for f in $RS/a733-retro.service $RS/a733-retro.pam $RS/a733-retro-session $RS/defaults.cfg $RS/fixed.cfg \
           $RS/80-a733-retro-usb.rules $RS/a733_powervr_icd.json $RS/README-roms.txt $HERE/retro/cores.conf \
           $RS/journald-a733-retro.conf $RS/60-a733-retro-writeback.conf $RS/a733-hdmi-fallback \
           $RS/50-a733-retro-volume.conf $RS/a733-retro-playlists $HERE/retro/make-fallback-edid.py; do
    [ -f $f ] || { echo "missing $f"; exit 1; }; done
  install -m 644 $RS/a733-retro.service $R/etc/systemd/system/a733-retro.service
  install -D -m 644 $RS/a733-retro.pam $R/etc/pam.d/a733-retro
  install -m 755 $RS/a733-retro-session $R/usr/local/bin/a733-retro-session
  install -D -m 644 $RS/defaults.cfg $R/etc/a733-retro/defaults.cfg
  install -m 644 $RS/fixed.cfg $R/etc/a733-retro/fixed.cfg
  install -m 644 $RS/80-a733-retro-usb.rules $R/etc/udev/rules.d/80-a733-retro-usb.rules
  # The Mesa tarball registers no Vulkan driver (on the desktop images the distribution's own Vulkan package does,
  # and its file then loads this Mesa). This image has no such package, so it names the PowerVR driver itself.
  install -D -m 644 $RS/a733_powervr_icd.json $R/etc/vulkan/icd.d/a733_powervr_icd.json
  install -D -m 644 $HERE/retro/cores.conf $R/etc/a733-retro/cores.conf
  install -D -m 644 $RS/README-roms.txt $R/etc/a733-retro/README-roms.txt
  install -D -m 644 $RS/journald-a733-retro.conf $R/etc/systemd/journald.conf.d/a733-retro.conf
  install -m 755 $RS/a733-hdmi-fallback $R/usr/local/sbin/a733-hdmi-fallback
  install -m 755 $RS/a733-retro-playlists $R/usr/local/bin/a733-retro-playlists
  mkdir -p $R/usr/local/share/a733-retro && python3 $HERE/retro/make-fallback-edid.py $R/usr/local/share/a733-retro/hdmi-fallback.edid
  install -D -m 644 $RS/50-a733-retro-volume.conf $R/etc/wireplumber/wireplumber.conf.d/50-a733-retro-volume.conf
  install -D -m 644 $RS/60-a733-retro-writeback.conf $R/etc/sysctl.d/60-a733-retro-writeback.conf
  # Controller profiles: without them a pad is "not configured" until its buttons are bound by hand.
  JP=$W/joypad-autoconfig.tar.gz
  curl -sfL --retry 3 -o $JP https://github.com/libretro/retroarch-joypad-autoconfig/archive/$JOYPAD_COMMIT.tar.gz
  echo "$JOYPAD_SHA  $JP" | sha256sum -c --quiet || { echo "controller profiles: checksum mismatch"; exit 1; }
  AC=$R/usr/local/share/a733-retro/autoconfig; rm -rf $AC; mkdir -p $AC
  tar -C $AC --strip-components=1 -xzf $JP retroarch-joypad-autoconfig-$JOYPAD_COMMIT/udev retroarch-joypad-autoconfig-$JOYPAD_COMMIT/COPYING
  [ "$(ls $AC/udev/*.cfg | wc -l)" -gt 300 ] || { echo "controller profiles: too few unpacked"; exit 1; }
  rm -f $JP
fi
cat > $R/etc/apt/preferences.d/no-generic-kernel <<'EOF'
# The A733 boards need the linux-a733 kernel shipped in this image (the distribution's kernel lacks their drivers).
Package: linux-image-* linux-modules-* linux-generic* linux-headers-* linux-image linux-virtual* flash-kernel
Pin: release *
Pin-Priority: -1
EOF

echo "== 3. desktop: $FLAVOR"
# Plain (non-recursive) binds, each made a slave right away, parent before child: binds of the host's shared /dev
# otherwise propagate every mount under one chroot to the host and to other builds' chroots (two builds at once left
# /dev/pts busy), and recursive binds would drag in the host's submounts (/run/user/<uid> FUSE, binfmt_misc) that
# then do not unmount.
for d in dev dev/pts proc sys run; do mount --bind /$d $R/$d; mount --make-slave $R/$d; done
trap 'umount -R $R/dev $R/proc $R/sys $R/run 2>/dev/null || true' EXIT
chroot $R bash -euxc "
  export DEBIAN_FRONTEND=noninteractive
  apt-get update
  apt-get -y full-upgrade              # the base system came from the release suite alone
  [ -z \"$NO_MTA_FIRST\" ] || apt-get install -y --no-install-recommends $NO_MTA_FIRST
  apt-get install -y $DESKTOP chrony   # no RTC battery: the clock must come from NTP
  # 4 GB boards running a desktop had no swap at all (OOM killed the session under load): compressed swap in RAM.
  apt-get install -y systemd-zram-generator
  apt-get install -y whiptail python3 curl iputils-ping $GUI_TOOLS   # whiptail, python3, curl: a733-config
  # NPU runtime for a733-npu-demo and the user's own models: LiteRT (Apache-2.0) in a venv, versions pinned
  if [ $NPU = 1 ]; then
    apt-get install -y python3-venv
    python3 -m venv /opt/a733-npu
    /opt/a733-npu/bin/pip install --no-cache-dir $NPU_PIP
    /opt/a733-npu/bin/python -c 'import ai_edge_litert.interpreter, numpy, PIL'
  fi
  systemctl disable e2scrub_reap.service 2>/dev/null || true   # LVM snapshots only; 11 s of SD card reads at every boot
  systemctl mask fwupd-refresh.timer   # LVFS has no firmware for these boards; it only failed on clockless first boots
  printf '[zram0]\\nzram-size = min(ram / 2, 4096)\\ncompression-algorithm = lzo-rle\\nswap-priority = 100\\n' > /etc/systemd/zram-generator.conf
  apt-get -y purge 'linux-image-*' 'linux-modules-*' 2>/dev/null || true
  if [ $DISTRO-$FLAVOR = ubuntu-xfce ]; then   # Recommends pull in gnome-shell, which brings gdm3 as the login screen
    if apt-get -s purge gdm3 gnome-shell | grep -E '^Purg (xubuntu|xfce4-session|lightdm)'; then echo 'ABORT: would remove XFCE'; exit 1; fi
    apt-get -y purge gdm3 gnome-shell; apt-get -y autoremove --purge
    echo /usr/sbin/lightdm > /etc/X11/default-display-manager
    ln -sf /lib/systemd/system/lightdm.service /etc/systemd/system/display-manager.service
  fi
  depmod -a $KVER
  ldconfig
  echo a733 > /etc/hostname        # a733-firstboot renames it after the board
  printf '127.0.0.1 localhost\n127.0.1.1 a733\n' > /etc/hosts
  sed -i 's/^# *en_US.UTF-8 UTF-8/en_US.UTF-8 UTF-8/' /etc/locale.gen 2>/dev/null || true   # Debian lists locales here
  locale-gen en_US.UTF-8 || locale-gen; update-locale LANG=en_US.UTF-8
  for g in sudo adm audio video render input plugdev netdev bluetooth kvm; do getent group \$g >/dev/null || groupadd -r \$g; done
  id $LOGIN >/dev/null 2>&1 || useradd -m -s /bin/bash -G sudo,adm,audio,video,render,input,plugdev,netdev,bluetooth $LOGIN
  echo $LOGIN:$LOGIN | chpasswd; chage -d 0 $LOGIN          # must change at first login
  # Virtual machines: edk2-a733 v1.1+ starts Linux at EL2, so KVM works. QEMU for arm64 guests, its UEFI firmware
  # (qemu-efi-aarch64 = AAVMF), and the kvm group for the user (an SSH login does not get the desktop's ACL on /dev/kvm).
  if [ $KVM = 1 ]; then
    apt-get install -y qemu-system-arm qemu-efi-aarch64 qemu-utils $QEMU_LESS
    usermod -aG kvm $LOGIN
  fi
  systemctl enable a733-board-init.service a733-bluetooth.service a733-firstboot.service a733-wifi-firmware.service
  systemctl set-default $BOOT_TARGET
  apt-get clean; rm -rf /var/lib/apt/lists/*
  rm -f /etc/ssh/ssh_host_*; : > /etc/machine-id; rm -f /var/lib/dbus/machine-id
"
if [ $FLAVOR = retro ]; then
  echo "== 3b. retro: cores (licence gate $RETRO_LICENCE_GATE), kiosk user, library check"
  CORES=$(sed -e 's/#.*//' -e 's/|.*//' $HERE/retro/cores.conf | tr -s ' \n' ' ')
  # A733 Arcade's source: the front end and the firmware UI library it draws with. Built inside the image (step 3b).
  TOP=$(cd $HERE/../.. && pwd); AS=$R/usr/local/src/a733-arcade
  rm -rf $AS; mkdir -p $AS/tools $AS/Silicon/Allwinner/A733Pkg/Library $AS/Silicon/Allwinner/A733Pkg/Include
  cp -r $TOP/tools/arcade $AS/tools/
  cp -r $TOP/Silicon/Allwinner/A733Pkg/Library/ByaiGfxLib $AS/Silicon/Allwinner/A733Pkg/Library/
  cp -r $TOP/Silicon/Allwinner/A733Pkg/Include/Library $AS/Silicon/Allwinner/A733Pkg/Include/
  rm -rf $AS/tools/arcade/a733-arcade $AS/tools/arcade/test_render $AS/tools/arcade/test   # no built files, no test tools
  cp $TOP/LICENSE $AS/
  install -m 755 $HERE/retro/setup-in-chroot.sh $R/tmp/a733-retro-setup.sh
  chroot $R env LOGIN=$LOGIN CORES="$CORES $RETRO_EXTRA_CORES" RETRO_LICENCE_GATE=$RETRO_LICENCE_GATE bash -eu /tmp/a733-retro-setup.sh
  rm -f $R/tmp/a733-retro-setup.sh
fi
umount -R $R/dev $R/proc $R/sys $R/run; trap - EXIT
# mmdebstrap copies the build machine's resolv.conf (needed until here); NetworkManager writes the real one at boot.
rm -f $R/etc/resolv.conf; echo "# Written by NetworkManager when a connection comes up" > $R/etc/resolv.conf
if [ $FLAVOR = xfce ]; then   # after the packages: these must win over their files
  [ -f $R/usr/share/wayland-sessions/xfce-wayland.desktop ] || { echo "no XFCE Wayland session in this image"; exit 1; }
  cat $HERE/rootfs/a733-wayland.env >> $R/etc/environment
  install -D -m 644 $HERE/rootfs/50-a733-xfce-session.conf $R/etc/lightdm/lightdm.conf.d/50-a733-xfce-session.conf
  install -m 755 $HERE/rootfs/a733-lock $R/usr/local/bin/a733-lock
  for d in $(ls -d $R/etc/xdg/xdg-*/xfce4 $R/etc/xdg/xfce4 2>/dev/null); do
    python3 - $d/xfconf/xfce-perchannel-xml $HERE/rootfs <<'PY'
# set one default per channel: edit the distribution's file if there is one, else install ours
import os, shutil, sys, xml.etree.ElementTree as E
d, src = sys.argv[1:]; os.makedirs(d, exist_ok=True)
for ch, key, val in (('xfwm4', 'vblank_mode', 'off'), ('xfce4-session', 'LockCommand', '/usr/local/bin/a733-lock')):
    f = f'{d}/{ch}.xml'
    if not os.path.exists(f): shutil.copyfile(f'{src}/a733-{ch}.xml', f); os.chmod(f, 0o644); continue
    t = E.parse(f); r = t.getroot(); g = r.find("property[@name='general']")
    if g is None: g = E.SubElement(r, 'property', name='general', type='empty')
    v = g.find(f"property[@name='{key}']")
    if v is None: v = E.SubElement(g, 'property', name=key)
    v.set('type', 'string'); v.set('value', val); t.write(f, encoding='UTF-8', xml_declaration=True)
PY
  done
fi

# NetworkManager must own the network devices. GNOME's ubuntu-settings ships this netplan file; XFCE has no
# equivalent (the Xubuntu installer writes it), so without it every device stays 'unmanaged' and nothing connects.
if [ $DISTRO = ubuntu ] && ! grep -qs 'renderer: NetworkManager' $R/usr/lib/netplan/*.yaml $R/etc/netplan/*.yaml; then
  printf 'network:\n  version: 2\n  renderer: NetworkManager\n' > $R/etc/netplan/01-network-manager-all.yaml
  chmod 600 $R/etc/netplan/01-network-manager-all.yaml
fi

# No filesystem IDs here: another drive with a copy of this image would match them. "/" is whatever the kernel mounted
# (root=PARTUUID from GRUB); this line only gives its options and turns on the root fsck. /boot/efi is mounted by
# /etc/systemd/system-generators/a733-esp-generator from the same disk.
cat > $R/etc/fstab <<EOF
/dev/root  /  ext4  errors=remount-ro  0 1
EOF
mkdir -p $R/boot/efi

echo "== 4. disk image (MBR, ESP at sector $ESP_START)"
ROOT_MB=$(( $(du -sm $R | cut -f1) * 13 / 10 + 512 ))
IMG=$OUT/$IMGNAME-a733-edk2-$FLAVOR.img
rm -f $IMG; truncate -s $(( ESP_START / 2048 + ESP_MB + ROOT_MB ))M $IMG
sfdisk -q $IMG <<EOF
label: dos
label-id: 0x$DISK_ID
start=$ESP_START, size=$(( ESP_MB * 2048 )), type=ef
start=$(( ESP_START + ESP_MB * 2048 )), type=83
EOF
LOOP=$(losetup -Pf --show $IMG)
mkfs.vfat -F32 -n UBUNTU-EFI -i $ESP_ID ${LOOP}p1 >/dev/null
mkfs.ext4 -q -L ubuntu-root -U $ROOT_UUID -O metadata_csum_seed ${LOOP}p2   # csum_seed: first boot can change the UUID while mounted
M=$W/mnt; mkdir -p $M; mount ${LOOP}p2 $M; mkdir -p $M/boot/efi; mount ${LOOP}p1 $M/boot/efi
cp -a $R/. $M/
E=$M/boot/efi
install -m 644 $ART/Image-$KVER $E/vmlinuz-618
mkdir -p $E/dtb $E/EFI/BOOT
for d in $DTBS; do install -m 644 $ART/$d $E/dtb/$d; done
# GRUB with no device in its prefix: it reads \EFI\BOOT\grub.cfg from the volume it was loaded from ($cmdpath),
# never from a disk found by UUID (an older card with the same UUID must not supply the menu).
chroot $M grub-mkimage -O arm64-efi -p /EFI/BOOT -o /boot/efi/EFI/BOOT/BOOTAA64.EFI \
  part_msdos part_gpt fat ext2 normal linux fdt smbios configfile echo test regexp probe sleep ls cat \
  efi_gop gfxterm font all_video
sed -e "s/@ROOT_PARTUUID@/$ROOT_PARTUUID/" -e "s/@EXTRA_ARGS@/$EXTRA_ARGS/" -e "s/\"Ubuntu - Linux/\"$NAME - Linux/" \
  $HERE/grub/grub.cfg > $E/EFI/BOOT/grub.cfg
grep -q '@' $E/EFI/BOOT/grub.cfg && { echo "unfilled placeholder in grub.cfg"; exit 1; }
sync; umount $M/boot/efi $M; losetup -d $LOOP
echo "image: $IMG"
[ "${NO_XZ:-0}" = 1 ] && { ls -lh $IMG; echo "NO_XZ=1: not compressed"; exit 0; }
echo "== 5. compress"
xz -T0 -6 --block-size=$XZ_BLOCK -k -f $IMG
xz --robot -lvv $IMG.xz | awk -F'\t' '$1=="block" && ($7 > 32*1048576 || $8 > 64*1048576) {print "block", $2, "is too big for the installer:", $7, $8; bad=1} END {exit bad}'
ls -lh $IMG $IMG.xz; sha256sum $IMG.xz
