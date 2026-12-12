#!/bin/bash
# install.sh - put the by-ai-for-ai EDK2 UEFI (v0.6.6 kit, firmware as v0.6.5) into the Orange Pi 4 Pro's SPI flash.
#
#   ./install.sh [--untested-boot0] [--i-know-what-im-doing] [vendor boot_package.fex]
#
# Run as root on the board, from an Orange Pi SD card image (5.15 or 6.6 kernel) or any Linux already booted on the
# board that shows the SPI flash as mtd0 (needs python3 and mtd-utils). It:
#   1. saves a FULL backup of the 16 MB flash next to this script (read twice, compared, sha256 printed)
#   2. identifies the boot0 in the flash against a table of known versions; unknown ones stop the install
#   3. builds the boot package from YOUR vendor files (ATF/SCP/DTB are never redistributed), trying the Orange Pi
#      package files on this system and the package already in the flash
#   4. checks the result is byte-identical to the package we tested on hardware (pinned SHA-256, never skipped)
#   5. writes only the package blocks (0x40000-0x3CFFFF) and verifies everything; boot0 and 0xF00000+ untouched
# ./restore.sh puts the backup from step 1 back exactly.
#
# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail
KIT=$(dirname "$(readlink -f "$0")")
cd "$KIT"
ISSUE=https://github.com/by-ai-for-ai/edk2-a733/issues/6

RESULT_SHA=cfd4bee2678c1829f1acfb1ea3d266c21320876b47b2c7609db930c6f6a91185      # the package tested on hardware (v0.6.5)

# boot0 in the SPI flash = its first 0x3a000 bytes. Our package runs after boot0 and replaces only the U-Boot item;
# BL31 (monitor), the SCP firmware and the SCP device tree stay the vendor's and must be byte-identical (step 4).
#   sha256 of boot0 | status | what it is
BOOT0_TABLE="
977e6a764720491225e3f65402e9b2fab9a0c357fac7b0cb81bee20d6258d03f tested   Orange Pi 1.0.6 (Linux 5.15 images)
7f0babc242c1e4614c7243bd2c45a980e4385727ffbb544a7c8f2d324cf8dc07 untested Orange Pi Linux 6.6 images (1.1.0; boot0 V0.6034)
"
# Not yet hardware-tested: 7f0babc2 is Orange Pi's current boot0_spinor_a733.fex (orangepi-build, shared by all their
# A733 boards since their Linux 6.6 update). Compared offline with 1.0.6: same header, size, load and hand-off; the
# differences are their DRAM library (V0.601 -> V0.6034) and a chip-ID check on boot parameters. The BL31, SCP and SCP
# device tree in their 6.6 packages are byte-identical to 1.0.6, so the package written here is the same.

UNTESTED_OK=0; FORCE=0; VENDOR_ARG=
for a in "$@"; do
  case $a in
    --untested-boot0) UNTESTED_OK=1 ;;
    --i-know-what-im-doing) FORCE=1; UNTESTED_OK=1 ;;
    -h|--help) sed -n '2,16p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    -*) echo "unknown option $a (see --help)"; exit 1 ;;
    *) VENDOR_ARG=$a ;;
  esac
done

die() { echo "ABORT: $*" >&2; echo "Nothing was written to the flash." >&2; exit 1; }
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 1; }
sha256sum -c SHA256SUMS --quiet || die "kit files do not match SHA256SUMS"
command -v python3 >/dev/null && command -v flash_erase >/dev/null && command -v mtd_debug >/dev/null ||
  die "needs python3 and mtd-utils (apt install mtd-utils)"
# 64 KB erase blocks on the vendor 5.15 kernel, 4 KB on some newer kernels (flash-spi.sh handles both)
grep -qE '^mtd0: 01000000 000(1|0)[0-9a-f]{4} ' /proc/mtd || { cat /proc/mtd; die "no 16 MB SPI-NOR at mtd0"; }
[ -r /dev/mtd0ro ] || die "/dev/mtd0ro missing"

T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
sha() { sha256sum "$1" | cut -d' ' -f1; }

echo "== 1. full backup of the SPI flash"
[ "$(df -Pk "$KIT" | awk 'NR==2{print $4}')" -gt 40000 ] || die "less than 40 MB free in $KIT for the backup"
dd if=/dev/mtd0ro of="$T/r1.bin" bs=64k status=none
dd if=/dev/mtd0ro of="$T/r2.bin" bs=64k status=none
cmp -s "$T/r1.bin" "$T/r2.bin" || die "two reads of the flash differ"
[ "$(stat -c %s "$T/r1.bin")" = 16777216 ] || die "flash read is not 16 MB"
FLASH_SHA=$(sha "$T/r1.bin")
save() {  # save <dest>: copy the flash read, verify, write <dest>.sha256
  cp "$T/r1.bin" "$1"; sync
  [ "$(sha "$1")" = "$FLASH_SHA" ] || die "backup file $1 does not read back correctly"
  echo "$FLASH_SHA  $(basename "$1")" > "$1.sha256"
}
BACKUP=$KIT/spi-backup-$(date +%Y%m%d-%H%M%S).bin
n=1; while [ -e "$BACKUP" ]; do BACKUP=$KIT/spi-backup-$(date +%Y%m%d-%H%M%S)-$n.bin; n=$((n + 1)); done
save "$BACKUP"
mkdir -p /root && cp "$BACKUP" "$BACKUP.sha256" /root/ 2>/dev/null || true
echo "   flash sha256 $FLASH_SHA"
echo "   saved $BACKUP (+ .sha256, copy in /root)"
# spi-original.bin = the flash as it was before the FIRST run of this kit; never overwritten. restore.sh uses it.
if [ ! -e "$KIT/spi-original.bin" ]; then
  save "$KIT/spi-original.bin"
  echo "   saved $KIT/spi-original.bin: the state before this kit's first install; ./restore.sh writes it back exactly"
