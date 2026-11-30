# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
set -e
R=/mnt/u; mountpoint -q $R && umount $R; mount /dev/nvme0n1p2 $R
grep -q byai-a733 $R/etc/hostname
cat > $R/usr/local/sbin/a733-board-init <<'S'
#!/bin/bash
# Orange Pi 4 Pro (A733) board bring-up for Ubuntu - the same steps the vendor
# Debian does in /usr/lib/orangepi/orangepi-hardware-optimization (orangepi4pro).
# Without them the on-board USB hub (keyboard/mouse) has no power.
G=/sys/class/gpio
[ -e $G/gpio40 ] || echo 40 > $G/export          # PB8 = on-board USB hub enable
echo out > $G/gpio40/direction
echo 1   > $G/gpio40/value
R=/sys/devices/platform/soc@3000000/10.usbc0/otg_role
# Pad to 64 bytes: the vendor driver sprintf()s a 35-byte message into the write buffer (heap overrun otherwise).
[ -w $R ] && printf 'usb_host%56s\n' '' > $R || true   # USB0 / USB3 port as host
exit 0
S
chmod 755 $R/usr/local/sbin/a733-board-init
cat > $R/etc/systemd/system/a733-board-init.service <<'S'
[Unit]
Description=Orange Pi 4 Pro board init (USB hub power, USB host role)
DefaultDependencies=no
After=systemd-udevd.service
Before=display-manager.service

[Service]
Type=oneshot
ExecStart=/usr/local/sbin/a733-board-init
RemainAfterExit=yes

[Install]
WantedBy=sysinit.target
S
mkdir -p $R/etc/systemd/system/sysinit.target.wants
ln -sf /etc/systemd/system/a733-board-init.service $R/etc/systemd/system/sysinit.target.wants/a733-board-init.service
printf 'aic8800_fdrv\naic8800_btlpm\n' > $R/etc/modules-load.d/aic8800.conf
ls -l $R/etc/systemd/system/sysinit.target.wants/a733-board-init.service $R/usr/local/sbin/a733-board-init $R/etc/modules-load.d/aic8800.conf
sync; umount $R; echo WRITTEN

# ---- Bluetooth (AIC8800 on ttyS1), as vendor Debian does it --------------
# Needs the vendor hciattach_opi (only libc) copied from the Orange Pi Debian.
R=/mnt/u; mount /dev/nvme0n1p2 $R
install -m 755 /usr/bin/hciattach_opi $R/usr/local/bin/hciattach_opi
cat > $R/etc/systemd/system/a733-bluetooth.service <<'S'
[Unit]
Description=Orange Pi 4 Pro Bluetooth (AIC8800 on ttyS1) - same as vendor Debian
After=a733-board-init.service systemd-modules-load.service
Before=bluetooth.service
Wants=bluetooth.service

[Service]
Type=simple
ExecStartPre=/bin/sh -c "for i in $(seq 1 30); do [ -e /proc/bluetooth/sleep/btwrite ] && break; sleep 1; done; echo 1 > /proc/bluetooth/sleep/btwrite"
ExecStart=/usr/local/bin/hciattach_opi -n -s 1500000 /dev/ttyS1 aic
Restart=on-failure
RestartSec=3

[Install]
WantedBy=multi-user.target
S
ln -sf /etc/systemd/system/a733-bluetooth.service $R/etc/systemd/system/multi-user.target.wants/a733-bluetooth.service
sync; umount $R; echo BT-WRITTEN
