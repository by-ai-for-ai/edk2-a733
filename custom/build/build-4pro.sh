#!/bin/bash
# Build ORANGEPI4PRO_EFI.fd in the edk2-a733-build container (Ubuntu 26.04, cross AArch64).
# EDK2 core: $D/edk2-build (tag edk2-stable202605). Platform overlay: $D/edk2-a733 (PACKAGES_PATH). Output: edk2-build/Build.
set -euo pipefail
D=/srv/OrangePi4Pro/ref/by-ai-for-ai
OVERLAY=${OVERLAY:-edk2-a733}
docker run --rm --memory=8g -u "$(id -u):$(id -g)" -e HOME=/tmp -e OVERLAY="$OVERLAY" -v "$D":/work ${IMAGE:-edk2-a733-build} bash -c '
set -eo pipefail
cd /work/edk2-build
export WORKSPACE=/work/edk2-build PACKAGES_PATH=/work/edk2-build:/work/$OVERLAY GCC_AARCH64_PREFIX=aarch64-linux-gnu-
. edksetup.sh BaseTools >/dev/null
make -C BaseTools clean >/dev/null 2>&1 || true
make -C BaseTools -j8 >/tmp/basetools.log 2>&1 || { tail -30 /tmp/basetools.log; exit 1; }
build -p Platform/OrangePi/OrangePi4ProPkg/OrangePi4Pro.dsc -a AARCH64 -t GCC -b DEBUG -n 8
ls -l Build/OrangePi4Pro/DEBUG_GCC/FV/ 2>/dev/null
'
