#!/bin/bash
# Build the A733 firmware in the edk2-a733-build:u2404 container (Dockerfile.ubuntu2404, cross AArch64).
#   EDK2_DIR  EDK2 core at tag edk2-stable202605 with patches/ applied (default: edk2-build next to this repository);
#             the output goes to $EDK2_DIR/Build
#   DSC       platform to build (default: the Orange Pi 4 Pro)
#   IMAGE     container image
set -euo pipefail
REPO=$(cd "$(dirname "$0")/../.." && pwd)
EDK2_DIR=${EDK2_DIR:-$(dirname "$REPO")/edk2-build}
DSC=${DSC:-Platform/OrangePi/OrangePi4ProPkg/OrangePi4Pro.dsc}
[ -f "$EDK2_DIR/edksetup.sh" ] || { echo "no EDK2 core in $EDK2_DIR: set EDK2_DIR" >&2; exit 1; }
docker run --rm --memory=8g -u "$(id -u):$(id -g)" -e HOME=/tmp -e DSC="$DSC" \
  -v "$EDK2_DIR":/work/edk2 -v "$REPO":/work/overlay:ro "${IMAGE:-edk2-a733-build:u2404}" bash -c '
set -eo pipefail
cd /work/edk2
export WORKSPACE=/work/edk2 PACKAGES_PATH=/work/edk2:/work/overlay GCC_AARCH64_PREFIX=aarch64-linux-gnu-
. edksetup.sh BaseTools >/dev/null
make -C BaseTools clean >/dev/null 2>&1 || true
make -C BaseTools -j8 >/tmp/basetools.log 2>&1 || { tail -30 /tmp/basetools.log; exit 1; }
build -p "$DSC" -a AARCH64 -t GCC -b DEBUG -n 8
ls -l Build/*/DEBUG_GCC/FV/*.fd
'
