#!/bin/bash
# restore.sh - put the SPI flash back the way it was before install.sh.
#
#   ./restore.sh                     write back spi-original.bin from this directory EXACTLY (all 16 MB): the flash
#                                    as it was before this kit's first install
#   ./restore.sh spi-backup-X.bin    the same with another full backup (also /root/spi-before-*.bin)
#   ./restore.sh boot_package.fex    write an Orange Pi boot package (vendor U-Boot) at 0x40000 only
#
# Run as root on the board from an Orange Pi SD card (the boot ROM always tries the SD card first, so this works
# even if the firmware in the SPI flash does not start). With no backup and no argument it uses the vendor package
# from /usr/lib/linux-u-boot-*/ (boot_package_a733_nvme.fex on 1.0.6, boot_package.fex on the 6.6 images).
# A full restore rewrites only the 64 KB blocks that differ, then reads the whole flash twice and compares it with
# the backup byte for byte.
#
# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail
KIT=$(dirname "$(readlink -f "$0")")
cd "$KIT"
die() { echo "ABORT: $*" >&2; exit 1; }
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 1; }
command -v flash_erase >/dev/null && command -v mtd_debug >/dev/null || die "needs mtd-utils (apt install mtd-utils)"
read -r _ MTDSIZE ES _ < <(grep '^mtd0:' /proc/mtd) || true
[ "${MTDSIZE:-}" = 01000000 ] && { [ "$ES" = 00010000 ] || [ "$ES" = 00001000 ]; } || {
  cat /proc/mtd; die "want a 16 MB mtd0 with 4 KB or 64 KB erase blocks"; }
ES=$((0x$ES)); BLK=$((0x10000)); MTD=/dev/mtd0

SRC=${1:-}
if [ -z "$SRC" ]; then
  [ -f "$KIT/spi-original.bin" ] && SRC=$KIT/spi-original.bin
  [ -n "$SRC" ] || SRC=$(ls /usr/lib/linux-u-boot-*/boot_package_a733_nvme.fex /usr/lib/linux-u-boot-*/boot_package.fex 2>/dev/null | head -1 || true)
fi
[ -n "$SRC" ] && [ -f "$SRC" ] || die "usage: restore.sh [spi-backup-*.bin | boot_package.fex] (no backup found here)"

if [ "$(stat -c %s "$SRC")" != 16777216 ]; then          # a boot package: the old, package-only path
  head -c 13 "$SRC" | grep -q sunxi-package || die "$SRC is neither a 16 MB backup nor a boot package"
  echo "Writing boot package $SRC ($(sha256sum "$SRC" | cut -c1-16)...) at 0x40000"
  bash "$KIT/flash-spi.sh" "$SRC" any
  echo "Boot package restored. The board boots vendor U-Boot from SPI again."; exit 0
fi

WANT=$(sha256sum "$SRC" | cut -d' ' -f1)
if [ -f "$SRC.sha256" ]; then
  [ "$(cut -d' ' -f1 "$SRC.sha256")" = "$WANT" ] || die "$SRC does not match its .sha256 (damaged backup?)"
fi
echo "Full restore from $SRC"
echo "   backup sha256 $WANT"
if ! head -c 12 "$SRC" | tail -c 8 | grep -q 'eGON.BT0'; then
  if [ "$(head -c $((0x3a000)) "$SRC" | tr -d '\377' | wc -c)" = 0 ]; then
    echo "   NOTE: this backup has an EMPTY boot0 area (the flash had no boot0 when it was taken). Restoring it erases"
    echo "   boot0 and the firmware again; the board then boots from SD/eMMC/NVMe only, as it did before."
  else
    die "$SRC has neither a boot0 nor an erased boot0 area at offset 0: not an SPI backup this kit made"
  fi
fi
if python3 - "$SRC" <<'EOF'
import struct, sys
d = open(sys.argv[1], 'rb').read()
ok = d[0x40000:0x4000d] == b'sunxi-package'
it = struct.unpack_from('<I', d, 0x40000 + 0x40 + 64)[0] if ok else 0
sys.exit(0 if ok and b'EDK2-STUB' in d[0x40000 + it:0x40000 + it + 0x10000] else 1)
EOF
then
  echo "   NOTE: this backup already contains edk2-a733 firmware (it was taken after an install), so restoring it"
  echo "   does not bring back the vendor U-Boot. For that use spi-original.bin or the vendor boot_package.fex."
fi

W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
dd if=${MTD}ro of=$W/a.bin bs=64k status=none
dd if=${MTD}ro of=$W/b.bin bs=64k status=none
cmp -s $W/a.bin $W/b.bin || die "two reads of the flash differ"
cp $W/a.bin /root/spi-before-restore-$(date +%Y%m%d-%H%M%S).bin 2>/dev/null || true
DIFF=$(python3 - "$SRC" $W/a.bin <<'EOF'
import sys
a = open(sys.argv[1], 'rb').read(); b = open(sys.argv[2], 'rb').read()
print(' '.join(str(i) for i in range(len(a) // 0x10000) if a[i*0x10000:(i+1)*0x10000] != b[i*0x10000:(i+1)*0x10000]))
EOF
)
if [ -z "$DIFF" ]; then echo "   the flash already equals the backup. Nothing to do."; exit 0; fi
echo "   $(echo $DIFF | wc -w) of 256 blocks (64 KB) differ: rewriting them"
for i in $DIFF; do
  OFF=$((i * BLK))
  dd if="$SRC" of=$W/blk bs=64k skip=$i count=1 status=none
  flash_erase -q $MTD $OFF $((BLK / ES))
  mtd_debug write $MTD $OFF $BLK $W/blk >/dev/null
done
sync
dd if=${MTD}ro of=$W/a.bin bs=64k status=none
dd if=${MTD}ro of=$W/b.bin bs=64k status=none
cmp -s $W/a.bin $W/b.bin || die "two reads after the restore differ; run ./restore.sh again"
[ "$(sha256sum $W/a.bin | cut -d' ' -f1)" = "$WANT" ] || die "flash after the restore differs from the backup; run ./restore.sh again"
echo "   flash sha256 now $WANT: byte-identical to the backup"
echo "Restored. Remove the SD card and power on: the board starts what it had before install.sh."
