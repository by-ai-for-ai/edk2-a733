#!/bin/bash
# flash-spi.sh <package.fex> <reference full-flash backup.bin | "any"> [boot0_spinor.fex]
#
# Writes an A733 boot package (toc1) to the SPI-NOR at 0x40000, from vendor
# Linux booted off an SD card (the boot ROM tries SD before SPI, so that SD is
# also the recovery path). Touches ONLY the 64 KB blocks the package needs:
# boot0 (0x0-0x3FFFF) and the UEFI variable store (0xF00000+) are never erased.
# With a third argument (a vendor SPI boot0) it also writes that at 0x0, but only where the flash is erased for the
# whole length of the boot0: an existing boot0 is never replaced, nothing is erased below 0x40000, and whatever
# lies between the end of boot0 and 0x40000 is left as it is. boot0 is written last, so a flash that was interrupted
# half-way has no boot0 and the boot ROM skips it.
#
# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail
PKG=$1; REF=${2:-any}; B0=${3:-}
MTD=/dev/mtd0; OFF=$((0x40000)); BLK=$((0x10000)); VARS=$((0xF00000))
W=$(mktemp -d)

# The vendor 5.15 kernel reports 64 KB erase blocks; Linux 6.18 (CONFIG_MTD_SPI_NOR_USE_4K_SECTORS) reports 4 KB.
# flash_erase counts in the device's own erase size, so take it from /proc/mtd.
read -r _ MTDSIZE ES _ < <(grep '^mtd0:' /proc/mtd) || true
[ "${MTDSIZE:-}" = 01000000 ] && { [ "$ES" = 00010000 ] || [ "$ES" = 00001000 ]; } || {
  echo "ABORT: unexpected /proc/mtd (want a 16 MB mtd0 with 4 KB or 64 KB erase blocks)"; cat /proc/mtd; exit 1; }
ES=$((0x$ES))
head -c 13 "$PKG" | grep -q sunxi-package || { echo "ABORT: not a sunxi-package"; exit 1; }
LEN=$(stat -c %s "$PKG"); END=$((OFF + LEN)); NB=$(( (LEN + BLK - 1) / BLK ))
[ $((OFF + NB * BLK)) -le $VARS ] || { echo "ABORT: package would reach the variable store"; exit 1; }
NE=$(( NB * BLK / ES ))   # erase blocks covering the same 64 KB-aligned region
B0LEN=0
if [ -n "$B0" ]; then
  head -c 12 "$B0" | tail -c 8 | grep -q 'eGON.BT0' || { echo "ABORT: $B0 is not a boot0"; exit 1; }
  B0LEN=$(stat -c %s "$B0"); [ "$B0LEN" -le $OFF ] || { echo "ABORT: boot0 larger than $(printf %#x $OFF)"; exit 1; }
fi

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

if [ -n "$B0" ]; then
  [ "$(head -c $B0LEN $W/before.bin | tr -d '\377' | wc -c)" = 0 ] || {
    echo "ABORT: the first $(printf %#x $B0LEN) bytes of the flash are not erased; refusing to write a boot0 over them"; exit 1; }
  echo "   first $(printf %#x $B0LEN) bytes are erased: boot0 will be written there after the package"
fi

echo "== 2. erase $((NB * BLK / 1024)) KB ($NE x $((ES / 1024)) KB blocks) at $(printf %#x $OFF)"
flash_erase $MTD $OFF $NE

echo "== 3. write $LEN bytes"
mtd_debug write $MTD $OFF $LEN "$PKG"

echo "== 4. verify package"
mtd_debug read $MTD $OFF $LEN $W/readback.bin >/dev/null
cmp "$PKG" $W/readback.bin && echo "   package readback: IDENTICAL"

if [ -n "$B0" ]; then
  echo "== 4b. write boot0 ($B0LEN bytes at 0x0)"
  mtd_debug write $MTD 0 $B0LEN "$B0"
  mtd_debug read $MTD 0 $B0LEN $W/b0read.bin >/dev/null
  cmp "$B0" $W/b0read.bin && echo "   boot0 readback: IDENTICAL"
fi

echo "== 5. verify nothing else changed"
dd if=${MTD}ro of=$W/after.bin bs=64k status=none
python3 - "$W/before.bin" "$W/after.bin" "$PKG" $OFF $((OFF + NB * BLK)) "$B0" <<'EOF'
import sys
b=open(sys.argv[1],'rb').read(); a=open(sys.argv[2],'rb').read(); p=open(sys.argv[3],'rb').read()
lo,hi=int(sys.argv[4]),int(sys.argv[5])
if sys.argv[6]:
    z=open(sys.argv[6],'rb').read()
    assert a[:len(z)]==z, 'boot0 region does not equal the boot0 file!'
    assert a[len(z):lo]==b[len(z):lo], 'bytes between boot0 and the package changed!'
    print('   boot0 written exactly, bytes between boot0 and the package unchanged')
else:
    assert a[:lo]==b[:lo], 'boot0 region changed!'
assert a[hi:]==b[hi:], 'region above the package (incl. variable store) changed!'
assert a[lo:lo+len(p)]==p, 'package region mismatch'
assert a[lo+len(p):hi]==b'\xff'*(hi-lo-len(p)), 'tail of last block not erased'
print('   %svariable store untouched, package exact: OK' % ('' if sys.argv[6] else 'boot0 untouched, '))
EOF
sha256sum $W/after.bin | sed 's/^/   new flash sha256 /'
sync; echo "DONE. Power off, remove the SD card, power on."
