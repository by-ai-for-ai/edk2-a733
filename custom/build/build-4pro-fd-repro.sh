#!/bin/bash
# Reproduce the published ORANGEPI4PRO_EFI.fd: same absolute path as the author's tree (/home/jacob/edk2),
# platform merged into the EDK2 root, Ubuntu 24.04 toolchain (GCC 13.3), __DATE__/__TIME__ fixed through SOURCE_DATE_EPOCH (GCC), the clock itself is not touched.
set -euo pipefail
D=/srv/OrangePi4Pro/ref/by-ai-for-ai
SDE=$(date -u -d "${BUILD_STAMP:-2026-11-29 12:04:35}" +%s)
docker run --rm --memory=8g -u "$(id -u):$(id -g)" -e HOME=/tmp -e SOURCE_DATE_EPOCH="$SDE" \
  -v "$D/edk2-merged":/home/jacob/edk2 edk2-a733-build:u2404 bash -c '
set -eo pipefail
cd /home/jacob/edk2
export WORKSPACE=/home/jacob/edk2 GCC_AARCH64_PREFIX=aarch64-linux-gnu-
. edksetup.sh BaseTools >/dev/null
make -C BaseTools clean >/dev/null 2>&1 || true
make -C BaseTools -j8 >/tmp/basetools.log 2>&1 || { tail -30 /tmp/basetools.log; exit 1; }
rm -rf Build/OrangePi4Pro
build -p Platform/OrangePi/OrangePi4ProPkg/OrangePi4Pro.dsc -a AARCH64 -t GCC -b DEBUG -n 8
ls -l Build/OrangePi4Pro/DEBUG_GCC/FV/ORANGEPI4PRO_EFI.fd
'
