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
[ -w $R ] && echo usb_host > $R || true           # USB0 / USB3 port as host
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
