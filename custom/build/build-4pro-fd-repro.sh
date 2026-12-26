#!/bin/bash
# Reproduce the published ORANGEPI4PRO_EFI.fd: platform merged into the EDK2 root, Ubuntu 24.04 toolchain (GCC 13.3),
# __DATE__/__TIME__ fixed through SOURCE_DATE_EPOCH (GCC); the clock itself is not touched.
#   SRC_PATH    absolute path the published file was built at. It is embedded in the file, so it must match:
#               strings ORANGEPI4PRO_EFI.fd | grep -m1 /Build/OrangePi4Pro/   (the part before /Build)
#   MERGED_DIR  EDK2 core with patches/ applied and Platform/ and Silicon/ copied in (default: edk2-merged next to
#               this repository)
#   BUILD_STAMP UTC build time to reproduce
set -euo pipefail
: "${SRC_PATH:?set SRC_PATH to the build path embedded in the published file (see the header)}"
REPO=$(cd "$(dirname "$0")/../.." && pwd)
MERGED_DIR=${MERGED_DIR:-$(dirname "$REPO")/edk2-merged}
[ -f "$MERGED_DIR/edksetup.sh" ] || { echo "no merged EDK2 tree in $MERGED_DIR: set MERGED_DIR" >&2; exit 1; }
SDE=$(date -u -d "${BUILD_STAMP:-2026-11-29 12:04:35}" +%s)
docker run --rm --memory=8g -u "$(id -u):$(id -g)" -e HOME=/tmp -e SOURCE_DATE_EPOCH="$SDE" -e SRC_PATH="$SRC_PATH" \
  -v "$MERGED_DIR":"$SRC_PATH" "${IMAGE:-edk2-a733-build:u2404}" bash -c '
set -eo pipefail
cd "$SRC_PATH"
export WORKSPACE="$SRC_PATH" GCC_AARCH64_PREFIX=aarch64-linux-gnu-
. edksetup.sh BaseTools >/dev/null
make -C BaseTools clean >/dev/null 2>&1 || true
make -C BaseTools -j8 >/tmp/basetools.log 2>&1 || { tail -30 /tmp/basetools.log; exit 1; }
rm -rf Build/OrangePi4Pro
build -p Platform/OrangePi/OrangePi4ProPkg/OrangePi4Pro.dsc -a AARCH64 -t GCC -b DEBUG -n 8
ls -l Build/OrangePi4Pro/DEBUG_GCC/FV/ORANGEPI4PRO_EFI.fd
'
