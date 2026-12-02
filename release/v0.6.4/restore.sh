#!/bin/bash
# restore.sh - put the vendor boot package (U-Boot) back into the SPI flash.
#
# Run as root on the board from the vendor Orange Pi Debian on an SD card (the boot ROM always
# tries the SD card first, so this works even if the SPI firmware does not boot).
# Writes the COMPLETE vendor boot_package_a733_nvme.fex (the vendor's own orangepi-config cuts
# its last 32 KB). Alternatively pass a full 16 MB backup made by install.sh / flash-spi.sh
# (/root/spi-before-*.bin) to write back its package region exactly.
#
# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")"
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 1; }

SRC=${1:-$(ls /usr/lib/linux-u-boot-*/boot_package_a733_nvme.fex 2>/dev/null | head -1 || true)}
[ -n "$SRC" ] && [ -f "$SRC" ] || { echo "usage: restore.sh [boot_package_a733_nvme.fex | spi-before-*.bin]"; exit 1; }

if [ "$(stat -c %s "$SRC")" = 16777216 ]; then             # a full SPI backup: take its package
  T=$(mktemp -d); python3 - "$SRC" "$T/pkg.fex" <<'EOF'
import struct,sys
d=open(sys.argv[1],'rb').read(); assert d[0x40000:0x4000d]==b'sunxi-package', 'no package at 0x40000'
vl=struct.unpack_from('<I',d,0x40024)[0]; open(sys.argv[2],'wb').write(d[0x40000:0x40000+vl])
EOF
  SRC=$T/pkg.fex
fi
bash flash-spi.sh "$SRC" any
echo "Vendor boot package restored. The board boots vendor U-Boot from SPI again."
