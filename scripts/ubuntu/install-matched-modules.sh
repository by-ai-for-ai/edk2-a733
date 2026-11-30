# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
# run as root on the board's Debian: install matched modules into Ubuntu on NVMe
set -e
K=5.15.147-sun60iw2; R=/mnt/u
mkdir -p $R; mountpoint -q $R || mount /dev/nvme0n1p2 $R
find /lib/modules/$K -name "*.ko" | sed "s#.*/##" | sort > /tmp/old.txt
[ -d $R/usr/lib/modules/$K.vendor ] || mv $R/usr/lib/modules/$K $R/usr/lib/modules/$K.vendor
rm -rf $R/usr/lib/modules/$K
tar -C $R/usr/lib/modules -xzf /tmp/mods-sun60iw2.tgz
chroot $R depmod -a $K
find $R/usr/lib/modules/$K -name "*.ko" | sed "s#.*/##" | sort > /tmp/new.txt
echo "vendor-only modules (missing from new build):"; comm -23 /tmp/old.txt /tmp/new.txt
lsinitramfs /mnt/esp/initrd-a733 2>/dev/null | grep -c '\.ko' || true
sync; umount $R; echo DONE