else
  echo "   kept $KIT/spi-original.bin ($(cut -c1-16 "$KIT/spi-original.bin.sha256")...) from the first run"
fi
[ -f "$KIT/restore.sh" ] || die "restore.sh missing from the kit"

echo "== 2. boot0"
head -c 12 "$BACKUP" | tail -c 8 | grep -q 'eGON.BT0' || die "no boot0 at the start of the SPI flash (blank or foreign flash)"
BOOT0=$(head -c $((0x3a000)) "$BACKUP" | sha256sum | cut -d' ' -f1)
LINE=$(echo "$BOOT0_TABLE" | grep "^$BOOT0 " || true)
STATUS=$(echo "$LINE" | awk '{print $2}'); WHAT=$(echo "$LINE" | cut -d' ' -f3-)

# The package now at 0x40000 (vendor U-Boot or an earlier edk2-a733), for building and for reports
python3 - "$BACKUP" "$T/spi-pkg.fex" <<'EOF' || true
import struct, sys
d = open(sys.argv[1], 'rb').read()
if d[0x40000:0x4000d] == b'sunxi-package':
    vl = struct.unpack_from('<I', d, 0x40024)[0]
    if 0 < vl <= 0xF00000 - 0x40000:
        open(sys.argv[2], 'wb').write(d[0x40000:0x40000 + vl])
EOF
CANDS=()
[ -n "$VENDOR_ARG" ] && { [ -f "$VENDOR_ARG" ] || die "no such file: $VENDOR_ARG"; CANDS+=("$VENDOR_ARG"); }
for f in /usr/lib/linux-u-boot-*/boot_package_a733_nvme.fex /usr/lib/linux-u-boot-*/boot_package.fex; do
  [ -f "$f" ] && CANDS+=("$f"); done
[ -f "$T/spi-pkg.fex" ] && CANDS+=("$T/spi-pkg.fex")

report() {
  echo
  echo "Please post these lines on $ISSUE so we can check this version and add it:"
  echo '```'
  echo "board:        $(cat /proc/device-tree/model 2>/dev/null | tr -d '\0' || true)"
  echo "os:           $(grep -h '^VERSION=' /etc/orangepi-release 2>/dev/null || echo ?) kernel $(uname -r)"
  echo "boot0 sha256: $BOOT0"
  echo "flash sha256: $FLASH_SHA"
  for c in "${CANDS[@]+"${CANDS[@]}"}"; do
    n=$c; [ "$c" = "$T/spi-pkg.fex" ] && n="(package in SPI at 0x40000)"
    echo "package:      $(sha "$c")  $(stat -c %s "$c")  $n"
  done
  echo '```'
  echo "Your full backup is $BACKUP"
}

case $STATUS in
  tested) echo "   $BOOT0: $WHAT, tested" ;;
  untested)
    echo "   $BOOT0: $WHAT"
    echo "   This boot0 is known but NOT yet tested on hardware with this firmware (compared offline only)."
    if [ $UNTESTED_OK = 0 ]; then
      report
      echo
      echo "To be one of the first to test it, run again with --untested-boot0."
      echo "If the board then does not start the firmware: insert an Orange Pi SD card (the boot ROM always tries SD"
      echo "first), boot it, and run ./restore.sh from this directory. It writes the backup above back exactly."
      exit 2
    fi
    echo "   --untested-boot0 given: continuing. Recovery: Orange Pi SD card + ./restore.sh" ;;
  *)
    echo "   $BOOT0: UNKNOWN boot0, not in our table"
    report
    if [ $FORCE = 0 ]; then
      echo; echo "Stopped: this firmware was never run after this boot0. Nothing was written."; exit 3
    fi
    echo "   --i-know-what-im-doing given: continuing with an unknown boot0." ;;
esac

echo "== 3. build the package from your vendor files"
PKG=
for c in "${CANDS[@]+"${CANDS[@]}"}"; do
  n=$c; [ "$c" = "$T/spi-pkg.fex" ] && n="the package now in the SPI flash"
  if python3 mkpackage.py --stub stub.bin "$c" ORANGEPI4PRO_EFI.fd "$T/out.fex" > "$T/mk.log" 2>&1 &&
     [ "$(sha "$T/out.fex")" = "$RESULT_SHA" ]; then
    echo "   from $n ($(sha "$c" | cut -c1-16)...): byte-identical to the hardware-tested package"
    PKG=$T/out.fex; break
  fi
  echo "   from $n ($(sha "$c" | cut -c1-16)...): no match ($(grep -m1 -oE 'pkg sha256 [0-9a-f]{16}|Gate A: [A-Z]+|Error.*|assert.*' "$T/mk.log" || echo 'failed'))"
done
if [ -z "$PKG" ]; then
  report
  die "none of the vendor packages gives the tested package (its BL31, SCP or SCP device tree differ). Not overridable."
fi
if [ -f "$T/spi-pkg.fex" ] && [ "$(sha "$T/spi-pkg.fex")" = "$RESULT_SHA" ]; then
  echo "This firmware is already in the flash. Nothing to do."; exit 0
fi

echo "== 4. write"
bash flash-spi.sh "$PKG" "$BACKUP"
echo
echo "Installed. Power off, REMOVE the SD card, power on: the board now boots UEFI from SPI."
echo "To go back: boot an Orange Pi SD card (the boot ROM prefers SD) and run ./restore.sh here."
echo "Backup: $BACKUP"
