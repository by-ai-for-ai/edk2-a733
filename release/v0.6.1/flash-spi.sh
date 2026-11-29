#!/bin/bash
# flash-spi.sh <package.fex> <reference full-flash backup.bin | "any">
#
# Writes an A733 boot package (toc1) to the SPI-NOR at 0x40000, from vendor
# Linux booted off an SD card (the boot ROM tries SD before SPI, so that SD is
# also the recovery path). Touches ONLY the 64 KB blocks the package needs:
# boot0 (0x0-0x3FFFF) and the UEFI variable store (0xF00000+) are never erased.
#
# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail
PKG=$1; REF=${2:-any}
MTD=/dev/mtd0; OFF=$((0x40000)); BLK=$((0x10000)); VARS=$((0xF00000))
W=$(mktemp -d)

grep -q '^mtd0: 01000000 00010000' /proc/mtd || { echo "ABORT: unexpected /proc/mtd"; cat /proc/mtd; exit 1; }
head -c 13 "$PKG" | grep -q sunxi-package || { echo "ABORT: not a sunxi-package"; exit 1; }
LEN=$(stat -c %s "$PKG"); END=$((OFF + LEN)); NB=$(( (LEN + BLK - 1) / BLK ))
[ $((OFF + NB * BLK)) -le $VARS ] || { echo "ABORT: package would reach the variable store"; exit 1; }

echo "== 1. backup + identity check"
dd if=${MTD}ro of=$W/before.bin bs=64k status=none
dd if=${MTD}ro of=$W/before2.bin bs=64k status=none
cmp $W/before.bin $W/before2.bin || { echo "ABORT: two reads differ"; exit 1; }
SHA=$(sha256sum $W/before.bin | cut -d' ' -f1); echo "   current flash sha256 $SHA"
cp $W/before.bin /root/spi-before-$(date +%Y%m%d-%H%M%S).bin
if [ "$REF" != any ]; then   # the variable store changes every boot: compare below it only
  cmp -n $VARS $W/before.bin "$REF" >/dev/null || { echo "ABORT: flash below 0xF00000 differs from $REF"; exit 1; }
  echo "   flash below 0xF00000 matches the reference backup"
fi

echo "== 2. erase $NB blocks at $(printf %#x $OFF)"
flash_erase $MTD $OFF $NB

echo "== 3. write $LEN bytes"
mtd_debug write $MTD $OFF $LEN "$PKG"

echo "== 4. verify package"
mtd_debug read $MTD $OFF $LEN $W/readback.bin >/dev/null
cmp "$PKG" $W/readback.bin && echo "   package readback: IDENTICAL"

echo "== 5. verify nothing else changed"
dd if=${MTD}ro of=$W/after.bin bs=64k status=none
python3 - "$W/before.bin" "$W/after.bin" "$PKG" $OFF $((OFF + NB * BLK)) <<'EOF'
import sys
b=open(sys.argv[1],'rb').read(); a=open(sys.argv[2],'rb').read(); p=open(sys.argv[3],'rb').read()
lo,hi=int(sys.argv[4]),int(sys.argv[5])
assert a[:lo]==b[:lo], 'boot0 region changed!'
assert a[hi:]==b[hi:], 'region above the package (incl. variable store) changed!'
assert a[lo:lo+len(p)]==p, 'package region mismatch'
assert a[lo+len(p):hi]==b'\xff'*(hi-lo-len(p)), 'tail of last block not erased'
print('   boot0 untouched, variable store untouched, package exact: OK')
EOF
sha256sum $W/after.bin | sed 's/^/   new flash sha256 /'
sync; echo "DONE. Power off, remove the SD card, power on."
