#!/bin/bash
# install.sh - put the by-ai-for-ai EDK2 UEFI (v0.6.4) into the Orange Pi 4 Pro's SPI flash.
#
# Run as root on the board, from the vendor Orange Pi Debian on an SD card OR from any Linux
# already booted on the board (needs python3 and mtd-utils). It:
#   1. checks the board: 16 MB SPI-NOR, the tested boot0, and the vendor boot package
#   2. builds the boot package from YOUR vendor files (ATF/SCP/DTB are never redistributed)
#   3. checks the result is byte-identical to the package we tested (pinned SHA-256)
#   4. writes only the package blocks (0x40000-0x3CFFFF), verifies everything, keeps a backup
#
# Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")"

VENDOR_PKG_SHA=e626234a6eb9420ac29f515dd6acc543e7f0876e3dc086eec2fe221a50cc54f2  # boot_package_a733_nvme.fex (Orange Pi 1.0.6)
BOOT0_SHA=977e6a764720491225e3f65402e9b2fab9a0c357fac7b0cb81bee20d6258d03f       # SPI boot0, first 0x3a000 bytes
RESULT_SHA=a4bc756f813973a0235ce2f0297972d131d94a3f4237489f09b516f6f656cb36      # the package tested on hardware

[ "$(id -u)" = 0 ] || { echo "run as root"; exit 1; }
sha256sum -c SHA256SUMS --quiet || { echo "ABORT: kit files do not match SHA256SUMS"; exit 1; }
command -v python3 >/dev/null && command -v flash_erase >/dev/null && command -v mtd_debug >/dev/null || {
  echo "ABORT: needs python3 and mtd-utils (apt install mtd-utils)"; exit 1; }
# 64 KB erase blocks on the vendor 5.15 kernel, 4 KB on Linux 6.18 (flash-spi.sh handles both)
grep -qE '^mtd0: 01000000 000(1|0)[0-9a-f]{4} ' /proc/mtd || { echo "ABORT: no 16 MB SPI-NOR at mtd0"; cat /proc/mtd; exit 1; }

VENDOR=${1:-$(ls /usr/lib/linux-u-boot-*/boot_package_a733_nvme.fex 2>/dev/null | head -1 || true)}
[ -n "$VENDOR" ] && [ -f "$VENDOR" ] || {
  echo "ABORT: vendor boot_package_a733_nvme.fex not found."
  echo "  It is in /usr/lib/linux-u-boot-*/ on the Orange Pi Debian image; pass its path as argument 1."; exit 1; }
echo "$VENDOR_PKG_SHA  $VENDOR" | sha256sum -c --quiet || { echo "ABORT: unknown vendor package version (tested: Orange Pi 1.0.6)"; exit 1; }

B0=$(dd if=/dev/mtd0ro bs=4096 count=58 status=none | sha256sum | cut -d' ' -f1)
[ "$B0" = "$BOOT0_SHA" ] || { echo "ABORT: SPI boot0 is not the tested one ($B0)"; exit 1; }

T=$(mktemp -d)
python3 mkpackage.py --stub stub.bin "$VENDOR" ORANGEPI4PRO_EFI.fd "$T/edk2-a733-boot_package.fex"
echo "$RESULT_SHA  $T/edk2-a733-boot_package.fex" | sha256sum -c --quiet || {
  echo "ABORT: built package differs from the tested one"; exit 1; }
echo "Package identical to the hardware-tested build."

bash flash-spi.sh "$T/edk2-a733-boot_package.fex" any
echo
echo "Installed. Power off, REMOVE the SD card, power on: the board now boots UEFI from SPI."
echo "To go back: boot any vendor SD card (the boot ROM prefers SD) and run ./restore.sh"
